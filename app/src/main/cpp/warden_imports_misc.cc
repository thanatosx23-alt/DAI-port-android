// Small kernel imports Inquisition makes that the inherited runtime lacked
// (docs/data/dai-step0-findings.md): XeCryptSha, the Ke calls with nothing to do here, the
// base-priority pair, and the bug checks.
//
//   XeCryptSha                      warden_crypt.cc, host-tested
//   KeEnterCriticalRegion,
//   KeLeaveCriticalRegion           APC disabling: this runtime delivers no kernel APCs
//   KeLockL2, KeUnlockL2            locking L2 cache lines for the GPU: host caches are
//                                   not lockable, and nothing is lost by not locking
//   KeSetCurrentProcessType         the process type (title or system): one process here
//   KeEnableFpuExceptions           floating-point traps: translated code takes none
//   KeQueryBasePriorityThread,
//   KeSetBasePriorityThread         kept per thread object, so a title reads back what it
//                                   set; host scheduling is not changed
//   KeBugCheck, KeBugCheckEx        the console's fatal stop: logged with the guest call
//                                   chain, then the thread stops, as an uncaught raise does
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_imports_kernel.cc uses.

#include <cstring>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <sched.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <cstdlib>
#include <mutex>
#include <thread>

#include "ppc_recomp_shared.h"
#include "warden_affinity.h"
#include "warden_crypt.h"
#include "warden_guest_registers.h"
#include "warden_threads.h"
#include "warden_trace.h"
#include "xenia/base/logging.h"

namespace {

void LogOnce(const char* call) {
  // Each of these is logged the first time only: they are called often and do nothing.
  static std::mutex mutex;
  static std::map<const char*, bool> said;
  std::lock_guard<std::mutex> lock(mutex);
  if (!said[call]) {
    said[call] = true;
    XELOGI("[{}] {}: nothing to do here (first call; later ones not logged)",
           warden::CurrentGuestThreadName(), call);
  }
}

std::mutex g_priority_mutex;
std::map<uint32_t, int32_t> g_base_priority;  // thread object -> base priority increment
std::map<uint32_t, long> g_host_tid;          // thread object -> host thread id

// WARDEN_STRICT_PRIORITIES=1 (a diagnostic, Linux, needs CAP_SYS_NICE): guest threads
// run SCHED_FIFO, the base priority increment raising or lowering them, so a higher
// one is never preempted by a lower one, as on the console's scheduler.
bool StrictPriorities() {
  static const bool on = getenv("WARDEN_STRICT_PRIORITIES") != nullptr;
  return on;
}

void ApplyHostPriority(long tid, int32_t increment) {
  if (!StrictPriorities() || tid <= 0) {
    return;
  }
  int level = increment >= 16 ? 31 : increment <= -16 ? 1 : 16 + increment;
  if (level < 1) level = 1;
  if (level > 31) level = 31;
  struct sched_param param = {};
  param.sched_priority = level;
  if (sched_setscheduler(pid_t(tid), SCHED_FIFO, &param) != 0) {
    static std::atomic<int> said{0};
    if (said.fetch_add(1) < 2) {
      XELOGE("strict priorities: sched_setscheduler({}, FIFO {}) failed", tid, level);
    }
  }
}

[[noreturn]] void BugCheck(uint8_t* base, uint32_t code, uint32_t p1, uint32_t p2, uint32_t p3,
                           uint32_t p4) {
  XELOGE("[{}] KeBugCheck {:08X} ({:08X}, {:08X}, {:08X}, {:08X}): the title stopped the "
         "console",
         warden::CurrentGuestThreadName(), code, p1, p2, p3, p4);
  xe::FlushLog();
  warden::LogGuestCallChainOnFault(base);
  warden::LogGuestTraceOnFault();
  XELOGE("guest thread stopped at a bug check");
  xe::FlushLog();
  for (;;) {
    std::this_thread::sleep_for(std::chrono::hours(1));
  }
}

}  // namespace

