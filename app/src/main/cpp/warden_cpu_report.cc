// Where the CPU time goes (Phase 3 performance, 2026-12-17): every 10 seconds, the
// process's busiest threads, from /proc/self/task/<tid>/stat - each one's name, its share
// of one core over the period (100% = a core kept busy), and the core it last ran on.
// Read from outside the threads, so it costs the game nothing; one log line a period,
// which Debugging Mode's report carries ("cpu: the last 10 s").

#include "warden_cpu_report.h"

#include <dirent.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "warden_suspend.h"
#include "xenia/base/logging.h"

namespace warden {

namespace {

constexpr int kPeriodSeconds = 10;
constexpr size_t kShown = 12;

struct Sample {
  std::string name;
  unsigned long long ticks = 0;  // utime + stime, in clock ticks
  int cpu = -1;
};

bool ReadTask(const char* tid, Sample& out) {
  char path[64];
  std::snprintf(path, sizeof(path), "/proc/self/task/%s/stat", tid);
  FILE* file = std::fopen(path, "r");
  if (!file) {
    return false;
  }
  char buffer[1024];
  const size_t length = std::fread(buffer, 1, sizeof(buffer) - 1, file);
  std::fclose(file);
  buffer[length] = 0;
  // pid (comm) state ppid ... - comm may hold spaces and parentheses: take the last ')'.
  const char* open = std::strchr(buffer, '(');
  const char* close = std::strrchr(buffer, ')');
  if (!open || !close || close < open) {
    return false;
  }
  out.name.assign(open + 1, close);
  // Fields after comm, counted from 3 (state): utime is 14, stime 15, processor 39.
  const char* p = close + 2;
  int field = 3;
  unsigned long long utime = 0, stime = 0;
  while (*p && field <= 39) {
    if (field == 14) {
      utime = std::strtoull(p, nullptr, 10);
    } else if (field == 15) {
      stime = std::strtoull(p, nullptr, 10);
    } else if (field == 39) {
      out.cpu = std::atoi(p);
    }
    const char* space = std::strchr(p, ' ');
    if (!space) {
      break;
    }
    p = space + 1;
    ++field;
  }
  out.ticks = utime + stime;
  return true;
}

std::map<std::string, Sample> ReadAll() {
  std::map<std::string, Sample> all;
  DIR* dir = opendir("/proc/self/task");
  if (!dir) {
    return all;
  }
  while (dirent* entry = readdir(dir)) {
    if (entry->d_name[0] == '.') {
      continue;
    }
    Sample sample;
    if (ReadTask(entry->d_name, sample)) {
      all[entry->d_name] = sample;
    }
  }
  closedir(dir);
  return all;
}

void ReportLoop() {
  const long hz = sysconf(_SC_CLK_TCK) > 0 ? sysconf(_SC_CLK_TCK) : 100;
  auto before = ReadAll();
  auto then = std::chrono::steady_clock::now();
  for (;;) {
    std::this_thread::sleep_for(std::chrono::seconds(kPeriodSeconds));
    GuestSuspendPoint("cpu report");
    auto now_samples = ReadAll();
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - then).count();
    struct Row {
      double percent;
      std::string name;
      int cpu;
    };
    std::vector<Row> rows;
    double total = 0;
    for (const auto& [tid, sample] : now_samples) {
      auto old = before.find(tid);
      const unsigned long long was = old != before.end() ? old->second.ticks : 0;
      if (sample.ticks <= was) {
        continue;
      }
      const double percent = 100.0 * double(sample.ticks - was) / hz / seconds;
      total += percent;
      rows.push_back({percent, sample.name + "/" + tid, sample.cpu});
    }
    std::sort(rows.begin(), rows.end(),
              [](const Row& a, const Row& b) { return a.percent > b.percent; });
    std::string line = fmt::format("cpu: the last {:.0f} s, all threads {:.0f}%:", seconds,
                                   total);
    for (size_t i = 0; i < rows.size() && i < kShown; ++i) {
      line += fmt::format(" [{} {:.0f}% c{}]", rows[i].name, rows[i].percent, rows[i].cpu);
    }
    XELOGI("{}", line);
    before = std::move(now_samples);
    then = now;
  }
}

}  // namespace

void StartCpuReport() {
  static bool started = false;
  if (started) {
    return;
  }
  started = true;
  std::thread(ReportLoop).detach();
}

}  // namespace warden
