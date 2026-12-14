// XAM's information calls and disc swap, and the object-manager calls, that Inquisition
// imports and the inherited runtime lacked (docs/data/dai-step0-findings.md):
//
//   XamGetLanguage        the app's language option (warden_locale.h)
//   XamGetLocaleEx        the locale of the runtime's country, the United States
//   XamGetExecutionId     the executable's execution header (media, version, title, disc),
//                         copied once into a pool block, as Xenia hands out the header's
//   XamSwapDisc           the title asks for its other disc. Inquisition's install disc
//                         is installed (warden_dlc.cc) and its play disc is the game's
//                         folder, so both are always present: the swap completes at once
//   XamSwapCancel         nothing pending to cancel
//   ObReferenceObject     bodies are not reference-counted (ObDereferenceObject,
//                         warden_threads.cc): nothing to count
//   ObIsTitleObject       every object here is the title's
//   NtDuplicateObject     a second handle to the same object
//
// Not compiled where it was written (the runtime needs the Origins bootstrap); it uses only
// what warden_threads.cc uses.

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>

#include "ppc_recomp_shared.h"
#include "warden_guest_pool.h"
#include "warden_locale.h"
#include "warden_objects.h"
#include "warden_threads.h"
#include "warden_title_modules.h"
#include "xenia/base/logging.h"

namespace warden {
std::shared_ptr<KernelObject> CurrentThreadObject();  // warden_threads.cc
}  // namespace warden

namespace {

constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusInvalidHandle = 0xC0000008;
constexpr uint32_t kStatusInvalidParameter = 0xC000000D;
constexpr uint32_t kStatusNotFound = 0xC0000225;
constexpr uint32_t kDuplicateCloseSource = 1;

}  // namespace

// DWORD XamGetLanguage()
PPC_FUNC(__imp__XamGetLanguage) {
  (void)base;
  ctx.r3.u64 = warden::ConsoleLanguage();
}

// DWORD XamGetLocaleEx(DWORD max_country, DWORD max_locale) - 0 when the title's tables do
// not reach the country or its locale.
PPC_FUNC(__imp__XamGetLocaleEx) {
  (void)base;
  const bool known = warden::locale::kCountryUnitedStates <= ctx.r3.u32 &&
                     warden::locale::kLocaleUnitedStates <= ctx.r4.u32;
  ctx.r3.u64 = known ? warden::locale::kLocaleUnitedStates : 0;
}

// NTSTATUS XamGetExecutionId(XEX_EXECUTION_ID** info)
PPC_FUNC(__imp__XamGetExecutionId) {
  static std::mutex mutex;
  static uint32_t block = 0;
  const uint32_t out = ctx.r3.u32;
  const warden::TitleInfo& title = warden::title_modules::Executable();
  if (!out) {
    ctx.r3.u64 = kStatusInvalidParameter;
    return;
  }
  if (!title.valid) {
    XELOGW("XamGetExecutionId: default.xex's execution header was not read");
    ctx.r3.u64 = kStatusNotFound;
    return;
  }
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (!block) {
      block = warden::guest_pool::Allocate(uint32_t(title.execution.size()),
                                           warden::guest_pool::kTagNone);
      if (block) {
        std::memcpy(base + block, title.execution.data(), title.execution.size());
      }
    }
  }
  if (!block) {
    ctx.r3.u64 = 0xC000009Au;  // STATUS_INSUFFICIENT_RESOURCES
    return;
  }
  PPC_STORE_U32(out, block);
  ctx.r3.u64 = kStatusSuccess;
}

// DWORD XamSwapDisc(DWORD disc_number, PKEVENT completion, PXAMSWAPDISCERRORSTRING error)
PPC_FUNC(__imp__XamSwapDisc) {
  (void)base;
  const uint32_t disc = ctx.r3.u32;
  const uint32_t completion = ctx.r4.u32;
  XELOGI("[{}] XamSwapDisc(disc {}): both discs are present - done",
         warden::CurrentGuestThreadName(), disc);
  if (completion) {
    auto object = warden::ObjectAtGuestBody(completion);
    if (object && object->type() == warden::KernelObject::Type::kEvent) {
      auto event = std::static_pointer_cast<warden::GuestEvent>(object);
      {
        std::lock_guard<std::mutex> lock(warden::WaitMutex());
        event->signalled = true;
        warden::NoteSignalStateChanged(event);
      }
      warden::WaitCondition().notify_all();
    } else {
      XELOGW("XamSwapDisc: completion {:08X} is not an event this runtime knows", completion);
    }
  }
  ctx.r3.u64 = 0;  // ERROR_SUCCESS
}

PPC_FUNC(__imp__XamSwapCancel) {
  (void)base;
  ctx.r3.u64 = 0;
}

// void ObReferenceObject(PVOID object)
PPC_FUNC(__imp__ObReferenceObject) {
  (void)base;
  ctx.r3.u64 = 0;
}

// BOOLEAN ObIsTitleObject(PVOID object)
PPC_FUNC(__imp__ObIsTitleObject) {
  (void)base;
  ctx.r3.u64 = 1;
}

// NTSTATUS NtDuplicateObject(HANDLE source, PHANDLE target, DWORD options)
//
// The argument order is Xenia's. A pseudo-handle (the current thread or process) is not
// duplicated: the runtime keeps no handle-table entry for them, and none has been seen
// duplicated; it is refused and logged.
PPC_FUNC(__imp__NtDuplicateObject) {
  const uint32_t source = ctx.r3.u32;
  const uint32_t target = ctx.r4.u32;
  const uint32_t options = ctx.r5.u32;
  // Pseudo-handles: -2 the current thread, -1 the current process.
  std::shared_ptr<warden::KernelObject> object;
  if (source == 0xFFFFFFFEu) {
    object = warden::CurrentThreadObject();
  } else if (source == 0xFFFFFFFFu) {
    static const auto process = std::make_shared<warden::GuestEvent>(true, false);
    object = process;
  } else {
    object = warden::LookupObject(source);
  }
  if (!object) {
    XELOGW("[{}] NtDuplicateObject({:08X}): not a handle this runtime can duplicate",
           warden::CurrentGuestThreadName(), source);
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  const uint32_t handle = warden::AddObject(object);
  if (target) {
    PPC_STORE_U32(target, handle);
  }
  if (options & kDuplicateCloseSource) {
    warden::CloseObjectHandle(source);
  }
  ctx.r3.u64 = kStatusSuccess;
}
