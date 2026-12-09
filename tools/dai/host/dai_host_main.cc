// Phase 2 host program (docs/DAI-PLAN.md): Inquisition's translated code on a Linux
// x86-64 host, with the inherited runtime's console layer and no window, GPU or sound.
// It repeats the boot that warden_runtime.cc's Runtime does on the phone - guest memory,
// the executable's image, its TLS, the title's modules and their call tables - then runs
// default.xex's entry point on a thread and reports what it reached.
//
//   dai_host <game folder> [--seconds N] [--files DIR] [--press BUTTON@SECONDS ...]
//
// --press attaches a virtual controller in slot 0 and holds BUTTON (a, b, x, y, start,
// back, up, down, left, right) for a quarter of a second, SECONDS after the entry point
// starts: the splash's "press start" screen waits for one.
//
// <game folder> holds default.xex and the DLLs beside it (work/dai/xex, which git
// ignores). The log goes to stderr; the imports the title reaches that nobody has
// written yet log their first call (the weak stubs, tools/dai/host/build_host.py).

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <android/keycodes.h>

#include "warden_boot.h"
#include "warden_fs.h"
#include "warden_game_library.h"
#include "warden_guest.h"
#include "warden_input.h"
#include "warden_suspend.h"
#include "warden_title_modules.h"
#include "xenia/base/logging.h"
#include "xenia/memory.h"
#include "third_party/fmt/include/fmt/format.h"

// Each DLL's translated functions, built with its module's prefix. Weak, so the host
// links with any subset of the modules built.
extern PPCFuncMapping PPCFuncMappings_DA3_Main[] __attribute__((weak));
extern PPCFuncMapping PPCFuncMappings_DA3_Splash[] __attribute__((weak));
extern PPCFuncMapping PPCFuncMappings_Engine_BuildInfo[] __attribute__((weak));

// The host's own lines go to stderr at once as well as to the log, which a thread
// writes: a failure before that thread catches up still says what it was.
#define HOST_LOG(...)                                                   \
  do {                                                                  \
    const std::string host_line_ = fmt::format(__VA_ARGS__);            \
    fprintf(stderr, "%s\n", host_line_.c_str());                        \
    XELOGI("{}", host_line_);                                           \
  } while (0)

extern "C" void dai_host_dump();
extern "C" void dai_host_snapshot();
bool DaiHostGpuStart(xe::Memory& memory);  // dai_host_gpu.cc

namespace {

std::atomic<bool> g_entry_returned{false};

size_t CountOf(const PPCFuncMapping* mappings) {
  size_t count = 0;
  while (mappings[count].host) {
    ++count;
  }
  return count;
}

void FillDll(const char* file, const PPCFuncMapping* mappings) {
  if (!mappings) {
    HOST_LOG("host: {} - its code is not linked into this build; calls into it fail", file);
    return;
  }
  size_t written = 0;
  const size_t count = CountOf(mappings);
  if (!warden::title_modules::FillTable(file, mappings, count, &written)) {
    HOST_LOG("host: {} - not among the registered modules", file);
    return;
  }
  HOST_LOG("host: {} - {} of {} translated functions in its call table", file, written, count);
}

// The log is written by a thread of its own: flushed before the program leaves.
int Finish(int code) {
  xe::FlushLog();
  fflush(stdout);
  return code;
}

int Usage() {
  fprintf(stderr,
          "usage: dai_host <game folder> [--seconds N] [--files DIR] [--press BUTTON@SECONDS]\n");
  return 2;
}

// BUTTON@SECONDS -> (Android key code, milliseconds), or key code 0 if not understood.
std::pair<int32_t, int> ParsePress(const std::string& text) {
  static const std::pair<const char*, int32_t> kNames[] = {
      {"a", AKEYCODE_BUTTON_A},         {"b", AKEYCODE_BUTTON_B},
      {"x", AKEYCODE_BUTTON_X},         {"y", AKEYCODE_BUTTON_Y},
      {"start", AKEYCODE_BUTTON_START}, {"back", AKEYCODE_BUTTON_SELECT},
      {"up", AKEYCODE_DPAD_UP},         {"down", AKEYCODE_DPAD_DOWN},
      {"left", AKEYCODE_DPAD_LEFT},     {"right", AKEYCODE_DPAD_RIGHT},
  };
  const size_t at = text.find('@');
  if (at == std::string::npos) {
    return {0, 0};
  }
  const std::string name = text.substr(0, at);
  for (const auto& entry : kNames) {
    if (name == entry.first) {
      return {entry.second, int(atof(text.c_str() + at + 1) * 1000.0)};
    }
  }
  return {0, 0};
}

}  // namespace

