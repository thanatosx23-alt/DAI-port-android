// Host harness for the kernel's printf formatting (app/src/main/cpp/warden_format.cc), run by
// tools/dai/test_dai_tools.py. Guest memory is a byte map, filled and read on stdin:
//
//   bytes <address> <hex bytes>                  put bytes in guest memory
//   format <format address> <slot>...            Format: prints "count N text <hex>"
//   sprintf <buffer> <format> <slot>...          Format + Sprintf: prints "result N"
//   snprintf <buffer> <size> <format> <slot>...  Format + Snprintf: prints "result N"
//   dump <address> <count>                       prints the bytes ("--" where never written)
//
// Every number is hex; slots are 64-bit.

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "warden_format.h"

namespace {

std::map<uint32_t, uint8_t> memory;

uint64_t Hex(const std::string& s) { return std::strtoull(s.c_str(), nullptr, 16); }

void Write8(uint32_t address, uint8_t value) { memory[address] = value; }

std::string HexText(const std::string& text) {
  std::string out;
  char b[4];
  for (unsigned char c : text) {
    std::snprintf(b, sizeof(b), "%02x", c);
    out += b;
  }
  return out;
}

}  // namespace

int main() {
  warden::format::Guest guest;
  guest.read8 = [](uint32_t address) {
    auto it = memory.find(address);
    return it == memory.end() ? uint8_t(0) : it->second;
  };
  guest.write16 = [](uint32_t address, uint16_t v) {
    Write8(address, uint8_t(v >> 8));
    Write8(address + 1, uint8_t(v));
  };
  guest.write32 = [](uint32_t address, uint32_t v) {
    for (int i = 0; i < 4; ++i) Write8(address + i, uint8_t(v >> (24 - 8 * i)));
  };
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    std::vector<std::string> words;
    for (std::string w; in >> w;) words.push_back(w);
    if (cmd == "bytes" && words.size() == 2) {
      const uint32_t at = uint32_t(Hex(words[0]));
      for (size_t i = 0; i + 1 < words[1].size(); i += 2) {
        Write8(at + uint32_t(i / 2), uint8_t(Hex(words[1].substr(i, 2))));
      }
      continue;
    }
    if (cmd == "dump" && words.size() == 2) {
      const uint32_t at = uint32_t(Hex(words[0]));
      std::string out;
      for (uint32_t i = 0; i < uint32_t(Hex(words[1])); ++i) {
        auto it = memory.find(at + i);
        char b[4];
        if (it == memory.end()) {
          out += "--";
        } else {
          std::snprintf(b, sizeof(b), "%02x", it->second);
          out += b;
        }
      }
      std::printf("dump %s\n", out.c_str());
      continue;
    }
    size_t first;  // index of the format address in words
    if (cmd == "format") {
      first = 0;
    } else if (cmd == "sprintf") {
      first = 1;
    } else if (cmd == "snprintf") {
      first = 2;
    } else {
      std::printf("unknown %s\n", cmd.c_str());
      continue;
    }
    if (words.size() <= first) {
      std::printf("unknown %s\n", cmd.c_str());
      continue;
    }
    std::vector<uint64_t> slots;
    for (size_t i = first + 1; i < words.size(); ++i) slots.push_back(Hex(words[i]));
    size_t used = 0;
    auto next = [&]() -> uint64_t { return used < slots.size() ? slots[used++] : 0; };
    std::string text;
    const int count = warden::format::Format(guest, uint32_t(Hex(words[first])), next, &text);
    if (cmd == "format") {
      std::printf("count %d text %s used %zu\n", count, HexText(text).c_str(), used);
    } else if (cmd == "sprintf") {
      std::printf("result %d\n", warden::format::Sprintf(text, count, Write8, uint32_t(Hex(words[0]))));
    } else {
      std::printf("result %d\n", warden::format::Snprintf(text, count, Write8, uint32_t(Hex(words[0])),
                                                          uint32_t(Hex(words[1]))));
    }
  }
  return 0;
}
