// The object manager's symbolic links and the I/O manager's driver-side calls that
// Inquisition imports and the inherited runtime lacked (docs/data/dai-step0-findings.md):
//
//   ObCreateSymbolicLink,   a name of the title's for a device path, resolved by every
//   ObDeleteSymbolicLink    file call after (warden_symlinks.h, through warden_fs.h)
//   IoCheckShareAccess,     a file system driver's bookkeeping for the files opened on
//   IoSetShareAccess,       its device. Only the title's own driver calls them, for a
//   IoRemoveShareAccess     device of its own (IoCreateDevice, warden_imports_devices.cc),
//   IoCompleteRequest,      and this runtime sends no request to a title's driver: file
//   IoInvalidDeviceRequest  calls are answered by warden_fs.cc. So: logged, and answered
//                           as a driver with nothing open would be answered
//   NtDeviceIoControlFile   as Xenia (xboxkrnl_io.cc): the two disk queries the
//                           XMountUtilityDrive cache code makes, answered for Xenia's
//                           cache size; any other control code is refused
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_imports_devices.cc and warden_fs.cc use.

#include <atomic>
#include <cstdint>
#include <string>

#include "ppc_recomp_shared.h"
#include "warden_fs.h"
#include "warden_threads.h"
#include "xenia/base/logging.h"

namespace {

constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusUnsuccessful = 0xC0000001;
constexpr uint32_t kStatusInvalidParameter = 0xC000000D;
constexpr uint32_t kStatusInvalidDeviceRequest = 0xC0000010;
constexpr uint32_t kStatusBufferTooSmall = 0xC0000023;

constexpr uint32_t kIoctlDiskGetDriveGeometry = 0x70000;
constexpr uint32_t kIoctlDiskGetPartitionInfo = 0x74004;
constexpr uint32_t kCacheSize = 0xFF000;  // Xenia's: values the title's checks accept

// An ANSI_STRING {u16 length, u16 maximum, u32 buffer}, as a host string; empty for null.
std::string AnsiString(uint8_t* base, uint32_t address) {
  if (!address) {
    return {};
  }
  const uint16_t length = PPC_LOAD_U16(address + 0);
  const uint32_t buffer = PPC_LOAD_U32(address + 4);
  if (!buffer) {
    return {};
  }
  return std::string(reinterpret_cast<const char*>(base + buffer), length);
}

// The share-access calls are logged once each: a title's driver would make them per open.
void LogOnce(std::atomic<bool>& logged, const char* name) {
  if (!logged.exchange(true)) {
    XELOGW("[{}] {}: the title's own file system driver is being used - this runtime "
           "sends it no requests (warden_imports_io.cc)",
           warden::CurrentGuestThreadName(), name);
  }
}

std::atomic<bool> g_check_logged{false};
std::atomic<bool> g_set_logged{false};
std::atomic<bool> g_remove_logged{false};
std::atomic<bool> g_complete_logged{false};

}  // namespace

// NTSTATUS ObCreateSymbolicLink(PANSI_STRING name, PANSI_STRING target)
PPC_FUNC(__imp__ObCreateSymbolicLink) {
  const std::string name = AnsiString(base, ctx.r3.u32);
  const std::string target = AnsiString(base, ctx.r4.u32);
  ctx.r3.u64 = warden::CreateSymbolicLink(name, target) ? kStatusSuccess : kStatusUnsuccessful;
}

// NTSTATUS ObDeleteSymbolicLink(PANSI_STRING name)
PPC_FUNC(__imp__ObDeleteSymbolicLink) {
  const std::string name = AnsiString(base, ctx.r3.u32);
  const bool removed = warden::DeleteSymbolicLink(name);
  XELOGI("symbolic link {} deleted{}", name, removed ? "" : ": was not linked");
  ctx.r3.u64 = removed ? kStatusSuccess : kStatusUnsuccessful;
}

// NTSTATUS IoCheckShareAccess(access, share, file, share_access, update)
PPC_FUNC(__imp__IoCheckShareAccess) {
  (void)base;
  LogOnce(g_check_logged, "IoCheckShareAccess");
  ctx.r3.u64 = kStatusSuccess;
}

// void IoSetShareAccess(access, share, file, share_access)
PPC_FUNC(__imp__IoSetShareAccess) {
  (void)base;
  LogOnce(g_set_logged, "IoSetShareAccess");
}

// void IoRemoveShareAccess(file, share_access)
PPC_FUNC(__imp__IoRemoveShareAccess) {
  (void)base;
  LogOnce(g_remove_logged, "IoRemoveShareAccess");
}

// void IoCompleteRequest(PIRP irp, CCHAR priority_boost) - no request is ever pending on a
// title's driver here, so none waits for this.
PPC_FUNC(__imp__IoCompleteRequest) {
  (void)base;
  LogOnce(g_complete_logged, "IoCompleteRequest");
}

// NTSTATUS IoInvalidDeviceRequest(PDEVICE_OBJECT device, PIRP irp) - a driver's dispatch
// entry for the requests it does not handle.
PPC_FUNC(__imp__IoInvalidDeviceRequest) {
  (void)base;
  ctx.r3.u64 = kStatusInvalidDeviceRequest;
}

// NTSTATUS NtDeviceIoControlFile(handle, event, apc, apc_context, io_status, code,
//                                input, input_length, output, output_length)
PPC_FUNC(__imp__NtDeviceIoControlFile) {
  const uint32_t code = ctx.r8.u32;
  // The ninth and tenth arguments are on the stack, in the low words of the 64-bit slots
  // at r1 + 0x50 and + 0x58 (as VdSwap's are read, warden_video.cc).
  const uint32_t output = PPC_LOAD_U32(ctx.r1.u32 + 0x54);
  const uint32_t output_length = PPC_LOAD_U32(ctx.r1.u32 + 0x5C);
  if (code == kIoctlDiskGetDriveGeometry) {
    if (output_length < 8) {
      ctx.r3.u64 = kStatusBufferTooSmall;
      return;
    }
    PPC_STORE_U32(output + 0, kCacheSize / 512);  // sectors
    PPC_STORE_U32(output + 4, 512);               // bytes per sector
  } else if (code == kIoctlDiskGetPartitionInfo) {
    if (output_length < 0x10) {
      ctx.r3.u64 = kStatusBufferTooSmall;
      return;
    }
    PPC_STORE_U64(output + 0, 0);           // starting offset
    PPC_STORE_U64(output + 8, kCacheSize);  // length
  } else {
    XELOGW("[{}] NtDeviceIoControlFile({:08X}, code {:X}): not a control code this runtime "
           "answers",
           warden::CurrentGuestThreadName(), ctx.r3.u32, code);
    ctx.r3.u64 = kStatusInvalidParameter;
    return;
  }
  ctx.r3.u64 = kStatusSuccess;
}
