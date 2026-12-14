// Phase 2 host build: a GPU that runs the title's command stream and draws nothing.
//
// The title waits on what its GPU writes back - the ring's read pointer, the fences its
// command buffers write with EVENT_WRITE and MEM_WRITE, the swap's completion - so with
// no GPU at all it stalls at its first wait. Xenia's command processor executes those
// packets itself; only drawing is the backend's. This is the runtime tree's graphics
// system with a backend that draws nothing (as Xenia's own gpu/null), standing in for
// warden_gpu.cc's Vulkan one until Phase 3 brings that to the host.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "warden_gpu.h"
#include "warden_guest.h"
#include "xenia/base/byte_order.h"
#include "xenia/base/cvar.h"
#include "xenia/gpu/d3d12/dao_frame_trace.h"
#include "xenia/base/logging.h"
#include "xenia/gpu/command_processor.h"
#include "xenia/gpu/graphics_system.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/xenos.h"
#include "xenia/gpu/vulkan/vulkan_graphics_system.h"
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
  bool IssueCopy() override {
    // A resolve: EDRAM to memory, which this backend does not perform. Logged with its
    // destination, to see what the title expects to find written there.
    const uint32_t dest = register_file_->values[xe::gpu::XE_GPU_REG_RB_COPY_DEST_BASE];
    const uint32_t n = copies_.fetch_add(1) + 1;
    if (n <= 16 || (n & (n - 1)) == 0 || (dest & ~0xFFFFu) == 0x0F960000u) {
      XELOGI("host GPU: resolve {} to {:08X} (not performed)", n, dest);
    }
    return true;
  }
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
      const uint8_t* guest = warden::GuestMemoryBase();
      XELOGI("host GPU: WAIT_REG_MEM waits: info {:08X} {} {:08X} ref {:08X} mask {:08X} "
             "interval {:X}; packet at guest {:08X}", w[0], (w[0] & 0x10) ? "memory" : "register",
             w[1], w[2], w[3], w[4], uint32_t((end - 24) - guest));
      if (w[2] == 0xFFFFFFFFu && end - reader_.buffer() >= 24 + 4 * 48) {
        std::string words;
        for (int i = 48; i > 0; --i) {
          char item[12];
          snprintf(item, sizeof item, " %08X", xe::load_and_swap<uint32_t>(end - 24 - 4 * i));
          words += item;
        }
        XELOGI("host GPU: the 48 words before it:{}", words);
      }
    }
    // This backend runs no shaders and performs no resolves, so a value the title
    // expects the GPU itself to write that way (a memexport or resolve marker) never
    // comes, and the wait would hold the stream forever. A memory wait for equality
    // that is still unmet after 50 ms is satisfied by writing its reference value
    // (in the packet's endian mode), and said so. Phase 3's real GPU writes it itself.
    if ((w[0] & 0x10) && (w[0] & 7) == 3) {
      const auto now = std::chrono::steady_clock::now();
      if (end != stall_packet_) {
        stall_packet_ = end;
        stall_since_ = now;
      } else if (now - stall_since_ > std::chrono::milliseconds(50)) {
        const uint32_t address = w[1] & ~uint32_t(3);
        auto* word = reinterpret_cast<uint32_t*>(memory_->TranslatePhysical(address));
        const uint32_t current = xe::gpu::xenos::GpuSwap(*word, xe::gpu::xenos::Endian(w[1] & 3));
        const uint32_t wanted = (current & ~w[3]) | (w[2] & w[3]);
        *word = xe::gpu::xenos::GpuSwap(wanted, xe::gpu::xenos::Endian(w[1] & 3));
        const uint32_t n = ++forced_waits_;
        if (n <= 8 || (n & (n - 1)) == 0) {
          XELOGW("host GPU: WAIT_REG_MEM on {:08X} for {:08X} unmet for 50 ms; written by the "
                 "null GPU ({} so far)", w[1], w[2], n);
        }
        stall_packet_ = nullptr;
      }
    }
  }

 private:
  std::atomic<uint32_t> swaps_{0};
  std::mutex wait_mutex_;
  uint64_t last_wait_ = 0;
  uint32_t waits_logged_ = 0;
  const uint8_t* stall_packet_ = nullptr;
  std::chrono::steady_clock::time_point stall_since_;
  uint32_t forced_waits_ = 0;
  std::atomic<uint32_t> draws_{0};
  std::atomic<uint32_t> copies_{0};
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
std::unique_ptr<xe::gpu::GraphicsSystem> g_graphics;
xe::Memory* g_memory = nullptr;

}  // namespace

