// driver.c — NZL shared-memory kernel transport (kdmapper-mapped, no service).
//
// Protocol (recovered from the original driver.sys):
//   Section \BaseNamedObjects\<8-hex-key>, size 0x10454.
//   Registry HKLM\SYSTEM\NaCoreFilter: Key=magic DWORD, Shm=key string.
//   Worker thread polls client_seq/server_seq every 0.5 ms and executes
//   commands 1..10 (see include/nzl/shared.h).
//
// Shutdown (cmd 10): the overlay sends this on exit so the driver tears
// itself down — worker thread stops, section view is unmapped, the
// section object and registry key are deleted. The driver image pages
// stay mapped (kdmapper owns that allocation) but are inert: no thread,
// no section, no registry. The loader can then map a fresh instance
// immediately — no reboot needed to retest.
//
// Build: WDK (see README). The driver has no DriverUnload; kdmapper
// maps it and the worker thread runs until cmd 10.
#include <ntddk.h>

// ---- Compatibility declarations ------------------------------------
// MmCopyVirtualMemory is exported by ntoskrnl but absent from WDK
// headers (identical redeclaration is legal if a WDK adds it).
NTSYSAPI NTSTATUS NTAPI MmCopyVirtualMemory(
    PEPROCESS SourceProcess, PVOID SourceAddress,
    PEPROCESS TargetProcess, PVOID TargetAddress,
    SIZE_T BufferSize, KPROCESSOR_MODE PreviousMode, PSIZE_T ReturnSize);
NTSYSAPI NTSTATUS NTAPI PsLookupProcessByProcessId(HANDLE ProcessId,
                                                   PEPROCESS* Process);
NTSYSAPI PPEB NTAPI PsGetProcessPeb(PEPROCESS Process);

#if !defined(_MSC_VER)
// Mingw-DDK shim used only for the Linux cross syntax check
// (scripts/build.sh notes); the WDK build uses the real types.
typedef struct _NZL_KAPC_STATE { PVOID opaque[16]; } KAPC_STATE, *PRKAPC_STATE;
typedef struct _NZL_MEMORY_BASIC_INFORMATION {
  PVOID BaseAddress;
  PVOID AllocationBase;
  ULONG AllocationProtect;
  SIZE_T RegionSize;
  ULONG State;
  ULONG Protect;
  ULONG Type;
} MEMORY_BASIC_INFORMATION;
NTSYSAPI NTSTATUS NTAPI ZwQueryVirtualMemory(HANDLE ProcessHandle,
    PVOID BaseAddress, ULONG MemoryInformationClass, PVOID MemoryInformation,
    SIZE_T MemoryInformationLength, PSIZE_T ReturnLength);
NTSYSAPI NTSTATUS NTAPI ZwAllocateVirtualMemory(HANDLE ProcessHandle,
    PVOID* BaseAddress, ULONG_PTR ZeroBits, PSIZE_T RegionSize,
    ULONG AllocationType, ULONG Protect);
NTSYSAPI VOID NTAPI KeStackAttachProcess(PEPROCESS Process, PRKAPC_STATE ApcState);
NTSYSAPI VOID NTAPI KeUnstackDetachProcess(PRKAPC_STATE ApcState);
#ifndef MemoryBasicInformation
#define MemoryBasicInformation 0
#endif
#endif

#define SHM_SIZE   0x10454
#define DATA_OFF   0x454
#define BULK_OFF   0x54
#define BULK_MAX   64
#define READ_MAX   0x10000
#define SCAN_MAX   0x100
#define POOL_TAG   'csNl' // "Nlsc" LE

// Shared view (offsets must match include/nzl/shared.h).
typedef struct _SHM {
  volatile LONG client_seq; // +0x00
  volatile LONG server_seq; // +0x04
  ULONG magic;              // +0x08
  ULONG cmd;                // +0x0c
  ULONG pid;                // +0x10
  ULONG size;               // +0x14
  ULONGLONG addr;           // +0x18
  ULONG protect;            // +0x20
  ULONG count;              // +0x24
  ULONG total;              // +0x28
  NTSTATUS status;          // +0x2c
  ULONG reserved;           // +0x30
  // +0x34 QueryResult (0x1c), +0x54 BulkEntry[64], +0x454 data[0x10000]
} SHM;

static ULONG g_magic = 0;
static PVOID g_view = NULL;
static HANDLE g_thread = NULL;
static HANDLE g_secHandle = NULL; // kept open so shutdown can delete it
static HANDLE g_regKey = NULL;    // kept open so shutdown can delete it
static volatile LONG g_stop = 0;

