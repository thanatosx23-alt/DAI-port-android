// Inquisition speed (2026-12-29): Android's performance hints (ADPF) for the game's
// threads. The Fold is heat-bound: with a phone cooler Haven holds ~12 fps, without one the
// CPU heats to ~90 C, Android cuts its clock from ~2.6 to ~1.6 GHz and the game falls to
// ~10. A hint session tells the CPU governor how long each frame's work took against a
// target, so it can pick clocks and cores for it instead of running flat out until the
// thermal limit steps in.
//
// The probe (always): logs once what the phone offers - whether a hint manager exists and
// its preferred update rate. DAI_PERF_HINTS=1 (test builds): a session over the game's own
// threads and the GPU command thread, made once the game has run 900 frames (its threads
// are up by then), each frame reported at the swap. DAI_PERF_HINT_TARGET_MS (default 83,
// ~12 fps: what the phone sustains) is the target; DAI_PERF_HINT_EFFICIENT=1 (default on)
// asks for power efficiency where the phone supports it (Android 15).

#include <android/performance_hint.h>
#include <dirent.h>
#include <dlfcn.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <string>
#include <mutex>
#include <vector>

#include "xenia/base/logging.h"

namespace {

std::mutex g_mutex;
std::vector<int32_t> g_tids;
APerformanceHintSession* g_session = nullptr;
bool g_failed = false;
bool g_probed = false;
uint64_t g_frames = 0;
uint64_t g_reports = 0;
std::chrono::steady_clock::time_point g_last{};

bool HintsOn() {
  static const bool on = [] {
    const char* v = std::getenv("DAI_PERF_HINTS");
    return v && std::atoi(v) != 0;
  }();
  return on;
}

int64_t TargetNanos() {
  static const int64_t target = [] {
    const char* v = std::getenv("DAI_PERF_HINT_TARGET_MS");
    const long ms = v ? std::strtol(v, nullptr, 10) : 83;
    return int64_t(ms > 0 ? ms : 83) * 1000000;
  }();
  return target;
}

void Probe() {
  g_probed = true;
  APerformanceHintManager* manager = APerformanceHint_getManager();
  if (!manager) {
    XELOGI("perf hints: the phone offers no hint manager");
    return;
  }
  XELOGI("perf hints: hint manager present, preferred update rate {} ms; sessions {}",
         APerformanceHint_getPreferredUpdateRateNanos(manager) / 1000000.0,
         HintsOn() ? "on (DAI_PERF_HINTS)" : "off");
}

void CreateSession() {
  APerformanceHintManager* manager = APerformanceHint_getManager();
  if (!manager) {
    g_failed = true;
    return;
  }
  // Every running thread of the app is a candidate, not only the ones registered: the
  // reports of 12-31 showed the session missing the game's main thread (92% busy) and
  // the GPU command thread, which started before the newest 16 registered or never
  // registered. The busiest by CPU time below are the ones the session is for.
  std::vector<int32_t> tids;
  if (DIR* dir = opendir("/proc/self/task")) {
    while (dirent* entry = readdir(dir)) {
      const long t = std::strtol(entry->d_name, nullptr, 10);
      if (t > 0) {
        tids.push_back(int32_t(t));
      }
    }
    closedir(dir);
  }
  if (tids.empty()) {
    tids = g_tids;
  }
  std::vector<int32_t> alive;
  for (int32_t t : tids) {
    if (access(("/proc/self/task/" + std::to_string(t)).c_str(), F_OK) == 0) {
      alive.push_back(t);
    }
  }
  if (alive.empty()) {
    g_failed = true;
    return;
  }
  const size_t found = tids.size();
  const size_t running = alive.size();
  // The busiest first (CPU time so far, /proc/self/task/N/stat utime + stime): the
  // game's main thread and its job workers, which the session is for.
  std::vector<std::pair<long long, int32_t>> by_time;
  for (int32_t t : alive) {
    long long ticks = 0;
    if (FILE* f = std::fopen(("/proc/self/task/" + std::to_string(t) + "/stat").c_str(), "r")) {
      char buffer[1024];
      const size_t n = std::fread(buffer, 1, sizeof(buffer) - 1, f);
      std::fclose(f);
      buffer[n] = 0;
      // Fields after the ")" that closes the name: state is the 3rd field overall,
      // utime the 14th and stime the 15th.
      const char* p = std::strrchr(buffer, ')');
      if (p) {
        long long utime = 0, stime = 0;
        if (std::sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lld %lld",
                        &utime, &stime) == 2) {
          ticks = utime + stime;
        }
      }
    }
    by_time.emplace_back(ticks, t);
  }
  std::sort(by_time.begin(), by_time.end(),
            [](const std::pair<long long, int32_t>& a, const std::pair<long long, int32_t>& b) {
              return a.first > b.first;
            });
  alive.clear();
  // DAI_PERF_HINT_THREADS (default 8): how many of the busiest go in the session.
  const char* nv = std::getenv("DAI_PERF_HINT_THREADS");
  const long nl = nv ? std::strtol(nv, nullptr, 10) : 8;
  const size_t wanted = size_t(nl > 0 && nl <= 64 ? nl : 8);
  for (const auto& entry : by_time) {
    if (alive.size() < wanted) {
      alive.push_back(entry.second);
    }
  }
  tids.swap(alive);
  while (!tids.empty()) {
    errno = 0;
    g_session =
        APerformanceHint_createSession(manager, tids.data(), tids.size(), TargetNanos());
    if (g_session) {
      break;
    }
    XELOGE("perf hints: a session over {} threads was refused (errno {})", tids.size(),
           errno);
    if (tids.size() == 1) {
      tids.clear();
    } else {
      tids.resize(tids.size() - tids.size() / 2);  // keep the busiest
    }
  }
  if (!g_session) {
    g_failed = true;
    XELOGE("perf hints: no session ({} threads registered, {} running)", found, running);
    return;
  }
  const char* eff = std::getenv("DAI_PERF_HINT_EFFICIENT");
  const bool efficient = !eff || std::atoi(eff) != 0;
  int eff_result = -1;
  if (efficient) {
    // Android 15 and later; looked up so older phones still load the library.
    using SetEfficiency = int (*)(APerformanceHintSession*, bool);
    auto set = reinterpret_cast<SetEfficiency>(
        dlsym(RTLD_DEFAULT, "APerformanceHint_setPreferPowerEfficiency"));
    if (set) {
      eff_result = set(g_session, true);
    }
  }
  std::string names;
  for (int32_t t : tids) {
    char name[32] = {};
    if (FILE* f = std::fopen(("/proc/self/task/" + std::to_string(t) + "/comm").c_str(), "r")) {
      if (std::fgets(name, sizeof(name), f)) {
        name[std::strcspn(name, "\n")] = 0;
      }
      std::fclose(f);
    }
    names += (names.empty() ? "" : ", ") + std::string(name) + "/" + std::to_string(t);
  }
  XELOGI("perf hints: session over {} threads ({}), target {} ms, power efficiency {}",
         tids.size(), names, TargetNanos() / 1000000,
         !efficient ? "not asked" : eff_result == 0 ? "on" : "not offered");
}

}  // namespace