namespace {

// DAI_HOST_CVARS="name=value,name=value": sets Xenia's GPU options (the ones a config
// file would) for experiments, e.g. readback_resolve=fast or
// gamma_render_target_as_unorm16=false. Values: true/false, integers, else strings.
void ApplyCvarList(const std::string& all) {
  if (!cvar::ConfigVars) return;
  size_t start = 0;
  while (start <= all.size()) {
    size_t end = all.find(',', start);
    if (end == std::string::npos) end = all.size();
    const std::string item = all.substr(start, end - start);
    start = end + 1;
    const size_t eq = item.find('=');
    if (eq == std::string::npos) continue;
    const std::string name = item.substr(0, eq), value = item.substr(eq + 1);
    auto it = cvar::ConfigVars->find(name);
    if (it == cvar::ConfigVars->end()) {
      XELOGE("DAI_HOST_CVARS: no option {}", name);
      continue;
    }
    char* number_end = nullptr;
    const long long number = strtoll(value.c_str(), &number_end, 0);
    if (value == "true" || value == "false") {
      toml::value<bool> node(value == "true");
      it->second->LoadConfigValue(&node);
    } else if (!value.empty() && number_end && *number_end == 0) {
      toml::value<int64_t> node(number);
      it->second->LoadConfigValue(&node);
    } else {
      toml::value<std::string> node(value);
      it->second->LoadConfigValue(&node);
    }
    XELOGI("DAI_HOST_CVARS: {} = {}", name, value);
    fprintf(stderr, "dai_host: option %s = %s\n", name.c_str(), value.c_str());
  }
}

// DAI_HOST_CVAR_SCHEDULE="seconds:name=value,...;seconds:..." changes options during a
// run ("seconds:trace" traces the next frame instead) (those Xenia reads each time, such as readback_resolve), so one run's
// screenshots can compare settings on the same scene.
void ApplyCvarsFromEnvironment() {
  if (const char* list = getenv("DAI_HOST_CVARS")) ApplyCvarList(list);
  const char* schedule = getenv("DAI_HOST_CVAR_SCHEDULE");
  if (!schedule || !*schedule) return;
  std::vector<std::pair<double, std::string>> steps;
  std::string all(schedule);
  size_t start = 0;
  while (start < all.size()) {
    size_t end = all.find(';', start);
    if (end == std::string::npos) end = all.size();
    const std::string item = all.substr(start, end - start);
    start = end + 1;
    const size_t colon = item.find(':');
    if (colon == std::string::npos) continue;
    steps.push_back({atof(item.substr(0, colon).c_str()), item.substr(colon + 1)});
  }
  std::thread([steps] {
    const auto t0 = std::chrono::steady_clock::now();
    for (const auto& [at, list] : steps) {
      std::this_thread::sleep_until(t0 + std::chrono::milliseconds(int64_t(at * 1000)));
      fprintf(stderr, "dai_host: at %.0f s:\n", at);
      // "trace": the next frame is traced (dao_frame_trace.h) - its draws logged, and
      // with DAO_HACK_RESOLVE_DUMP=<dir> its resolves (up to 48 in a run) written out.
      if (list == "trace") {
        xe::gpu::dao_trace::RequestTrace(1);
        fprintf(stderr, "dai_host: frame trace requested\n");
        continue;
      }
      ApplyCvarList(list);
    }
  }).detach();
}

}  // namespace

// Started by dai_host_main.cc before the title's entry point.
bool DaiHostGpuStart(xe::Memory& memory) {
  // The two lighting fixes (runs 39 and 40, 2026-12-14), on unless the environment sets
  // them: small resolves read back (the CPU sets the exposure from an 8x8 luminance
  // resolve, so without it 3D scenes are 20-50x too dark), and the colour-grading 3D
  // lookup's red and blue swapped back (without it skin comes out blue). Set either to 0
  // to turn it off.
  setenv("DAO_HACK_READBACK_SMALL", "8192", 0);
  setenv("DAO_HACK_3D_SWAP_RB", "1", 0);
  ApplyCvarsFromEnvironment();
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_graphics) {
    return true;
  }
  // DAI_HOST_GPU=vulkan: Xenia's Vulkan backend (warden_gpu.cc's), headless - it runs
  // the title's shaders, resolves and memexports on whatever Vulkan device the host has
  // (lavapipe in the cloud, the GPU's driver under WSL) and presents nothing.
  const char* mode = getenv("DAI_HOST_GPU");
  if (mode && strcmp(mode, "vulkan") == 0) {
    // DA3.Main starts some jobs from the GPU: a draw memexports into the job's start
    // word, which the CPU's job system polls (e.g. lightTileSetup, whose command buffer
    // the GPU then waits for). So memexported data must reach guest memory.
    xe::gpu::SaveGPUSetting(xe::gpu::GPUSetting::ReadbackMemexport, 1);
    auto graphics = std::make_unique<xe::gpu::vulkan::VulkanGraphicsSystem>();
    const xe::X_STATUS status = graphics->Setup(&memory, nullptr, false);
    if (status != 0) {
      XELOGE("host GPU: the Vulkan graphics system did not set up ({:08X})", uint32_t(status));
      return false;
    }
    g_memory = &memory;
    g_graphics = std::move(graphics);
    XELOGI("host GPU: Xenia's Vulkan backend runs the title's command stream (headless)");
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