static void Hex8(ULONG v, WCHAR out[9]) {
  static const WCHAR hex[] = L"0123456789ABCDEF";
  for (int i = 7; i >= 0; --i) { out[i] = hex[v & 0xF]; v >>= 4; }
  out[8] = 0;
}

// ---- Command handlers (each sets shm->status) ----

static NTSTATUS DoRead(SHM* s) {
  ULONG size = s->size;
  ULONGLONG src = s->addr;
  if (size == 0 || size > READ_MAX) return STATUS_INVALID_PARAMETER;
  if (src >= 0x800000000000ULL) return STATUS_INVALID_PARAMETER;
  if (size > 0x800000000000ULL - src) return STATUS_INVALID_PARAMETER;
  PEPROCESS proc = NULL;
  NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)s->pid, &proc);
  if (!NT_SUCCESS(st)) return st;
  SIZE_T done = 0;
  st = MmCopyVirtualMemory(proc, (PVOID)(ULONG_PTR)src,
                           IoGetCurrentProcess(), (PVOID)((PUCHAR)g_view + DATA_OFF),
                           size, KernelMode, &done);
  ObDereferenceObject(proc);
  if (!NT_SUCCESS(st)) return st;
  if (done != size) return STATUS_PARTIAL_COPY;
  return STATUS_SUCCESS;
}

static NTSTATUS DoWrite(SHM* s) {
  ULONG size = s->size;
  ULONGLONG dst = s->addr;
  if (size == 0 || size > READ_MAX) return STATUS_INVALID_PARAMETER;
  if (dst >= 0x800000000000ULL) return STATUS_INVALID_PARAMETER;
  if (size > 0x800000000000ULL - dst) return STATUS_INVALID_PARAMETER;
  PEPROCESS proc = NULL;
  NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)s->pid, &proc);
  if (!NT_SUCCESS(st)) return st;
  SIZE_T done = 0;
  st = MmCopyVirtualMemory(IoGetCurrentProcess(), (PVOID)((PUCHAR)g_view + DATA_OFF),
                           proc, (PVOID)(ULONG_PTR)dst,
                           size, KernelMode, &done);
  ObDereferenceObject(proc);
  if (!NT_SUCCESS(st)) return st;
  if (done != size) return STATUS_PARTIAL_COPY;
  return STATUS_SUCCESS;
}

static NTSTATUS DoGetPeb(SHM* s) {
  PEPROCESS proc = NULL;
  NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)s->pid, &proc);
  if (!NT_SUCCESS(st)) return st;
  PPEB peb = PsGetProcessPeb(proc);
  ObDereferenceObject(proc);
  if (!peb) return STATUS_INVALID_PARAMETER;
  *(ULONGLONG*)((PUCHAR)g_view + DATA_OFF) = (ULONGLONG)(ULONG_PTR)peb;
  return STATUS_SUCCESS;
}

static NTSTATUS DoGetImageBase(SHM* s) {
  PEPROCESS proc = NULL;
  NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)s->pid, &proc);
  if (!NT_SUCCESS(st)) return st;
  PPEB peb = PsGetProcessPeb(proc);
  if (!peb) { ObDereferenceObject(proc); return STATUS_INVALID_PARAMETER; }
  ULONGLONG base = 0;
  SIZE_T done = 0;
  // PEB+0x10 = ImageBaseAddress.
  st = MmCopyVirtualMemory(proc, (PVOID)((PUCHAR)peb + 0x10),
                           IoGetCurrentProcess(), &base, 8, KernelMode, &done);
  ObDereferenceObject(proc);
  if (!NT_SUCCESS(st)) return st;
  if (done != 8) return STATUS_PARTIAL_COPY;
  *(ULONGLONG*)((PUCHAR)g_view + DATA_OFF) = base;
  return STATUS_SUCCESS;
}

static NTSTATUS DoQueryVm(SHM* s) {
  ULONGLONG addr = s->addr;
  if (addr >= 0x800000000000ULL) return STATUS_INVALID_PARAMETER;
  PEPROCESS proc = NULL;
  NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)s->pid, &proc);
  if (!NT_SUCCESS(st)) return st;
  KAPC_STATE apc;
  KeStackAttachProcess(proc, &apc);
  MEMORY_BASIC_INFORMATION mbi;
  RtlZeroMemory(&mbi, sizeof(mbi));
  SIZE_T ret = 0;
  st = ZwQueryVirtualMemory((HANDLE)-1, (PVOID)(ULONG_PTR)addr,
                            MemoryBasicInformation, &mbi, sizeof(mbi), &ret);
  KeUnstackDetachProcess(&apc);
  ObDereferenceObject(proc);
  if (!NT_SUCCESS(st)) return st;
  PUCHAR out = (PUCHAR)g_view + 0x34;
  *(ULONGLONG*)(out + 0x00) = (ULONGLONG)(ULONG_PTR)mbi.BaseAddress;
  *(ULONGLONG*)(out + 0x08) = (ULONGLONG)mbi.RegionSize;
  *(ULONG*)(out + 0x10) = mbi.State;
  *(ULONG*)(out + 0x14) = mbi.Protect;
  *(ULONG*)(out + 0x18) = mbi.Type;
  *(ULONG*)(out + 0x1c) = 0;
  return STATUS_SUCCESS;
}

