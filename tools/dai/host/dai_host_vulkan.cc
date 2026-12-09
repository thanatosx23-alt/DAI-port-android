// Phase 2 host build: what Xenia's Vulkan backend (DAI_HOST_GPU=vulkan, dai_host_gpu.cc)
// asks of the phone's app, answered for a headless host. The phone's versions are in
// warden_gpu.cc, warden_upscale.cc, warden_fsr3.cc and warden_vulkan_loader.cc, which
// need Android or a window and are not built here: no upscaling, no frame generation,
// no presenter (nothing is shown), and the system's Vulkan loader.

#include <dlfcn.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

#include "xenia/gpu/vulkan/vulkan_command_processor.h"

namespace {

void* Loader() {
  static void* loader = [] {
    void* handle = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
      fprintf(stderr, "host GPU: libvulkan.so.1 did not load: %s\n", dlerror());
    }
    return handle;
  }();
  return loader;
}

}  // namespace

extern "C" void* warden_vulkan_loader() { return Loader(); }
extern "C" const char* warden_vulkan_cache_suffix() { return ""; }

extern "C" PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance, const char* name) {
  static auto get = PFN_vkGetInstanceProcAddr(Loader() ? dlsym(Loader(), "vkGetInstanceProcAddr")
                                                       : nullptr);
  return get ? get(instance, name) : nullptr;
}

extern "C" PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice device, const char* name) {
  static auto get = PFN_vkGetDeviceProcAddr(Loader() ? dlsym(Loader(), "vkGetDeviceProcAddr")
                                                     : nullptr);
  return get ? get(device, name) : nullptr;
}

// The presenter's settings hooks: never reached without a window, answered as "the
// presenter's own choice" in case they are.
extern "C" bool warden_surface_format(const VkSurfaceFormatKHR*, uint32_t, VkSurfaceFormatKHR*) {
  return false;
}
extern "C" void warden_paint_shader(size_t* code_size, const uint32_t** code) {
  *code_size = 0;
  *code = nullptr;
}
extern "C" bool warden_hdr_paint_shader(int, size_t*, const uint32_t**) { return false; }
extern "C" uint32_t warden_hdr_key(const VkSpecializationInfo** specialization) {
  if (specialization) {
    *specialization = nullptr;
  }
  return 0;
}
extern "C" void warden_swapchain_created(VkFormat, VkColorSpaceKHR) {}

// The GPU's progress counter (warden_gpu_progress_note is dai_host_gpu.cc's no-op).
extern "C" uint32_t warden_gpu_progress() { return 0; }
extern "C" void warden_gpu_progress_wait(uint32_t, uint32_t timeout_us) {
  std::this_thread::sleep_for(std::chrono::microseconds(timeout_us < 1000 ? timeout_us : 1000));
}

namespace warden::fsr3 {
void RenderSize(uint32_t& width, uint32_t& height) {
  width = 1280;
  height = 720;
}
uint32_t RenderScale() { return 1; }
}  // namespace warden::fsr3

namespace xe::gpu {

void WardenUpscaler::Initialize(vulkan::VulkanCommandProcessor&, vulkan::VulkanRenderTargetCache&) {}
void WardenUpscaler::Shutdown() {}
void WardenUpscaler::OnDraw(const RegisterFile&, draw_util::ViewportInfo&, reg::RB_DEPTHCONTROL,
                            uint32_t, uint32_t, uint64_t, uint64_t, bool) {}
void WardenUpscaler::AfterDraw() {}
bool WardenUpscaler::SkipDraw(const RegisterFile&, uint64_t, uint32_t) { return false; }
void WardenUpscaler::OnResolve(const draw_util::ResolveInfo&) {}
void WardenUpscaler::OnSwap(VkImageView&, uint32_t&, uint32_t&, xenos::TextureFormat&) {}
bool WardenUpscaler::FrameUpscaled() { return false; }
bool WardenUpscaler::FrameGenerationReady(uint32_t, uint32_t, bool) { return false; }
void WardenUpscaler::OnGuestOutput(VkImage, VkImageView, const VkImage*, uint32_t, uint32_t) {}

}  // namespace xe::gpu
