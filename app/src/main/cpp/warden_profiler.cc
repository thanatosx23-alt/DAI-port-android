// DAI_PROFILE=<microseconds> (a diagnostic): a sampling profiler for the thread that
// calls StartThreadProfiler - the game's main thread. A timer on that thread's own CPU
// clock interrupts it every N microseconds of CPU time it uses; the handler keeps the
// interrupted pc and lr. Every 10 s a report names the game's functions the samples fell
// in (the game library's exported symbols, read from its file) with their share, and
// for the busiest, the functions they were called from.
#include "warden_profiler.h"

#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "xenia/base/logging.h"

namespace warden {
namespace {

constexpr uint32_t kRing = 1u << 16;
struct Sample {
  uintptr_t pc;
  uintptr_t lr;
};
Sample g_ring[kRing];
std::atomic<uint32_t> g_head{0};

void OnProfileSignal(int, siginfo_t*, void* context) {
  const auto* uc = static_cast<const ucontext_t*>(context);
  const uint32_t at = g_head.load(std::memory_order_relaxed);
  g_ring[at & (kRing - 1)] = {uintptr_t(uc->uc_mcontext.pc),
                              uintptr_t(uc->uc_mcontext.regs[30])};
  g_head.store(at + 1, std::memory_order_release);
}

// The game library's functions, from its file's .dynsym: address (relative to the
// library's load base), size, name.
struct Symbol {
  uintptr_t start;
  uintptr_t size;
  std::string name;
};

struct Library {
  std::string path;
  uintptr_t base = 0;
  std::vector<Symbol> symbols;  // sorted by start
};

bool LoadSymbols(Library& library) {
  const int fd = open(library.path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return false;
  }
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size < off_t(sizeof(Elf64_Ehdr))) {
    close(fd);
    return false;
  }
  void* map = mmap(nullptr, size_t(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (map == MAP_FAILED) {
    return false;
  }
  const auto* bytes = static_cast<const uint8_t*>(map);
  const auto* header = reinterpret_cast<const Elf64_Ehdr*>(bytes);
  bool ok = false;
  if (std::memcmp(header->e_ident, ELFMAG, SELFMAG) == 0 && header->e_shoff &&
      header->e_shoff + uint64_t(header->e_shnum) * sizeof(Elf64_Shdr) <= uint64_t(st.st_size)) {
    const auto* sections = reinterpret_cast<const Elf64_Shdr*>(bytes + header->e_shoff);
    for (int i = 0; i < header->e_shnum; ++i) {
      // .symtab if the library kept one, else .dynsym; both list the functions.
      if (sections[i].sh_type != SHT_DYNSYM && sections[i].sh_type != SHT_SYMTAB) {
        continue;
      }
      const Elf64_Shdr& strings = sections[sections[i].sh_link];
      const auto* symbols = reinterpret_cast<const Elf64_Sym*>(bytes + sections[i].sh_offset);
      const size_t count = sections[i].sh_size / sizeof(Elf64_Sym);
      for (size_t s = 0; s < count; ++s) {
        if (ELF64_ST_TYPE(symbols[s].st_info) != STT_FUNC || !symbols[s].st_value) {
          continue;
        }
        library.symbols.push_back(
            {uintptr_t(symbols[s].st_value), uintptr_t(symbols[s].st_size),
             reinterpret_cast<const char*>(bytes + strings.sh_offset + symbols[s].st_name)});
      }
      ok = true;
    }
  }
  munmap(map, size_t(st.st_size));
  // Weak aliases and their strong names share an address: one name per address is
  // enough, the shortest (the plain sub_ name rather than an __imp__ one).
  std::sort(library.symbols.begin(), library.symbols.end(),
            [](const Symbol& a, const Symbol& b) {
              return a.start != b.start ? a.start < b.start : a.name.size() < b.name.size();
            });
  library.symbols.erase(std::unique(library.symbols.begin(), library.symbols.end(),
                                    [](const Symbol& a, const Symbol& b) {
                                      return a.start == b.start;
                                    }),
                        library.symbols.end());
  return ok && !library.symbols.empty();
}

std::vector<Library> g_libraries;

// A name for a pc: the game function it is in, else the library and offset.
std::string NameOf(uintptr_t pc) {
  if (!pc) {
    return "-";
  }
  Dl_info info{};
  if (!dladdr(reinterpret_cast<void*>(pc), &info) || !info.dli_fbase || !info.dli_fname) {
    return fmt::format("{:X}", pc);
  }
  const uintptr_t base = reinterpret_cast<uintptr_t>(info.dli_fbase);
  const char* slash = std::strrchr(info.dli_fname, '/');
  const std::string file = slash ? slash + 1 : info.dli_fname;
  Library* library = nullptr;
  for (Library& known : g_libraries) {
    if (known.base == base) {
      library = &known;
      break;
    }
  }
  if (!library) {
    g_libraries.push_back({info.dli_fname, base, {}});
    library = &g_libraries.back();
    if (!LoadSymbols(*library)) {
      XELOGW("profile: no symbols read from {}", info.dli_fname);
    }
  }
  const uintptr_t offset = pc - base;
  auto it = std::upper_bound(library->symbols.begin(), library->symbols.end(), offset,
                             [](uintptr_t value, const Symbol& symbol) {
                               return value < symbol.start;
                             });
  if (it != library->symbols.begin()) {
    --it;
    if (!it->size || offset < it->start + it->size) {
      return it->name;
    }
  }
  return fmt::format("{}+{:X}", file, offset);
}

void ReportLoop(uint32_t interval_us) {
  std::unordered_map<uintptr_t, std::string> names;
  auto name = [&](uintptr_t pc) -> const std::string& {
    auto it = names.find(pc);
    if (it == names.end()) {
      it = names.emplace(pc, NameOf(pc)).first;
    }
    return it->second;
  };
  uint32_t tail = 0;
  for (;;) {
    std::this_thread::sleep_for(std::chrono::seconds(10));
    const uint32_t head = g_head.load(std::memory_order_acquire);
    uint32_t count = head - tail;
    if (count > kRing) {
      tail = head - kRing;
      count = kRing;
    }
    if (!count) {
      continue;
    }
    std::map<std::string, uint32_t> self;
    std::map<std::string, std::map<std::string, uint32_t>> callers;
    for (uint32_t i = tail; i != head; ++i) {
      const Sample sample = g_ring[i & (kRing - 1)];
      const std::string& function = name(sample.pc);
      ++self[function];
      ++callers[function][name(sample.lr)];
    }
    tail = head;
    std::vector<std::pair<uint32_t, std::string>> rows;
    for (const auto& entry : self) {
      rows.push_back({entry.second, entry.first});
    }
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
      return a.first > b.first;
    });
    std::string line = fmt::format("profile: main thread, {} samples ({} us of its CPU each):",
                                   count, interval_us);
    for (size_t i = 0; i < rows.size() && i < 40; ++i) {
      line += fmt::format(" [{} {:.1f}%]", rows[i].second, 100.0 * rows[i].first / count);
    }
    XELOGI("{}", line);
    for (size_t i = 0; i < rows.size() && i < 12; ++i) {
      std::vector<std::pair<uint32_t, std::string>> from;
      for (const auto& entry : callers[rows[i].second]) {
        from.push_back({entry.second, entry.first});
      }
      std::sort(from.begin(), from.end(), [](const auto& a, const auto& b) {
        return a.first > b.first;
      });
      std::string calls = fmt::format("profile:   {} ({:.1f}%) lr in:", rows[i].second,
                                      100.0 * rows[i].first / count);
      for (size_t f = 0; f < from.size() && f < 5; ++f) {
        calls += fmt::format(" [{} {}]", from[f].second, from[f].first);
      }
      XELOGI("{}", calls);
    }
  }
}

}  // namespace

