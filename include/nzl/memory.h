// nzl/memory.h — IMemory abstraction + DriverMemory (shared-memory client).
#pragma once
#include <cstdint>
#include <vector>
#include "nzl/shared.h"

namespace nzl {

struct BulkReq { uint64_t src; uint32_t offset; uint32_t size; };

class IMemory {
 public:
  virtual ~IMemory() = default;
  virtual bool read(uint32_t pid, uint64_t addr, void* dst, uint32_t size) = 0;
  virtual bool write(uint32_t pid, uint64_t addr, const void* src, uint32_t size) = 0;
  virtual bool get_peb(uint32_t pid, uint64_t& peb) = 0;
  virtual bool get_image_base(uint32_t pid, uint64_t& base) = 0;
  virtual bool query_vm(uint32_t pid, uint64_t addr, QueryResult& out) = 0;
  virtual bool bulk_read(uint32_t pid, const std::vector<BulkReq>& reqs,
                         uint32_t total, void* dst) = 0;
  virtual bool alloc(uint32_t pid, uint64_t base, uint32_t protect, uint64_t& out) = 0;
  // Heap scan for qword == pattern. resume in/out, results out.
  virtual bool scan(uint32_t pid, uint64_t pattern, uint64_t& resume,
                    uint32_t max_results, std::vector<uint64_t>& out) = 0;
  // Ask the driver to tear down its transport (cmd 10). Default no-op.
  virtual void shutdown() {}
};

// Factory for the shared-memory driver client (defined in memory.cpp).
IMemory* make_driver_memory();

// Typed helpers (header-only, work against any IMemory).
template <typename T>
inline bool read_t(IMemory& m, uint32_t pid, uint64_t addr, T& out) {
  return m.read(pid, addr, &out, sizeof(T));
}
template <typename T>
inline bool read_ptr(IMemory& m, uint32_t pid, uint64_t addr, T& out) {
  uint64_t v = 0;
  if (!m.read(pid, addr, &v, 8)) return false;
  out = v;
  return true;
}

} // namespace nzl