// Each guest thread and the GPU command thread, as they start.
extern "C" void warden_perf_hint_register_thread() {
  const int32_t tid = int32_t(syscall(SYS_gettid));
  std::lock_guard<std::mutex> lock(g_mutex);
  for (int32_t t : g_tids) {
    if (t == tid) {
      return;
    }
  }
  if (g_tids.size() < 64) {
    g_tids.push_back(tid);
  }
}

// At each of the game's swaps.
extern "C" void warden_perf_hint_frame() {
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_probed) {
    Probe();
  }
  const auto last = g_last;
  g_last = now;
  if (!HintsOn() || g_failed) {
    return;
  }
  ++g_frames;
  if (!g_session) {
    if (g_frames >= 900) {
      CreateSession();
    }
    return;
  }
  if (last == std::chrono::steady_clock::time_point{}) {
    return;
  }
  const int64_t ns =
      std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count();
  if (ns <= 0 || ns > 2000000000) {
    return;  // a pause (menu, load): not a frame's work
  }
  const int result = APerformanceHint_reportActualWorkDuration(g_session, ns);
  ++g_reports;
  if ((g_reports & (g_reports - 1)) == 0 && g_reports >= 64) {
    XELOGI("perf hints: {} frames reported, the last {:.1f} ms (result {})", g_reports,
           ns / 1000000.0, result);
  }
}
