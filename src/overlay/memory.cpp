// memory.cpp — DriverMemory client + GameAssembly finder + chain resolver.
#include "nzl/memory.h"
#include "nzl/config.h"
#include <windows.h>
#include <cstdio>
#include <cstring>

namespace nzl {

// Re-entrant client-side lock: the shared-memory protocol is strictly
// one-at-a-time (single header), so every entry point - including calls
// from the background scanner thread - serializes here.
struct AutoLock {
  CRITICAL_SECTION& cs;
  explicit AutoLock(CRITICAL_SECTION& c) : cs(c) { EnterCriticalSection(&cs); }
  ~AutoLock() { LeaveCriticalSection(&cs); }
};

class DriverMemory : public IMemory {
 public:
  DriverMemory() { InitializeCriticalSection(&cs_); }
  ~DriverMemory() override { detach(); DeleteCriticalSection(&cs_); }

  // Local session cache (%TEMP%\nzl.session) - survives overlay restarts
  // after the driver's registry key was removed. Format: name\nmagic\n.
  static void cache_path(WCHAR* out, size_t cap) {
    WCHAR tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    swprintf_s(out, cap, L"%snzl.session", tmp);
  }
  static void write_cache(const WCHAR* shm, DWORD magic) {
    WCHAR p[MAX_PATH + 16];
    cache_path(p, MAX_PATH + 16);
    FILE* f = _wfopen(p, L"w");
    if (!f) return;
    fwprintf(f, L"%s\n%lu\n", shm, (unsigned long)magic);
    fclose(f);
  }
  static bool read_cache(WCHAR* shm, DWORD& magic) {
    WCHAR p[MAX_PATH + 16];
    cache_path(p, MAX_PATH + 16);
    FILE* f = _wfopen(p, L"r");
    if (!f) return false;
    unsigned long m = 0;
    bool ok = fwscanf(f, L"%31ls\n%lu", shm, &m) == 2 && shm[0] != 0;
    fclose(f);
    magic = (DWORD)m;
    return ok;
  }
  static void del_cache() {
    WCHAR p[MAX_PATH + 16];
    cache_path(p, MAX_PATH + 16);
    DeleteFileW(p);
  }