namespace warden {
// WARDEN_HOST_AFFINITY=1 (a diagnostic): each guest thread is pinned to host CPU
// (hardware thread % host CPUs), so threads the title put on one console hardware
// thread never run at the same moment, as on the console.
void ApplyHostAffinity(uint32_t kthread, uint32_t hardware_thread) {
  static const bool on = getenv("WARDEN_HOST_AFFINITY") != nullptr;
  if (!on) {
    return;
  }
  long tid = 0;
  {
    std::lock_guard<std::mutex> lock(g_priority_mutex);
    auto it = g_host_tid.find(kthread);
    if (it == g_host_tid.end()) {
      return;  // not started yet: pinned when it attaches
    }
    tid = it->second;
  }
  const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
  // WARDEN_HOST_AFFINITY=one: every guest thread on the last host CPU (guest code
  // never runs on two cores at once, while the host's GPU and audio threads keep the
  // others) - a race test that does not also starve a software renderer.
  static const bool one = [] {
    const char* value = getenv("WARDEN_HOST_AFFINITY");
    return value && strcmp(value, "one") == 0;
  }();
  // WARDEN_HOST_AFFINITY=spare-prime: threads the title put on console hardware
  // threads 1-5 (Frostbite's job workers, among them DAI's spinning job manager) are
  // kept on the performance cluster without the prime core, which is left to the
  // threads on hardware thread 0 - the game's main thread - that otherwise lose it to
  // a spinning worker and run on a slower core.
  static const bool spare_prime = [] {
    const char* value = getenv("WARDEN_HOST_AFFINITY");
    return value && strcmp(value, "spare-prime") == 0;
  }();
  cpu_set_t set;
  CPU_ZERO(&set);
  if (spare_prime) {
    if (hardware_thread == 0) {
      return;  // keeps the guest thread pinning (prime + performance)
    }
    const std::vector<int>& cores = Affinity::Get().PerformanceCores();
    if (cores.empty()) {
      return;
    }
    for (int core : cores) {
      CPU_SET(core, &set);
    }
    const int result = sched_setaffinity(pid_t(tid), sizeof set, &set);
    XELOGI("affinity: guest thread {:08X} (host {}, hardware thread {}) kept off the prime "
           "core{}",
           kthread, tid, hardware_thread, result == 0 ? "" : " - refused");
    return;
  }
  if (one) {
    CPU_SET(int(cpus > 1 ? cpus - 1 : 0), &set);
  } else {
    CPU_SET(int(hardware_thread % uint32_t(cpus > 0 ? cpus : 1)), &set);
  }
  sched_setaffinity(pid_t(tid), sizeof set, &set);
}

// Called on each guest thread as it attaches: remembers its host thread id for
// KeSetBasePriorityThread and gives it its current base priority.
void NoteGuestThreadForPriority(uint32_t kthread) {
  const long tid = long(syscall(SYS_gettid));
  std::lock_guard<std::mutex> lock(g_priority_mutex);
  g_host_tid[kthread] = tid;
  auto it = g_base_priority.find(kthread);
  ApplyHostPriority(tid, it == g_base_priority.end() ? 0 : it->second);
}

}  // namespace warden

// void XeCryptSha(PVOID in1, DWORD size1, PVOID in2, DWORD size2, PVOID in3, DWORD size3,
//                 PBYTE out, DWORD out_size)
PPC_FUNC(__imp__XeCryptSha) {
  auto span = [base](uint32_t address, uint32_t size) {
    return warden::crypt::Span{address ? base + address : nullptr, address ? size : 0};
  };
  const uint32_t out = ctx.r9.u32;
  warden::crypt::Sha(span(ctx.r3.u32, ctx.r4.u32), span(ctx.r5.u32, ctx.r6.u32),
                     span(ctx.r7.u32, ctx.r8.u32), out ? base + out : nullptr, ctx.r10.u32);
}

PPC_FUNC(__imp__KeEnterCriticalRegion) {
  (void)ctx;
  (void)base;
}

PPC_FUNC(__imp__KeLeaveCriticalRegion) {
  (void)ctx;
  (void)base;
}

// DWORD KeLockL2(DWORD lock) - 0, as Xenia answers.
PPC_FUNC(__imp__KeLockL2) {
  (void)base;
  LogOnce("KeLockL2");
  ctx.r3.u64 = 0;
}

PPC_FUNC(__imp__KeUnlockL2) {
  (void)ctx;
  (void)base;
}

PPC_FUNC(__imp__KeSetCurrentProcessType) {
  (void)base;
  XELOGI("[{}] KeSetCurrentProcessType({})", warden::CurrentGuestThreadName(), ctx.r3.u32);
}

// DWORD KeEnableFpuExceptions(DWORD enable) - the previous setting: never enabled.
PPC_FUNC(__imp__KeEnableFpuExceptions) {
  (void)base;
  LogOnce("KeEnableFpuExceptions");
  ctx.r3.u64 = 0;
}

// LONG KeQueryBasePriorityThread(PKTHREAD thread)
PPC_FUNC(__imp__KeQueryBasePriorityThread) {
  (void)base;
  std::lock_guard<std::mutex> lock(g_priority_mutex);
  auto it = g_base_priority.find(ctx.r3.u32);
  ctx.r3.u64 = uint64_t(int64_t(it == g_base_priority.end() ? 0 : it->second));
}

// LONG KeSetBasePriorityThread(PKTHREAD thread, LONG increment) - the previous increment.
PPC_FUNC(__imp__KeSetBasePriorityThread) {
  (void)base;
  const uint32_t thread = ctx.r3.u32;
  const int32_t increment = int32_t(ctx.r4.u32);
  int32_t previous = 0;
  {
    std::lock_guard<std::mutex> lock(g_priority_mutex);
    int32_t& slot = g_base_priority[thread];
    previous = slot;
    slot = increment;
    auto tid = g_host_tid.find(thread);
    if (tid != g_host_tid.end()) {
      ApplyHostPriority(tid->second, increment);
    }
  }
  XELOGI("[{}] KeSetBasePriorityThread({:08X}, {}) - kept, host scheduling unchanged",
         warden::CurrentGuestThreadName(), thread, increment);
  ctx.r3.u64 = uint64_t(int64_t(previous));
}

PPC_FUNC(__imp__KeBugCheck) {
  BugCheck(base, ctx.r3.u32, 0, 0, 0, 0);
}

PPC_FUNC(__imp__KeBugCheckEx) {
  BugCheck(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}