static NTSTATUS DoBulkRead(SHM* s) {
  ULONG count = s->count;
  ULONG total = s->total;
  if (count == 0 || count > BULK_MAX) return STATUS_INVALID_PARAMETER;
  if (total == 0 || total > READ_MAX) return STATUS_INVALID_PARAMETER;
  PUCHAR buf = (PUCHAR)ExAllocatePoolWithTag(NonPagedPool, total, POOL_TAG);
  if (!buf) return STATUS_INSUFFICIENT_RESOURCES;
  RtlZeroMemory(buf, total);
  PEPROCESS proc = NULL;
  NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)s->pid, &proc);
  if (!NT_SUCCESS(st)) { ExFreePoolWithTag(buf, POOL_TAG); return st; }
  for (ULONG i = 0; i < count; ++i) {
    PUCHAR e = (PUCHAR)g_view + BULK_OFF + (SIZE_T)i * 16;
    ULONGLONG src = *(ULONGLONG*)(e + 0);
    ULONG off = *(ULONG*)(e + 8);
    ULONG sz = *(ULONG*)(e + 12);
    if (sz == 0) continue;
    if ((ULONGLONG)off + sz > total) continue;
    if (src >= 0x800000000000ULL) continue;
    SIZE_T done = 0;
    MmCopyVirtualMemory(proc, (PVOID)(ULONG_PTR)src,
                        IoGetCurrentProcess(), buf + off, sz, KernelMode, &done);
  }
  ObDereferenceObject(proc);
  RtlCopyMemory((PUCHAR)g_view + DATA_OFF, buf, total);
  ExFreePoolWithTag(buf, POOL_TAG);
  return STATUS_SUCCESS;
}

static NTSTATUS DoAlloc(SHM* s) {
  PEPROCESS proc = NULL;
  NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)s->pid, &proc);
  if (!NT_SUCCESS(st)) return st;
  KAPC_STATE apc;
  KeStackAttachProcess(proc, &apc);
  PVOID base = (PVOID)(ULONG_PTR)s->addr;
  SIZE_T region = 0x1000;
  ULONG prot = s->protect;
  st = ZwAllocateVirtualMemory((HANDLE)-1, &base, 0, &region,
                               MEM_COMMIT | MEM_RESERVE, prot);
  KeUnstackDetachProcess(&apc);
  ObDereferenceObject(proc);
  if (!NT_SUCCESS(st)) return st;
  *(ULONGLONG*)((PUCHAR)g_view + DATA_OFF) = (ULONGLONG)(ULONG_PTR)base;
  return STATUS_SUCCESS;
}

