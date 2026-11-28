// nzl/shared.h — shared-memory transport protocol (driver <-> overlay).
// Layout recovered from driver.sys worker thread (0x140001aa0) and
// overlay client (0x1400093c0 / 0x140009700). All offsets are byte
// offsets into the section mapped at Global\<Shm> (size 0x10454).
#pragma once
#include <cstdint>
#include <cstddef>

namespace nzl {

enum class Cmd : uint32_t {
  Read        = 1, // pid,size,src -> data
  Write       = 2, // pid,size,dst <- data
  GetPeb      = 3, // pid -> u64
  GetImageBase= 4, // pid -> u64 (PEB+0x10)
  QueryVm     = 5, // pid,addr -> QueryResult @0x34
  BulkRead    = 6, // pid,count,total,entries -> data
  Alloc       = 7, // pid,base,protect -> u64
  Invalid     = 8, // reserved (driver returns 0xc0000010)
  Scan        = 9, // pid,resume,max,pattern -> results,resume,count
  Shutdown    = 10,// no args: stop worker, unmap, delete section+registry
};

struct ShmHeader {
  uint32_t client_seq;   // +0x00
  uint32_t server_seq;   // +0x04
  uint32_t magic;        // +0x08 (registry Key DWORD)
  uint32_t cmd;          // +0x0c
  uint32_t pid;          // +0x10
  uint32_t size;         // +0x14 (read/write size, bulk total)
  uint64_t addr;         // +0x18 (src/dst VA, scan resume, alloc base)
  uint32_t protect;      // +0x20 (alloc protect)
  uint32_t count;        // +0x24 (bulk count, scan max/results)
  uint32_t total;        // +0x28 (bulk total size)
  int32_t  status;       // +0x2c (NTSTATUS)
  uint32_t reserved;     // +0x30
};
// Wire offsets matter, sizeof includes trailing padding on MSVC/Itanium.
static_assert(offsetof(ShmHeader, addr) == 0x18, "addr @0x18");
static_assert(offsetof(ShmHeader, status) == 0x2c, "status @0x2c");
static_assert(offsetof(ShmHeader, reserved) == 0x30, "reserved @0x30");

struct QueryResult { // @0x34, semantic 0x1c + 4 reserved = 0x20 (bulk table at 0x54)
  uint64_t base;
  uint64_t region_size;
  uint32_t state;
  uint32_t protect;
  uint32_t type;
  uint32_t pad;
};
static_assert(sizeof(QueryResult) == 0x20, "query result occupies 0x34..0x54");
static_assert(offsetof(QueryResult, type) == 0x18, "type @+0x18");

struct BulkEntry { // @0x54 + i*16
  uint64_t src;
  uint32_t offset;
  uint32_t size;
};
static_assert(sizeof(BulkEntry) == 16, "bulk entry size");

// Full section view (header + bulk table + data buffer).
// Data buffer starts at 0x454, size 0x10000.
inline constexpr uint32_t kOffHeader = 0;
inline constexpr uint32_t kOffQuery  = 0x34;
inline constexpr uint32_t kOffBulk   = 0x54;
inline constexpr uint32_t kOffData   = 0x454;

} // namespace nzl