int main(int argc, char** argv) {
  std::string game_dir;
  std::string files_dir = "/tmp/dai-host-files";
  int seconds = 20;
  std::vector<std::pair<int32_t, int>> presses;
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--seconds") && i + 1 < argc) {
      seconds = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--files") && i + 1 < argc) {
      files_dir = argv[++i];
    } else if (!strcmp(argv[i], "--press") && i + 1 < argc) {
      const auto press = ParsePress(argv[++i]);
      if (!press.first) {
        return Usage();
      }
      presses.push_back(press);
    } else if (argv[i][0] == '-') {
      return Usage();
    } else {
      game_dir = argv[i];
    }
  }
  if (game_dir.empty()) {
    return Usage();
  }
  // The GPU's write watch protects guest pages one at a time in three views, and each
  // splits the kernel's mappings; Vulkan mode reached the default vm.max_map_count
  // (65530) within minutes. Raised when the host runs as root (the cloud, WSL); the
  // runtime also copes when it is not (warden_memory.cc).
  // DAI_HOST_KEEP_MAP_COUNT=1 leaves it, to exercise the runtime's own handling.
  FILE* limit = getenv("DAI_HOST_KEEP_MAP_COUNT") ? nullptr
                                                  : fopen("/proc/sys/vm/max_map_count", "r+");
  if (limit) {
    long current = 0;
    if (fscanf(limit, "%ld", &current) == 1 && current < 1048576) {
      rewind(limit);
      const bool raised = fprintf(limit, "1048576\n") > 0 && fflush(limit) == 0;
      fprintf(stderr, "dai_host: vm.max_map_count %ld%s\n", current,
              raised ? ", raised to 1048576" : " (could not raise it)");
    }
    fclose(limit);
  }
  std::string mkdir = "mkdir -p '" + files_dir + "/override'";
  if (system(mkdir.c_str()) != 0) {
    fprintf(stderr, "dai_host: cannot make %s\n", files_dir.c_str());
    return 1;
  }
  setenv("WARDEN_FILES_DIR", files_dir.c_str(), 1);

  xe::InitializeLogging("dai_host");
  HOST_LOG("host: Inquisition on a Linux host, game folder {}", game_dir);

  auto memory = std::make_unique<xe::Memory>();
  if (!memory->virtual_membase()) {
    HOST_LOG("host: guest memory could not be reserved");
    return Finish(1);
  }
  warden::SetGuestFileRoot(game_dir);
  warden::SetGuestOverrideRoot(files_dir + "/override");

  std::string error;
  if (!warden::game::Load(warden::game::LibraryPath(files_dir), &error)) {
    HOST_LOG("host: {}", error);
    return Finish(1);
  }
  const std::vector<std::string> search_dirs = {game_dir};
  warden::BootImage image = warden::LoadTitleImage(game_dir, search_dirs, *memory);
  HOST_LOG("host: image: {}", image.Describe());
  if (!image.loaded) {
    return Finish(1);
  }
  warden::SetGuestTlsInfo(image.tls_slot_count, image.tls_raw_data_address,
                          image.tls_data_size, image.tls_raw_data_size);

  std::string detail;
  if (!warden::title_modules::Register(game_dir, *memory, &detail)) {
    HOST_LOG("host: modules: {}", detail);
    return Finish(1);
  }
  FillDll("DA3.Main.xex", PPCFuncMappings_DA3_Main);
  FillDll("DA3.Splash.xex", PPCFuncMappings_DA3_Splash);
  FillDll("Engine.BuildInfo.xex", PPCFuncMappings_Engine_BuildInfo);

  if (!image.matches_build) {
    HOST_LOG("host: the image does not match the linked code");
    return Finish(1);
  }
  warden::GuestBoot boot = warden::StartGuest(image.entry_point, *memory);
  HOST_LOG("host: guest: {}", boot.Describe());
  if (!boot.entry_found) {
    return Finish(1);
  }
  warden::GuestStarting();
  // As Runtime::BootGuest: the GPU before the title (here one that draws nothing).
  if (!DaiHostGpuStart(*memory)) {
    return Finish(1);
  }
  const uint32_t entry = boot.entry_point;
  xe::Memory* guest = memory.get();
  std::thread([entry, guest]() {
    warden::CallEntryPoint(entry, *guest);
    g_entry_returned = true;
  }).detach();

  if (!presses.empty()) {
    warden::Input::Get().PadAttached(0, 1, 0x045E, 0x028E, "dai_host virtual pad", "virtual",
                                     true, true);
    const auto start = std::chrono::steady_clock::now();
    std::thread([presses, start]() {
      for (const auto& press : presses) {
        std::this_thread::sleep_until(start + std::chrono::milliseconds(press.second));
        HOST_LOG("host: pad 0 presses key {} at {:.2f} s", press.first, press.second / 1000.0);
        warden::Input::Get().PadKey(0, press.first, true);
        // DAI_HOST_PRESS_MS: how long each press is held (default 250 ms; slow runs
        // need longer, or a screen that polls once a frame misses it).
        static const int hold_ms = [] {
          const char* value = getenv("DAI_HOST_PRESS_MS");
          return value ? std::max(1, atoi(value)) : 250;
        }();
        std::this_thread::sleep_for(std::chrono::milliseconds(hold_ms));
        warden::Input::Get().PadKey(0, press.first, false);
      }
    }).detach();
  }

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (!g_entry_returned && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  HOST_LOG("host: {} after the entry point started",
         g_entry_returned ? "the entry point returned" : "time is up");
  dai_host_snapshot();
  dai_host_dump();
  Finish(0);
  // The title's threads never return; leave without running destructors under them.
  _exit(g_entry_returned ? 0 : 3);
}