void StartThreadProfiler() {
  const char* value = getenv("DAI_PROFILE");
  const long interval_us = value ? std::strtol(value, nullptr, 0) : 0;
  if (interval_us <= 0) {
    return;
  }
  static bool started = false;
  if (started) {
    return;
  }
  started = true;
  struct sigaction action {};
  action.sa_sigaction = OnProfileSignal;
  action.sa_flags = SA_SIGINFO | SA_RESTART;
  sigemptyset(&action.sa_mask);
  if (sigaction(SIGPROF, &action, nullptr) != 0) {
    XELOGW("profile: no SIGPROF handler");
    return;
  }
  clockid_t clock;
  if (pthread_getcpuclockid(pthread_self(), &clock) != 0) {
    XELOGW("profile: no CPU clock for this thread");
    return;
  }
  sigevent event{};
  event.sigev_notify = SIGEV_THREAD_ID;
  event.sigev_signo = SIGPROF;
  event.sigev_notify_thread_id = pid_t(syscall(SYS_gettid));
  timer_t timer;
  if (timer_create(clock, &event, &timer) != 0) {
    XELOGW("profile: timer_create failed: {}", std::strerror(errno));
    return;
  }
  itimerspec spec{};
  spec.it_interval.tv_sec = interval_us / 1000000;
  spec.it_interval.tv_nsec = (interval_us % 1000000) * 1000;
  spec.it_value = spec.it_interval;
  timer_settime(timer, 0, &spec, nullptr);
  XELOGI("profile: sampling this thread every {} us of its CPU time", interval_us);
  std::thread(ReportLoop, uint32_t(interval_us)).detach();
}

}  // namespace warden