  bool attach() {
    timeBeginPeriod(1);
    DWORD magic = 0;
    WCHAR shm[32] = {0};
    bool got = false;
    // 1) Registry (fresh driver load). The fixed-name key is a static
    // signature - once we hold the names we cache them locally and drop
    // the key (same idea as the reference's %TEMP%\focus.key).
    HKEY h = NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\NaCoreFilter",
                      0, KEY_READ, &h) == ERROR_SUCCESS) {
      DWORD sz = sizeof(magic);
      DWORD shmSz = sizeof(shm);
      LSTATUS s1 = RegQueryValueExW(h, L"Key", NULL, NULL, (BYTE*)&magic, &sz);
      LSTATUS s2 = RegQueryValueExW(h, L"Shm", NULL, NULL, (BYTE*)shm, &shmSz);
      RegCloseKey(h);
      if (s1 == ERROR_SUCCESS && s2 == ERROR_SUCCESS && shm[0] != 0) {
        got = true;
        write_cache(shm, magic);
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, L"SYSTEM\\NaCoreFilter");
      }
    }
    // 2) Local cache (overlay restarted after the key was removed).
    if (!got) {
      if (!read_cache(shm, magic)) return false;
    }
    magic_ = magic;
    WCHAR full[64];
    swprintf_s(full, L"Global\\%s", shm);
    HANDLE hMap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, full);
    if (!hMap) return false;
    void* view = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, kShmSize);
    if (!view) { CloseHandle(hMap); return false; }
    hMap_ = hMap;
    view_ = (volatile uint8_t*)view;
    return true;
  }
  void detach() {
    if (view_) { UnmapViewOfFile((void*)view_); view_ = nullptr; }
    if (hMap_) { CloseHandle(hMap_); hMap_ = nullptr; }
  }

  bool read(uint32_t pid, uint64_t addr, void* dst, uint32_t size) override {
    // rev13: MUST hold the lock - an unlocked read racing the render
    // thread's bulk_read corrupted the shared command header in both
    // directions (garbage/zeros + handshake timeout storms).
    AutoLock lock(cs_);
    if (!call(Cmd::Read, pid, addr, size, 0, 0)) return false;
    std::memcpy(dst, (const void*)(view_ + kOffData), size);
    return true;
  }
  bool write(uint32_t pid, uint64_t addr, const void* src, uint32_t size) override {
    AutoLock lock(cs_);
    std::memcpy((void*)(view_ + kOffData), src, size);
    return call(Cmd::Write, pid, addr, size, 0, 0);
  }
  bool get_peb(uint32_t pid, uint64_t& peb) override {
    AutoLock lock(cs_);
    if (!call(Cmd::GetPeb, pid, 0, 0, 0, 0)) return false;
    std::memcpy(&peb, (const void*)(view_ + kOffData), 8);
    return true;
  }
  bool get_image_base(uint32_t pid, uint64_t& base) override {
    AutoLock lock(cs_);
    if (!call(Cmd::GetImageBase, pid, 0, 0, 0, 0)) return false;
    std::memcpy(&base, (const void*)(view_ + kOffData), 8);
    return true;
  }
  bool query_vm(uint32_t pid, uint64_t addr, QueryResult& out) override {
    AutoLock lock(cs_);
    if (!call(Cmd::QueryVm, pid, addr, 0, 0, 0)) return false;
    std::memcpy(&out, (const void*)(view_ + kOffQuery), sizeof(out));
    return true;
  }
  bool bulk_read(uint32_t pid, const std::vector<BulkReq>& reqs,
                 uint32_t total, void* dst) override {
    AutoLock lock(cs_);
    if (reqs.empty() || reqs.size() > kShmBulkMax) return false;
    // Fill bulk table at 0x54.
    for (size_t i = 0; i < reqs.size(); ++i) {
      uint8_t* e = (uint8_t*)view_ + kOffBulk + i * 16;
      std::memcpy(e + 0, &reqs[i].src, 8);
      std::memcpy(e + 8, &reqs[i].offset, 4);
      std::memcpy(e + 12, &reqs[i].size, 4);
    }
    if (!call(Cmd::BulkRead, pid, 0, 0, (uint32_t)reqs.size(), total)) return false;
    std::memcpy(dst, (const void*)(view_ + kOffData), total);
    return true;
  }
  bool alloc(uint32_t pid, uint64_t base, uint32_t protect, uint64_t& out) override {
    if (!call(Cmd::Alloc, pid, base, 0, protect, 0)) return false;
    std::memcpy(&out, (const void*)(view_ + kOffData), 8);
    return true;
  }
  bool scan(uint32_t pid, uint64_t pattern, uint64_t& resume,
            uint32_t max_results, std::vector<uint64_t>& out) override {
    AutoLock lock(cs_);
    std::memcpy((void*)(view_ + kOffData), &pattern, 8);
    if (!call(Cmd::Scan, pid, resume, 0, max_results, 0)) return false;
    uint32_t n = 0;
    std::memcpy(&n, (const void*)(view_ + 0x24), 4);
    std::memcpy(&resume, (const void*)(view_ + 0x18), 8);
    out.resize(n);
    if (n) std::memcpy(out.data(), (const void*)(view_ + kOffData), n * 8);
    return true;
  }

  // Send cmd 10 so the driver unmaps its section, deletes the registry
  // key and stops its worker. After this the loader can map a fresh
  // driver without a reboot. The view is unmapped by the driver, so we
  // must not touch it afterwards — detach() only closes our handle.
  void shutdown() override {
    AutoLock lock(cs_);
    if (!view_) return;
    auto* h = (ShmHeader*)view_;
    h->magic = magic_;
    h->cmd = (uint32_t)Cmd::Shutdown;
    h->pid = 0; h->size = 0; h->addr = 0; h->count = 0; h->total = 0;
    InterlockedIncrement((volatile LONG*)view_);
    uint32_t seq = *(volatile uint32_t*)view_;
    ULONGLONG t0 = GetTickCount64();
    while (*(volatile uint32_t*)(view_ + 4) < seq) {
      if (GetTickCount64() - t0 > kCmdTimeoutMs) break;
      _mm_pause();
    }
    // Driver has unmapped its view; drop ours.
    detach();
    del_cache(); // session is gone with the driver
  }

 private:
  bool call(Cmd cmd, uint32_t pid, uint64_t addr, uint32_t size,
            uint32_t count, uint32_t total) {
    if (!view_) return false;
    auto* h = (ShmHeader*)view_;
    h->magic = magic_;
    h->cmd = (uint32_t)cmd;
    h->pid = pid;
    h->size = size;
    h->addr = addr;
    h->count = count;
    h->total = total;
    InterlockedIncrement((volatile LONG*)view_); // client_seq++
    uint32_t seq = *(volatile uint32_t*)view_;
    ULONGLONG t0 = GetTickCount64();
    // rev13: ack >= seq, not == - a missed/extra seq bump must not spin
    // until the full timeout.
    while (*(volatile uint32_t*)(view_ + 4) < seq) {
      if (GetTickCount64() - t0 > kCmdTimeoutMs) return false;
      _mm_pause();
    }
    return h->status >= 0;
  }
  HANDLE hMap_ = nullptr;
  volatile uint8_t* view_ = nullptr;
  uint32_t magic_ = 0;
  CRITICAL_SECTION cs_;
};

