// What the guest heap has handed out, for the kernel's memory queries: NtQueryVirtualMemory,
// MmQueryAllocationSize and MmQueryAddressProtect (missing from the inherited runtime,
// imported by Inquisition). The heap (warden_guest_heap.cc) records each allocation here;
// warden_imports_memory.cc answers the queries. Host-tested by tools/regions_host.cc
// (test_memory_regions).
//
// Two maps: virtual allocations by guest address, and physical ones by physical address
// (the title sees those through the 0xA0000000, 0xC0000000 and 0xE0000000 views, which
// all alias the same 512 MB; Physical() strips the view).
//
// A whole allocation released (MEM_RELEASE) is removed; decommits keep their region. Pure; not thread-safe: the heap's lock covers it.
#ifndef WARDEN_REGIONS_H_
#define WARDEN_REGIONS_H_

#include <cstdint>
#include <map>
#include <optional>

namespace warden::regions {

// Win32's values, as the title compares them.
constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kMemFree = 0x10000;
constexpr uint32_t kMemPrivate = 0x20000;
constexpr uint32_t kPageNoAccess = 0x01;
constexpr uint32_t kPageReadWrite = 0x04;

// One answer, as MEMORY_BASIC_INFORMATION has it.
struct Info {
  uint32_t base = 0;              // the page-aligned address asked about's region start
  uint32_t allocation_base = 0;   // 0 for free space
  uint32_t allocation_protect = 0;
  uint32_t size = 0;              // from `base` to the region's end
  uint32_t state = kMemFree;
  uint32_t protect = kPageNoAccess;
  uint32_t type = 0;              // kMemPrivate when allocated
};

// An address in a physical view, as a physical address; nullopt outside the views.
std::optional<uint32_t> Physical(uint32_t address);

class Map {
 public:
  // Records an allocation. Overlapping one already recorded replaces the parts it covers
  // (the heap honours a requested base, so the title can allocate over itself).
  void Add(uint32_t base, uint32_t size, uint32_t protect);

  // The region holding `address`: the allocation, from the address's page to its end;
  // or the free space from that page to the next allocation, or to `space_end`.
  // nullopt when address >= space_end.
  std::optional<Info> Query(uint32_t address, uint32_t space_end) const;
  // Forgets the allocation that starts exactly at `base` (a MEM_RELEASE).
  void Remove(uint32_t base) { regions_.erase(base); }
  // The size of the allocation that starts exactly at `base`, else 0.
  uint32_t SizeAt(uint32_t base) const;
  // The protection of the allocation holding `address`, else 0.
  uint32_t ProtectAt(uint32_t address) const;

 private:
  struct Region {
    uint32_t size;
    uint32_t protect;
  };
  std::map<uint32_t, Region> regions_;  // base -> region, non-overlapping
};

}  // namespace warden::regions

#endif  // WARDEN_REGIONS_H_
