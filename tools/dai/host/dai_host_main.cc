// Phase 2 host program (docs/DAI-PLAN.md): Inquisition's translated code on a Linux
// x86-64 host, with the inherited runtime's console layer and no window, GPU or sound.
// It repeats the boot that warden_runtime.cc's Runtime does on the phone - guest memory,
// the executable's image, its TLS, the title's modules and their call tables - then runs
// default.xex's entry point on a thread and reports what it reached.
//
//   dai_host <game folder> [--seconds N] [--files DIR]
//
// <game folder> holds default.xex and the DLLs beside it (work/dai/xex, which git
// ignores). The log goes to stderr; the imports the title reaches that nobody has
// written yet log their first call (the weak stubs, tools/dai/host/build_host.py).

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include "warden_boot.h"
#include "warden_fs.h"
#include "warden_game_library.h"
#include "warden_guest.h"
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
  fprintf(stderr, "usage: dai_host <game folder> [--seconds N] [--files DIR]\n");
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  std::string game_dir;
  std::string files_dir = "/tmp/dai-host-files";
  int seconds = 20;
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--seconds") && i + 1 < argc) {
      seconds = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--files") && i + 1 < argc) {
      files_dir = argv[++i];
    } else if (argv[i][0] == '-') {
      return Usage();
    } else {
      game_dir = argv[i];
    }
  }
  if (game_dir.empty()) {
    return Usage();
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

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (!g_entry_returned && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  HOST_LOG("host: {} after the entry point started",
         g_entry_returned ? "the entry point returned" : "time is up");
  dai_host_dump();
  Finish(0);
  // The title's threads never return; leave without running destructors under them.
  _exit(g_entry_returned ? 0 : 3);
}
