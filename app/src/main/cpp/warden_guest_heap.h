// The guest heap. See warden_guest_heap.cc.
#ifndef WARDEN_GUEST_HEAP_H_
#define WARDEN_GUEST_HEAP_H_

#include <cstdint>
#include <optional>
#include <string>

#include "warden_regions.h"

namespace warden {

// Hands out a guest address range. `requested_base` of 0 means "anywhere".
// Returns an NTSTATUS: 0 on success.
// `protect` is recorded for the memory queries below (PAGE_READWRITE unless the title
// asked for something else).
uint32_t AllocateGuestMemory(uint32_t requested_base, uint32_t size,
                             uint32_t granularity, uint32_t& out_base,
                             uint32_t& out_size, uint32_t protect = 0x04);

// NtFreeVirtualMemory's pages (MEM_DECOMMIT 0x4000 / MEM_RELEASE 0x8000; size 0 with
// release = the whole allocation): zero-filled when committed again, as on the console.
void MarkGuestMemoryDecommitted(uint32_t address, uint32_t size, uint32_t free_type);

// Physical memory, which the GPU reads through the aliased views. Returns a
// *physical* address (0 .. 0x1FFFFFFF); the caller adds the view base it wants.
uint32_t AllocatePhysicalMemory(uint32_t size, uint32_t granularity,
                                uint32_t& out_base, uint32_t& out_size,
                                uint32_t protect = 0x04);

// The memory queries (warden_regions.h), over what the two allocators above handed out:
// addresses below 0x80000000 are virtual, those in the 0xA0000000-0xFFFFFFFF views are
// physical (answered in the view asked about). nullopt for anything else - the
// executable's image and the kernel's space are not the heap's.
std::optional<regions::Info> QueryGuestMemory(uint32_t address);
// The size of the allocation starting at `address`, or 0.
uint32_t GuestAllocationSize(uint32_t address);
// The protection of the allocation holding `address`, or 0.
uint32_t GuestAddressProtect(uint32_t address);

// What the physical heap has handed out and what it can still hand out, in bytes.
// For MmQueryStatistics, which has to agree with what AllocatePhysicalMemory will
// actually do - the title sizes its allocations from the answer.
void PhysicalMemoryUsage(uint32_t& in_use, uint32_t& available);

std::string GuestHeapReport();

}  // namespace warden

#endif  // WARDEN_GUEST_HEAP_H_
