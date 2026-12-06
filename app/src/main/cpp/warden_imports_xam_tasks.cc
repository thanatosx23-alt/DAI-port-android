// XAM's tasks, memory, overlapped results and launch data - imported by Inquisition, missing
// from the inherited runtime (docs/data/dai-step0-findings.md):
//
//   XamTaskSchedule          runs callback(message) on a guest thread of its own, as Xenia
//                            does (xam_task.cc) - the EA library's cache worker is
//                            scheduled this way, beside StfsCreateDevice
//   XamTaskShouldExit        0: a task is never asked to stop early
//   XamTaskCloseHandle       closes the task's thread handle
//   XamAlloc, XamFree        the kernel pool (warden_guest_pool.h), zeroed, tag "XAM "
//   XamGetOverlappedResult   the result an XAM call left in its XOVERLAPPED (this
//                            runtime's XAM calls complete before they return)
//   XamLoaderSetLaunchData,
//   XamLoaderGetLaunchData   kept for this run: a relaunch (XamLoaderLaunchTitle) ends the
//                            process here, so nothing survives it
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_xam.cc uses.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#include "ppc_recomp_shared.h"
#include "warden_guest_pool.h"
#include "warden_objects.h"
#include "warden_threads.h"
#include "xenia/base/logging.h"

namespace {

constexpr uint32_t kErrorSuccess = 0;
constexpr uint32_t kErrorInvalidParameter = 87;
constexpr uint32_t kErrorNotEnoughMemory = 8;
constexpr uint32_t kErrorIoIncomplete = 996;
constexpr uint32_t kErrorIoPending = 997;
constexpr uint32_t kErrorNotFound = 1168;
constexpr uint32_t kTagXam = 0x58414D20;  // "XAM "
// The most launch data a title can pass (XLAUNCH_DATA's limit as XDK titles size their
// buffers).
constexpr uint32_t kMaxLaunchData = 0x400;

std::mutex g_launch_mutex;
bool g_launch_present = false;
std::vector<uint8_t> g_launch_data;

}  // namespace

// DWORD XamTaskSchedule(PVOID callback, PVOID message, PDWORD unknown, PHANDLE handle)
PPC_FUNC(__imp__XamTaskSchedule) {
  (void)base;
  const uint32_t callback = ctx.r3.u32;
  const uint32_t message = ctx.r4.u32;
  const uint32_t handle_pointer = ctx.r6.u32;
  if (!callback) {
    ctx.r3.u64 = kErrorInvalidParameter;
    return;
  }
  uint32_t handle = 0;
  const uint32_t status = warden::CreateGuestThread(0, callback, message, 0, 0, &handle, nullptr);
  XELOGI("[{}] XamTaskSchedule({:08X}, message {:08X}) -> {:08X} (status {:08X})",
         warden::CurrentGuestThreadName(), callback, message, handle, status);
  if (status != 0) {
    ctx.r3.u64 = kErrorNotEnoughMemory;
    return;
  }
  if (handle_pointer) {
    PPC_STORE_U32(handle_pointer, handle);
  }
  ctx.r3.u64 = kErrorSuccess;
}

// BOOL XamTaskShouldExit()
PPC_FUNC(__imp__XamTaskShouldExit) {
  (void)base;
  ctx.r3.u64 = 0;
}

// BOOL XamTaskCloseHandle(HANDLE task)
PPC_FUNC(__imp__XamTaskCloseHandle) {
  (void)base;
  ctx.r3.u64 = warden::CloseObjectHandle(ctx.r3.u32) ? 1 : 0;
}

// DWORD XamAlloc(DWORD flags, DWORD size, PVOID* block)
PPC_FUNC(__imp__XamAlloc) {
  const uint32_t size = ctx.r4.u32;
  const uint32_t out = ctx.r5.u32;
  if (!out) {
    ctx.r3.u64 = kErrorInvalidParameter;
    return;
  }
  const uint32_t block = warden::guest_pool::Allocate(std::max<uint32_t>(size, 1), kTagXam);
  PPC_STORE_U32(out, block);
  if (!block) {
    ctx.r3.u64 = kErrorNotEnoughMemory;
    return;
  }
  std::memset(base + block, 0, size);
  ctx.r3.u64 = kErrorSuccess;
}

// DWORD XamFree(PVOID block)
PPC_FUNC(__imp__XamFree) {
  (void)base;
  if (ctx.r3.u32) {
    warden::guest_pool::Free(ctx.r3.u32);
  }
  ctx.r3.u64 = kErrorSuccess;
}

// DWORD XamGetOverlappedResult(PXOVERLAPPED overlapped, PDWORD length, BOOL wait)
//
// XOVERLAPPED: result +0, length +4, event +0xC. A call still pending would need waiting
// on its event; none is left pending here, so one that is, is reported incomplete.
PPC_FUNC(__imp__XamGetOverlappedResult) {
  const uint32_t overlapped = ctx.r3.u32;
  const uint32_t length = ctx.r4.u32;
  if (!overlapped) {
    ctx.r3.u64 = kErrorInvalidParameter;
    return;
  }
  const uint32_t result = PPC_LOAD_U32(overlapped + 0);
  if (result == kErrorIoPending) {
    XELOGW("XamGetOverlappedResult({:08X}): still pending", overlapped);
    ctx.r3.u64 = kErrorIoIncomplete;
    return;
  }
  if (length) {
    PPC_STORE_U32(length, PPC_LOAD_U32(overlapped + 4));
  }
  ctx.r3.u64 = result;
}

// DWORD XamLoaderSetLaunchData(PVOID data, DWORD size)
PPC_FUNC(__imp__XamLoaderSetLaunchData) {
  const uint32_t data = ctx.r3.u32;
  const uint32_t size = std::min(ctx.r4.u32, kMaxLaunchData);
  std::lock_guard<std::mutex> lock(g_launch_mutex);
  g_launch_data.assign(data ? base + data : nullptr, data ? base + data + size : nullptr);
  g_launch_present = data && size;
  ctx.r3.u64 = kErrorSuccess;
}

// DWORD XamLoaderGetLaunchData(PVOID buffer, DWORD size)
PPC_FUNC(__imp__XamLoaderGetLaunchData) {
  const uint32_t buffer = ctx.r3.u32;
  const uint32_t size = ctx.r4.u32;
  std::lock_guard<std::mutex> lock(g_launch_mutex);
  if (!g_launch_present) {
    ctx.r3.u64 = kErrorNotFound;
    return;
  }
  const uint32_t n = std::min<uint32_t>(size, uint32_t(g_launch_data.size()));
  if (buffer && n) {
    std::memcpy(base + buffer, g_launch_data.data(), n);
  }
  ctx.r3.u64 = kErrorSuccess;
}
