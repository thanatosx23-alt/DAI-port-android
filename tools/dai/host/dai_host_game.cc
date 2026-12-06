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

uint64_t ImageBase() { return kConfig[0]; }
uint64_t ImageSize() { return kConfig[1]; }
uint64_t CodeBase() { return kConfig[2]; }
uint64_t CodeSize() { return kConfig[3]; }

}  // namespace warden::game
