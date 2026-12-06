// The kernel's printf family: sprintf, _snprintf, _vsnprintf (xboxkrnl 0x13B, 0x13A, 0x14D)
// - missing from the inherited runtime, imported by Inquisition
// (docs/data/dai-step0-findings.md). Formatting is warden_format.cc, host-tested; this
// file only binds it to the guest's registers, stack and memory.
//
// Arguments, as Xenia reads them (xboxkrnl_strings.cc): every argument occupies a 64-bit
// slot. A variadic call's slots are the integer registers from its first variadic
// argument on (sprintf: r5, _snprintf: r6), then the caller's parameter area on the stack,
// slot n >= 8 the doubleword at r1 + 0x50 + 8 * (n - 8) (Xenia reads only its low word, at
// + 0x54; the whole doubleword keeps a double passed there). A va_list is a pointer to
// 8-byte slots.
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_imports_kernel.cc uses.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "ppc_recomp_shared.h"
#include "warden_format.h"
#include "warden_threads.h"
#include "xenia/base/logging.h"

namespace {

warden::format::Guest GuestOf(uint8_t* base) {
  warden::format::Guest g;
  g.read8 = [base](uint32_t address) { return uint8_t(PPC_LOAD_U8(address)); };
  g.write16 = [base](uint32_t address, uint16_t v) { PPC_STORE_U16(address, v); };
  g.write32 = [base](uint32_t address, uint32_t v) { PPC_STORE_U32(address, v); };
  return g;
}

std::function<void(uint32_t, uint8_t)> Writer(uint8_t* base) {
  return [base](uint32_t address, uint8_t v) { PPC_STORE_U8(address, v); };
}

uint64_t Register(const PPCContext& ctx, uint32_t n) {
  switch (n) {
    case 0: return ctx.r3.u64;
    case 1: return ctx.r4.u64;
    case 2: return ctx.r5.u64;
    case 3: return ctx.r6.u64;
    case 4: return ctx.r7.u64;
    case 5: return ctx.r8.u64;
    case 6: return ctx.r9.u64;
    default: return ctx.r10.u64;
  }
}

// The slots of a variadic call from argument `first` (0 = r3) on. The registers are copied
// now; the stack is read as the format asks for it.
warden::format::NextSlot StackSlots(const PPCContext& ctx, uint8_t* base, uint32_t first) {
  std::array<uint64_t, 8> regs;
  for (uint32_t i = 0; i < 8; ++i) regs[i] = Register(ctx, i);
  const uint32_t sp = ctx.r1.u32;
  auto n = std::make_shared<uint32_t>(first);
  return [regs, sp, base, n]() -> uint64_t {
    const uint32_t i = (*n)++;
    if (i < 8) return regs[i];
    const uint32_t at = sp + 0x50 + 8 * (i - 8);
    return (uint64_t(PPC_LOAD_U32(at)) << 32) | PPC_LOAD_U32(at + 4);
  };
}

// The slots of a va_list.
warden::format::NextSlot ListSlots(uint8_t* base, uint32_t list) {
  auto n = std::make_shared<uint32_t>(0);
  return [base, list, n]() -> uint64_t {
    const uint32_t at = list + 8 * (*n)++;
    return (uint64_t(PPC_LOAD_U32(at)) << 32) | PPC_LOAD_U32(at + 4);
  };
}

void LogFailure(const char* call, int count) {
  if (count < 0) {
    XELOGW("[{}] {}: a wide string with characters beyond Latin-1 cannot be narrowed -> -1",
           warden::CurrentGuestThreadName(), call);
  }
}

}  // namespace

// int sprintf(char* buffer, const char* format, ...)
PPC_FUNC(__imp__sprintf) {
  const uint32_t buffer = ctx.r3.u32, format = ctx.r4.u32;
  std::string text;
  const int count = warden::format::Format(GuestOf(base), format, StackSlots(ctx, base, 2), &text);
  LogFailure("sprintf", count);
  ctx.r3.u64 = uint64_t(int64_t(warden::format::Sprintf(text, count, Writer(base), buffer)));
}

// int _snprintf(char* buffer, size_t size, const char* format, ...)
PPC_FUNC(__imp___snprintf) {
  const uint32_t buffer = ctx.r3.u32, size = ctx.r4.u32, format = ctx.r5.u32;
  std::string text;
  const int count = warden::format::Format(GuestOf(base), format, StackSlots(ctx, base, 3), &text);
  LogFailure("_snprintf", count);
  ctx.r3.u64 = uint64_t(int64_t(warden::format::Snprintf(text, count, Writer(base), buffer, size)));
}

// int _vsnprintf(char* buffer, size_t size, const char* format, va_list list)
PPC_FUNC(__imp___vsnprintf) {
  const uint32_t buffer = ctx.r3.u32, size = ctx.r4.u32, format = ctx.r5.u32, list = ctx.r6.u32;
  std::string text;
  const int count = warden::format::Format(GuestOf(base), format, ListSlots(base, list), &text);
  LogFailure("_vsnprintf", count);
  ctx.r3.u64 = uint64_t(int64_t(warden::format::Snprintf(text, count, Writer(base), buffer, size)));
}