// Heap scan: find qwords == pattern in committed private memory.
// Args: pid@0x10, resume@0x18, max@0x24, pattern@0x454.
// Out: results@0x454, resume@0x18, count@0x24.
static NTSTATUS DoScan(SHM* s, ULONGLONG* out_resume, ULONG* out_count) {
  ULONG max = s->count;
  if (max == 0 || max > SCAN_MAX) max = SCAN_MAX;
  ULONGLONG resume = s->addr;
  ULONGLONG pattern = *(ULONGLONG*)((PUCHAR)g_view + DATA_OFF);
  if (resume >= 0x800000000000ULL) return STATUS_INVALID_PARAMETER;
  PEPROCESS proc = NULL;
  NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)s->pid, &proc);
  if (!NT_SUCCESS(st)) return st;
  PUCHAR buf = (PUCHAR)ExAllocatePoolWithTag(NonPagedPool, READ_MAX, POOL_TAG);
  if (!buf) { ObDereferenceObject(proc); return STATUS_INSUFFICIENT_RESOURCES; }
  ULONG found = 0;
  ULONGLONG scanned = 0;
  ULONGLONG cur = resume;
  while (found < max && scanned < 0x8000000ULL && cur < 0x800000000000ULL) {
    KAPC_STATE apc;
    KeStackAttachProcess(proc, &apc);
    MEMORY_BASIC_INFORMATION mbi;
    RtlZeroMemory(&mbi, sizeof(mbi));
    SIZE_T ret = 0;
    st = ZwQueryVirtualMemory((HANDLE)-1, (PVOID)(ULONG_PTR)cur,
                              MemoryBasicInformation, &mbi, sizeof(mbi), &ret);
    KeUnstackDetachProcess(&apc);
    if (!NT_SUCCESS(st)) break;
    ULONGLONG base = (ULONGLONG)(ULONG_PTR)mbi.BaseAddress;
    ULONGLONG end = base + (ULONGLONG)mbi.RegionSize;
    if (end <= cur) break;
    if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
        !(mbi.Protect & PAGE_GUARD)) {
      ULONGLONG p = (cur > base) ? cur : base;
      p = (p + 7) & ~7ULL;
      while (p + 8 <= end && found < max && scanned < 0x8000000ULL) {
        ULONG chunk = READ_MAX;
        ULONGLONG remain = end - p;
        if (remain < chunk) chunk = (ULONG)remain;
        if (chunk < 8) break;
        SIZE_T done = 0;
        NTSTATUS cst = MmCopyVirtualMemory(proc, (PVOID)(ULONG_PTR)p,
                                           IoGetCurrentProcess(), buf,
                                           chunk, KernelMode, &done);
        if (!NT_SUCCESS(cst) || done < 8) break;
        for (SIZE_T o = 0; o + 8 <= done && found < max; o += 8) {
          if (*(ULONGLONG*)(buf + o) == pattern) {
            *(ULONGLONG*)((PUCHAR)g_view + DATA_OFF + (SIZE_T)found * 8) = p + o;
            ++found;
          }
        }
        scanned += done;
        p += done;
        if (done < chunk) break;
      }
      cur = end;
    } else {
      cur = end;
    }
  }
  ExFreePoolWithTag(buf, POOL_TAG);
  ObDereferenceObject(proc);
  *out_resume = cur;
  *out_count = found;
  return STATUS_SUCCESS;
}

// ---- Shutdown: tear the transport down so the loader can re-map ----
// Order matters: ack the client first (so it doesn't hang), then unmap
// and delete the section + registry key. The worker thread exits right
// after this returns; it must not touch the view again.
static NTSTATUS DoShutdown(SHM* s) {
  LONG c = InterlockedCompareExchange(&s->client_seq, 0, 0);
  s->status = STATUS_SUCCESS;
  InterlockedExchange(&s->server_seq, c); // ack before unmapping
  g_stop = 1;

  // Unmap our view of the section.
  if (g_view) {
    ZwUnmapViewOfSection((HANDLE)-1, g_view);
    g_view = NULL;
  }
  // Close our section handle. The section object is destroyed once the
  // overlay also closes its mapping (it does so right after sending
  // this command), so the name disappears and a fresh map can reuse it.
  if (g_secHandle) {
    ZwClose(g_secHandle);
    g_secHandle = NULL;
  }
  // Delete the registry key so the loader sees a clean state.
  if (g_regKey) {
    ZwDeleteKey(g_regKey);
    ZwClose(g_regKey);
    g_regKey = NULL;
  }
  return STATUS_SUCCESS;
}

