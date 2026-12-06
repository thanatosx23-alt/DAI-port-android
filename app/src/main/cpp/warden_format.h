// printf-style formatting over guest memory, for the kernel's sprintf, _snprintf and
// _vsnprintf (warden_imports_strings.cc).
//
// The console's conventions, as Xenia reads them (xboxkrnl_strings.cc): every argument
// is a 64-bit slot. A variadic call's slots are the integer registers from its first
// variadic argument (r3 + n), then the stack from r1 + 0x54, 8 bytes each. A va_list is
// a pointer to an array of 8-byte slots. A double travels as its 64-bit pattern in a
// slot, not in a floating-point register.
//
// The format language is MSVC's: flags (- + space # 0), width and precision (either may
// be *), sizes h, l, ll, w, I32 and I64, and the conversions d i u o x X c C s S p n e E
// f g G a A and %. `s` in a narrow format is a narrow string, `S` (or `ls`, `ws`) a wide
// (UTF-16 big-endian) one; a wide character that does not fit one byte makes the whole
// call fail (-1), as MSVC's wctomb does. A null string prints "(null)".
// `a` / `A` follow the host's C library (MSVC always prints 13 hex digits).
//
// Pure: guest memory and the argument slots come through callbacks. Host-tested by
// tools/format_host.cc against the C library's own printf.
#ifndef WARDEN_FORMAT_H_
#define WARDEN_FORMAT_H_

#include <cstdint>
#include <functional>
#include <string>

namespace warden::format {

struct Guest {
  std::function<uint8_t(uint32_t)> read8;
  std::function<void(uint32_t, uint16_t)> write16;  // for %hn
  std::function<void(uint32_t, uint32_t)> write32;  // for %n
};

// The next argument slot.
using NextSlot = std::function<uint64_t()>;

// Formats the NUL-terminated narrow format at `format` into *out. Returns the number of
// characters, or -1 when a wide string cannot be narrowed (out is then what came before).
int Format(const Guest& guest, uint32_t format, const NextSlot& next, std::string* out);

// The kernel's result conventions, MSVC's, on a formatted `text` (`count` from Format):
//   sprintf:   all of it and a NUL; the count.
//   _snprintf, _vsnprintf: at most `size` bytes (a size_t: no sign); a NUL when there is
//              room for one; the count when the text fits (exactly filling the buffer
//              leaves it unterminated), -1 when it was cut or on error.
// Returns the call's result; writes through `write`.
int Sprintf(const std::string& text, int count, const std::function<void(uint32_t, uint8_t)>& write,
            uint32_t buffer);
int Snprintf(const std::string& text, int count, const std::function<void(uint32_t, uint8_t)>& write,
             uint32_t buffer, uint32_t size);

}  // namespace warden::format

#endif  // WARDEN_FORMAT_H_
