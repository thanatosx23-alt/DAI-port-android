// Phase 2 host build: what the phone gets from files the host leaves out.
#include <atomic>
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

// No GPU on the host yet (Phase 3 brings Xenia's Vulkan backend): warden_gpu.cc is left
// out, and the video imports (warden_video.cc) see none and take their no-GPU paths.
// One thing of the GPU's is kept: its read pointer. The title waits for it to catch up
// with what it wrote to the ring, so each write of the ring's write pointer is copied
// to the read pointer's write-back address, as if the GPU had consumed it at once.
namespace {
std::atomic<uint32_t> g_writeback_physical{0};
std::atomic<uint32_t> g_kicks{0};
constexpr uint32_t kRegWritePointer = 0x01C5;  // CP_RB_WPTR
}  // namespace

namespace warden::gpu {

bool Active() { return false; }
void InitializeRingBuffer(uint32_t, uint32_t) {}
void EnableReadPointerWriteBack(uint32_t address, uint32_t) {
  g_writeback_physical.store(address & 0x1FFFFFFF);
}
void SetInterruptCallback(uint32_t, uint32_t) {}
void WriteSwapPacket(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}

}  // namespace warden::gpu

// The game's code reports memory-mapped GPU register stores here (hooks.h).
extern "C" void warden_gpu_register_write(uint32_t address, uint32_t value) {
  if (((address & 0xFFFF) >> 2) != kRegWritePointer) {
    return;
  }
  const uint32_t kicks = g_kicks.fetch_add(1) + 1;
  if (kicks <= 4 || (kicks & (kicks - 1)) == 0) {
    XELOGI("host GPU: ring write pointer <- {:08X} (kick {}), read pointer follows", value, kicks);
  }
  const uint32_t writeback = g_writeback_physical.load();
  uint8_t* base = warden::GuestMemoryBase();
  if (!writeback || !base) {
    return;
  }
  uint8_t* p = base + 0xA0000000u + writeback;
  p[0] = uint8_t(value >> 24);
  p[1] = uint8_t(value >> 16);
  p[2] = uint8_t(value >> 8);
  p[3] = uint8_t(value);
}

// Where a symbol the host build left out lands if it is called (build_host.py's traps).
extern "C" [[noreturn]] void dai_host_unresolved(const char* name) {
  fprintf(stderr, "dai_host: called %s, which the host build leaves out\n", name);
  fflush(stderr);
  abort();
}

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
  dai_host_dump();
  warden::LogGuestTraceNow("bad indirect call");
  xe::FlushLog();
  fflush(stderr);
  abort();
}
