// The kernel's module imports, over the title's module registry (warden_modules.h):
// XexLoadImage, XexUnloadImage, XexGetModuleHandle, XexGetProcedureAddress. Their
// arguments and results are Xenia's (xboxkrnl_modules.cc); what they do is
// warden_modules.cc's, tested on the host (tools/modules_host.cc).
//
// Not compiled where it was written: the runtime builds only with the Origins disc's
// bootstrap and the patched Xenia tree. The registry it binds is pure and tested; this
// file is the binding, kept thin so what is untested here is little.

#include "warden_title_modules.h"

#include <dirent.h>
#include <strings.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "ppc_recomp_shared.h"
#include "warden_game_library.h"
#include "warden_guest.h"
#include "warden_guest_heap.h"
#include "warden_kernel_variables.h"
#include "warden_seh.h"
#include "warden_threads.h"
#include "xenia/base/logging.h"
#include "xenia/memory.h"

namespace warden::title_modules {

namespace {

std::unique_ptr<modules::Registry> g_registry;
xe::Memory* g_memory = nullptr;
std::string g_game_dir;

bool ReadWhole(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  out.assign(std::istreambuf_iterator<char>(in), {});
  return true;
}

// The .xex files at the top of the game's folder, as named there.
std::vector<std::string> TopLevelXex(const std::string& dir) {
  std::vector<std::string> names;
  if (DIR* d = opendir(dir.c_str())) {
    while (const dirent* e = readdir(d)) {
      const std::string name = e->d_name;
      if (name.size() > 4 && !strcasecmp(name.c_str() + name.size() - 4, ".xex")) {
        names.push_back(name);
      }
    }
    closedir(d);
  }
  return names;
}

// A module's file by the registry's lower-case name: the disc's names are mixed case.
bool ReadModule(const std::string& file, std::vector<uint8_t>& out) {
  for (const std::string& name : TopLevelXex(g_game_dir)) {
    if (modules::FileNameOf(name) == file) {
      return ReadWhole(g_game_dir + "/" + name, out);
    }
  }
  return false;
}

// Calls guest code (a DLL's entry point) on the calling guest thread, from inside one of
// these imports: a copy of the thread's registers with r3..r5 set, so the import's own
// caller finds its registers as it left them, on the same stack.
void CallGuest(uint32_t address, uint32_t r3, uint32_t r4, uint32_t r5) {
  PPCContext* current = CurrentGuestContext();
  uint8_t* base = g_memory ? g_memory->virtual_membase() : nullptr;
  if (!current || !base) {
    XELOGE("modules: no guest thread to call {:08X} on", address);
    return;
  }
  PPCFunc* function = WARDEN_LOOKUP_FUNC(base, address);
  if (!function) {
    // A DLL whose code is not translated yet (Phase 1 makes it): its DllMain cannot run.
    XELOGE("modules: {:08X} (a DllMain) is not a translated function; not called", address);
    return;
  }
  PPCContext call = *current;
  call.r3.u64 = r3;
  call.r4.u64 = r4;
  call.r5.u64 = r5;
  function(call, base);
  XELOGI("modules: DllMain {:08X}({:08X}, {}) returned {}", address, r3, r4, call.r3.u32);
}

uint32_t AllocateZeroed(uint32_t size) {
  uint32_t at = 0, got = 0;
  if (AllocateGuestMemory(0, size, 0x1000, at, got) != 0) {
    return 0;
  }
  std::memset(g_memory->TranslateVirtual(at), 0, got);
  return at;
}

// A NUL-terminated guest string, at most `limit` bytes.
std::string GuestText(uint8_t* base, uint32_t address, size_t limit = 260) {
  if (!address) {
    return {};
  }
  const char* p = reinterpret_cast<const char*>(base + address);
  return std::string(p, strnlen(p, limit));
}

}  // namespace

modules::Registry* Get() { return g_registry.get(); }

std::string DescribeRaise(uint32_t pc, uint32_t sp) {
  if (!g_registry || !g_memory) {
    return "no modules registered";
  }
  // Read from the images as loaded, once each: their .pdata and scope tables do not change.
  static std::mutex mutex;
  static std::map<std::string, std::unique_ptr<seh::Table>> tables;
  std::lock_guard<std::mutex> lock(mutex);
  uint8_t* base = g_memory->virtual_membase();
  std::vector<const seh::Table*> loaded;
  for (const modules::Layout& l : g_registry->layouts()) {
    uint32_t handle = 0;
    if (g_registry->GetHandle(l.file, &handle) != modules::kStatusSuccess) {
      continue;
    }
    std::unique_ptr<seh::Table>& table = tables[l.file];
    if (!table) {
      table = std::make_unique<seh::Table>();
      std::string error;
      if (!table->Read(base + l.base, l.size, l.base, l.c_specific_thunks, &error)) {
        XELOGW("exceptions: {}: {}", l.file, error);
      }
    }
    loaded.push_back(table.get());
  }
  const seh::Search search = seh::Find(
      loaded,
      [base](uint32_t address, uint32_t* value) {
        const uint8_t* p = base + address;
        *value = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
        return true;
      },
      pc, sp);
  return seh::Describe(search);
}

namespace {
TitleInfo g_executable;
std::vector<uint8_t> g_patched_executable;
}  // namespace

void SetPatchedExecutable(std::vector<uint8_t> bytes) { g_patched_executable = std::move(bytes); }

bool Register(const std::string& game_data_dir, xe::Memory& memory, std::string* detail) {
  g_memory = &memory;
  g_game_dir = game_data_dir;
  modules::Registry::Host host;
  host.read_file = ReadModule;
  host.memory = []() { return g_memory->virtual_membase(); };
  host.allocate = AllocateZeroed;
  host.bind_variables = [](const std::vector<XexImport>& imports) {
    PatchImportVariables(*g_memory, imports);
  };
  host.call = CallGuest;
  g_registry = std::make_unique<modules::Registry>(std::move(host));

  // The executable first: the registry's first is the one the others are placed against.
  std::vector<std::string> names = TopLevelXex(game_data_dir);
  std::stable_partition(names.begin(), names.end(), [](const std::string& n) {
    return modules::FileNameOf(n) == "default.xex";
  });
  for (const std::string& name : names) {
    std::vector<uint8_t> xex;
    modules::Layout layout;
    std::string error;
    const bool patched_executable =
        modules::FileNameOf(name) == "default.xex" && !g_patched_executable.empty();
    if (patched_executable) {
      xex.swap(g_patched_executable);
      XELOGI("modules: default.xex as the title update patched it ({} bytes)", xex.size());
    }
    if ((!patched_executable && !ReadWhole(game_data_dir + "/" + name, xex)) ||
        !modules::ReadLayout(name, xex.data(), xex.size(), layout, &error)) {
      // Not a module of this title (a stray file); the title cannot load it either.
      XELOGW("modules: {} skipped: {}", name, error.empty() ? "unreadable" : error);
      continue;
    }
    XELOGI("modules: {} at {:08X}, {:X} bytes, code {:08X}+{:X}, {} exports by ordinal, {} by name{}",
           layout.file, layout.base, layout.size, layout.code_base, layout.code_size,
           layout.exports.by_ordinal.size(), layout.exports.by_name.size(),
           layout.dll ? ", a DLL" : "");
    if (layout.executable) {
      g_executable = ParseXex(xex.data(), xex.size());
      // The game's code reads the executable's table where XenonRecomp put it.
      const uint64_t expected = warden::game::ImageBase() + warden::game::ImageSize();
      const uint64_t aligned = (uint64_t(layout.base) + layout.size + 0xFFFF) & ~uint64_t(0xFFFF);
      if (aligned != expected) {
        *detail = "default.xex's call table would be at " + std::to_string(aligned) +
                  ", the game's code reads it at " + std::to_string(expected);
        return false;
      }
    }
    if (!g_registry->Add(std::move(layout), &error)) {
      *detail = error;
      return false;
    }
  }
  g_registry->PublishWindows();
  const uint32_t executable = g_registry->AttachExecutable();
  if (!executable) {
    *detail = "no default.xex among the game's modules";
    return false;
  }
  // XexExecutableModuleHandle: a cell holding the executable's handle, its loader entry,
  // as Xenia sets it (kernel_state.cc, SetExecutableModule). Allocated when the title
  // imports it (PatchImportVariables, at the image's load).
  constexpr uint32_t kXexExecutableModuleHandle = 0x0193;
  if (const uint32_t cell = KernelVariableAddress(kXexExecutableModuleHandle)) {
    uint8_t* p = memory.TranslateVirtual(cell);
    p[0] = uint8_t(executable >> 24);
    p[1] = uint8_t(executable >> 16);
    p[2] = uint8_t(executable >> 8);
    p[3] = uint8_t(executable);
  }
  return true;
}

const TitleInfo& Executable() { return g_executable; }

bool FillTable(const std::string& file, const PPCFuncMapping* mappings, size_t count,
               size_t* written) {
  *written = 0;
  if (!g_registry) {
    return false;
  }
  for (const modules::Layout& l : g_registry->layouts()) {
    if (l.file != modules::FileNameOf(file)) {
      continue;
    }
    uint8_t* table = g_memory->virtual_membase() + l.table;
    std::memset(table, 0, size_t(l.code_size) * 2);
    for (size_t i = 0; i < count; ++i) {
      const uint32_t address = uint32_t(mappings[i].guest);
      if (address < l.code_base || address - l.code_base + sizeof(PPCFunc*) > uint64_t(l.code_size) * 2) {
        continue;
      }
      *reinterpret_cast<PPCFunc**>(table + uint64_t(address - l.code_base) * 2) = mappings[i].host;
      ++*written;
    }
    return true;
  }
  return false;
}

}  // namespace warden::title_modules

