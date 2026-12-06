// Host harness for the kernel's pool (app/src/main/cpp/warden_pool.cc), run by
// tools/dai/test_dai_tools.py. Regions come from a bump allocator at 0x40000000 (or from
// wherever `gap` puts the next one). Every number is hex. On stdin:
//
//   alloc <size> <tag>     prints "alloc <address>"
//   free <address>         prints "free 1" or "free 0"
//   size <address>         prints "size <asked size>"
//   gap <bytes>            leave a hole before the next region (regions not adjacent)
//   fail <0|1>             make growing fail
//   report                 prints the pool's report
//   stress <seed> <steps>  random allocations and frees, checked against a model:
//                          blocks never overlap, are aligned as promised, keep their
//                          bytes while live; prints "stress ok <regions> <peak> <grown>"
//                          (grown: the bytes taken from the heap) or the first fault
//
// Growing prints "grow <size> <base>".

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "warden_pool.h"

namespace {

uint32_t next_region = 0x40000000;
bool fail = false;

uint32_t Hex(const std::string& s) { return uint32_t(std::strtoul(s.c_str(), nullptr, 16)); }

std::string Stress(uint32_t seed, uint32_t steps) {
  uint64_t grown = 0;
  warden::pool::Pool pool([&grown](uint32_t size) -> uint32_t {
    const uint32_t at = next_region;
    next_region += size;
    grown += size;
    return at;
  });
  std::mt19937 rng(seed);
  std::map<uint32_t, uint32_t> live;    // block -> size
  std::map<uint32_t, uint8_t> stamp;    // block -> the byte its memory was filled with
  std::map<uint32_t, uint8_t> memory;   // sampled guest bytes: first and last of each block
  for (uint32_t step = 0; step < steps; ++step) {
    const bool allocate = live.empty() || rng() % 100 < 55;
    if (allocate) {
      const uint32_t kind = rng() % 10;
      const uint32_t size = kind < 7 ? 1 + rng() % 256 : kind < 9 ? 1 + rng() % 0x3000 : 0x1000 + rng() % 0x30000;
      const uint32_t b = pool.Allocate(size, 0x54455354);
      char text[160];
      if (!b) return "allocation failed";
      const uint32_t align = size >= 0x1000 ? 0x1000 : 16;
      if (b % align) {
        std::snprintf(text, sizeof(text), "%X for %X not aligned to %X", b, size, align);
        return text;
      }
      auto after = live.lower_bound(b);
      if ((after != live.end() && uint64_t(b) + size > after->first) ||
          (after != live.begin() && uint64_t(std::prev(after)->first) + std::prev(after)->second > b)) {
        std::snprintf(text, sizeof(text), "%X+%X overlaps a live block", b, size);
        return text;
      }
      live[b] = size;
      const uint8_t s = uint8_t(rng());
      stamp[b] = s;
      memory[b] = s;
      memory[b + size - 1] = s;
    } else {
      auto it = live.begin();
      std::advance(it, rng() % live.size());
      const uint32_t b = it->first, size = it->second;
      if (memory[b] != stamp[b] || memory[b + size - 1] != stamp[b]) return "a live block's bytes changed";
      if (pool.SizeOf(b) != size) return "SizeOf disagrees";
      if (!pool.Free(b)) return "free of a live block refused";
      if (pool.Free(b)) return "double free accepted";
      memory.erase(b);
      memory.erase(b + size - 1);
      live.erase(it);
    }
  }
  for (const auto& [b, size] : live) pool.Free(b);
  if (pool.in_use() || pool.blocks()) return "blocks left after freeing all";
  char text[64];
  std::snprintf(text, sizeof(text), "ok %X %X %llX", pool.regions(), pool.peak(),
                (unsigned long long)grown);
  return text;
}

}  // namespace

int main() {
  warden::pool::Pool pool([](uint32_t size) -> uint32_t {
    if (fail) {
      std::printf("grow %X 0\n", size);
      return 0;
    }
    const uint32_t at = next_region;
    next_region += size;
    std::printf("grow %X %X\n", size, at);
    return at;
  });
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    std::vector<uint32_t> a;
    for (std::string w; in >> w;) a.push_back(Hex(w));
    if (cmd == "alloc") {
      std::printf("alloc %X\n", pool.Allocate(a[0], a[1]));
    } else if (cmd == "free") {
      std::printf("free %d\n", pool.Free(a[0]) ? 1 : 0);
    } else if (cmd == "size") {
      std::printf("size %X\n", pool.SizeOf(a[0]));
    } else if (cmd == "gap") {
      next_region += a[0];
    } else if (cmd == "fail") {
      fail = a[0] != 0;
    } else if (cmd == "report") {
      std::printf("report %s\n", pool.Report().c_str());
    } else if (cmd == "stress") {
      const uint32_t saved = next_region;
      next_region = 0x60000000;
      std::printf("stress %s\n", Stress(a[0], a[1]).c_str());
      next_region = saved;
    } else {
      std::printf("unknown %s\n", cmd.c_str());
    }
  }
  return 0;
}
