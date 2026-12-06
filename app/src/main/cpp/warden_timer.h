// Kernel timers: NtCreateTimer, NtSetTimerEx, NtCancelTimer (all missing from the inherited
// runtime, all imported by Inquisition). This is the schedule - when an armed timer fires,
// and when a periodic one fires next; warden_imports_timer.cc keeps the timer objects and
// a host thread that signals them. Host-tested by tools/timer_host.cc (test_kernel_timers)
// with a simulated clock.
//
// Times are 100 ns ticks. A due time as the title gives it: negative, relative to now;
// positive, an absolute system time (FILETIME ticks since 1601), already past meaning now;
// zero, now. Deadlines are on the steady clock, so a change to the wall clock after arming
// does not move them. A periodic timer (period in milliseconds) fires again one period
// after each deadline; periods missed while the process was not scheduled are not fired
// one by one - the next deadline is the first still ahead, as NT's timer DPC catches up.
#ifndef WARDEN_TIMER_H_
#define WARDEN_TIMER_H_

#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace warden::timer {

constexpr int64_t kTicksPerMs = 10000;

// The steady-clock deadline for a due time, given both clocks now.
int64_t FirstDeadline(int64_t due, int64_t system_now, int64_t steady_now);

// The deadline after `fired` for a period of `period_ms` (> 0): the first of fired + k
// periods (k >= 1) that is after steady_now.
int64_t NextDeadline(int64_t fired, uint32_t period_ms, int64_t steady_now);

// Armed timers by id. Not thread-safe: the binding holds a lock.
class Queue {
 public:
  // Arms (or re-arms) a timer. A timer is armed once: arming again replaces it.
  void Arm(uint32_t id, int64_t deadline, uint32_t period_ms);
  // Disarms. True if it was armed.
  bool Cancel(uint32_t id);
  bool Armed(uint32_t id) const { return timers_.count(id) != 0; }
  // Every timer due at `steady_now`, in deadline order (then id); one-shot timers are
  // disarmed, periodic ones re-armed for their next deadline.
  std::vector<uint32_t> Fire(int64_t steady_now);
  // The earliest deadline, or INT64_MAX when nothing is armed.
  int64_t NextWake() const;

 private:
  struct Armed_ {
    int64_t deadline;
    uint32_t period_ms;
  };
  std::map<uint32_t, Armed_> timers_;
  std::set<std::pair<int64_t, uint32_t>> order_;  // (deadline, id)
};

}  // namespace warden::timer

#endif  // WARDEN_TIMER_H_
