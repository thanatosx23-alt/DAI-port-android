// Phase 2 host build: what the phone gets from files the host leaves out.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>
#include <chrono>
#include <thread>
#include <vector>
#include <dirent.h>
#include <pthread.h>
#include <signal.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "warden_guest.h"
#include "warden_guest_heap.h"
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

// DAI_HOST_DUMP=<hex address>:<hex size>:<file>[,...]: that much guest memory, written
// out when the program stops (a bad indirect call, or the time given is up).
extern "C" void dai_host_dump() {
  const char* spec = getenv("DAI_HOST_DUMP");
  uint8_t* base = warden::GuestMemoryBase();
  if (!spec || !base) {
    return;
  }
  for (const char* item = spec; item && *item; item = strchr(item, ',') ? strchr(item, ',') + 1 : nullptr) {
    unsigned address = 0, size = 0;
    char path[512] = {};
    if (sscanf(item, "%x:%x:%511[^,]", &address, &size, path) != 3) {
      fprintf(stderr, "dai_host: DAI_HOST_DUMP is <hex address>:<hex size>:<file>[,...]\n");
      return;
    }
    if (FILE* file = fopen(path, "wb")) {
      fwrite(base + address, 1, size, file);
      fclose(file);
      fprintf(stderr, "dai_host: %X bytes at %08X written to %s\n", size, address, path);
    }
  }
}

