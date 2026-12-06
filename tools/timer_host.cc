// Host harness for the kernel timer schedule (app/src/main/cpp/warden_timer.cc), run by
// tools/dai/test_dai_tools.py with a simulated clock. Numbers are decimal. On stdin:
//
//   first <due> <system now> <steady now>   FirstDeadline: "first <deadline>"
//   next <fired> <period ms> <steady now>   NextDeadline:  "next <deadline>"
//   arm <id> <deadline> <period ms>         Queue::Arm
//   cancel <id>                             "cancel 1|0"
//   fire <steady now>                       "fire <ids, comma-separated, or ->"
//   wake                                    "wake <next deadline or none>"
//   armed <id>                              "armed 1|0"

#include <climits>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>

#include "warden_timer.h"

int main() {
  warden::timer::Queue queue;
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd;
    long long a = 0, b = 0, c = 0;
    in >> cmd >> a >> b >> c;
    if (cmd == "first") {
      std::printf("first %lld\n", (long long)warden::timer::FirstDeadline(a, b, c));
    } else if (cmd == "next") {
      std::printf("next %lld\n", (long long)warden::timer::NextDeadline(a, uint32_t(b), c));
    } else if (cmd == "arm") {
      queue.Arm(uint32_t(a), b, uint32_t(c));
    } else if (cmd == "cancel") {
      std::printf("cancel %d\n", queue.Cancel(uint32_t(a)) ? 1 : 0);
    } else if (cmd == "fire") {
      std::string ids;
      for (uint32_t id : queue.Fire(a)) ids += (ids.empty() ? "" : ",") + std::to_string(id);
      std::printf("fire %s\n", ids.empty() ? "-" : ids.c_str());
    } else if (cmd == "wake") {
      const int64_t w = queue.NextWake();
      if (w == INT64_MAX) {
        std::printf("wake none\n");
      } else {
        std::printf("wake %lld\n", (long long)w);
      }
    } else if (cmd == "armed") {
      std::printf("armed %d\n", queue.Armed(uint32_t(a)) ? 1 : 0);
    } else {
      std::printf("unknown %s\n", cmd.c_str());
    }
  }
  return 0;
}
