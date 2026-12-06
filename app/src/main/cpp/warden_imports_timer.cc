// Kernel timers: NtCreateTimer, NtSetTimerEx, NtCancelTimer - missing from the inherited
// runtime, imported by Inquisition (docs/data/dai-step0-findings.md). The schedule is
// warden_timer.cc, host-tested; the timer is a dispatcher object (GuestTimer,
// warden_objects.h), so the title waits on it with the waits it already has. One host
// thread, started at the first NtSetTimerEx, sleeps until the earliest deadline and
// signals what is due.
//
// Completion routines (NtSetTimerEx's APC) are not delivered: this runtime has no APCs.
// One passed is logged; the timer is still signalled, which is what a title that also
// waits on it needs.
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_threads.cc uses.

#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include "ppc_recomp_shared.h"
#include "warden_objects.h"
#include "warden_threads.h"
#include "warden_timer.h"
#include "xenia/base/logging.h"

namespace {

using warden::GuestTimer;
using warden::KernelObject;

constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusInvalidHandle = 0xC0000008;
constexpr uint32_t kStatusInvalidParameter = 0xC000000D;
constexpr int64_t kUnixEpochAsFiletime = 116444736000000000ll;

int64_t SteadyTicks() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
             .count() /
         100;
}

int64_t SystemTicks() {
  return kUnixEpochAsFiletime + std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                        .count() /
                                    100;
}

// The service: the queue, the timers it names, and the thread that fires them.
std::mutex g_mutex;
std::condition_variable g_changed;
warden::timer::Queue g_queue;
std::map<uint32_t, std::weak_ptr<GuestTimer>> g_timers;
std::atomic<uint32_t> g_next_id{1};
bool g_started = false;

void Signal(const std::shared_ptr<GuestTimer>& timer) {
  {
    std::lock_guard<std::mutex> lock(warden::WaitMutex());
    timer->signalled = true;
    warden::NoteSignalStateChanged(timer);
  }
  warden::WaitCondition().notify_all();
}

void Service() {
  std::unique_lock<std::mutex> lock(g_mutex);
  for (;;) {
    const int64_t wake = g_queue.NextWake();
    if (wake == INT64_MAX) {
      g_changed.wait(lock);
    } else {
      const int64_t now = SteadyTicks();
      if (wake > now) {
        g_changed.wait_for(lock, std::chrono::nanoseconds((wake - now) * 100));
      }
    }
    std::vector<std::shared_ptr<GuestTimer>> due;
    for (uint32_t id : g_queue.Fire(SteadyTicks())) {
      auto it = g_timers.find(id);
      std::shared_ptr<GuestTimer> timer = it == g_timers.end() ? nullptr : it->second.lock();
      if (!timer) {
        g_queue.Cancel(id);  // closed while armed: a periodic one would go on forever
        g_timers.erase(id);
        continue;
      }
      due.push_back(std::move(timer));
    }
    lock.unlock();
    for (const auto& timer : due) {
      Signal(timer);
    }
    lock.lock();
  }
}

}  // namespace

// NTSTATUS NtCreateTimer(PHANDLE handle, POBJECT_ATTRIBUTES attributes, TIMER_TYPE type)
//
// Type 0 a notification timer (stays signalled), 1 a synchronization timer (one waiter).
PPC_FUNC(__imp__NtCreateTimer) {
  const uint32_t handle_pointer = ctx.r3.u32;
  const uint32_t type = ctx.r5.u32;
  if (!handle_pointer || type > 1) {
    ctx.r3.u64 = kStatusInvalidParameter;
    return;
  }
  auto timer = std::make_shared<GuestTimer>(type == 0, g_next_id.fetch_add(1));
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_timers[timer->id] = timer;
  }
  const uint32_t handle = warden::AddObject(timer);
  PPC_STORE_U32(handle_pointer, handle);
  XELOGI("[{}] NtCreateTimer({}) -> {:08X}", warden::CurrentGuestThreadName(),
         type == 0 ? "notification" : "synchronization", handle);
  ctx.r3.u64 = kStatusSuccess;
}

// NTSTATUS NtSetTimerEx(HANDLE timer, PLARGE_INTEGER due_time, PTIMER_APC_ROUTINE routine,
//                       KPROCESSOR_MODE mode, PVOID context, BOOLEAN resume, LONG period,
//                       PBOOLEAN previous_state)
//
// The argument order is Xenia's (xboxkrnl_threading.cc). Arming clears the signal.
PPC_FUNC(__imp__NtSetTimerEx) {
  auto timer = warden::LookupObject<GuestTimer>(ctx.r3.u32, KernelObject::Type::kTimer);
  const uint32_t due_pointer = ctx.r4.u32;
  const uint32_t routine = ctx.r5.u32;
  const uint32_t period_ms = ctx.r9.u32;
  const uint32_t previous_pointer = ctx.r10.u32;
  if (!timer) {
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  if (!due_pointer || int32_t(period_ms) < 0) {
    ctx.r3.u64 = kStatusInvalidParameter;
    return;
  }
  const int64_t due = int64_t(PPC_LOAD_U64(due_pointer));
  bool previous;
  {
    std::lock_guard<std::mutex> lock(warden::WaitMutex());
    previous = timer->signalled;
    timer->signalled = false;
    warden::NoteSignalStateChanged(timer);
  }
  if (previous_pointer) {
    PPC_STORE_U8(previous_pointer, previous ? 1 : 0);
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_queue.Arm(timer->id, warden::timer::FirstDeadline(due, SystemTicks(), SteadyTicks()),
                period_ms);
    if (!g_started) {
      g_started = true;
      std::thread(Service).detach();
    }
  }
  g_changed.notify_all();
  if (routine) {
    static std::atomic<int> said{0};
    if (said.fetch_add(1) < 8) {
      XELOGW("[{}] NtSetTimerEx({:08X}): completion routine {:08X} not delivered (no APCs); "
             "the timer is still signalled",
             warden::CurrentGuestThreadName(), ctx.r3.u32, routine);
    }
  }
  ctx.r3.u64 = kStatusSuccess;
}

// NTSTATUS NtCancelTimer(HANDLE timer, PBOOLEAN current_state) - the signal is left as it
// is; current_state gets it.
PPC_FUNC(__imp__NtCancelTimer) {
  auto timer = warden::LookupObject<GuestTimer>(ctx.r3.u32, KernelObject::Type::kTimer);
  if (!timer) {
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_queue.Cancel(timer->id);
  }
  g_changed.notify_all();
  if (ctx.r4.u32) {
    std::lock_guard<std::mutex> lock(warden::WaitMutex());
    PPC_STORE_U8(ctx.r4.u32, timer->signalled ? 1 : 0);
  }
  ctx.r3.u64 = kStatusSuccess;
}