// ---- GameAssembly finder (PEB/VM walk, mirrors original 0x140003440) ----
uint64_t find_game_assembly(IMemory& mem, uint32_t pid) {
  // Fast path: PEB -> Ldr -> InLoadOrderModuleList (tens of reads,
  // milliseconds). The old VAD walk below is the slow fallback.
  uint64_t peb = 0;
  if (mem.get_peb(pid, peb) && peb) {
    uint64_t ldr = 0;
    if (mem.read(pid, peb + 0x18, &ldr, 8) && ldr) {
      uint64_t head = ldr + 0x10; // InLoadOrderModuleList head
      uint64_t flink = 0;
      if (mem.read(pid, head, &flink, 8) && flink) {
        for (int i = 0; i < 512 && flink && flink != head; ++i) {
          uint64_t base = 0, namePtr = 0;
          uint16_t nameLen = 0;
          mem.read(pid, flink + 0x30, &base, 8);
          mem.read(pid, flink + 0x58, &nameLen, 2);
          mem.read(pid, flink + 0x60, &namePtr, 8);
          if (base && namePtr && nameLen >= 2 && nameLen < 256) {
            uint16_t wname[128] = {0};
            uint32_t n = nameLen / 2;
            if (n > 127) n = 127;
            if (mem.read(pid, namePtr, wname, n * 2)) {
              char ascii[128] = {0};
              for (uint32_t k = 0; k < n; ++k) ascii[k] = (char)wname[k];
              if (_stricmp(ascii, "GameAssembly.dll") == 0) return base;
            }
          }
          uint64_t next = 0;
          if (!mem.read(pid, flink, &next, 8) || next == flink) break;
          flink = next;
        }
      }
    }
  }
  // Fallback: VAD walk (original method).
  uint64_t cur = 0x10000;
  for (int iter = 0; iter < 0x4000; ++iter) {
    QueryResult q{};
    if (!mem.query_vm(pid, cur, q)) return 0;
    uint64_t end = q.base + (q.region_size ? q.region_size : 0x1000);
    if (end <= cur) return 0;
    // MEM_IMAGE == 0x1000000
    if (q.type == 0x1000000 && q.base != 0) {
      uint16_t mz = 0;
      if (mem.read(pid, q.base, &mz, 2) && mz == 0x5a4d) {
        uint32_t peOff = 0;
        if (mem.read(pid, q.base + 0x3c, &peOff, 4) && peOff < 0x1000) {
          uint16_t magic = 0;
          if (mem.read(pid, q.base + 0x18 + peOff, &magic, 2)) {
            uint32_t expRva = 0;
            uint64_t dd = q.base + 0x18 + peOff + (magic == 0x20b ? 0x70 : 0x60);
            if (mem.read(pid, dd, &expRva, 4) && expRva) {
              // Export dir: Name RVA at +12.
              uint32_t nameRva = 0;
              if (mem.read(pid, q.base + expRva + 12, &nameRva, 4) && nameRva) {
                char name[64] = {0};
                if (mem.read(pid, q.base + nameRva, name, 63)) {
                  if (_stricmp(name, "GameAssembly.dll") == 0) return q.base;
                }
              }
            }
          }
        }
      }
    }
    cur = end;
    if (cur >= 0x800000000000ULL) break;
  }
  return 0;
}

// ---- Klass validation (klass+0x10 -> name) ----
bool validate_klass(IMemory& mem, uint32_t pid, uint64_t ga_base,
                    uint64_t klass_rva, const char* expected) {
  uint64_t klass = 0;
  if (!mem.read(pid, ga_base + klass_rva, &klass, 8) || !klass) return false;
  uint64_t namePtr = 0;
  if (!mem.read(pid, klass + kKlassNameOff, &namePtr, 8) || !namePtr) return false;
  char buf[64] = {0};
  if (!mem.read(pid, namePtr, buf, 63)) return false;
  return std::strcmp(buf, expected) == 0;
}

IMemory* make_driver_memory() {
  auto* m = new DriverMemory();
  if (!m->attach()) { delete m; return nullptr; }
  return m;
}

} // namespace nzl