static VOID Worker(PVOID ctx) {
  UNREFERENCED_PARAMETER(ctx);
  SHM* s = (SHM*)g_view;
  LARGE_INTEGER delay;
  delay.QuadPart = -5000; // 0.5 ms in 100 ns units
  while (!g_stop) {
    LONG c = InterlockedCompareExchange(&s->client_seq, 0, 0);
    LONG v = InterlockedCompareExchange(&s->server_seq, 0, 0);
    if (c != v) {
      if (s->cmd == 10) {
        // Shutdown: DoShutdown unmaps the view; do not touch s after.
        DoShutdown(s);
        break;
      }
      NTSTATUS st = STATUS_INVALID_PARAMETER;
      if (s->magic != g_magic) {
        st = STATUS_ACCESS_DENIED;
      } else if (s->cmd < 1 || s->cmd > 9) {
        st = STATUS_INVALID_PARAMETER;
      } else {
        switch (s->cmd) {
          case 1: st = DoRead(s); break;
          case 2: st = DoWrite(s); break;
          case 3: st = DoGetPeb(s); break;
          case 4: st = DoGetImageBase(s); break;
          case 5: st = DoQueryVm(s); break;
          case 6: st = DoBulkRead(s); break;
          case 7: st = DoAlloc(s); break;
          case 8: st = STATUS_INVALID_PARAMETER; break;
          case 9: {
            ULONGLONG r = 0; ULONG n = 0;
            st = DoScan(s, &r, &n);
            if (NT_SUCCESS(st)) { s->addr = r; s->count = n; }
            break;
          }
          default: st = STATUS_INVALID_PARAMETER; break;
        }
      }
      s->status = st;
      InterlockedExchange(&s->server_seq, c);
    }
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
  }
  PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS CreateSectionAndPublish(const WCHAR key[9]) {
  UNICODE_STRING name;
  WCHAR full[64];
  // Concatenate L"\\BaseNamedObjects\\" + key without CRT (kernel-safe).
  static const WCHAR prefix[] = L"\\BaseNamedObjects\\";
  int i = 0;
  for (; prefix[i] != 0 && i < 62; ++i) full[i] = prefix[i];
  for (int k = 0; key[k] != 0 && i < 62; ++k, ++i) full[i] = key[k];
  full[i] = 0;
  RtlInitUnicodeString(&name, full);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE, NULL, NULL);
  LARGE_INTEGER maxSize;
  maxSize.QuadPart = SHM_SIZE;
  HANDLE hSec = NULL;
  NTSTATUS st = ZwCreateSection(&hSec, SECTION_ALL_ACCESS, &oa, &maxSize,
                                PAGE_READWRITE, SEC_COMMIT, NULL);
  if (!NT_SUCCESS(st)) return st;
  g_secHandle = hSec; // kept open for shutdown
  SIZE_T viewSize = SHM_SIZE;
  PVOID view = NULL;
  st = ZwMapViewOfSection(hSec, (HANDLE)-1, &view, 0, 0, NULL, &viewSize,
                          ViewShare, 0, PAGE_READWRITE);
  if (!NT_SUCCESS(st)) return st;
  g_view = view;
  RtlZeroMemory(view, SHM_SIZE);

  // Registry: HKLM\SYSTEM\NaCoreFilter { Key=magic, Shm=key }
  UNICODE_STRING regPath;
  RtlInitUnicodeString(&regPath, L"\\Registry\\Machine\\SYSTEM\\NaCoreFilter");
  OBJECT_ATTRIBUTES roa;
  InitializeObjectAttributes(&roa, &regPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
  HANDLE hKey = NULL;
  st = ZwCreateKey(&hKey, KEY_ALL_ACCESS, &roa, 0, NULL, REG_OPTION_NON_VOLATILE, NULL);
  if (!NT_SUCCESS(st)) return st;
  g_regKey = hKey; // kept open for shutdown
  UNICODE_STRING vKey, vShm;
  RtlInitUnicodeString(&vKey, L"Key");
  RtlInitUnicodeString(&vShm, L"Shm");
  ZwSetValueKey(hKey, &vKey, 0, REG_DWORD, &g_magic, sizeof(g_magic));
  ZwSetValueKey(hKey, &vShm, 0, REG_SZ, (PVOID)key, 9 * sizeof(WCHAR));
  // Debug markers (parity with original; harmless).
  const ULONG dbg[7] = {0xeeee0001,0xeeee0002,0xeeee0003,0xeeee0004,
                        0xeeee0005,0xeeee0006,0xeeee0007};
  const WCHAR* dbgNames[7] = {L"DbgSd",L"DbgAcl",L"DbgAce1",L"DbgAce2",
                              L"DbgAce3",L"DbgDacl",L"DbgSection"};
  for (int i = 0; i < 7; ++i) {
    UNICODE_STRING n; RtlInitUnicodeString(&n, dbgNames[i]);
    ZwSetValueKey(hKey, &n, 0, REG_DWORD, (PVOID)&dbg[i], sizeof(ULONG));
  }
  return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg) {
  UNREFERENCED_PARAMETER(drv);
  UNREFERENCED_PARAMETER(reg);
  // Magic + key from KUSER_SHARED_DATA tick ^ driver base ^ constant.
  ULONG tick = *(volatile ULONG*)0xfffff78000000320ULL;
  ULONG base = (ULONG)((ULONG_PTR)DriverEntry >> 32) ^ (ULONG)(ULONG_PTR)DriverEntry;
  g_magic = tick ^ base ^ 0xc3a7f519UL;
  WCHAR key[9];
  Hex8(g_magic, key);
  NTSTATUS st = CreateSectionAndPublish(key);
  if (!NT_SUCCESS(st)) return st;
  st = PsCreateSystemThread(&g_thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, Worker, NULL);
  if (!NT_SUCCESS(st)) return st;
  ZwClose(g_thread);
  return STATUS_SUCCESS;
}
