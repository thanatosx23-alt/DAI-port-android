// Host harness for the guest heap's region map (app/src/main/cpp/warden_regions.cc), run by
// tools/dai/test_dai_tools.py. Numbers are hex. On stdin:
//
//   add <base> <size> <protect>
//   query <address> <space end>   "query <base> <allocation base> <allocation protect>
//                                  <size> <state> <protect> <type>" or "query none"
//   size <base>                   "size <n>"
//   protect <address>             "protect <p>"
//   physical <address>            "physical <p>" or "physical none"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "warden_regions.h"

int main() {
  warden::regions::Map map;
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    std::vector<uint32_t> a;
    for (std::string w; in >> w;) a.push_back(uint32_t(std::strtoul(w.c_str(), nullptr, 16)));
    if (cmd == "add") {
      map.Add(a[0], a[1], a[2]);
    } else if (cmd == "query") {
      const auto info = map.Query(a[0], a[1]);
      if (!info) {
        std::printf("query none\n");
      } else {
        std::printf("query %X %X %X %X %X %X %X\n", info->base, info->allocation_base,
                    info->allocation_protect, info->size, info->state, info->protect,
                    info->type);
      }
    } else if (cmd == "size") {
      std::printf("size %X\n", map.SizeAt(a[0]));
    } else if (cmd == "protect") {
      std::printf("protect %X\n", map.ProtectAt(a[0]));
    } else if (cmd == "physical") {
      const auto p = warden::regions::Physical(a[0]);
      if (p) {
        std::printf("physical %X\n", *p);
      } else {
        std::printf("physical none\n");
      }
    } else {
      std::printf("unknown %s\n", cmd.c_str());
    }
  }
  return 0;
}
