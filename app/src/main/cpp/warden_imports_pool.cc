// The kernel's pool imports: ExAllocatePool, ExAllocatePoolTypeWithTag, ExFreePool - all
// missing from the inherited runtime, all imported by Inquisition
// (docs/data/dai-step0-findings.md). The pool is warden_pool.cc, host-tested; this file
// gives the guest one, growing it from the guest heap 64 KB (or more) at a time.
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_imports_kernel.cc uses.

#include <atomic>
#include <cstdint>
#include <mutex>

#include "ppc_recomp_shared.h"
#include "warden_guest_heap.h"
#include "warden_guest_pool.h"
#include "warden_pool.h"
#include "warden_threads.h"
#include "xenia/base/logging.h"

namespace warden::guest_pool {

namespace {

std::mutex g_mutex;

pool::Pool& ThePool() {
  static pool::Pool* p = new pool::Pool([](uint32_t size) -> uint32_t {
    uint32_t region = 0, got = 0;
    if (AllocateGuestMemory(0, size, pool::Pool::kRegion, region, got) != 0) {
      XELOGW("kernel pool: the guest heap has no {:X} bytes for a region", size);
      return 0;
    }
    return region;
  });
  return *p;
}

}  // namespace

uint32_t Allocate(uint32_t size, uint32_t tag) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return ThePool().Allocate(size, tag);
}

bool Free(uint32_t address) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (ThePool().Free(address)) {
    return true;
  }
  static std::atomic<int> logged{0};
  if (logged.fetch_add(1) < 16) {
    XELOGW("[{}] kernel pool: free of {:08X}, not a live block - ignored",
           CurrentGuestThreadName(), address);
  }
  return false;
}

std::string Report() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return ThePool().Report();
}

}  // namespace warden::guest_pool

namespace {

void AllocateFor(PPCContext& ctx, const char* call, uint32_t size, uint32_t tag, uint32_t type) {
  const uint32_t block = warden::guest_pool::Allocate(size, tag);
  if (!block) {
    XELOGW("[{}] {}({:X}, tag {:08X}, type {}) -> no memory ({})",
           warden::CurrentGuestThreadName(), call, size, tag, type,
           warden::guest_pool::Report());
  }
  ctx.r3.u64 = block;
}

}  // namespace

// PVOID ExAllocatePool(SIZE_T size)
PPC_FUNC(__imp__ExAllocatePool) {
  (void)base;
  AllocateFor(ctx, "ExAllocatePool", ctx.r3.u32, warden::guest_pool::kTagNone, 0);
}

// PVOID ExAllocatePoolTypeWithTag(SIZE_T size, ULONG tag, POOL_TYPE type) - the console has
// one pool for every type.
PPC_FUNC(__imp__ExAllocatePoolTypeWithTag) {
  (void)base;
  AllocateFor(ctx, "ExAllocatePoolTypeWithTag", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// void ExFreePool(PVOID block)
PPC_FUNC(__imp__ExFreePool) {
  (void)base;
  if (ctx.r3.u32) {
    warden::guest_pool::Free(ctx.r3.u32);
  }
}
