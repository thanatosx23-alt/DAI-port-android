// The kernel's device calls for a title-managed cache partition: StfsCreateDevice,
// StfsControlDevice, IoCreateDevice, IoDeleteDevice, IoDismountVolume,
// IoDismountVolumeByFileHandle - all missing from the inherited runtime, all imported by
// Inquisition (docs/data/dai-step0-findings.md).
//
// What they are for. Xenia implements neither Stfs call. The one public analysis
// (xenia-canary issue 48, Ecredes/xenia-canary) finds titles calling
// StfsCreateDevice(params, 0x58) from a cache worker, beside a FATX formatter
// (IoDismountVolumeByFileHandle) and XeKeysConsolePrivateKeySign / XamTaskSchedule - the set
// Inquisition imports too - to build a cache partition of their own and copy archives into
// it with StfsControlDevice. A failed StfsCreateDevice is retried once, then the title goes
// on without the cache and reads from the disc; answering STATUS_NOT_SUPPORTED made one
// such title stop looping and run at full speed. Among the importers are EA titles, through
// a shared EA library: Inquisition is EA's.
//
// So: no cache partition. The data the cache would hold is already on fast storage (the
// play disc's files and the install disc's packages, installed by warden_dlc.cc), and the
// install packages do not go through these calls - the title reaches content through XAM
// (warden_xam.cc), which lists what warden_dlc.cc installed. Every call is logged with its
// arguments: if Inquisition turns out to need a device (Phase 2's boot log will say), the
// log shows what it asked for.
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_imports_kernel.cc uses.

#include <cstdint>
#include <cstring>

#include "ppc_recomp_shared.h"
#include "warden_guest_heap.h"
#include "warden_threads.h"
#include "xenia/base/logging.h"

namespace {

constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusNoMemory = 0xC0000017;
constexpr uint32_t kStatusNotSupported = 0xC00000BB;

}  // namespace

// NTSTATUS StfsCreateDevice(params, size) - as titles call it, a 0x58-byte parameter block.
// Not supported: the title goes on without its cache partition.
PPC_FUNC(__imp__StfsCreateDevice) {
  (void)base;
  XELOGW("[{}] StfsCreateDevice({:08X}, {:X} ...) -> not supported (no cache partition)",
         warden::CurrentGuestThreadName(), ctx.r3.u32, ctx.r4.u32);
  ctx.r3.u64 = kStatusNotSupported;
}

// NTSTATUS StfsControlDevice(device, code, buffer) - only reached with a device made above,
// which never is.
PPC_FUNC(__imp__StfsControlDevice) {
  (void)base;
  XELOGW("[{}] StfsControlDevice({:08X}, {}, {:08X}) -> not supported",
         warden::CurrentGuestThreadName(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = kStatusNotSupported;
}

// NTSTATUS IoDismountVolume(device) and IoDismountVolumeByFileHandle(handle): the FATX
// formatter's, for a partition there is none of.
PPC_FUNC(__imp__IoDismountVolume) {
  (void)base;
  XELOGW("[{}] IoDismountVolume({:08X}) -> not supported", warden::CurrentGuestThreadName(),
         ctx.r3.u32);
  ctx.r3.u64 = kStatusNotSupported;
}

PPC_FUNC(__imp__IoDismountVolumeByFileHandle) {
  (void)base;
  XELOGW("[{}] IoDismountVolumeByFileHandle({:08X}) -> not supported",
         warden::CurrentGuestThreadName(), ctx.r3.u32);
  ctx.r3.u64 = kStatusNotSupported;
}

// NTSTATUS IoCreateDevice(driver, extension_size, name, type, characteristics, *device)
//
// As Xenia (xboxkrnl_io.cc): a zeroed device object, with a 0x1000-byte block at +0x18 that
// XMountUtilityDrive's code writes a header into. Its 0x24 bytes are Xenia's guess from the
// accesses it saw; the title's own fields, if it has others, show in a fault's report.
PPC_FUNC(__imp__IoCreateDevice) {
  const uint32_t out = ctx.r8.u32;
  uint32_t device = 0, device_size = 0, block = 0, block_size = 0;
  if (warden::AllocateGuestMemory(0, 0x24, 0x1000, device, device_size) != 0 ||
      warden::AllocateGuestMemory(0, 0x1000, 0x1000, block, block_size) != 0) {
    ctx.r3.u64 = kStatusNoMemory;
    return;
  }
  std::memset(base + device, 0, device_size);
  std::memset(base + block, 0, block_size);
  PPC_STORE_U32(device + 0x18, block);
  if (out) {
    PPC_STORE_U32(out, device);
  }
  XELOGI("[{}] IoCreateDevice(driver {:08X}, extension {:X}, name {:08X}, type {:X}) -> {:08X}",
         warden::CurrentGuestThreadName(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
         device);
  ctx.r3.u64 = kStatusSuccess;
}

// VOID IoDeleteDevice(device): the object stays (guest memory is not reused); nothing to do.
PPC_FUNC(__imp__IoDeleteDevice) {
  (void)base;
  XELOGI("[{}] IoDeleteDevice({:08X})", warden::CurrentGuestThreadName(), ctx.r3.u32);
}
