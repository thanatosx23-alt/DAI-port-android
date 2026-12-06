// The guest heap's regions. See warden_regions.h.

#include "warden_regions.h"

#include <algorithm>

namespace warden::regions {

namespace {
constexpr uint32_t kPage = 0x1000;
}  // namespace

std::optional<uint32_t> Physical(uint32_t address) {
  if (address >= 0xA0000000u) {
    return address & 0x1FFFFFFFu;
  }
  return std::nullopt;
}

void Map::Add(uint32_t base, uint32_t size, uint32_t protect) {
  if (!size) {
    return;
  }
  const uint64_t end = uint64_t(base) + size;
  // Trim or split whatever the new region overlaps.
  auto it = regions_.lower_bound(base);
  if (it != regions_.begin()) {
    auto prev = std::prev(it);
    const uint64_t prev_end = uint64_t(prev->first) + prev->second.size;
    if (prev_end > base) {
      const Region old = prev->second;
      prev->second.size = base - prev->first;
      if (prev_end > end) {
        regions_[uint32_t(end)] = Region{uint32_t(prev_end - end), old.protect};
      }
    }
  }
  it = regions_.lower_bound(base);
  while (it != regions_.end() && it->first < end) {
    const uint64_t it_end = uint64_t(it->first) + it->second.size;
    const Region old = it->second;
    it = regions_.erase(it);
    if (it_end > end) {
      regions_[uint32_t(end)] = Region{uint32_t(it_end - end), old.protect};
      break;
    }
  }
  regions_[base] = Region{uint32_t(end - base), protect};
}

std::optional<Info> Map::Query(uint32_t address, uint32_t space_end) const {
  if (address >= space_end) {
    return std::nullopt;
  }
  const uint32_t page = address & ~(kPage - 1);
  Info info;
  info.base = page;
  auto next = regions_.upper_bound(address);
  if (next != regions_.begin()) {
    auto holder = std::prev(next);
    const uint64_t end = uint64_t(holder->first) + holder->second.size;
    if (address < end) {
      info.allocation_base = holder->first;
      info.allocation_protect = holder->second.protect;
      info.size = uint32_t(end - page);
      info.state = kMemCommit;
      info.protect = holder->second.protect;
      info.type = kMemPrivate;
      return info;
    }
  }
  const uint64_t free_end = next == regions_.end() ? space_end : std::min<uint64_t>(next->first, space_end);
  info.size = uint32_t(free_end - page);
  return info;
}

uint32_t Map::SizeAt(uint32_t base) const {
  auto it = regions_.find(base);
  return it == regions_.end() ? 0 : it->second.size;
}

uint32_t Map::ProtectAt(uint32_t address) const {
  auto next = regions_.upper_bound(address);
  if (next == regions_.begin()) {
    return 0;
  }
  auto holder = std::prev(next);
  return uint64_t(address) < uint64_t(holder->first) + holder->second.size ? holder->second.protect : 0;
}

}  // namespace warden::regions
