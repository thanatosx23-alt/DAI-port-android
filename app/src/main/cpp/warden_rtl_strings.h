// The kernel's Rtl string and compare routines Inquisition imports and the inherited
// runtime lacked: RtlInitUnicodeString, RtlFreeAnsiString, RtlUnicodeStringToAnsiString,
// RtlMultiByteToUnicodeN, RtlUnicodeToMultiByteN, RtlUpcaseUnicodeChar, RtlCompareStringN,
// RtlCompareMemoryUlong, RtlImageXexHeaderField. Bound to the guest by
// warden_imports_rtl.cc; host-tested by tools/rtl_host.cc (test_rtl_strings).
//
// Guest structures (big-endian):
//   ANSI_STRING / UNICODE_STRING   +0 u16 length (bytes), +2 u16 maximum length, +4 u32 buffer
//   XEX2 header                    +0x14 u32 optional header count, +0x18 {u32 key, u32 value}
//
// The console's code page for these calls is taken as Latin-1, as Xenia's N variants do: a
// character above 0xFF narrows to '?'. (Xenia's RtlUnicodeStringToAnsiString writes UTF-8
// instead; the console's own ANSI calls do not, and one rule for every narrowing call keeps
// lengths consistent between them.)
//
// Pure: guest memory and allocation come through callbacks.
#ifndef WARDEN_RTL_STRINGS_H_
#define WARDEN_RTL_STRINGS_H_

#include <cstdint>
#include <functional>

namespace warden::rtl {

struct Guest {
  std::function<uint8_t(uint32_t)> read8;
  std::function<void(uint32_t, uint8_t)> write8;
  // A guest block of `size` bytes, or 0 when there is no memory.
  std::function<uint32_t(uint32_t size)> allocate;
  // Returns a block from `allocate` (or one the title got from the kernel's own heap).
  std::function<void(uint32_t address)> release;
};

constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusBufferOverflow = 0x80000005;
constexpr uint32_t kStatusNoMemory = 0xC0000017;
constexpr uint32_t kStatusInvalidParameter2 = 0xC00000F0;

// Fills *destination from a NUL-terminated UTF-16 string (or zeroes it for a null source):
// length = 2 * characters, maximum = length + 2. Returns destination.
uint32_t InitUnicodeString(const Guest& g, uint32_t destination, uint32_t source);

// Releases the buffer, if any, and zeroes the structure. For ANSI and Unicode strings both.
void FreeString(const Guest& g, uint32_t string);

// Narrows a UNICODE_STRING into an ANSI_STRING: into a new block when `allocate` is set,
// else into the destination's own buffer, as much as fits with a NUL (BUFFER_OVERFLOW
// when it does not all fit).
uint32_t UnicodeStringToAnsiString(const Guest& g, uint32_t destination, uint32_t source,
                                   bool allocate);

// Widen / narrow up to the smaller of the two lengths (destination in bytes for the first,
// source in bytes for the second); *written (if not null) gets the bytes written.
// Always STATUS_SUCCESS.
uint32_t MultiByteToUnicodeN(const Guest& g, uint32_t destination, uint32_t destination_bytes,
                             uint32_t written, uint32_t source, uint32_t source_bytes);
uint32_t UnicodeToMultiByteN(const Guest& g, uint32_t destination, uint32_t destination_bytes,
                             uint32_t written, uint32_t source, uint32_t source_bytes);

// Upper case: Latin-1's single-byte table (RtlUpperChar), and the UTF-16 one for Latin-1,
// Latin Extended-A, Greek, Cyrillic and full-width Latin (the alphabets a title's text
// uses); anything else is returned unchanged.
uint8_t UpperChar(uint8_t c);
uint16_t UpcaseUnicodeChar(uint16_t c);

// Compares the first min(length1, length2) bytes (a length of 0xFFFFFFFF means up to the
// NUL), case-folded with UpperChar when asked; equal prefixes order by length.
int32_t CompareStringN(const Guest& g, uint32_t string1, uint32_t length1, uint32_t string2,
                       uint32_t length2, bool case_insensitive);

// How many bytes from `source` match `pattern` as whole big-endian words, up to `length`
// rounded down to a word.
uint32_t CompareMemoryUlong(const Guest& g, uint32_t source, uint32_t length, uint32_t pattern);

// An XEX2 optional header field: for a key whose low byte is 0 the value itself, 1 the
// address of the value, otherwise the address of the data at header + value. 0 when the
// header is null or has no such key.
uint32_t ImageXexHeaderField(const Guest& g, uint32_t header, uint32_t key);

}  // namespace warden::rtl

#endif  // WARDEN_RTL_STRINGS_H_
