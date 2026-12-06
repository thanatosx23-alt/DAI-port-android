// Host harness for the kernel's Rtl string routines (app/src/main/cpp/warden_rtl_strings.cc),
// run by tools/dai/test_dai_tools.py. Guest memory is a byte map; every number is hex.
//
//   bytes <address> <hex bytes>      put bytes in guest memory
//   dump <address> <count>           the bytes ("--" where never written)
//   nomem <0|1>                      make allocation fail
//   init <dest> <source>             InitUnicodeString
//   free <string>                    FreeString
//   u2a <dest> <source> <allocate>   UnicodeStringToAnsiString
//   mb2u <dst> <dst bytes> <written> <src> <src bytes>
//   u2mb <dst> <dst bytes> <written> <src> <src bytes>
//   cmp <s1> <len1> <s2> <len2> <case-insensitive>
//   cmpul <source> <length> <pattern>
//   field <header> <key>
//   upper                            UpperChar for 0..FF, one line
//   upcase                           UpcaseUnicodeChar for 0..FFFF, one line
//
// Each call prints "<name> <result>"; allocations print "alloc <size> <address>", releases
// "release <address>".

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "warden_rtl_strings.h"

namespace {

std::map<uint32_t, uint8_t> memory;
uint32_t next_block = 0x50000000;
bool no_memory = false;

uint32_t Hex(const std::string& s) { return uint32_t(std::strtoul(s.c_str(), nullptr, 16)); }

}  // namespace

int main() {
  warden::rtl::Guest g;
  g.read8 = [](uint32_t a) {
    auto it = memory.find(a);
    return it == memory.end() ? uint8_t(0) : it->second;
  };
  g.write8 = [](uint32_t a, uint8_t v) { memory[a] = v; };
  g.allocate = [](uint32_t size) -> uint32_t {
    if (no_memory) {
      std::printf("alloc %X 0\n", size);
      return 0;
    }
    const uint32_t at = next_block;
    next_block += 0x100;
    std::printf("alloc %X %X\n", size, at);
    return at;
  };
  g.release = [](uint32_t a) { std::printf("release %X\n", a); };

  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    std::vector<uint32_t> a;
    std::vector<std::string> words;
    for (std::string w; in >> w;) {
      words.push_back(w);
      a.push_back(Hex(w));
    }
    if (cmd == "bytes") {
      for (size_t i = 0; i + 1 < words[1].size(); i += 2) {
        memory[a[0] + uint32_t(i / 2)] = uint8_t(Hex(words[1].substr(i, 2)));
      }
    } else if (cmd == "dump") {
      std::string out;
      for (uint32_t i = 0; i < a[1]; ++i) {
        auto it = memory.find(a[0] + i);
        char b[4];
        std::snprintf(b, sizeof(b), "%02x", it == memory.end() ? 0 : it->second);
        out += it == memory.end() ? "--" : b;
      }
      std::printf("dump %s\n", out.c_str());
    } else if (cmd == "nomem") {
      no_memory = a[0] != 0;
    } else if (cmd == "init") {
      std::printf("init %X\n", warden::rtl::InitUnicodeString(g, a[0], a[1]));
    } else if (cmd == "free") {
      warden::rtl::FreeString(g, a[0]);
      std::printf("free\n");
    } else if (cmd == "u2a") {
      std::printf("u2a %X\n", warden::rtl::UnicodeStringToAnsiString(g, a[0], a[1], a[2] != 0));
    } else if (cmd == "mb2u") {
      std::printf("mb2u %X\n", warden::rtl::MultiByteToUnicodeN(g, a[0], a[1], a[2], a[3], a[4]));
    } else if (cmd == "u2mb") {
      std::printf("u2mb %X\n", warden::rtl::UnicodeToMultiByteN(g, a[0], a[1], a[2], a[3], a[4]));
    } else if (cmd == "cmp") {
      std::printf("cmp %d\n", warden::rtl::CompareStringN(g, a[0], a[1], a[2], a[3], a[4] != 0));
    } else if (cmd == "cmpul") {
      std::printf("cmpul %X\n", warden::rtl::CompareMemoryUlong(g, a[0], a[1], a[2]));
    } else if (cmd == "field") {
      std::printf("field %X\n", warden::rtl::ImageXexHeaderField(g, a[0], a[1]));
    } else if (cmd == "upper") {
      std::string out;
      char b[4];
      for (int c = 0; c < 0x100; ++c) {
        std::snprintf(b, sizeof(b), "%02x", warden::rtl::UpperChar(uint8_t(c)));
        out += b;
      }
      std::printf("upper %s\n", out.c_str());
    } else if (cmd == "upcase") {
      std::string out;
      char b[8];
      for (int c = 0; c < 0x10000; ++c) {
        std::snprintf(b, sizeof(b), "%04x", warden::rtl::UpcaseUnicodeChar(uint16_t(c)));
        out += b;
      }
      std::printf("upcase %s\n", out.c_str());
    } else {
      std::printf("unknown %s\n", cmd.c_str());
    }
  }
  return 0;
}
