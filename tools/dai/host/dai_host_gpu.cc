// Phase 2 host build: a GPU that runs the title's command stream and draws nothing.
//
// The title waits on what its GPU writes back - the ring's read pointer, the fences its
// command buffers write with EVENT_WRITE and MEM_WRITE, the swap's completion - so with
// no GPU at all it stalls at its first wait. Xenia's command processor executes those
// packets itself; only drawing is the backend's. This is the runtime tree's graphics
// system with a backend that draws nothing (as Xenia's own gpu/null), standing in for
// warden_gpu.cc's Vulkan one until Phase 3 brings that to the host.

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>

#include "warden_gpu.h"
#include "warden_guest.h"
#include "xenia/base/byte_order.h"
#include "xenia/base/logging.h"
#include "xenia/gpu/command_processor.h"
#include "xenia/gpu/graphics_system.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/xenos.h"
#include "xenia/memory.h"

namespace {

class NullCommandProcessor : public xe::gpu::CommandProcessor {
 public:
  explicit NullCommandProcessor(xe::gpu::GraphicsSystem* graphics)
      : CommandProcessor(graphics) {}
  void TracePlaybackWroteMemory(uint32_t, uint32_t) override {}
  void RestoreEdramSnapshot(const void*) override {}

 protected:
  bool SetupContext() override { return CommandProcessor::SetupContext(); }
  void ShutdownContext() override { CommandProcessor::ShutdownContext(); }
  void IssueSwap(uint32_t, uint32_t, uint32_t) override {
    const uint32_t swaps = swaps_.fetch_add(1) + 1;
    if (swaps <= 3 || (swaps & (swaps - 1)) == 0) {
      XELOGI("host GPU: swap {} executed (nothing drawn)", swaps);
    }
  }
  bool IssueDraw(xe::gpu::xenos::PrimitiveType, uint32_t, IndexBufferInfo*, bool) override {
    draws_.fetch_add(1);
    return true;
  }
  bool IssueCopy() override { return true; }
  // A WAIT_REG_MEM that does not match at once sleeps here; its five words were just
  // read, so they sit before the reader. Each new wait (info, address, reference) is
  // logged once, to say what the stream waits on.
  void PrepareForWait() override {
    CommandProcessor::PrepareForWait();
    const uint8_t* end = reinterpret_cast<const uint8_t*>(reader_.read_ptr());
    if (end - reader_.buffer() < 20) {
      return;
    }
    uint32_t w[5];
    for (int i = 0; i < 5; ++i) {
      w[i] = xe::load_and_swap<uint32_t>(end - 20 + 4 * i);
    }
    const uint64_t key = (uint64_t(w[1]) << 32) ^ w[2] ^ (uint64_t(w[0]) << 56);
    std::lock_guard<std::mutex> lock(wait_mutex_);
    if (waits_logged_ < 32 && key != last_wait_) {
      last_wait_ = key;
      ++waits_logged_;
      XELOGI("host GPU: WAIT_REG_MEM waits: info {:08X} {} {:08X} ref {:08X} mask {:08X} "
             "interval {:X}", w[0], (w[0] & 0x10) ? "memory" : "register", w[1], w[2], w[3],
             w[4]);
    }
  }

 private:
  std::atomic<uint32_t> swaps_{0};
  std::mutex wait_mutex_;
  uint64_t last_wait_ = 0;
  uint32_t waits_logged_ = 0;
  std::atomic<uint32_t> draws_{0};
};

class NullGraphicsSystem : public xe::gpu::GraphicsSystem {
 public:
  std::string name() const override { return "host null"; }

 protected:
  std::unique_ptr<xe::gpu::CommandProcessor> CreateCommandProcessor() override {
    return std::make_unique<NullCommandProcessor>(this);
  }
};

std::mutex g_mutex;
std::unique_ptr<NullGraphicsSystem> g_graphics;
xe::Memory* g_memory = nullptr;

}  // namespace

