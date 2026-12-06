// Host harness for the exception dispatcher's search (app/src/main/cpp/warden_seh.cc), run
// by tools/dai/test_dai_tools.py on a synthetic image and stack:
//
//   seh_host <image.bin> <base, hex> <__C_specific_handler thunk, hex>
//
// then on stdin:
//   word <address> <value>   a word of guest stack memory (hex)
//   find <pc> <sp>           search from a raise there (hex); prints the result and frames
//   table                    the flagged functions read from the image

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "warden_seh.h"

int main(int argc, char** argv) {
  if (argc != 4) {
    std::fprintf(stderr, "usage: seh_host <image.bin> <base> <thunk>\n");
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  const std::vector<uint8_t> image((std::istreambuf_iterator<char>(in)), {});
  const uint32_t base = uint32_t(std::strtoul(argv[2], nullptr, 16));
  const uint32_t thunk = uint32_t(std::strtoul(argv[3], nullptr, 16));
  warden::seh::Table table;
  std::string error;
  if (!table.Read(image.data(), image.size(), base, {thunk}, &error)) {
    std::printf("table: %s\n", error.c_str());
    return 1;
  }
  std::map<uint32_t, uint32_t> memory;
  auto read = [&memory](uint32_t address, uint32_t* value) {
    auto it = memory.find(address);
    if (it == memory.end()) return false;
    *value = it->second;
    return true;
  };
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream words(line);
    std::string cmd, a, b;
    words >> cmd >> a >> b;
    if (cmd == "word") {
      memory[uint32_t(std::strtoul(a.c_str(), nullptr, 16))] = uint32_t(std::strtoul(b.c_str(), nullptr, 16));
    } else if (cmd == "table") {
      for (const auto& f : table.functions()) {
        std::printf("function %08X-%08X kind %d scopes %zu\n", f.start, f.end, int(f.kind),
                    f.scopes.size());
      }
    } else if (cmd == "find") {
      const auto s = warden::seh::Find({&table}, read, uint32_t(std::strtoul(a.c_str(), nullptr, 16)),
                                       uint32_t(std::strtoul(b.c_str(), nullptr, 16)));
      std::printf("%s\n", warden::seh::Describe(s).c_str());
      for (const auto& f : s.frames) {
        std::printf("  frame pc %08X sp %08X function %08X\n", f.pc, f.sp,
                    f.function ? f.function->start : 0);
      }
    }
  }
  return 0;
}
