// Phase 2 host build: what the phone gets from files the host leaves out.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "warden_guest.h"
#include "warden_trace.h"
#include "xenia/base/logging.h"
#include "xenia/base/system.h"

namespace xe {

// system_android.cc shows a dialog; system_gnulinux.cc needs SDL. The host prints it.
void ShowSimpleMessageBox(SimpleMessageBoxType, std::string_view message) {
  fprintf(stderr, "dai_host: message box: %.*s\n", int(message.size()), message.data());
}

}  // namespace xe

namespace xe::amd64 {

// platform_amd64.cc detects these with xbyak, which the runtime tree does not vendor.
// None: the callers (xenia/base/memory.cc's copies) then take their plain paths.
uint64_t GetFeatureFlags() { return 0; }

}  // namespace xe::amd64

// Frame generation (warden_frame_generation.cc, left out with the GPU): never on.
extern "C" uint32_t warden_frame_generation_count() { return 0; }
extern "C" bool warden_frame_generation_presents() { return false; }

// DAI_HOST_DUMP=<hex address>:<hex size>:<file>: that much guest memory, written out
// when the program stops (a bad indirect call, or the time given is up).
extern "C" void dai_host_dump() {
  const char* spec = getenv("DAI_HOST_DUMP");
  uint8_t* base = warden::GuestMemoryBase();
  if (!spec || !base) {
    return;
  }
  unsigned address = 0, size = 0;
  char path[512] = {};
  if (sscanf(spec, "%x:%x:%511s", &address, &size, path) != 3) {
    fprintf(stderr, "dai_host: DAI_HOST_DUMP is <hex address>:<hex size>:<file>\n");
    return;
  }
  if (FILE* file = fopen(path, "wb")) {
    fwrite(base + address, 1, size, file);
    fclose(file);
    fprintf(stderr, "dai_host: %X bytes at %08X written to %s\n", size, address, path);
  }
}

// dai_host_hooks.h: an indirect call to a guest address with no translated function.
extern "C" [[noreturn]] void dai_host_bad_indirect(uint32_t target, uint32_t lr) {
  fprintf(stderr, "dai_host: indirect call to %08X (lr %08X): no translated function there\n",
          target, lr);
  XELOGE("host: indirect call to {:08X} (lr {:08X}): no translated function there", target, lr);
  // The thread's guest registers as they stand (the generated code works on this one
  // context in place), the words around the likely object pointers, and the guest
  // stack's saved return addresses: enough to name the object and its callers.
  if (PPCContext* c = warden::CurrentGuestContext()) {
    const uint32_t regs[32] = {
        c->r0.u32,  c->r1.u32,  c->r2.u32,  c->r3.u32,  c->r4.u32,  c->r5.u32,
        c->r6.u32,  c->r7.u32,  c->r8.u32,  c->r9.u32,  c->r10.u32, c->r11.u32,
        c->r12.u32, c->r13.u32, c->r14.u32, c->r15.u32, c->r16.u32, c->r17.u32,
        c->r18.u32, c->r19.u32, c->r20.u32, c->r21.u32, c->r22.u32, c->r23.u32,
        c->r24.u32, c->r25.u32, c->r26.u32, c->r27.u32, c->r28.u32, c->r29.u32,
        c->r30.u32, c->r31.u32};
    for (int i = 0; i < 32; i += 8) {
      fprintf(stderr, "dai_host: r%-2d %08X %08X %08X %08X %08X %08X %08X %08X\n", i,
              regs[i], regs[i + 1], regs[i + 2], regs[i + 3], regs[i + 4], regs[i + 5],
              regs[i + 6], regs[i + 7]);
    }
    fprintf(stderr, "dai_host: ctr %08X lr %08X\n", c->ctr.u32, uint32_t(c->lr));
    uint8_t* base = warden::GuestMemoryBase();
    auto words = [&](const char* name, uint32_t at) {
      at &= ~3u;
      if (!base || at < 0x10000 || at > 0xFFFF0000u) {
        return;
      }
      fprintf(stderr, "dai_host: [%s %08X]", name, at);
      for (int i = 0; i < 16; ++i) {
        const uint8_t* p = base + at + i * 4;
        fprintf(stderr, " %02X%02X%02X%02X", p[0], p[1], p[2], p[3]);
      }
      fprintf(stderr, "\n");
    };
    words("r3", regs[3]);
    words("r29", regs[29]);
    words("r30", regs[30]);
    words("r31", regs[31]);
    // Back chain: each frame's first word links to the caller's frame, whose word at
    // -8 holds the return address this title's prologues save (stw r12,-8(r1)).
    uint32_t sp = regs[1];
    fprintf(stderr, "dai_host: stack");
    for (int i = 0; i < 16 && base && sp >= 0x10000 && sp < 0xFFFF0000u; ++i) {
      const uint8_t* p = base + sp;
      const uint32_t next = (uint32_t(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
      if (next <= sp || next - sp > 0x100000) {
        break;
      }
      const uint8_t* q = base + next - 8;
      fprintf(stderr, " %08X", (uint32_t(q[0]) << 24) | (q[1] << 16) | (q[2] << 8) | q[3]);
      sp = next;
    }
    fprintf(stderr, "\n");
  }
  dai_host_dump();
  warden::LogGuestTraceNow("bad indirect call");
  xe::FlushLog();
  fflush(stderr);
  abort();
}

// Where a symbol the host build left out lands if it is called (build_host.py's traps).
extern "C" [[noreturn]] void dai_host_unresolved(const char* name) {
  fprintf(stderr, "dai_host: called %s, which the host build leaves out\n", name);
  fflush(stderr);
  abort();
}
