// The kernel's Rtl string and compare routines. See warden_rtl_strings.h.

#include "warden_rtl_strings.h"

#include <algorithm>
#include <string>

namespace warden::rtl {

namespace {

uint16_t Read16(const Guest& g, uint32_t a) { return uint16_t((g.read8(a) << 8) | g.read8(a + 1)); }
uint32_t Read32(const Guest& g, uint32_t a) { return (uint32_t(Read16(g, a)) << 16) | Read16(g, a + 2); }
void Write16(const Guest& g, uint32_t a, uint16_t v) {
  g.write8(a, uint8_t(v >> 8));
  g.write8(a + 1, uint8_t(v));
}
void Write32(const Guest& g, uint32_t a, uint32_t v) {
  Write16(g, a, uint16_t(v >> 16));
  Write16(g, a + 2, uint16_t(v));
}
void SetString(const Guest& g, uint32_t s, uint16_t length, uint16_t maximum, uint32_t buffer) {
  Write16(g, s, length);
  Write16(g, s + 2, maximum);
  Write32(g, s + 4, buffer);
}
uint8_t Narrow(uint16_t c) { return c < 0x100 ? uint8_t(c) : uint8_t('?'); }

}  // namespace

uint32_t InitUnicodeString(const Guest& g, uint32_t destination, uint32_t source) {
  if (!source) {
    SetString(g, destination, 0, 0, 0);
    return destination;
  }
  uint32_t n = 0;
  while (n < 0x7FFE && Read16(g, source + 2 * n)) ++n;  // lengths are u16 bytes
  SetString(g, destination, uint16_t(2 * n), uint16_t(2 * n + 2), source);
  return destination;
}

void FreeString(const Guest& g, uint32_t string) {
  if (const uint32_t buffer = Read32(g, string + 4)) g.release(buffer);
  SetString(g, string, 0, 0, 0);
}

uint32_t UnicodeStringToAnsiString(const Guest& g, uint32_t destination, uint32_t source,
                                   bool allocate) {
  const uint32_t chars = Read16(g, source) / 2u, from = Read32(g, source + 4);
  std::string text;
  for (uint32_t i = 0; i < chars; ++i) text.push_back(char(Narrow(Read16(g, from + 2 * i))));
  if (text.size() > 0xFFFE) {
    return kStatusInvalidParameter2;
  }
  auto put = [&](uint32_t to, size_t n) {
    for (size_t i = 0; i < n; ++i) g.write8(to + uint32_t(i), uint8_t(text[i]));
    g.write8(to + uint32_t(n), 0);
  };
  if (allocate) {
    const uint32_t block = g.allocate(uint32_t(text.size() + 1));
    if (!block) {
      return kStatusNoMemory;
    }
    put(block, text.size());
    SetString(g, destination, uint16_t(text.size()), uint16_t(text.size() + 1), block);
    return kStatusSuccess;
  }
  const uint32_t capacity = Read16(g, destination + 2), to = Read32(g, destination + 4);
  if (capacity >= text.size() + 1) {
    put(to, text.size());
    Write16(g, destination, uint16_t(text.size()));
    return kStatusSuccess;
  }
  if (capacity) {
    put(to, capacity - 1);
    Write16(g, destination, uint16_t(capacity - 1));
  }
  return kStatusBufferOverflow;
}

uint32_t MultiByteToUnicodeN(const Guest& g, uint32_t destination, uint32_t destination_bytes,
                             uint32_t written, uint32_t source, uint32_t source_bytes) {
  const uint32_t n = std::min(destination_bytes / 2, source_bytes);
  for (uint32_t i = 0; i < n; ++i) Write16(g, destination + 2 * i, g.read8(source + i));
  if (written) Write32(g, written, 2 * n);
  return kStatusSuccess;
}

uint32_t UnicodeToMultiByteN(const Guest& g, uint32_t destination, uint32_t destination_bytes,
                             uint32_t written, uint32_t source, uint32_t source_bytes) {
  const uint32_t n = std::min(source_bytes / 2, destination_bytes);
  for (uint32_t i = 0; i < n; ++i) g.write8(destination + i, Narrow(Read16(g, source + 2 * i)));
  if (written) Write32(g, written, n);
  return kStatusSuccess;
}

uint8_t UpperChar(uint8_t c) {
  if (c >= 'a' && c <= 'z') return uint8_t(c - 0x20);
  if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return uint8_t(c - 0x20);
  if (c == 0xFF) return '?';  // its capital (U+0178) is not a Latin-1 character
  return c;
}

uint16_t UpcaseUnicodeChar(uint16_t c) {
  if (c < 0x100) {
    if (c == 0xFF) return 0x178;
    if (c == 0xB5) return 0x39C;  // micro sign -> capital mu
    return c == 0xDF ? c : UpperChar(uint8_t(c));
  }
  if (c >= 0x100 && c <= 0x17F) {
    // Latin Extended-A: case pairs on (even, odd), except the runs paired (odd, even)
    if (c == 0x131) return 'I';  // dotless i
    if (c == 0x17F) return 'S';  // long s
    const bool odd_lower = !((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E));
    if (c == 0x138 || c == 0x149) return c;  // kra, n preceded by apostrophe: no capital
    if (odd_lower) return (c & 1) ? uint16_t(c - 1) : c;
    return (c & 1) ? c : uint16_t(c - 1);
  }
  if (c >= 0x3B1 && c <= 0x3CB && c != 0x3C2) return uint16_t(c - 0x20);  // Greek
  if (c == 0x3C2) return 0x3A3;                                          // final sigma
  if (c >= 0x3AC && c <= 0x3AF) {                                        // Greek with tonos
    static const uint16_t kTonos[] = {0x386, 0x388, 0x389, 0x38A};
    return kTonos[c - 0x3AC];
  }
  if (c == 0x3CC) return 0x38C;
  if (c == 0x3CD || c == 0x3CE) return uint16_t(c - 0x3F);
  if (c >= 0x430 && c <= 0x44F) return uint16_t(c - 0x20);  // Cyrillic
  if (c >= 0x450 && c <= 0x45F) return uint16_t(c - 0x50);
  if (c >= 0x460 && c <= 0x4FF && !(c >= 0x482 && c <= 0x489)) {
    // Cyrillic supplements: (even, odd) pairs, except 0x4C1-0x4CE paired (odd, even)
    if (c == 0x4CF) return 0x4C0;
    if (c >= 0x4C1 && c <= 0x4CE) return (c & 1) ? c : uint16_t(c - 1);
    return (c & 1) ? uint16_t(c - 1) : c;
  }
  if (c >= 0xFF41 && c <= 0xFF5A) return uint16_t(c - 0x20);  // full-width Latin
  return c;
}

int32_t CompareStringN(const Guest& g, uint32_t string1, uint32_t length1, uint32_t string2,
                       uint32_t length2, bool case_insensitive) {
  auto measure = [&](uint32_t s, uint32_t length) {
    if (length != 0xFFFFFFFFu) return length;
    uint32_t n = 0;
    while (g.read8(s + n)) ++n;
    return n;
  };
  length1 = measure(string1, length1);
  length2 = measure(string2, length2);
  const uint32_t n = std::min(length1, length2);
  for (uint32_t i = 0; i < n; ++i) {
    int32_t a = g.read8(string1 + i), b = g.read8(string2 + i);
    if (case_insensitive) {
      a = UpperChar(uint8_t(a));
      b = UpperChar(uint8_t(b));
    }
    if (a != b) return a - b;
  }
  return int32_t(length1 - length2);
}

uint32_t CompareMemoryUlong(const Guest& g, uint32_t source, uint32_t length, uint32_t pattern) {
  uint32_t matched = 0;
  while (matched + 4 <= length && Read32(g, source + matched) == pattern) matched += 4;
  return matched;
}

uint32_t ImageXexHeaderField(const Guest& g, uint32_t header, uint32_t key) {
  if (!header) {
    return 0;
  }
  const uint32_t count = std::min<uint32_t>(Read32(g, header + 0x14), 0x100);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t entry = header + 0x18 + 8 * i;
    if (Read32(g, entry) != key) {
      continue;
    }
    switch (key & 0xFF) {
      case 0x00:
        return Read32(g, entry + 4);
      case 0x01:
        return entry + 4;
      default:
        return header + Read32(g, entry + 4);
    }
  }
  return 0;
}

}  // namespace warden::rtl
