// The kernel's pool. See warden_pool.h.

#include "warden_pool.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace warden::pool {

namespace {

uint64_t RoundUp(uint64_t v, uint64_t to) { return (v + to - 1) / to * to; }

std::string TagText(uint32_t tag) {
  // Tags are four characters, stored so that they read in order in memory.
  std::string text;
  for (int shift = 24; shift >= 0; shift -= 8) {
    const char c = char(tag >> shift);
    text.push_back(c >= 0x20 && c < 0x7F ? c : '.');
  }
  return text;
}

}  // namespace

void Pool::AddFree(uint32_t at, uint32_t size) {
  // Merge with the free neighbour before and after, if they touch.
  auto next = free_by_address_.lower_bound(at);
  if (next != free_by_address_.begin()) {
    auto prev = std::prev(next);
    if (uint64_t(prev->first) + prev->second == at) {
      at = prev->first;
      size += prev->second;
      RemoveFree(prev->first, prev->second);
      next = free_by_address_.lower_bound(at);
    }
  }
  if (next != free_by_address_.end() && uint64_t(at) + size == next->first) {
    const uint32_t s = next->second;
    RemoveFree(next->first, s);
    size += s;
  }
  free_by_address_[at] = size;
  free_by_size_.insert({size, at});
}

void Pool::RemoveFree(uint32_t at, uint32_t size) {
  free_by_address_.erase(at);
  free_by_size_.erase({size, at});
}

uint32_t Pool::Carve(uint32_t need, uint32_t align) {
  // Best fit: the smallest free run that holds the block once aligned.
  for (auto it = free_by_size_.lower_bound({need, 0}); it != free_by_size_.end(); ++it) {
    const auto [size, start] = *it;
    const uint64_t block = RoundUp(start, align);
    if (block + need > uint64_t(start) + size) {
      continue;
    }
    RemoveFree(start, size);
    if (block > start) {
      AddFree(start, uint32_t(block - start));
    }
    const uint64_t end = uint64_t(start) + size;
    if (block + need < end) {
      AddFree(uint32_t(block + need), uint32_t(end - block - need));
    }
    return uint32_t(block);
  }
  return 0;
}

uint32_t Pool::Allocate(uint32_t size, uint32_t tag) {
  if (!size || size > 0x7FFF0000u) {
    return 0;
  }
  const uint32_t need = uint32_t(RoundUp(size, kAlign));
  const uint32_t align = size >= kPage ? kPage : kAlign;
  uint32_t block = Carve(need, align);
  if (!block) {
    const uint64_t want = std::max<uint64_t>(kRegion, RoundUp(uint64_t(need) + align, kRegion));
    const uint32_t base = grow_(uint32_t(want));
    if (!base) {
      return 0;
    }
    ++regions_;
    AddFree(base, uint32_t(want));
    block = Carve(need, align);
    if (!block) {
      return 0;
    }
  }
  live_[block] = Live{size, need, tag};
  in_use_ += need;
  peak_ = std::max(peak_, in_use_);
  return block;
}

bool Pool::Free(uint32_t address) {
  auto it = live_.find(address);
  if (it == live_.end()) {
    return false;
  }
  const uint32_t reserved = it->second.reserved;
  live_.erase(it);
  in_use_ -= reserved;
  AddFree(address, reserved);
  return true;
}

uint32_t Pool::SizeOf(uint32_t address) const {
  auto it = live_.find(address);
  return it == live_.end() ? 0 : it->second.size;
}

std::string Pool::Report() const {
  std::map<uint32_t, uint32_t> by_tag;
  for (const auto& [block, live] : live_) ++by_tag[live.tag];
  std::vector<std::pair<uint32_t, uint32_t>> tags(by_tag.begin(), by_tag.end());
  std::stable_sort(tags.begin(), tags.end(),
                   [](const auto& a, const auto& b) { return a.second > b.second; });
  std::string text = std::to_string(live_.size()) + " blocks, " + std::to_string(in_use_) +
                     " bytes in use (peak " + std::to_string(peak_) + ") in " +
                     std::to_string(regions_) + " regions";
  for (size_t i = 0; i < tags.size() && i < 4; ++i) {
    text += (i ? ", " : "; top tags: ") + TagText(tags[i].first) + " " +
            std::to_string(tags[i].second);
  }
  return text;
}

}  // namespace warden::pool
