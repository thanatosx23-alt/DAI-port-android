// Guest threads and the dispatcher imports. See warden_threads.cc.
#ifndef WARDEN_THREADS_H_
#define WARDEN_THREADS_H_

#include <cstdint>
#include <string>
#include <string_view>

namespace warden {

// Records the name the title gave the calling guest thread (through the MSVC
// thread-naming exception), for the log and the host thread's own name.
void NameCurrentGuestThread(std::string_view name);

// The calling guest thread's name - the title's, once it has named itself - or "boot"
// for the title's main thread. For logs: Xenia's logger writes from its own thread, so
// logcat's tid never says who called.
std::string CurrentGuestThreadName();

// Starts a guest thread as ExCreateThread does - start_address(start_context), through the
// title's XAPI trampoline when one is given; flags as ExCreateThread's (0x1 suspended,
// 0x80 hand out the KTHREAD). Returns an NTSTATUS; on success *handle_out (if given) is
// the handle, or the KTHREAD with 0x80, and *thread_id_out (if given) the thread id.
uint32_t CreateGuestThread(uint32_t xapi_thread_startup, uint32_t start_address,
                           uint32_t start_context, uint32_t stack_size, uint32_t flags,
                           uint32_t* handle_out, uint32_t* thread_id_out);

// The signals and blocking waits since the last call, one line each, for the report.
void RecentSyncReport(std::string& out);

}  // namespace warden

#endif  // WARDEN_THREADS_H_