using warden::title_modules::Get;

// NTSTATUS XexLoadImage(const char* name, DWORD flags, DWORD min_version, HANDLE* handle)
//
// The launcher loads DA3.Main and the rest by path ("game:\DA3.Main.xex"). The version
// is not checked: the modules come from the same disc as the executable.
PPC_FUNC(__imp__XexLoadImage) {
  const std::string name = warden::title_modules::GuestText(base, ctx.r3.u32);
  const uint32_t out = ctx.r6.u32;
  uint32_t handle = 0;
  const uint32_t status = Get() ? Get()->Load(name, &handle) : 0xC000000F;
  if (out) {
    PPC_STORE_U32(out, handle);
  }
  XELOGI("[{}] XexLoadImage(\"{}\", flags {:X}) -> {:08X}, handle {:08X}, count {}",
         warden::CurrentGuestThreadName(), name, ctx.r4.u32, status, handle,
         Get() ? Get()->LoadCount(handle) : 0);
  ctx.r3.u64 = status;
}

// NTSTATUS XexUnloadImage(HANDLE handle)
PPC_FUNC(__imp__XexUnloadImage) {
  (void)base;
  const uint32_t handle = ctx.r3.u32;
  const uint32_t status = Get() ? Get()->Unload(handle) : 0xC0000008;
  XELOGI("[{}] XexUnloadImage({:08X}) -> {:08X}", warden::CurrentGuestThreadName(), handle,
         status);
  ctx.r3.u64 = status;
}

