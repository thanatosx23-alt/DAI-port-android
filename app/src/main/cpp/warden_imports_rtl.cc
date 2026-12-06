// The kernel's Rtl string and compare routines Inquisition imports and the inherited runtime
// lacked (docs/data/dai-step0-findings.md): RtlInitUnicodeString, RtlFreeAnsiString,
// RtlUnicodeStringToAnsiString, RtlMultiByteToUnicodeN, RtlUnicodeToMultiByteN,
// RtlUpcaseUnicodeChar, RtlCompareStringN, RtlCompareMemoryUlong, RtlImageXexHeaderField.
// The routines are warden_rtl_strings.cc, host-tested; this file binds them to the guest.
//
// The one allocation (RtlUnicodeStringToAnsiString asked to allocate) takes guest pages
// from the guest heap, which never frees (NtFreeVirtualMemory keeps what it is given), so
// RtlFreeAnsiString only logs the block. A small-block pool for these and ExAllocatePool
// is the next piece.
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_imports_kernel.cc uses.

#include <atomic>
#include <cstdint>

#include "ppc_recomp_shared.h"
#include "warden_guest_heap.h"
#include "warden_rtl_strings.h"
#include "warden_threads.h"
#include "xenia/base/logging.h"

namespace {

warden::rtl::Guest GuestOf(uint8_t* base) {
  warden::rtl::Guest g;
  g.read8 = [base](uint32_t address) { return uint8_t(PPC_LOAD_U8(address)); };
  g.write8 = [base](uint32_t address, uint8_t v) { PPC_STORE_U8(address, v); };
  g.allocate = [](uint32_t size) -> uint32_t {
    uint32_t block = 0, got = 0;
    return warden::AllocateGuestMemory(0, size, 0x1000, block, got) == 0 ? block : 0;
  };
  g.release = [](uint32_t address) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 8) {
      XELOGI("[{}] Rtl string buffer {:08X} released (kept: the guest heap does not free)",
             warden::CurrentGuestThreadName(), address);
    }
  };
  return g;
}

}  // namespace

// PUNICODE_STRING RtlInitUnicodeString(PUNICODE_STRING destination, PCWSTR source)
PPC_FUNC(__imp__RtlInitUnicodeString) {
  ctx.r3.u64 = warden::rtl::InitUnicodeString(GuestOf(base), ctx.r3.u32, ctx.r4.u32);
}

// void RtlFreeAnsiString(PANSI_STRING string)
PPC_FUNC(__imp__RtlFreeAnsiString) {
  if (ctx.r3.u32) {
    warden::rtl::FreeString(GuestOf(base), ctx.r3.u32);
  }
}

// NTSTATUS RtlUnicodeStringToAnsiString(PANSI_STRING destination, PCUNICODE_STRING source,
//                                       BOOLEAN allocate)
PPC_FUNC(__imp__RtlUnicodeStringToAnsiString) {
  ctx.r3.u64 = warden::rtl::UnicodeStringToAnsiString(GuestOf(base), ctx.r3.u32, ctx.r4.u32,
                                                      (ctx.r5.u32 & 0xFF) != 0);
}

// NTSTATUS RtlMultiByteToUnicodeN(PWCH destination, ULONG destination_bytes, PULONG written,
//                                 PCH source, ULONG source_bytes)
PPC_FUNC(__imp__RtlMultiByteToUnicodeN) {
  ctx.r3.u64 = warden::rtl::MultiByteToUnicodeN(GuestOf(base), ctx.r3.u32, ctx.r4.u32,
                                                ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// NTSTATUS RtlUnicodeToMultiByteN(PCH destination, ULONG destination_bytes, PULONG written,
//                                 PCWCH source, ULONG source_bytes)
PPC_FUNC(__imp__RtlUnicodeToMultiByteN) {
  ctx.r3.u64 = warden::rtl::UnicodeToMultiByteN(GuestOf(base), ctx.r3.u32, ctx.r4.u32,
                                                ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// WCHAR RtlUpcaseUnicodeChar(WCHAR c)
PPC_FUNC(__imp__RtlUpcaseUnicodeChar) {
  (void)base;
  ctx.r3.u64 = warden::rtl::UpcaseUnicodeChar(uint16_t(ctx.r3.u32));
}

// LONG RtlCompareStringN(PCSZ s1, ULONG length1, PCSZ s2, ULONG length2, BOOLEAN fold)
PPC_FUNC(__imp__RtlCompareStringN) {
  ctx.r3.u64 = uint64_t(int64_t(warden::rtl::CompareStringN(
      GuestOf(base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, (ctx.r7.u32 & 0xFF) != 0)));
}

// SIZE_T RtlCompareMemoryUlong(PVOID source, SIZE_T length, ULONG pattern)
PPC_FUNC(__imp__RtlCompareMemoryUlong) {
  ctx.r3.u64 = warden::rtl::CompareMemoryUlong(GuestOf(base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// PVOID RtlImageXexHeaderField(PVOID xex_header, ULONG key)
PPC_FUNC(__imp__RtlImageXexHeaderField) {
  const uint32_t header = ctx.r3.u32, key = ctx.r4.u32;
  ctx.r3.u64 = warden::rtl::ImageXexHeaderField(GuestOf(base), header, key);
  static std::atomic<int> logged{0};
  if (logged.fetch_add(1) < 16) {
    XELOGI("[{}] RtlImageXexHeaderField({:08X}, {:08X}) -> {:08X}",
           warden::CurrentGuestThreadName(), header, key, ctx.r3.u32);
  }
}
