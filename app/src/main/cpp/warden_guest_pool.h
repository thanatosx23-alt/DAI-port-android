// The guest's one kernel pool (warden_pool.h), bound to the guest heap: for the Ex pool
// imports and every runtime routine that allocates small guest blocks on the title's
// behalf. warden_imports_pool.cc. Thread-safe.
#ifndef WARDEN_GUEST_POOL_H_
#define WARDEN_GUEST_POOL_H_

#include <cstdint>
#include <string>

namespace warden::guest_pool {

// Four-character tags, as they read in memory.
constexpr uint32_t kTagNone = 0x4E6F6E65;  // "None": ExAllocatePool's
constexpr uint32_t kTagRtl = 0x52746C20;   // "Rtl ": the Rtl string routines' buffers

// A block of at least `size` bytes, or 0.
uint32_t Allocate(uint32_t size, uint32_t tag);
// False (and logged) for an address that is not a live block.
bool Free(uint32_t address);
std::string Report();

}  // namespace warden::guest_pool

#endif  // WARDEN_GUEST_POOL_H_