// NTSTATUS XexGetModuleHandle(const char* name, HANDLE* handle)
//
// A loaded module by name, no name being the executable. The handle is its loader
// entry, as the console's and Xenia's: the title may read the entry's fields.
PPC_FUNC(__imp__XexGetModuleHandle) {
  const std::string name = warden::title_modules::GuestText(base, ctx.r3.u32);
  const uint32_t out = ctx.r4.u32;
  if (!out) {
    ctx.r3.u64 = 0xC000000D;  // STATUS_INVALID_PARAMETER
    return;
  }
  uint32_t handle = 0;
  const uint32_t status = Get() ? Get()->GetHandle(name, &handle) : 0xC000000F;
  PPC_STORE_U32(out, handle);
  XELOGI("[{}] XexGetModuleHandle(\"{}\") -> {:08X}, handle {:08X}",
         warden::CurrentGuestThreadName(), name, status, handle);
  ctx.r3.u64 = status;
}

// NTSTATUS XexGetProcedureAddress(HANDLE module, DWORD ordinal_or_name, PVOID* address)
//
// By ordinal, or by name when the value has high bits (a pointer to the name), as
// Xenia tells them apart.
PPC_FUNC(__imp__XexGetProcedureAddress) {
  const uint32_t module = ctx.r3.u32;
  const uint32_t what = ctx.r4.u32;
  const uint32_t out = ctx.r5.u32;
  const bool by_name = (what & 0xFFFF0000u) != 0;
  const std::string name = by_name ? warden::title_modules::GuestText(base, what) : "";
  uint32_t address = 0;
  const uint32_t status =
      Get() ? Get()->GetProcedure(module, what, by_name ? name.c_str() : nullptr, &address)
            : 0xC0000008;
  if (out) {
    PPC_STORE_U32(out, address);
  }
  if (status) {
    XELOGW("[{}] XexGetProcedureAddress(module {:08X}, {} {}) -> {:08X}",
           warden::CurrentGuestThreadName(), module, by_name ? "name" : "ordinal",
           by_name ? name : std::to_string(what), status);
  } else {
    XELOGI("[{}] XexGetProcedureAddress(module {:08X}, {} {}) -> {:08X}",
           warden::CurrentGuestThreadName(), module, by_name ? "name" : "ordinal",
           by_name ? name : std::to_string(what), address);
  }
  ctx.r3.u64 = status;
}
