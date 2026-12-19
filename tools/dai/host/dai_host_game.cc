// Phase 2 host build (docs/DAI-PLAN.md): the game's code linked into the host program,
// in place of app/src/main/cpp/warden_game_library.cc, which dlopens Origins' one-module
// libdaogame.so. Same interface (warden_game_library.h); the executable's table and
// layout come from the four modules' generated code, each built with its own symbol
// prefix (tools/dai/recomp_setup.py), so they link side by side.
//
// The Symbols the runtime names are Origins functions (warden_game.cc and its hooks):
// Inquisition has none of them, so they stay null and are listed once at Load.

#include "warden_game_library.h"

#include <string>

#include "xenia/base/logging.h"

#include "ppc_config.h"  // Default's: the host build puts work/dai/ppc/Default on the path

// Each DLL's translated functions, built with its module's prefix. Weak, so the host
// links with any subset of the modules built.
extern PPCFuncMapping PPCFuncMappings_DA3_Main[] __attribute__((weak));
extern PPCFuncMapping PPCFuncMappings_DA3_Splash[] __attribute__((weak));
extern PPCFuncMapping PPCFuncMappings_Engine_BuildInfo[] __attribute__((weak));

namespace warden::game {
namespace {

Symbol* g_symbols = nullptr;
Override* g_overrides = nullptr;
bool g_loaded = false;
const PPCFuncMapping kNoMappings[1] = {};
const PPCFuncMapping* g_mappings = kNoMappings;
// Default.xex's layout as XenonRecomp translated it.
const uint64_t kConfig[4] = {PPC_IMAGE_BASE, PPC_IMAGE_SIZE, PPC_CODE_BASE, PPC_CODE_SIZE};

}  // namespace

Symbol::Symbol(const char* name_in, void** slot_in) : name(name_in), slot(slot_in), next(g_symbols) {
  g_symbols = this;
}

Override::Override(const char* name_in) : name(name_in), next(g_overrides) {
  g_overrides = this;
}

std::string LibraryPath(const std::string& files_dir) { return files_dir + " (linked in)"; }

bool Load(const std::string&, std::string*) {
  if (g_loaded) {
    return true;
  }
  std::string unbound;
  size_t count = 0;
  for (Symbol* symbol = g_symbols; symbol; symbol = symbol->next) {
    *symbol->slot = nullptr;
    unbound += unbound.empty() ? "" : " ";
    unbound += symbol->name;
    ++count;
  }
  g_mappings = PPCFuncMappings_Default;
  g_loaded = true;
  XELOGI("game code: linked in: Default image {:08X}+{:X}, code {:08X}+{:X}; {} Origins "
         "functions the runtime names stay unbound: {}",
         ImageBase(), ImageSize(), CodeBase(), CodeSize(), count, unbound);
  return true;
}

bool Loaded() { return g_loaded; }

const PPCFuncMapping* Mappings() { return g_mappings; }

const char* const kInquisitionDlls[3] = {"DA3.Main.xex", "DA3.Splash.xex",
                                         "Engine.BuildInfo.xex"};

bool IsInquisition() { return true; }

const PPCFuncMapping* ModuleMappings(const std::string& file) {
  if (file == kInquisitionDlls[0]) return PPCFuncMappings_DA3_Main;
  if (file == kInquisitionDlls[1]) return PPCFuncMappings_DA3_Splash;
  if (file == kInquisitionDlls[2]) return PPCFuncMappings_Engine_BuildInfo;
  return nullptr;
}

uint64_t ImageBase() { return kConfig[0]; }
uint64_t ImageSize() { return kConfig[1]; }
uint64_t CodeBase() { return kConfig[2]; }
uint64_t CodeSize() { return kConfig[3]; }

}  // namespace warden::game
