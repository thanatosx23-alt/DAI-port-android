// printf-style formatting over guest memory. See warden_format.h.
//
// Numbers go through the host's own snprintf with the parsed specification rebuilt
// (flags, width and precision as numbers): C's rules for d i u o x X e f g a and their
// flags are MSVC's. What differs is done here: argument slots, sizes (h, l, ll, w, I32,
// I64), %p (eight upper-case hex digits, no prefix), strings from guest memory, wide
// strings, %n.

#include "warden_format.h"

#include <cstdio>
#include <cstring>

namespace warden::format {

namespace {

enum Size { kDefault, kShort, kLong, kLongLong, kWide };

std::string Pad(std::string text, int width, bool left) {
  if (width > 0 && int(text.size()) < width) {
    const std::string fill(size_t(width) - text.size(), ' ');
    text = left ? text + fill : fill + text;
  }
  return text;
}

}  // namespace

int Format(const Guest& guest, uint32_t format, const NextSlot& next, std::string* out) {
  out->clear();
  uint32_t at = format;
  auto peek = [&](uint32_t ahead) { return char(guest.read8(at + ahead)); };
  for (char c = peek(0); c; c = peek(0)) {
    ++at;
    if (c != '%') {
      out->push_back(c);
      continue;
    }
    // flags
    std::string flags;
    bool left = false;
    for (char f = peek(0); f && std::strchr("-+ #0", f); f = peek(0)) {
      flags.push_back(f);
      left |= f == '-';
      ++at;
    }
    // width
    int width = -1;
    if (peek(0) == '*') {
      ++at;
      width = int32_t(uint32_t(next()));
      if (width < 0) {
        left = true;
        flags.push_back('-');
        width = -width;
      }
    } else {
      for (char d = peek(0); d >= '0' && d <= '9'; d = peek(0)) {
        width = (width < 0 ? 0 : width) * 10 + (d - '0');
        ++at;
      }
    }
    // precision
    int precision = -1;
    if (peek(0) == '.') {
      ++at;
      precision = 0;
      if (peek(0) == '*') {
        ++at;
        precision = int32_t(uint32_t(next()));
        if (precision < 0) precision = -1;  // as if none were given
      } else {
        for (char d = peek(0); d >= '0' && d <= '9'; d = peek(0)) {
          precision = precision * 10 + (d - '0');
          ++at;
        }
      }
    }
    // size
    Size size = kDefault;
    const char s0 = peek(0);
    if (s0 == 'h') {
      size = kShort;
      ++at;
    } else if (s0 == 'l') {
      ++at;
      size = kLong;
      if (peek(0) == 'l') {
        size = kLongLong;
        ++at;
      }
    } else if (s0 == 'w') {
      size = kWide;
      ++at;
    } else if (s0 == 'I' && peek(1) == '6' && peek(2) == '4') {
      size = kLongLong;
      at += 3;
    } else if (s0 == 'I' && peek(1) == '3' && peek(2) == '2') {
      size = kLong;
      at += 3;
    }
    const char conv = peek(0);
    if (!conv) {
      break;  // a format ending in a bare specification prints nothing for it
    }
    ++at;

    std::string spec = "%" + flags;
    if (width >= 0) spec += std::to_string(width);
    if (precision >= 0) spec += "." + std::to_string(precision);
    char text[512];

    switch (conv) {
      case '%':
        out->push_back('%');
        break;
      case 'd':
      case 'i':
      case 'u':
      case 'o':
      case 'x':
      case 'X': {
        const uint64_t slot = next();
        const bool is_signed = conv == 'd' || conv == 'i';
        long long value;
        if (size == kLongLong) {
          value = (long long)slot;
        } else if (size == kShort) {
          value = is_signed ? (long long)int16_t(slot) : (long long)uint16_t(slot);
        } else {
          value = is_signed ? (long long)int32_t(slot) : (long long)uint32_t(slot);
        }
        spec += "ll";
        spec.push_back(conv);
        if (is_signed) {
          std::snprintf(text, sizeof(text), spec.c_str(), value);
        } else {
          std::snprintf(text, sizeof(text), spec.c_str(), (unsigned long long)value);
        }
        out->append(text);
        break;
      }
      case 'p': {
        // MSVC: the pointer as eight upper-case hex digits, padded to the width.
        std::snprintf(text, sizeof(text), "%08X", uint32_t(next()));
        out->append(Pad(text, width, left));
        break;
      }
      case 'e':
      case 'E':
      case 'f':
      case 'F':
      case 'g':
      case 'G':
      case 'a':
      case 'A': {
        const uint64_t slot = next();
        double value;
        std::memcpy(&value, &slot, sizeof(value));
        spec.push_back(conv);
        std::snprintf(text, sizeof(text), spec.c_str(), value);
        out->append(text);
        break;
      }
      case 'c':
      case 'C': {
        const bool wide = conv == 'C' ? size != kShort : (size == kLong || size == kWide);
        const uint32_t ch = uint32_t(next()) & (wide ? 0xFFFF : 0xFF);
        if (ch > 0xFF) return -1;
        out->append(Pad(std::string(1, char(ch)), width, left));
        break;
      }
      case 's':
      case 'S': {
        const uint32_t pointer = uint32_t(next());
        const bool wide = conv == 'S' ? size != kShort : (size == kLong || size == kWide);
        std::string s;
        if (!pointer) {
          s = "(null)";
          if (precision >= 0 && int(s.size()) > precision) s.resize(size_t(precision));
        } else {
          for (uint32_t i = 0; precision < 0 || int(i) < precision; ++i) {
            uint32_t ch;
            if (wide) {
              ch = (uint32_t(guest.read8(pointer + 2 * i)) << 8) | guest.read8(pointer + 2 * i + 1);
            } else {
              ch = guest.read8(pointer + i);
            }
            if (!ch) break;
            if (ch > 0xFF) return -1;
            s.push_back(char(ch));
          }
        }
        out->append(Pad(s, width, left));
        break;
      }
      case 'n': {
        const uint32_t pointer = uint32_t(next());
        if (pointer) {
          if (size == kShort) {
            guest.write16(pointer, uint16_t(out->size()));
          } else {
            guest.write32(pointer, uint32_t(out->size()));
          }
        }
        break;
      }
      default:
        // Not a conversion: printed as it stands, as MSVC prints an unknown one.
        out->push_back(conv);
        break;
    }
  }
  return int(out->size());
}

int Sprintf(const std::string& text, int count, const std::function<void(uint32_t, uint8_t)>& write,
            uint32_t buffer) {
  const size_t n = count < 0 ? 0 : text.size();
  for (size_t i = 0; i < n; ++i) write(buffer + uint32_t(i), uint8_t(text[i]));
  write(buffer + uint32_t(n), 0);
  return count;
}

int Snprintf(const std::string& text, int count, const std::function<void(uint32_t, uint8_t)>& write,
             uint32_t buffer, uint32_t size) {
  if (count < 0) {
    if (size) write(buffer, 0);
    return -1;
  }
  const size_t room = size;
  const size_t n = text.size() < room ? text.size() : room;
  for (size_t i = 0; i < n; ++i) write(buffer + uint32_t(i), uint8_t(text[i]));
  if (text.size() < room) {
    write(buffer + uint32_t(n), 0);
  }
  return text.size() <= room ? count : -1;
}

}  // namespace warden::format
