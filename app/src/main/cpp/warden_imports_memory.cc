// The kernel's memory queries and the rest of its memory calls that Inquisition imports and
// the inherited runtime lacked (docs/data/dai-step0-findings.md). Answered from the guest
// heap's region maps (warden_guest_heap.h, warden_regions.cc - host-tested).
//
//   NtQueryVirtualMemory    MEMORY_BASIC_INFORMATION for an address: base +0, allocation
//                           base +4, allocation protect +8, region size +0xC, state +0x10,
//                           protect +0x14, type +0x18 (Xenia's X_MEMORY_BASIC_INFORMATION)
//   MmQueryAllocationSize   the size of the allocation starting at an address
//   MmQueryAddressProtect   the protection of the allocation holding an address
//   MmFreePhysicalMemory    kept, as NtFreeVirtualMemory keeps what it is given
//   MmMapIoSpace            device registers: none here; refused (0) and logged
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_imports_kernel.cc uses.

#include <atomic>
#include <cstdint>

#include "ppc_recomp_shared.h"
#include "warden_guest_heap.h"
#include "warden_threads.h"
#include "xenia/base/logging.h"

namespace {
constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusInvalidParameter = 0xC000000D;
}  // namespace

// NTSTATUS NtQueryVirtualMemory(PVOID address, PMEMORY_BASIC_INFORMATION info, DWORD type)
PPC_FUNC(__imp__NtQueryVirtualMemory) {
  const uint32_t address = ctx.r3.u32;
  const uint32_t out = ctx.r4.u32;
  const auto info = warden::QueryGuestMemory(address);
  if (!info || !out) {
    static std::atomic<int> said{0};
    if (said.fetch_add(1) < 8) {
      XELOGW("[{}] NtQueryVirtualMemory({:08X}): not the guest heap's",
             warden::CurrentGuestThreadName(), address);
    }
    ctx.r3.u64 = kStatusInvalidParameter;
    return;
  }
  PPC_STORE_U32(out + 0x00, info->base);
  PPC_STORE_U32(out + 0x04, info->allocation_base);
  PPC_STORE_U32(out + 0x08, info->allocation_protect);
  PPC_STORE_U32(out + 0x0C, info->size);
  PPC_STORE_U32(out + 0x10, info->state);
  PPC_STORE_U32(out + 0x14, info->protect);
  PPC_STORE_U32(out + 0x18, info->type);
  ctx.r3.u64 = kStatusSuccess;
}

// SIZE_T MmQueryAllocationSize(PVOID address)
PPC_FUNC(__imp__MmQueryAllocationSize) {
  (void)base;
  ctx.r3.u64 = warden::GuestAllocationSize(ctx.r3.u32);
}

// DWORD MmQueryAddressProtect(PVOID address)
PPC_FUNC(__imp__MmQueryAddressProtect) {
  (void)base;
  ctx.r3.u64 = warden::GuestAddressProtect(ctx.r3.u32);
}

// void MmFreePhysicalMemory(DWORD type, PVOID address)
PPC_FUNC(__imp__MmFreePhysicalMemory) {
  (void)base;
  static std::atomic<int> said{0};
  if (said.fetch_add(1) < 8) {
    XELOGI("[{}] MmFreePhysicalMemory({:08X}): kept (the physical heap does not free)",
           warden::CurrentGuestThreadName(), ctx.r4.u32);
  }
}

// PVOID MmMapIoSpace(DWORD unknown, PHYSICAL_ADDRESS address, SIZE_T size, DWORD protect)
//
// XMA libraries map a context's physical address (unknown 2, size 0x40, protect 0x404)
// to reach it as device memory. Xenia and ReXGlue answer with the address itself, which
// is where this runtime keeps such memory (the XMA context pool lies at its physical
// address); the old answer of 0 sent every such context's writes to guest address 0.
PPC_FUNC(__imp__MmMapIoSpace) {
  (void)base;
  static std::atomic<int> said{0};
  if (said.fetch_add(1) < 24) {
    XELOGI("[{}] MmMapIoSpace({:X}, {:08X}, {:X}, {:X}) -> {:08X}",
           warden::CurrentGuestThreadName(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
           ctx.r6.u32, ctx.r4.u32);
  }
  ctx.r3.u64 = ctx.r4.u32;
}
