// Indirect calls across several recompiled modules.
//
// XenonRecomp's PPC_LOOKUP_FUNC (ppc_context.h) assumes one image: every `bctrl` reads a
// host function pointer from a table right after it, at (target - CODE_BASE) * 2. A
// title made of a launcher and DLLs (Inquisition: default.xex at 0x82000000, DA3.Main
// at 0x83000000, DA3.Splash at 0x88000000, Engine.BuildInfo at 0x8B000000) calls across
// them - the launcher through XexGetProcedureAddress, the modules through each other's
// function pointers - so one formula cannot serve: each module keeps its own table
// after its own image, and this directory, indexed by the target's top byte (16 MB
// windows), says whose table to read. warden_modules.cc fills it and checks no two
// modules' code shares a window.
//
// Included by the runtime (warden_game_library.h replaces PPC_LOOKUP_FUNC with it) and
// by the game's code, force-included through its hooks.h after ppc_context.h, so both
// sides read one table the same way. Plain C++, no runtime headers.
#ifndef WARDEN_MODULE_TABLE_H_
#define WARDEN_MODULE_TABLE_H_

#include <cstdint>

struct PPCContext;
typedef void PPCFunc(struct PPCContext& __restrict__ ctx, uint8_t* base);

// One 16 MB window of guest address space: the module whose code is in it - its
// indirect-call table's guest address and its code's range - or a zero table.
struct WardenModuleWindow {
  uint64_t table;      // guest address of the module's table; 0: no module here
  uint32_t code_base;  // the module's code, as XenonRecomp's PPC_CODE_BASE / _SIZE
  uint32_t code_end;
};

// Defined in the runtime (warden_modules.cc), exported for the game's code.
extern "C" WardenModuleWindow warden_module_windows[256];

// The slot for guest function `target`: a null slot for an address in no module's code,
// so a call there is a null call - a diagnosable crash - and never a read of whatever
// lies at a computed address.
inline PPCFunc** WardenFunctionSlot(uint8_t* base, uint32_t target) {
  static PPCFunc* null_slot = nullptr;
  const WardenModuleWindow& w = warden_module_windows[target >> 24];
  if (!w.table || target < w.code_base || target >= w.code_end) {
    null_slot = nullptr;
    return &null_slot;
  }
  return reinterpret_cast<PPCFunc**>(base + w.table + uint64_t(target - w.code_base) * 2);
}

#define WARDEN_LOOKUP_FUNC(x, y) (*WardenFunctionSlot((x), uint32_t(y)))

#endif  // WARDEN_MODULE_TABLE_H_
