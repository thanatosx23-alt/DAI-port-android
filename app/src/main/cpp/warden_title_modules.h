// The title's modules in the running game: the registry (warden_modules.h) bound to guest
// memory, the game's folder and the guest's threads. warden_imports_modules.cc.
#ifndef WARDEN_TITLE_MODULES_H_
#define WARDEN_TITLE_MODULES_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "warden_modules.h"
#include "warden_title.h"

namespace xe {
class Memory;
}

struct PPCFuncMapping;

namespace warden::title_modules {

// At boot, after the executable's image is loaded and before any guest code runs:
// reads the layout of every .xex at the top of the game's folder (default.xex and the
// DLLs it loads; $SystemUpdate is a folder and not read), adds each to the registry,
// publishes the indirect-call windows and attaches the executable. False, with *detail,
// when a module's layout does not fit beside the others, or the executable's call table
// is not where the game's code puts it (warden::game::ImageBase() + ImageSize()).
bool Register(const std::string& game_data_dir, xe::Memory& memory, std::string* detail);

// The executable as loaded when a title update patched it (warden_boot.cc): Register then
// reads default.xex's layout and identity from these bytes, not the disc's file - the
// update moves the image's end and so the call table, and changes its version.
void SetPatchedExecutable(std::vector<uint8_t> bytes);

// Writes a module's translated functions into its call table: the executable's is
// written by BuildFunctionTable (warden_guest.cc); each DLL's code, once Phase 1 makes
// it, comes with its own mapping list. False if the module is not registered.
bool FillTable(const std::string& file, const PPCFuncMapping* mappings, size_t count,
               size_t* written);

// What exception dispatch would do with a raise at `pc` (the call to RtlRaiseException)
// with stack pointer `sp`, over the modules loaded now (warden_seh.h): one line for the
// log. Dispatch itself is not done yet.
std::string DescribeRaise(uint32_t pc, uint32_t sp);

// The registry, for logs and the imports. Null before Register.
modules::Registry* Get();

// The executable's identity, read from default.xex by Register (invalid before).
const TitleInfo& Executable();

}  // namespace warden::title_modules

#endif  // WARDEN_TITLE_MODULES_H_
