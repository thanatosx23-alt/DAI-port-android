// Deferred procedure calls and the title-terminate notification, imported by Inquisition
// and missing from the inherited runtime (docs/data/dai-step0-findings.md):
//
//   KeInitializeDpc       fills the title's KDPC as Xenia's XDPC lays it out: type 19 at
//                         +0, the list entry at +4, routine +0xC, context +0x10, the two
//                         arguments +0x14 and +0x18
//   KeInsertQueueDpc      queues it, with its two arguments, for the DPC thread; FALSE
//                         when it is queued already, as the kernel's
//   KiApcNormalRoutineNop the kernel's empty APC routine: nothing
//   ExRegisterTitleTerminateNotification
//                         kept, by routine. A title's terminate routines run when the
//                         title is ended for another; here the process ends instead
//                         (XamLoaderLaunchTitle), and nothing is left to notify. The list
//                         is logged at registration
//
// The console runs DPCs at dispatch level on the processor that queued them, after the
// interrupt or call that queued them returns. Here a host thread attached to the guest
// (as the graphics interrupt's, warden_video.cc) runs them in order, routine(dpc, context,
// argument1, argument2): one at a time, as one processor's would be.
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_video.cc and warden_imports_modules.cc use.

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "ppc_recomp_shared.h"
#include "warden_guest.h"
#include "warden_module_table.h"
#include "warden_threads.h"
#include "xenia/base/logging.h"

namespace {

constexpr uint16_t kDpcObjectType = 19;

std::mutex g_dpc_mutex;
std::condition_variable g_dpc_ready;
std::deque<uint32_t> g_dpc_queue;
std::set<uint32_t> g_dpc_queued;  // what is in g_dpc_queue, for KeInsertQueueDpc's answer
std::once_flag g_dpc_thread_once;

void DpcThread() {
  if (!warden::AttachGuestThreadForHost("dpc")) {
    XELOGE("dpc: could not attach to the guest; no DPC will ever run");
    return;
  }
  uint8_t* base = warden::GuestMemoryBase();
  PPCContext* ctx = warden::CurrentGuestContext();
  for (;;) {
    uint32_t dpc;
    {
      std::unique_lock<std::mutex> lock(g_dpc_mutex);
      g_dpc_ready.wait(lock, [] { return !g_dpc_queue.empty(); });
      dpc = g_dpc_queue.front();
      g_dpc_queue.pop_front();
      g_dpc_queued.erase(dpc);
    }
    const uint32_t routine = PPC_LOAD_U32(dpc + 0xC);
    PPCFunc* function = routine ? WARDEN_LOOKUP_FUNC(base, routine) : nullptr;
    if (!function) {
      XELOGE("dpc: {:08X}'s routine {:08X} is not a translated function; not run", dpc,
             routine);
      continue;
    }
    {
      static uint32_t runs = 0;
      ++runs;
      if (runs <= 8 || (runs & (runs - 1)) == 0) {
        XELOGI("dpc: run {}: {:08X} routine {:08X}", runs, dpc, routine);
      }
    }
    ctx->r3.u64 = dpc;
    ctx->r4.u64 = PPC_LOAD_U32(dpc + 0x10);
    ctx->r5.u64 = PPC_LOAD_U32(dpc + 0x14);
    ctx->r6.u64 = PPC_LOAD_U32(dpc + 0x18);
    function(*ctx, base);
  }
}

std::mutex g_terminate_mutex;
std::map<uint32_t, uint32_t> g_terminate_routines;  // routine -> priority

}  // namespace

// void KeInitializeDpc(PKDPC dpc, PKDEFERRED_ROUTINE routine, PVOID context)
PPC_FUNC(__imp__KeInitializeDpc) {
  const uint32_t dpc = ctx.r3.u32;
  if (!dpc) {
    return;
  }
  PPC_STORE_U16(dpc + 0, kDpcObjectType);
  PPC_STORE_U8(dpc + 2, 0);  // selected processor
  PPC_STORE_U8(dpc + 3, 0);  // desired processor
  PPC_STORE_U32(dpc + 4, 0);
  PPC_STORE_U32(dpc + 8, 0);
  PPC_STORE_U32(dpc + 0xC, ctx.r4.u32);
  PPC_STORE_U32(dpc + 0x10, ctx.r5.u32);
  PPC_STORE_U32(dpc + 0x14, 0);
  PPC_STORE_U32(dpc + 0x18, 0);
}

// BOOLEAN KeInsertQueueDpc(PKDPC dpc, PVOID argument1, PVOID argument2)
PPC_FUNC(__imp__KeInsertQueueDpc) {
  const uint32_t dpc = ctx.r3.u32;
  if (!dpc) {
    ctx.r3.u64 = 0;
    return;
  }
  {
    std::lock_guard<std::mutex> lock(g_dpc_mutex);
    if (!g_dpc_queued.insert(dpc).second) {
      ctx.r3.u64 = 0;
      return;
    }
    // Stored under the lock: the DPC thread reads them only after taking it.
    PPC_STORE_U32(dpc + 0x14, ctx.r4.u32);
    PPC_STORE_U32(dpc + 0x18, ctx.r5.u32);
    g_dpc_queue.push_back(dpc);
  }
  std::call_once(g_dpc_thread_once, [] { std::thread(DpcThread).detach(); });
  g_dpc_ready.notify_one();
  ctx.r3.u64 = 1;
}

// void KiApcNormalRoutineNop(PVOID context, PVOID argument1, PVOID argument2)
PPC_FUNC(__imp__KiApcNormalRoutineNop) {
  (void)ctx;
  (void)base;
}

// void ExRegisterTitleTerminateNotification(PEX_TITLE_TERMINATE_REGISTRATION registration,
//                                           BOOLEAN create)
//
// The registration: routine +0, priority +4, a list entry after.
PPC_FUNC(__imp__ExRegisterTitleTerminateNotification) {
  const uint32_t registration = ctx.r3.u32;
  const bool create = (ctx.r4.u32 & 0xFF) != 0;
  if (!registration) {
    return;
  }
  const uint32_t routine = PPC_LOAD_U32(registration + 0);
  const uint32_t priority = PPC_LOAD_U32(registration + 4);
  size_t count;
  {
    std::lock_guard<std::mutex> lock(g_terminate_mutex);
    if (create) {
      g_terminate_routines[routine] = priority;
    } else {
      g_terminate_routines.erase(routine);
    }
    count = g_terminate_routines.size();
  }
  XELOGI("[{}] ExRegisterTitleTerminateNotification({:08X}, priority {}) {} - {} kept, never "
         "called: the process ends with the title",
         warden::CurrentGuestThreadName(), routine, priority, create ? "added" : "removed",
         count);
}
