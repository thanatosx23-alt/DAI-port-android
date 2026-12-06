// Host harness for content package paths (app/src/main/cpp/warden_content_path.cc), run by
// tools/dai/test_dai_tools.py. One command per stdin line:
//
//   path <xuid> <title> <type> <name>   HddPath (numbers hex): prints "path <path>"
//   parse <path>                        ParseHdd: "parse <type> <name or -> <rest|joined>"
//                                       or "parse none"
//   name <hex bytes>                    PackageName over 42 bytes (zero-padded): "name <n>"
//                                       or "name none"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>

#include "warden_content_path.h"

int main() {
  std::string line;
  while (std::getline(std::cin, line)) {
    const size_t space = line.find(' ');
    const std::string cmd = line.substr(0, space);
    const std::string arg = space == std::string::npos ? "" : line.substr(space + 1);
    if (cmd == "path") {
      char name[256] = {0};
      unsigned long long xuid = 0;
      unsigned title = 0, type = 0;
      std::sscanf(arg.c_str(), "%llx %x %x %255s", &xuid, &title, &type, name);
      std::printf("path %s\n", warden::content_path::HddPath(xuid, title, type, name).c_str());
    } else if (cmd == "parse") {
      const auto location = warden::content_path::ParseHdd(arg);
      if (!location) {
        std::printf("parse none\n");
        continue;
      }
      std::string rest;
      for (const auto& part : location->rest) rest += (rest.empty() ? "" : "|") + part;
      std::printf("parse %08X %s %s\n", location->type,
                  location->name.empty() ? "-" : location->name.c_str(),
                  rest.empty() ? "-" : rest.c_str());
    } else if (cmd == "name") {
      uint8_t bytes[42] = {0};
      for (size_t i = 0; i + 1 < arg.size() && i / 2 < 42; i += 2) {
        bytes[i / 2] = uint8_t(std::strtoul(arg.substr(i, 2).c_str(), nullptr, 16));
      }
      const auto name = warden::content_path::PackageName(bytes);
      std::printf("name %s\n", name ? name->c_str() : "none");
    } else {
      std::printf("unknown %s\n", cmd.c_str());
    }
  }
  return 0;
}
