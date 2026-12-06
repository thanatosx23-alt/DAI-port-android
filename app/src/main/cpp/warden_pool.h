// The kernel's pool: ExAllocatePool, ExAllocatePoolTypeWithTag and ExFreePool (all missing
// from the inherited runtime, all imported by Inquisition), and the small buffers the Rtl
// string routines allocate. Bound to the guest by warden_imports_pool.cc; host-tested by
// tools/pool_host.cc (test_guest_pool).
//
// The guest heap (warden_guest_heap.cc) hands out whole pages and never takes them back,
// which is right for NtAllocateVirtualMemory and wrong for a pool a title allocates small
// blocks from and frees all game long. So the pool takes regions from the heap and keeps
// its own free list over them:
//   - blocks are 16-byte aligned; a block of a page or more is page aligned, as the
//     console's pool aligns them;
//   - freed blocks merge with free neighbours (regions that happen to be adjacent merge
//     too: the pool owns both) and are reused, best fit;
//   - the bookkeeping is host-side, so a title writing past a block cannot corrupt it.
//     The console keeps a header in front of each block; a title that reads one would
//     read zeros here (none is known to).
//
// Pure: regions come from a callback. Not thread-safe: the binding holds a lock.
#ifndef WARDEN_POOL_H_
#define WARDEN_POOL_H_

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace warden::pool {

class Pool {
 public:
  // `grow(size)` returns the base of a fresh guest region of `size` bytes (a multiple of
  // kRegion), or 0 when there is no more memory.
  explicit Pool(std::function<uint32_t(uint32_t size)> grow) : grow_(std::move(grow)) {}

  static constexpr uint32_t kAlign = 16;
  static constexpr uint32_t kPage = 0x1000;
  static constexpr uint32_t kRegion = 0x10000;

  // A block of at least `size` bytes, or 0 (size 0 or no memory).
  uint32_t Allocate(uint32_t size, uint32_t tag);
  // Returns a block. False when `address` is not a live block (a double or stray free),
  // which changes nothing.
  bool Free(uint32_t address);
  // The size the block was asked for, or 0 when it is not a live block.
  uint32_t SizeOf(uint32_t address) const;

  uint32_t in_use() const { return in_use_; }
  uint32_t peak() const { return peak_; }
  uint32_t blocks() const { return uint32_t(live_.size()); }
  uint32_t regions() const { return regions_; }
  // "N blocks, B bytes in use (peak P) in R regions; top tags: TAG n, ..."
  std::string Report() const;

 private:
  struct Live {
    uint32_t size;      // as asked
    uint32_t reserved;  // as carved: size rounded up to kAlign
    uint32_t tag;
  };
  void AddFree(uint32_t at, uint32_t size);
  void RemoveFree(uint32_t at, uint32_t size);
  uint32_t Carve(uint32_t need, uint32_t align);  // 0 when nothing free fits

  std::function<uint32_t(uint32_t)> grow_;
  std::map<uint32_t, uint32_t> free_by_address_;             // start -> size
  std::set<std::pair<uint32_t, uint32_t>> free_by_size_;     // (size, start)
  std::map<uint32_t, Live> live_;                            // block -> what it is
  uint32_t in_use_ = 0, peak_ = 0, regions_ = 0;
};

}  // namespace warden::pool

#endif  // WARDEN_POOL_H_