// dai_host_hooks.h: an indirect call to a guest address with no translated function.
static void dai_host_print_guest_context(PPCContext* c, const char* tag) {
  if (c) {
    const uint32_t regs[32] = {
        c->r0.u32,  c->r1.u32,  c->r2.u32,  c->r3.u32,  c->r4.u32,  c->r5.u32,
        c->r6.u32,  c->r7.u32,  c->r8.u32,  c->r9.u32,  c->r10.u32, c->r11.u32,
        c->r12.u32, c->r13.u32, c->r14.u32, c->r15.u32, c->r16.u32, c->r17.u32,
        c->r18.u32, c->r19.u32, c->r20.u32, c->r21.u32, c->r22.u32, c->r23.u32,
        c->r24.u32, c->r25.u32, c->r26.u32, c->r27.u32, c->r28.u32, c->r29.u32,
        c->r30.u32, c->r31.u32};
    for (int i = 0; i < 32; i += 8) {
      fprintf(stderr, "dai_host:%s r%-2d %08X %08X %08X %08X %08X %08X %08X %08X\n", tag, i,
              regs[i], regs[i + 1], regs[i + 2], regs[i + 3], regs[i + 4], regs[i + 5],
              regs[i + 6], regs[i + 7]);
    }
    fprintf(stderr, "dai_host:%s ctr %08X lr %08X\n", tag, c->ctr.u32, uint32_t(c->lr));
    uint8_t* base = warden::GuestMemoryBase();
    auto words = [&](const char* name, uint32_t at) {
      at &= ~3u;
      if (!base || at < 0x10000 || at > 0xFFFF0000u) {
        return;
      }
      fprintf(stderr, "dai_host:%s [%s %08X]", tag, name, at);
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
    fprintf(stderr, "dai_host:%s stack", tag);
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
}

// DAI_HOST_SNAPSHOT=1: when time is up, every host thread that runs guest code prints
// its guest registers and stack (SIGUSR2 to each thread in turn), to see what a hung
// title is waiting or spinning on. Unsafe in a signal handler by the book; for debugging.
static void dai_host_snapshot_handler(int) {
  PPCContext* c = warden::CurrentGuestContext();
  if (!c) {
    return;
  }
  char name[32] = {};
  pthread_getname_np(pthread_self(), name, sizeof name);
  char tag[64];
  snprintf(tag, sizeof tag, " [%ld %s]", long(syscall(SYS_gettid)), name);
  dai_host_print_guest_context(c, tag);
  fflush(stderr);
}

extern "C" void dai_host_snapshot() {
  if (!getenv("DAI_HOST_SNAPSHOT")) {
    return;
  }
  struct sigaction action = {};
  action.sa_handler = dai_host_snapshot_handler;
  sigemptyset(&action.sa_mask);
  action.sa_flags = SA_RESTART;
  sigaction(SIGUSR2, &action, nullptr);
  const long self = syscall(SYS_gettid);
  if (DIR* dir = opendir("/proc/self/task")) {
    while (dirent* entry = readdir(dir)) {
      const long tid = atol(entry->d_name);
      if (tid <= 0 || tid == self) continue;
      char path[64], stat[512] = {};
      snprintf(path, sizeof path, "/proc/self/task/%ld/stat", tid);
      if (FILE* f = fopen(path, "r")) {
        fread(stat, 1, sizeof stat - 1, f);
        fclose(f);
        // Fields after the ")" of the name: state is 3rd, utime 14th, stime 15th.
        const char* rest = strrchr(stat, ')');
        unsigned long utime = 0, stime = 0;
        char state = '?';
        if (rest) sscanf(rest + 2, "%c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &state, &utime, &stime);
        fprintf(stderr, "dai_host: thread %ld state %c cpu %.2f s\n", tid, state, (utime + stime) / 100.0);
      }
      syscall(SYS_tgkill, long(getpid()), tid, SIGUSR2);
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    closedir(dir);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  fflush(stderr);
}

// For a debugger's watchpoint commands: this thread's guest registers and stack.
extern "C" void dai_host_print_current() {
  char name[32] = {};
  pthread_getname_np(pthread_self(), name, sizeof name);
  char tag[64];
  snprintf(tag, sizeof tag, " {%ld %s}", long(syscall(SYS_gettid)), name);
  dai_host_print_guest_context(warden::CurrentGuestContext(), tag);
  fflush(stderr);
}

extern "C" [[noreturn]] void dai_host_bad_indirect(uint32_t target, uint32_t lr) {
  fprintf(stderr, "dai_host: indirect call to %08X (lr %08X): no translated function there\n",
          target, lr);
  XELOGE("host: indirect call to {:08X} (lr {:08X}): no translated function there", target, lr);
  // The thread's guest registers as they stand (the generated code works on this one
  // context in place), the words around the likely object pointers, and the guest
  // stack's saved return addresses: enough to name the object and its callers.
  dai_host_print_guest_context(warden::CurrentGuestContext(), "");
  // The raw guest stack (2 KB above r1), then 64 bytes at every distinct word in it
  // that looks like a heap or .data pointer: the callers' saved registers are in
  // there, so the objects they were working on can be named after the fact.
  if (PPCContext* c = warden::CurrentGuestContext()) {
    uint8_t* gbase = warden::GuestMemoryBase();
    const uint32_t sp = c->r1.u32 & ~15u;
    auto load = [&](uint32_t at) {
      const uint8_t* p = gbase + at;
      return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
    };
    if (gbase && sp >= 0x10000 && sp < 0x7FFF0000u) {
      std::vector<uint32_t> pointers;
      for (uint32_t row = 0; row < 0x800; row += 32) {
        fprintf(stderr, "dai_host: stackdump %08X:", sp + row);
        for (uint32_t i = 0; i < 32; i += 4) {
          const uint32_t w = load(sp + row + i);
          fprintf(stderr, " %08X", w);
          const bool heap = w >= 0x40000000u && w < 0x7FFF0000u;
          const bool data = w >= 0x84BB0000u && w < 0x84E46D90u;
          if ((heap || data) && pointers.size() < 160 &&
              std::find(pointers.begin(), pointers.end(), w & ~3u) == pointers.end()) {
            pointers.push_back(w & ~3u);
          }
        }
        fprintf(stderr, "\n");
      }
      // Two levels: the stack's pointers, then the pointers in what they point at.
      const size_t first_level = pointers.size();
      for (size_t n = 0; n < pointers.size(); ++n) {
        const uint32_t at = pointers[n];
        fprintf(stderr, "dai_host: memdump %08X:", at);
        for (uint32_t i = 0; i < 64; i += 4) {
          const uint32_t w = load(at + i);
          fprintf(stderr, " %08X", w);
          const bool heap = w >= 0x40000000u && w < 0x7FFF0000u;
          const bool data = w >= 0x84BB0000u && w < 0x84E46D90u;
          if (n < first_level && (heap || data) && pointers.size() < 600 &&
              std::find(pointers.begin(), pointers.end(), w & ~3u) == pointers.end()) {
            pointers.push_back(w & ~3u);
          }
        }
        fprintf(stderr, "\n");
      }
    }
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

// DAI_HOST_INFLATE_TEST=<zlib file>:<expected raw file>: once a guest thread opens a
// file while DA3.Main is loaded, inflate the zlib stream with the title's own zlib
// (inflateInit_ 844E3338, inflate 844E34A0, inflateEnd 844E4BF8) on a copy of that
// thread's context, compare with the expected bytes, and report - a check of the
// translated decompressor that does not depend on threads or timing.
extern "C" void dai_host_on_create_file(PPCContext& ctx, uint8_t* base) {
  static std::atomic<bool> done{false};
  const char* spec = getenv("DAI_HOST_INFLATE_TEST");
  if (!spec || done.load()) {
    return;
  }
  PPCFunc* init = PPC_LOOKUP_FUNC(base, 0x844E3338);
  PPCFunc* inflate = PPC_LOOKUP_FUNC(base, 0x844E34A0);
  // Every module's code is linked in from the start, but DA3.Main's data only arrives
  // with XexLoadImage: wait until inflate's code-length order table (8318E1C0) is there.
  if (!init || !inflate || base[0x8318E1C3] != 17) {
    return;
  }
  if (done.exchange(true)) {
    return;
  }
  std::string text(spec);
  const size_t colon = text.find(':');
  auto slurp = [](const std::string& path) {
    std::string data;
    if (FILE* f = fopen(path.c_str(), "rb")) {
      char buffer[65536];
      size_t got;
      while ((got = fread(buffer, 1, sizeof buffer, f)) > 0) data.append(buffer, got);
      fclose(f);
    }
    return data;
  };
  const std::string packed = slurp(text.substr(0, colon));
  const std::string expected = slurp(text.substr(colon + 1));
  uint32_t area = 0, got = 0;
  const uint32_t need = uint32_t(packed.size() + expected.size() + 0x40000);
  if (warden::AllocateGuestMemory(0, need, 0x10000, area, got, 4) != 0) {
    fprintf(stderr, "dai_host: inflate test: no guest memory\n");
    return;
  }
  const uint32_t strm = area, version = area + 0x100, in = area + 0x1000;
  const uint32_t out = (in + uint32_t(packed.size() + 0x1000) + 0xFFF) & ~0xFFFu;
  std::memset(base + area, 0, 0x1000);
  std::memcpy(base + version, "1.2.3", 6);
  std::memcpy(base + in, packed.data(), packed.size());
  auto store32 = [&](uint32_t at, uint32_t v) {
    base[at] = uint8_t(v >> 24); base[at + 1] = uint8_t(v >> 16);
    base[at + 2] = uint8_t(v >> 8); base[at + 3] = uint8_t(v);
  };
  auto load32 = [&](uint32_t at) {
    return (uint32_t(base[at]) << 24) | (base[at + 1] << 16) | (base[at + 2] << 8) | base[at + 3];
  };
  // The title's own bump allocator (8353AB08: *opaque += size) over a scratch area,
  // as its loader sets up for each stream.
  const uint32_t opaque = area + 0x200, scratch = (out + uint32_t(expected.size() + 0x1000) + 0xFFF) & ~0xFFFu;
  store32(opaque, scratch);
  store32(opaque + 4, 0);
  store32(strm + 32, 0x8353AB08);
  store32(strm + 40, opaque);
  PPCContext c = ctx;
  c.r1.u64 = ctx.r1.u32 - 0x4000;  // below the caller's frames
  c.r3.u64 = strm; c.r4.u64 = version; c.r5.u64 = 56;
  init(c, base);
  fprintf(stderr, "dai_host: inflate test: inflateInit_ -> %d\n", int32_t(c.r3.u32));
  store32(strm + 0, in);
  store32(strm + 4, uint32_t(packed.size()));
  store32(strm + 12, out);
  store32(strm + 16, uint32_t(expected.size() + 64));
  int calls = 0;
  int32_t status = 0;
  // DAI_HOST_INFLATE_STEP=1 feeds one input byte per call and logs the mode after each.
  const bool step = getenv("DAI_HOST_INFLATE_STEP") != nullptr;
  if (step) store32(strm + 4, 1);
  const int limit = step ? 400000 : 1000;
  std::string modes;
  uint32_t last_mode = 0xFFFFFFFF;
  while (calls < limit) {
    ++calls;
    if (step) {
      const uint32_t used = load32(strm + 8);
      if (load32(strm + 4) == 0 && used < packed.size()) store32(strm + 4, 1);
    }
    c.r1.u64 = ctx.r1.u32 - 0x4000;
    c.r3.u64 = strm; c.r4.u64 = 0;  // Z_NO_FLUSH
    inflate(c, base);
    status = int32_t(c.r3.u32);
    if (step) {
      const uint32_t st = load32(strm + 28), mode = st ? load32(st) : 0;
      if (mode == 17 || (mode == 18 && last_mode == 17)) {
        char item[32];
        snprintf(item, sizeof item, " <h%u b%u hold%08X:", load32(st + 104), load32(st + 60), load32(st + 56));
        modes += item;
        for (int i = 0; i < 19; ++i) {
          snprintf(item, sizeof item, "%u", (base[st + 112 + 2 * i] << 8) | base[st + 113 + 2 * i]);
          modes += item;
        }
        modes += ">";
      }
      if (mode == 18 && last_mode != 18) {
        const uint32_t lc = load32(st + 76);
        char item[64];
        snprintf(item, sizeof item, " {lenbits %u lencode %08X:", load32(st + 84), lc);
        modes += item;
        for (int i = 0; i < 4 && lc; ++i) {
          snprintf(item, sizeof item, " %02X/%u/%u", base[lc + 4 * i], base[lc + 4 * i + 1],
                   (base[lc + 4 * i + 2] << 8) | base[lc + 4 * i + 3]);
          modes += item;
        }
        modes += "} lens";
        for (int i = 0; i < 19; ++i) {
          snprintf(item, sizeof item, " %u", (base[st + 112 + 2 * i] << 8) | base[st + 113 + 2 * i]);
          modes += item;
        }
      }
      if (mode == 18 || mode == 29) {
        char item[48];
        snprintf(item, sizeof item, " [h%u b%u]", load32(st + 104), load32(st + 60));
        modes += item;
      }
      if (mode != last_mode) {
        char item[48];
        snprintf(item, sizeof item, " %u@%u", mode, load32(strm + 8));
        modes += item;
        last_mode = mode;
      }
      if (status == -5) status = 0;  // Z_BUF_ERROR: just out of input
    }
    if (status != 0) break;
  }
  const uint32_t produced = load32(strm + 20);
  if (step) {
    if (modes.size() > 40000) modes = modes.substr(0, 2000) + " ... " + modes.substr(modes.size() - 2000);
    fprintf(stderr, "dai_host: inflate test: modes%s\n", modes.c_str());
  }
  {
    const uint32_t msg = load32(strm + 24), state = load32(strm + 28);
    std::string text_msg;
    for (uint32_t i = 0; msg && i < 80 && base[msg + i]; ++i) text_msg += char(base[msg + i]);
    fprintf(stderr, "dai_host: inflate test: total_in %u, msg '%s', state %08X mode %u\n",
            load32(strm + 8), text_msg.c_str(), state, state ? load32(state) : 0u);
  }
  size_t first_bad = expected.size();
  for (size_t i = 0; i < std::min<size_t>(produced, expected.size()); ++i) {
    if (base[out + i] != uint8_t(expected[i])) { first_bad = i; break; }
  }
  fprintf(stderr,
          "dai_host: inflate test: status %d after %d calls, %u of %zu bytes out, "
          "first difference at %zu%s\n",
          status, calls, produced, expected.size(), first_bad,
          (status == 1 && produced == expected.size() && first_bad == expected.size())
              ? " - MATCHES" : " - WRONG");
  fflush(stderr);
}

// The real XMA decoder needs FFmpeg's xmaframes codec, which the host build leaves out
// (warden_xma_real.cc): no decoder, so warden_xma.cc's silent pass runs instead.
namespace warden::xma {
class RealDecoder;
RealDecoder* CreateRealDecoder(uint8_t*) { return nullptr; }
void DestroyRealDecoder(RealDecoder*) {}
void RunRealPass(RealDecoder*, uint32_t, uint32_t, uint32_t, uint32_t) {}
void ResetRealDecoder(RealDecoder*) {}
}  // namespace warden::xma
