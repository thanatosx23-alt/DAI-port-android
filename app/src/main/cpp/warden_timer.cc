// Kernel timer schedule. See warden_timer.h.

#include "warden_timer.h"

#include <climits>

namespace warden::timer {

int64_t FirstDeadline(int64_t due, int64_t system_now, int64_t steady_now) {
  if (due < 0) {
    // Relative. INT64_MIN cannot be negated; it is as far away as a timer gets anyway.
    const int64_t relative = due == INT64_MIN ? INT64_MAX : -due;
    return relative > INT64_MAX - steady_now ? INT64_MAX : steady_now + relative;
  }
  if (due <= system_now) {  // zero, or a time already past: now
    return steady_now;
  }
  const int64_t relative = due - system_now;
  return relative > INT64_MAX - steady_now ? INT64_MAX : steady_now + relative;
}

int64_t NextDeadline(int64_t fired, uint32_t period_ms, int64_t steady_now) {
  const int64_t period = int64_t(period_ms) * kTicksPerMs;
  if (period <= 0) {
    return INT64_MAX;
  }
  int64_t next = fired + period;
  if (next <= steady_now) {
    next += ((steady_now - next) / period + 1) * period;
  }
  return next;
}

void Queue::Arm(uint32_t id, int64_t deadline, uint32_t period_ms) {
  Cancel(id);
  timers_[id] = Armed_{deadline, period_ms};
  order_.insert({deadline, id});
}

bool Queue::Cancel(uint32_t id) {
  auto it = timers_.find(id);
  if (it == timers_.end()) {
    return false;
  }
  order_.erase({it->second.deadline, id});
  timers_.erase(it);
  return true;
}

std::vector<uint32_t> Queue::Fire(int64_t steady_now) {
  std::vector<std::pair<uint32_t, Armed_>> due;
  while (!order_.empty() && order_.begin()->first <= steady_now) {
    const uint32_t id = order_.begin()->second;
    order_.erase(order_.begin());
    due.push_back({id, timers_[id]});
    timers_.erase(id);
  }
  std::vector<uint32_t> fired;
  for (const auto& [id, armed] : due) {
    fired.push_back(id);
    if (armed.period_ms) {
      Arm(id, NextDeadline(armed.deadline, armed.period_ms, steady_now), armed.period_ms);
    }
  }
  return fired;
}

int64_t Queue::NextWake() const {
  return order_.empty() ? INT64_MAX : order_.begin()->first;
}

}  // namespace warden::timer