// Started by dai_host_main.cc before the title's entry point.
bool DaiHostGpuStart(xe::Memory& memory) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_graphics) {
    return true;
  }
  auto graphics = std::make_unique<NullGraphicsSystem>();
  const xe::X_STATUS status = graphics->Setup(&memory, nullptr, false);
  if (status != 0) {
    XELOGE("host GPU: the null graphics system did not set up ({:08X})", uint32_t(status));
    return false;
  }
  g_memory = &memory;
  g_graphics = std::move(graphics);
  XELOGI("host GPU: Xenia's command processor runs the title's command stream; nothing is drawn");
  return true;
}

namespace warden::gpu {

bool Active() { return g_graphics != nullptr; }

void InitializeRingBuffer(uint32_t physical_address, uint32_t size_log2) {
  if (g_graphics) {
    g_graphics->InitializeRingBuffer(physical_address, size_log2);
  }
}

void EnableReadPointerWriteBack(uint32_t address, uint32_t block_size_log2) {
  if (g_graphics) {
    g_graphics->EnableReadPointerWriteBack(address, block_size_log2);
  }
}

void SetInterruptCallback(uint32_t callback, uint32_t user_data) {
  if (g_graphics) {
    g_graphics->SetInterruptCallback(callback, user_data);
  }
}

// As warden_gpu.cc: VdSwap's packet - the front buffer's fetch constant, then
// PM4_XE_SWAP - written into the title's command buffer.
void WriteSwapPacket(uint32_t buffer, uint32_t fetch_constant, uint32_t front_buffer_virtual,
                     uint32_t width, uint32_t height) {
  namespace xenos = xe::gpu::xenos;
  uint8_t* base = GuestMemoryBase();
  if (!base || !buffer || !fetch_constant) {
    return;
  }
  xenos::xe_gpu_texture_fetch_t fetch;
  xe::copy_and_swap_32_unaligned(&fetch, base + fetch_constant, 6);
  uint32_t front_buffer_physical =
      g_memory ? g_memory->GetPhysicalAddress(front_buffer_virtual) : UINT32_MAX;
  if (front_buffer_physical == UINT32_MAX) {
    front_buffer_physical = front_buffer_virtual & 0x1FFFFFFF;
  }
  fetch.base_address = front_buffer_physical >> 12;
  auto* dwords = reinterpret_cast<xe::be<uint32_t>*>(base + buffer);
  uint32_t offset = 0;
  dwords[offset++] = xenos::MakePacketType0(xe::gpu::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0, 6);
  dwords[offset++] = fetch.dword_0;
  dwords[offset++] = fetch.dword_1;
  dwords[offset++] = fetch.dword_2;
  dwords[offset++] = fetch.dword_3;
  dwords[offset++] = fetch.dword_4;
  dwords[offset++] = fetch.dword_5;
  dwords[offset++] = xenos::MakePacketType3(xenos::PM4_XE_SWAP, 4);
  dwords[offset++] = xenos::kSwapSignature;
  dwords[offset++] = front_buffer_physical;
  dwords[offset++] = width;
  dwords[offset++] = height;
  while (offset < 64) {
    dwords[offset++] = xenos::MakePacketType2();
  }
}

}  // namespace warden::gpu

// The game's code reports memory-mapped stores into the GPU's register window here
// (hooks.h): the ring's write pointer above all, which wakes the command processor.
extern "C" void warden_gpu_register_write(uint32_t address, uint32_t value) {
  if (g_graphics) {
    g_graphics->WriteRegister(address, value);
  }
}

// The command processor's notes to warden_gpu.cc (its pacing and its reports): the
// host keeps only a failed packet, which it logs.
extern "C" void warden_gpu_barrier_note(uint32_t, uint32_t) {}
extern "C" void warden_gpu_pass_note() {}
extern "C" void warden_gpu_present_note(double) {}
extern "C" void warden_gpu_progress_note() {}
extern "C" void warden_gpu_submit_note(double) {}
extern "C" void warden_gpu_wait_note(double) {}
extern "C" void warden_gpu_packet_failed(bool primary, uint32_t buffer, uint32_t buffer_dwords,
                                         uint32_t read_index, uint32_t write_index,
                                         uint32_t position) {
  XELOGE("host GPU: a {} packet failed: buffer {:08X} ({} dwords), read {} write {} at {}",
         primary ? "ring" : "indirect", buffer, buffer_dwords, read_index, write_index,
         position);
}
