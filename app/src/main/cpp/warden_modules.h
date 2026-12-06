// The title's modules: its executable and the DLLs it loads with XexLoadImage.
//
// Origins was one executable. Inquisition is a launcher (default.xex) that loads DLLs
// with the same title ID - DA3.Main, DA3.Splash, Engine.BuildInfo (docs/data/
// dai-step0-findings.md) - so the runtime needs what the console's loader does for them:
//
//   - each module's layout, read from its XEX at boot: where its image goes, its code
//     (for its indirect-call table, warden_module_table.h), its entry point, its exports;
//   - loading a DLL's image into guest memory when the title asks, once, with a loader
//     entry (X_LDR_DATA_TABLE_ENTRY) as its handle and a load count, and DllMain called
//     with DLL_PROCESS_ATTACH, as Xenia does (kernel_state.cc, LoadUserModule);
//   - unloading: the count down, DllMain(DLL_PROCESS_DETACH) at zero;
//   - procedures by ordinal (the XEX export table, else the PE export directory) and by
//     name (the PE export directory), as Xenia's XexModule::GetProcAddress.
//
// Pure: the guest memory, the files, the guest heap and calls into guest code come
// through Host, so the whole of it runs on the host against synthetic modules
// (tools/modules_host.cc, test_dai_tools.py). warden_imports_modules.cc binds it to the
// runtime and implements the kernel imports over it.
#ifndef WARDEN_MODULES_H_
#define WARDEN_MODULES_H_

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "warden_module_table.h"
#include "warden_xex.h"

namespace warden::modules {

// NTSTATUS values the imports return.
constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusInvalidHandle = 0xC0000008;
constexpr uint32_t kStatusInvalidParameter = 0xC000000D;
constexpr uint32_t kStatusNoSuchFile = 0xC000000F;
constexpr uint32_t kStatusNoMemory = 0xC0000017;
constexpr uint32_t kStatusEntrypointNotFound = 0xC0000263;  // STATUS_DRIVER_ENTRYPOINT_NOT_FOUND

// X_LDR_DATA_TABLE_ENTRY, as Xenia lays it out (xmodule.h): the fields this fills.
constexpr uint32_t kLdrSize = 0x64;
constexpr uint32_t kLdrDllBase = 0x18;
constexpr uint32_t kLdrImageBase = 0x1C;
constexpr uint32_t kLdrImageSize = 0x20;
constexpr uint32_t kLdrFullDllName = 0x24;  // X_UNICODE_STRING: u16 length, u16 max, u32 buffer
constexpr uint32_t kLdrBaseDllName = 0x2C;
constexpr uint32_t kLdrFlags = 0x34;
constexpr uint32_t kLdrFullImageSize = 0x38;
constexpr uint32_t kLdrEntryPoint = 0x3C;
constexpr uint32_t kLdrLoadCount = 0x40;    // u16
constexpr uint32_t kLdrModuleIndex = 0x42;  // u16
constexpr uint32_t kLdrDllBaseOriginal = 0x44;

// Where everything ends: the 0x80000000 heap holds the images and their tables.
constexpr uint32_t kImageRegionEnd = 0x90000000;

struct Exports {
  std::map<uint32_t, uint32_t> by_ordinal;  // ordinal -> guest address
  std::map<std::string, uint32_t> by_name;  // PE export name -> guest address
};

// What one module is, from its XEX: everything but whether it is loaded.
struct Layout {
  std::string file;        // lower-case file name on the disc: "da3.main.xex"
  bool executable = false;  // the title's default.xex; loaded at boot, never unloaded
  bool dll = false;
  uint32_t base = 0;
  uint32_t size = 0;
  uint32_t entry_point = 0;
  uint32_t code_base = 0;  // the PE code sections' span: XenonRecomp's PPC_CODE_BASE/SIZE
  uint32_t code_size = 0;
  uint32_t table = 0;      // its indirect-call table: after the image, 64 KB aligned
  Exports exports;
  // Its __C_specific_handler import thunks (xboxkrnl.exe 0x1A5, type 1 records): what the
  // exception search (warden_seh.h) recognises as that handler.
  std::vector<uint32_t> c_specific_thunks;
};

// The lower-case file name of a guest path: "game:\DA3.Main.xex" -> "da3.main.xex".
std::string FileNameOf(std::string_view guest_path);

// The span of an image's PE code sections (IMAGE_SCN_CNT_CODE), as guest addresses.
// False when the image has no PE headers or no code.
bool CodeRange(const std::vector<uint8_t>& image, uint32_t base, uint32_t& code_base,
               uint32_t& code_size);

// A module's exports from its assembled image and its XEX's export locations.
Exports ReadExports(const std::vector<uint8_t>& image, const XexImage& info);

// Reads a module's layout from its XEX file. False, with *error, when it does not load.
bool ReadLayout(const std::string& file_name, const uint8_t* xex, size_t xex_size,
                Layout& out, std::string* error);

class Registry {
 public:
  struct Host {
    // The module's XEX file by its lower-case file name, from the game's folder.
    std::function<bool(const std::string& file, std::vector<uint8_t>& out)> read_file;
    // Guest memory: the 4 GB view's base.
    std::function<uint8_t*()> memory;
    // `size` bytes of zeroed guest memory, or 0.
    std::function<uint32_t(uint32_t size)> allocate;
    // Binds a loaded image's variable imports (warden_kernel_variables.cc).
    std::function<void(const std::vector<XexImport>&)> bind_variables;
    // Calls guest code at `address` with r3..r5 on the current guest thread.
    std::function<void(uint32_t address, uint32_t r3, uint32_t r4, uint32_t r5)> call;
  };

  explicit Registry(Host host) : host_(std::move(host)) {}

  // Adds a module from its layout. The executable first. False, with *error, if its
  // image or table would overlap another's, run past kImageRegionEnd, or its code share
  // a 16 MB window with another module's code.
  bool Add(Layout layout, std::string* error);

  // Fills warden_module_windows from the modules added; call once all are.
  void PublishWindows() const;

  // Marks the executable loaded (the runtime loaded its image at boot) and gives it a
  // loader entry. Returns its handle, 0 on failure.
  uint32_t AttachExecutable();

  // XexLoadImage: the module named by `guest_path` (its file name; any folder), loaded
  // into guest memory on its first load, with DllMain(handle, 1, 0) then. Returns an
  // NTSTATUS; *handle is its loader entry.
  uint32_t Load(std::string_view guest_path, uint32_t* handle);
  // XexUnloadImage.
  uint32_t Unload(uint32_t handle);
  // XexGetModuleHandle: a loaded module by name; an empty name is the executable.
  uint32_t GetHandle(std::string_view name, uint32_t* handle) const;
  // XexGetProcedureAddress: by ordinal, or by name when `name` is not null. A null
  // handle is the executable.
  uint32_t GetProcedure(uint32_t handle, uint32_t ordinal, const char* name,
                        uint32_t* address) const;

  // For logs and the tests.
  const std::vector<Layout>& layouts() const { return layouts_; }
  uint16_t LoadCount(uint32_t handle) const;

 private:
  struct State {
    uint32_t ldr = 0;  // loader entry, once loaded
    bool image_loaded = false;
  };
  int Find(std::string_view file) const;
  int FindHandle(uint32_t handle) const;
  uint32_t MakeLoaderEntry(int index);

  Host host_;
  std::vector<Layout> layouts_;
  std::vector<State> states_;
  mutable std::mutex mutex_;
};

}  // namespace warden::modules

#endif  // WARDEN_MODULES_H_
