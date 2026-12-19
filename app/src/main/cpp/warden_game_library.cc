// The game's code as a library of its own (PLAN 12.2) - see warden_game_library.h.

#include "warden_game_library.h"

#include <dlfcn.h>
#include <unistd.h>

#include <cstring>
#include <set>
#include <string>

#include "warden_gamecode_abi.h"
#include "xenia/base/logging.h"

namespace warden::game {
namespace {

// Constant-initialised, so the Symbols' and Overrides' constructors (dynamic
// initialisation, in any order across the runtime's files) all find them ready.
Symbol* g_symbols = nullptr;
Override* g_overrides = nullptr;

void* g_handle = nullptr;
// One zeroed entry: an empty, terminated table until the game's code is loaded.
const PPCFuncMapping kNoMappings[1] = {};
const PPCFuncMapping* g_mappings = kNoMappings;
uint64_t g_config[4] = {};
// Inquisition's library (IsInquisition): its DLLs' tables, as kInquisitionDlls orders them.
bool g_inquisition = false;
// Dragon Age II's library (IsDragonAge2): one module, default.xex, and no DLLs.
bool g_dragon_age_2 = false;
const PPCFuncMapping* g_dll_mappings[3] = {};

// Inquisition's: the executable's table and each DLL's carry their module's symbol
// prefix (tools/dai/recomp_setup.py), so they sit side by side in one library.
const char* const kDllMappingSymbols[3] = {"PPCFuncMappings_DA3_Main",
                                           "PPCFuncMappings_DA3_Splash",
                                           "PPCFuncMappings_Engine_BuildInfo"};

// Loads Inquisition's library (tools/dai/build_gamecode.py): it forwards none of the
// runtime's overrides and has none of the Origins functions the runtime names - those
// stay null, as on the desktop host (tools/dai/host/dai_host_game.cc).
// Dragon Age II's (tools/dai/build_gamecode.py --title da2) is the same with no DLLs.
bool LoadInquisition(void* handle, const std::string& path, const char* abi,
                     std::string* error, bool dragon_age_2) {
  // The symbol prefix is the executable's file name as on the disc: Inquisition's
  // "Default.xex", Dragon Age II's "default.xex".
  const auto* mappings = static_cast<const PPCFuncMapping*>(dlsym(handle, "PPCFuncMappings_Default"));
  if (!mappings) {
    mappings = static_cast<const PPCFuncMapping*>(dlsym(handle, "PPCFuncMappings_default"));
  }
  const auto* config = static_cast<const uint64_t*>(dlsym(handle, "warden_gamecode_config"));
  if (!mappings || !config) {
    *error = std::string(dragon_age_2 ? "Dragon Age II" : "Inquisition") +
             "'s game code has no function table for default.xex";
    dlclose(handle);
    return false;
  }
  size_t unbound = 0;
  for (Symbol* symbol = g_symbols; symbol; symbol = symbol->next) {
    *symbol->slot = nullptr;
    ++unbound;
  }
  std::string dlls;
  for (size_t i = 0; i < 3 && !dragon_age_2; ++i) {
    g_dll_mappings[i] = static_cast<const PPCFuncMapping*>(dlsym(handle, kDllMappingSymbols[i]));
    dlls += std::string(dlls.empty() ? "" : ", ") + kInquisitionDlls[i] +
            (g_dll_mappings[i] ? "" : " (absent)");
  }
  std::memcpy(g_config, config, sizeof(g_config));
  g_mappings = mappings;
  g_handle = handle;
  g_inquisition = !dragon_age_2;
  g_dragon_age_2 = dragon_age_2;
  XELOGI("game code: {} loaded ({}, ABI {}): default.xex image {:08X}+{:X}, code "
         "{:08X}+{:X}; DLLs: {}; {} Origins functions the runtime names stay unbound",
         path, dragon_age_2 ? "Dragon Age II" : "Inquisition", abi, g_config[0], g_config[1],
         g_config[2], g_config[3], dlls.empty() ? "none" : dlls, unbound);
  return true;
}

}  // namespace

const char* const kInquisitionDlls[3] = {"DA3.Main.xex", "DA3.Splash.xex",
                                         "Engine.BuildInfo.xex"};

Symbol::Symbol(const char* name_in, void** slot_in) : name(name_in), slot(slot_in), next(g_symbols) {
  g_symbols = this;
}

Override::Override(const char* name_in) : name(name_in), next(g_overrides) {
  g_overrides = this;
}

std::string LibraryPath(const std::string& files_dir) {
  // Inquisition's library, when there is one (made on the computer while developing,
  // copied in by the app: GameCode.java), else the one the app makes on the device.
  const std::string inquisition = files_dir + "/gamecode/libdaigame.so";
  if (access(inquisition.c_str(), R_OK) == 0) {
    return inquisition;
  }
  // Dragon Age II's, the same way (tools/dai/build_gamecode.py --title da2).
  const std::string dragon_age_2 = files_dir + "/gamecode/libda2game.so";
  if (access(dragon_age_2.c_str(), R_OK) == 0) {
    return dragon_age_2;
  }
  return files_dir + "/gamecode/libdaogame.so";
}

bool Load(const std::string& path, std::string* error) {
  if (g_handle) {
    return true;
  }
  void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!handle) {
    const char* why = dlerror();
    *error = std::string("the game's code could not be loaded: ") + (why ? why : path);
    return false;
  }
  const auto* abi = static_cast<const char*>(dlsym(handle, "warden_gamecode_abi"));
  if (!abi || std::strcmp(abi, WARDEN_GAMECODE_ABI) != 0) {
    *error = std::string("the game's code was made for another version of the app (") +
             (abi ? abi : "none") + ", this one is " + WARDEN_GAMECODE_ABI + ")";
    dlclose(handle);
    return false;
  }
  if (const auto* title = static_cast<const char*>(dlsym(handle, "warden_gamecode_title"));
      title && (std::strcmp(title, "DAI") == 0 || std::strcmp(title, "DA2") == 0)) {
    return LoadInquisition(handle, path, abi, error, std::strcmp(title, "DA2") == 0);
  }
  const auto* mappings = static_cast<const PPCFuncMapping*>(dlsym(handle, "PPCFuncMappings_tu6"));
  const auto* config = static_cast<const uint64_t*>(dlsym(handle, "warden_gamecode_config"));
  const auto* forwarded = static_cast<const char* const*>(dlsym(handle, "warden_gamecode_overrides"));
  if (!mappings || !config || !forwarded) {
    *error = "the game's code has no function table";
    dlclose(handle);
    return false;
  }
  // The same overrides on both sides: one the game's code does not forward would never
  // run, and a forwarder to one the runtime lacks could not have linked - the ABI says as
  // much, this says which.
  std::set<std::string> theirs;
  for (const char* const* name = forwarded; *name; ++name) {
    theirs.insert(*name);
  }
  std::set<std::string> ours;
  for (Override* override_record = g_overrides; override_record; override_record = override_record->next) {
    ours.insert(override_record->name);
  }
  if (theirs != ours) {
    std::string differ;
    for (const std::string& name : ours) {
      if (!theirs.count(name)) {
        differ += " " + name + " (not forwarded)";
      }
    }
    for (const std::string& name : theirs) {
      if (!ours.count(name)) {
        differ += " " + name + " (no override)";
      }
    }
    *error = "the game's code was made for another version of the app: its overrides differ:" +
             differ;
    dlclose(handle);
    return false;
  }
  std::string missing;
  size_t count = 0;
  for (Symbol* symbol = g_symbols; symbol; symbol = symbol->next) {
    void* address = dlsym(handle, symbol->name);
    if (!address) {
      missing += missing.empty() ? "" : ", ";
      missing += symbol->name;
      continue;
    }
    *symbol->slot = address;
    ++count;
  }
  if (!missing.empty()) {
    *error = "the game's code lacks functions the app calls: " + missing;
    for (Symbol* symbol = g_symbols; symbol; symbol = symbol->next) {
      *symbol->slot = nullptr;
    }
    dlclose(handle);
    return false;
  }
  std::memcpy(g_config, config, sizeof(g_config));
  g_mappings = mappings;
  g_handle = handle;
  XELOGI("game code: {} loaded (ABI {}): image {:08X}+{:X}, code {:08X}+{:X}, {} functions "
         "the runtime calls resolved",
         path, abi, g_config[0], g_config[1], g_config[2], g_config[3], count);
  return true;
}

bool Loaded() { return g_handle != nullptr; }

const PPCFuncMapping* Mappings() { return g_mappings; }

bool IsInquisition() { return g_inquisition; }

bool IsDragonAge2() { return g_dragon_age_2; }

const PPCFuncMapping* ModuleMappings(const std::string& file) {
  for (size_t i = 0; i < 3; ++i) {
    if (file == kInquisitionDlls[i]) {
      return g_dll_mappings[i];
    }
  }
  return nullptr;
}

uint64_t ImageBase() { return g_config[0]; }
uint64_t ImageSize() { return g_config[1]; }
uint64_t CodeBase() { return g_config[2]; }
uint64_t CodeSize() { return g_config[3]; }

}  // namespace warden::game
