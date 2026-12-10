// DA3.Main's own heap (a dlmalloc-style mspace, entry points at 84357670..84357A80)
// seen from outside, for the level-load crash: a bundle op object at a heap address
// was used after its memory went back to the heap.
//
// DAI_HOST_HEAPCHECK=1 wraps the mspace's entry points. Every pointer freed through
// them is remembered until an allocation hands it out again; a second free of it
// before that is reported as a double free, with both freers' guest call chains. An
// allocation that returns a pointer still live is reported too. Reports stop after
// DAI_HOST_HEAPCHECK_MAX (default 40).
//
// DAI_HOST_HEAP_WATCH=<hex start>-<hex end>[,...] logs every allocation and free whose
// block overlaps one of the ranges, with its call chain.
//
// The wrappers replace the generated code's weak aliases (PPC_WEAK_FUNC), so calls
// from the game land here first; the real functions are their __imp__ names.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "ppc_context.h"
#include "warden_guest.h"
#include <sys/syscall.h>
#include <unistd.h>

#define DAI_HEAP_FN(addr) \
  extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_##addr); \
  PPC_FUNC(DA3_Main_sub_##addr)

DAI_HEAP_FN(84357670);
DAI_HEAP_FN(843577C8);
DAI_HEAP_FN(84357718);
DAI_HEAP_FN(84357868);
DAI_HEAP_FN(84357918);

namespace {

constexpr int kChain = 12;

struct Chain {
  uint32_t at[kChain] = {};
  long thread = 0;
};

struct Watch {
  bool check = false;
  int max_reports = 40;
  std::vector<std::pair<uint32_t, uint32_t>> ranges;
  std::mutex mutex;
  std::map<uint32_t, Chain> freed;   // pointer -> who freed it last
  struct Live {
    uint32_t size = 0;
    Chain by;
  };
  std::map<uint32_t, Live> live;     // pointer -> chunk size, who allocated it
  int corruptions = 0;
  int reports = 0;
  uint64_t frees = 0, allocs = 0;
};

Watch& W() {
  static Watch* w = [] {
    auto* w = new Watch;
    const char* c = getenv("DAI_HOST_HEAPCHECK");
    w->check = c && *c && strcmp(c, "0") != 0;
    if (const char* m = getenv("DAI_HOST_HEAPCHECK_MAX")) w->max_reports = atoi(m);
    if (const char* r = getenv("DAI_HOST_HEAP_WATCH")) {
      std::string s(r);
      size_t pos = 0;
      while (pos < s.size()) {
        size_t comma = s.find(',', pos);
        std::string item = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        unsigned a = 0, b = 0;
        if (sscanf(item.c_str(), "%x-%x", &a, &b) == 2 && b > a) {
          w->ranges.push_back({a, b});
        } else if (sscanf(item.c_str(), "%x", &a) == 1) {
          w->ranges.push_back({a, a + 4});
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
      }
    }
    if (w->check || !w->ranges.empty()) {
      fprintf(stderr, "dai_host: heapwatch on (check %d, %zu ranges)\n", int(w->check),
              w->ranges.size());
    }
    return w;
  }();
  return *w;
}

uint32_t Load32(uint8_t* base, uint32_t at) {
  const uint8_t* p = base + at;
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

// The chunk size from the header word before the pointer (mask as the mspace does:
// rlwinm 0,2,28).
uint32_t ChunkSize(uint8_t* base, uint32_t p) {
  if (p < 0x10004 || p >= 0xF0000000u) return 0;
  return Load32(base, p - 4) & 0x3FFFFFF8u;
}

Chain Capture(PPCContext& ctx, uint8_t* base) {
  Chain c;
  c.thread = long(syscall(SYS_gettid));
  c.at[0] = uint32_t(ctx.lr);
  uint32_t frame = ctx.r1.u32;
  for (int i = 1; i < kChain; ++i) {
    if (frame < 0x10000 || frame >= 0x7FFF0000u) break;
    const uint32_t up = Load32(base, frame);
    if (up <= frame || up - frame > 0x100000 || up < 8) break;
    c.at[i] = Load32(base, up - 8);
    frame = up;
  }
  return c;
}

void PrintChain(const char* label, const Chain& c) {
  fprintf(stderr, "dai_host: heapwatch   %s thread %ld:", label, c.thread);
  for (uint32_t a : c.at) {
    if (!a) break;
    fprintf(stderr, " %08X", a);
  }
  fprintf(stderr, "\n");
}

bool InRanges(const Watch& w, uint32_t p, uint32_t size) {
  for (const auto& r : w.ranges) {
    if (p < r.second && p + (size ? size : 4) > r.first) return true;
  }
  return false;
}

void DumpBytes(uint8_t* base, uint32_t from, uint32_t count) {
  fprintf(stderr, "dai_host: heapwatch   bytes %08X:", from);
  for (uint32_t i = 0; i < count; i += 4) fprintf(stderr, " %08X", Load32(base, from + i));
  fprintf(stderr, "  \"");
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t ch = base[from + i];
    fputc(ch >= 32 && ch < 127 ? ch : '.', stderr);
  }
  fprintf(stderr, "\"\n");
}

// A live chunk's header no longer says the size it was handed out with: something
// wrote over it. Name the live chunk just below it (the likely overflowing buffer)
// and who allocated both. Caller holds w.mutex.
bool VerifyLocked(Watch& w, uint8_t* base, uint32_t p, const char* when) {
  auto it = w.live.find(p);
  if (it == w.live.end()) return true;
  const uint32_t found = ChunkSize(base, p);
  if (found == it->second.size) return true;
  if (w.corruptions < w.max_reports) {
    ++w.corruptions;
    fprintf(stderr, "dai_host: heapwatch CORRUPT header of live chunk %08X (%s): size %X when "
            "allocated, header now %08X\n", p, when, it->second.size, Load32(base, p - 4));
    PrintChain("allocated by", it->second.by);
    DumpBytes(base, p - 48, 64);
    if (it != w.live.begin()) {
      auto below = std::prev(it);
      fprintf(stderr, "dai_host: heapwatch   live chunk below: %08X size %X (ends %08X)\n",
              below->first, below->second.size, below->first + below->second.size - 8);
      PrintChain("below allocated by", below->second.by);
    }
  }
  w.live.erase(it);
  return false;
}

void SweepLocked(Watch& w, uint8_t* base) {
  std::vector<uint32_t> bad;
  for (const auto& [p, rec] : w.live) {
    if (ChunkSize(base, p) != rec.size) bad.push_back(p);
  }
  for (uint32_t p : bad) VerifyLocked(w, base, p, "sweep");
}

void OnFree(PPCContext& ctx, uint8_t* base, uint32_t heap, uint32_t p, const char* how) {
  Watch& w = W();
  if (!p || (!w.check && w.ranges.empty())) return;
  const uint32_t size = ChunkSize(base, p);
  Chain c = Capture(ctx, base);
  std::lock_guard<std::mutex> lock(w.mutex);
  ++w.frees;
  if (w.frees >= 4096 && (w.frees & (w.frees - 1)) == 0) {
    fprintf(stderr, "dai_host: heapwatch %llu frees, %llu allocs, %zu live, %zu freed tracked\n",
            (unsigned long long)w.frees, (unsigned long long)w.allocs, w.live.size(),
            w.freed.size());
  }
  if (InRanges(w, p, size)) {
    fprintf(stderr, "dai_host: heapwatch %s heap %08X ptr %08X chunk %X head %08X\n", how, heap,
            p, size, Load32(base, p - 4));
    PrintChain("by", c);
  }
  if (!w.check) return;
  auto it = w.freed.find(p);
  if (it != w.freed.end() && w.reports < w.max_reports) {
    ++w.reports;
    fprintf(stderr, "dai_host: heapwatch DOUBLE FREE heap %08X ptr %08X chunk %X (%s)\n", heap, p,
            size, how);
    PrintChain("now", c);
    PrintChain("before", it->second);
  }
  auto mine = w.live.find(p);
  if (mine != w.live.end()) {
    const uint32_t next = p + mine->second.size;
    if (VerifyLocked(w, base, p, "at free")) w.live.erase(p);
    VerifyLocked(w, base, next, "next to a free");
  }
  if ((w.frees & 2047) == 0) SweepLocked(w, base);
  w.freed[p] = c;
}

void OnAlloc(PPCContext& ctx, uint8_t* base, uint32_t heap, uint32_t p, uint32_t request,
             const char* how) {
  Watch& w = W();
  if (!p || (!w.check && w.ranges.empty())) return;
  const uint32_t size = ChunkSize(base, p);
  if ((p & 7) && w.check && strcmp(how, "alloc") != 0) {
    static std::atomic<int> n{0};
    if (n.fetch_add(1) < 40) {
      fprintf(stderr, "dai_host: heapwatch MISALIGNED %s heap %08X -> %08X: request %X\n", how,
              heap, p, request);
      PrintChain("by", Capture(ctx, base));
    }
  }
  std::lock_guard<std::mutex> lock(w.mutex);
  ++w.allocs;
  if (InRanges(w, p, size)) {
    Chain c = Capture(ctx, base);
    fprintf(stderr, "dai_host: heapwatch %s heap %08X ptr %08X chunk %X request %X\n", how, heap,
            p, size, request);
    PrintChain("by", c);
  }
  if (!w.check) return;
  // Everything freed inside the new block is now part of it.
  const uint32_t end = p + (size ? size - 4 : 4);
  w.freed.erase(w.freed.lower_bound(p), w.freed.lower_bound(end));
  auto live = w.live.find(p);
  if (live != w.live.end() && w.reports < w.max_reports) {
    ++w.reports;
    Chain c = Capture(ctx, base);
    fprintf(stderr, "dai_host: heapwatch LIVE AGAIN heap %08X ptr %08X chunk %X (%s): handed out "
            "twice without a free seen\n", heap, p, size, how);
    PrintChain("now", c);
  }
  // Live records inside the new block were freed by a path not wrapped here.
  w.live.erase(w.live.upper_bound(p), w.live.lower_bound(end));
  {
    auto above = w.live.upper_bound(p);
    if (above != w.live.end()) VerifyLocked(w, base, above->first, "next to an alloc");
  }
  Watch::Live rec;
  rec.size = size;
  rec.by = Capture(ctx, base);
  w.live[p] = rec;
}

}  // namespace

// void* alloc_small(mspace, size, flags)
PPC_FUNC(DA3_Main_sub_84357670) {
  const uint32_t heap = ctx.r3.u32, request = ctx.r4.u32, a5 = ctx.r5.u32;
  __imp__DA3_Main_sub_84357670(ctx, base);
  if ((ctx.r3.u32 & 7) && W().check) {
    fprintf(stderr, "dai_host: heapwatch MISALIGNED alloc_small heap %08X -> %08X: size %X flags %X\n",
            heap, ctx.r3.u32, request, a5);
    PrintChain("by", Capture(ctx, base));
  }
  OnAlloc(ctx, base, heap, ctx.r3.u32, request, "alloc");
}

// void* alloc(mspace, size, align, ..., flags)
PPC_FUNC(DA3_Main_sub_843577C8) {
  const uint32_t heap = ctx.r3.u32, request = ctx.r4.u32;
  const uint32_t a5 = ctx.r5.u32, a6 = ctx.r6.u32, a7 = ctx.r7.u32;
  __imp__DA3_Main_sub_843577C8(ctx, base);
  if ((ctx.r3.u32 & 7) && W().check) {
    static std::atomic<int> n{0};
    if (n.fetch_add(1) < 40) {
      fprintf(stderr, "dai_host: heapwatch MISALIGNED alloc heap %08X -> %08X: size %X align %X "
              "offset %X flags %X\n", heap, ctx.r3.u32, request, a5, a6, a7);
      PrintChain("by", Capture(ctx, base));
    }
  }
  OnAlloc(ctx, base, heap, ctx.r3.u32, request, "alloc");
}

// void free(mspace, ptr)
PPC_FUNC(DA3_Main_sub_84357718) {
  OnFree(ctx, base, ctx.r3.u32, ctx.r4.u32, "free");
  __imp__DA3_Main_sub_84357718(ctx, base);
}

// void* realloc(mspace, ptr, size, ...)
PPC_FUNC(DA3_Main_sub_84357868) {
  const uint32_t heap = ctx.r3.u32, old = ctx.r4.u32, request = ctx.r5.u32;
  const uint32_t old_size = old ? ChunkSize(base, old) : 0;
  Watch& w = W();
  const bool tracked = w.check || !w.ranges.empty();
  Chain before;
  if (tracked && old) before = Capture(ctx, base);
  __imp__DA3_Main_sub_84357868(ctx, base);
  const uint32_t p = ctx.r3.u32;
  if (!tracked) return;
  if (old && p != old) {
    std::lock_guard<std::mutex> lock(w.mutex);
    if (InRanges(w, old, old_size)) {
      fprintf(stderr, "dai_host: heapwatch realloc-moved-from heap %08X ptr %08X chunk %X to %08X\n",
              heap, old, old_size, p);
      PrintChain("by", before);
    }
    if (w.check && p) {
      w.live.erase(old);
      w.freed[old] = before;
    }
  }
  if (p && p != old) OnAlloc(ctx, base, heap, p, request, "realloc");
  if (p && p == old && w.check) {
    std::lock_guard<std::mutex> lock(w.mutex);
    auto it = w.live.find(p);
    if (it != w.live.end()) it->second.size = ChunkSize(base, p);
  }
}

// void* calloc(mspace, n, size, ...)
PPC_FUNC(DA3_Main_sub_84357918) {
  const uint32_t heap = ctx.r3.u32, request = ctx.r4.u32 * ctx.r5.u32;
  __imp__DA3_Main_sub_84357918(ctx, base);
  OnAlloc(ctx, base, heap, ctx.r3.u32, request, "calloc");
}

// ---------------------------------------------------------------- bundle ops
//
// The level-load crash: DA3.Main destroys a bundle op (83548EA8, from the slot
// flush 835490C8) while the loader still has it as the active op of one of its
// priority queues (loader + prio*1536: op at +5884), then builds a new op at the
// same address. DAI_HOST_OPWATCH=1 logs every op destroy, whether a queue still
// holds it, and every change of a queue's active op. DAI_HOST_DEFER_OP_DESTROY=<ms>
// makes a destroy of a still-queued op wait up to that long for the loader to let
// go of it first.

DAI_HEAP_FN(83572130);
DAI_HEAP_FN(83548EA8);

namespace {

constexpr int kLoaderQueues = 16;
constexpr uint32_t kQueueStride = 1536, kQueueOp = 5884, kQueueActive = 5876;

struct OpWatch {
  bool on = false;
  int defer_ms = 0;
  std::atomic<uint32_t> loader{0};
  uint32_t last_op[kLoaderQueues] = {};
  std::mutex mutex;
};

OpWatch& O() {
  static OpWatch* o = [] {
    auto* o = new OpWatch;
    const char* v = getenv("DAI_HOST_OPWATCH");
    o->on = v && *v && strcmp(v, "0") != 0;
    if (const char* d = getenv("DAI_HOST_DEFER_OP_DESTROY")) o->defer_ms = atoi(d);
    if (o->defer_ms > 0) o->on = true;
    if (o->on) fprintf(stderr, "dai_host: opwatch on (defer %d ms)\n", o->defer_ms);
    return o;
  }();
  return *o;
}

int QueueHolding(uint8_t* base, uint32_t loader, uint32_t op) {
  if (!loader || !op) return -1;
  for (int p = 0; p < kLoaderQueues; ++p) {
    if (Load32(base, loader + p * kQueueStride + kQueueOp) == op) return p;
  }
  return -1;
}

}  // namespace

// int loader_stage(loader, prio, flags)
PPC_FUNC(DA3_Main_sub_83572130) {
  OpWatch& o = O();
  if (o.on) {
    const uint32_t loader = ctx.r3.u32, prio = ctx.r4.u32;
    o.loader.store(loader, std::memory_order_relaxed);
    if (prio < kLoaderQueues) {
      const uint32_t op = Load32(base, loader + prio * kQueueStride + kQueueOp);
      std::lock_guard<std::mutex> lock(o.mutex);
      if (op != o.last_op[prio]) {
        o.last_op[prio] = op;
        fprintf(stderr, "dai_host: opwatch loader %08X queue %u now runs op %08X (thread %ld)\n",
                loader, prio, op, long(syscall(SYS_gettid)));
      }
      // The stage builds a hash of the bundle's entries: count at [[queue+1164]+16].
      const uint32_t q = loader + prio * kQueueStride + 4736 + 1136;
      // If [q+20] is 0 the stage first copies 48 bytes from queue+500 over q+20.
      const uint32_t src = loader + prio * kQueueStride + 4736 + 304 + 196;
      const uint32_t h = Load32(base, q + 20) ? Load32(base, q + 28) : Load32(base, src + 8);
      if (h >= 0x10000 && h < 0x80000000u) {
        const uint32_t count = Load32(base, h + 16);
        static std::atomic<int> told{0};
        if (count > 0x100000 && told.fetch_add(1) < 5) {
          fprintf(stderr, "dai_host: opwatch BAD COUNT %X at %08X (header %08X, queue state %08X, op %08X)\n",
                  count, h + 16, h, q, op);
          DumpBytes(base, h - 32, 64);
          DumpBytes(base, h + 32, 64);
          DumpBytes(base, q, 64);
          DumpBytes(base, q + 64, 64);
          DumpBytes(base, loader + prio * kQueueStride + 4736 + 304 + 196, 48);
          Watch& w = W();
          std::lock_guard<std::mutex> hl(w.mutex);
          auto it = w.live.upper_bound(h);
          if (it != w.live.begin()) {
            --it;
            fprintf(stderr, "dai_host: opwatch   header lies %s live chunk %08X size %X\n",
                    h < it->first + it->second.size ? "in" : "past", it->first, it->second.size);
            PrintChain("allocated by", it->second.by);
          }
          auto f = w.freed.upper_bound(h);
          if (f != w.freed.begin()) {
            --f;
            fprintf(stderr, "dai_host: opwatch   nearest freed pointer below: %08X\n", f->first);
            PrintChain("freed by", f->second);
          }
        }
      }
    }
  }
  __imp__DA3_Main_sub_83572130(ctx, base);
}

// void op_destroy(allocator, op)
PPC_FUNC(DA3_Main_sub_83548EA8) {
  OpWatch& o = O();
  if (o.on && ctx.r4.u32) {
    const uint32_t op = ctx.r4.u32;
    const uint32_t loader = o.loader.load(std::memory_order_relaxed);
    int q = QueueHolding(base, loader, op);
    Chain c = Capture(ctx, base);
    fprintf(stderr, "dai_host: opwatch destroy op %08X%s", op,
            q >= 0 ? " WHILE QUEUED" : "");
    if (q >= 0) {
      fprintf(stderr, " in queue %d (active %08X)", q,
              Load32(base, loader + q * kQueueStride + kQueueActive));
    }
    fprintf(stderr, "\n");
    PrintChain("by", c);
    if (q >= 0 && o.defer_ms > 0) {
      int waited = 0;
      while (waited < o.defer_ms && QueueHolding(base, loader, op) >= 0) {
        usleep(1000);
        ++waited;
      }
      fprintf(stderr, "dai_host: opwatch destroy op %08X waited %d ms: %s\n", op, waited,
              QueueHolding(base, loader, op) >= 0 ? "still queued, destroying anyway"
                                                   : "queue let go");
    }
  }
  __imp__DA3_Main_sub_83548EA8(ctx, base);
}

// ---------------------------------------------------------------- loader runs
//
// Run 23: two job threads freed the same loader data through the same stage
// functions, as if the loader's state machine (83543C50, run by the loader job
// 83543D68 or inline by 83544140) ran twice at once on one loader. With
// DAI_HOST_OPWATCH=1 a second entry while one is in progress is reported with both
// call chains; DAI_HOST_LOADER_SERIAL=1 also makes the second one wait its turn.

DAI_HEAP_FN(83543C50);

namespace {

struct LoaderRun {
  std::recursive_mutex serial;
  std::mutex state;
  int inside = 0;
  long thread = 0;
  Chain entry;
};

struct LoaderRuns {
  bool serial = false;
  std::mutex mutex;
  std::map<uint32_t, LoaderRun*> runs;
  std::atomic<int> reports{0};
  LoaderRun& For(uint32_t loader) {
    std::lock_guard<std::mutex> lock(mutex);
    auto& r = runs[loader];
    if (!r) r = new LoaderRun;
    return *r;
  }
};

LoaderRuns& L() {
  static LoaderRuns* l = [] {
    auto* l = new LoaderRuns;
    const char* s = getenv("DAI_HOST_LOADER_SERIAL");
    l->serial = s && *s && strcmp(s, "0") != 0;
    if (l->serial) fprintf(stderr, "dai_host: loader state machine runs one at a time per loader\n");
    return l;
  }();
  return *l;
}

}  // namespace

// void loader_run(loader, budget)
PPC_FUNC(DA3_Main_sub_83543C50) {
  OpWatch& o = O();
  LoaderRuns& l = L();
  if (!o.on && !l.serial) {
    __imp__DA3_Main_sub_83543C50(ctx, base);
    return;
  }
  const uint32_t loader = ctx.r3.u32;
  LoaderRun& run = l.For(loader);
  const long me = long(syscall(SYS_gettid));
  Chain c = Capture(ctx, base);
  {
    std::lock_guard<std::mutex> lock(run.state);
    if (run.inside > 0 && l.reports.fetch_add(1) < 20) {
      fprintf(stderr, "dai_host: opwatch LOADER RUN AGAIN loader %08X: thread %ld enters while "
              "thread %ld is inside (%d deep)%s\n", loader, me, run.thread, run.inside,
              run.thread == me ? " - same thread, re-entered" : "");
      PrintChain("now", c);
      PrintChain("inside since", run.entry);
    }
  }
  if (l.serial) run.serial.lock();
  {
    std::lock_guard<std::mutex> lock(run.state);
    if (run.inside++ == 0) {
      run.thread = me;
      run.entry = c;
    }
  }
  __imp__DA3_Main_sub_83543C50(ctx, base);
  {
    std::lock_guard<std::mutex> lock(run.state);
    --run.inside;
  }
  if (l.serial) run.serial.unlock();
}

// ---------------------------------------------------------------- copies
//
// Run 24: resource-name text was copied over live chunk headers. With
// DAI_HOST_HEAPCHECK=2 the CRT's memcpy (844F0830) and memmove (844F0D60) check
// their destination against the live chunks: a copy that runs past the end of the
// chunk it starts in, or across a live chunk's header, is reported with its call
// chain and the start of what it copied.

DAI_HEAP_FN(844F0830);
DAI_HEAP_FN(844F0D60);

namespace {

bool CopyCheckOn() {
  static const bool on = [] {
    const char* c = getenv("DAI_HOST_HEAPCHECK");
    return c && atoi(c) >= 2;
  }();
  return on;
}

void CheckCopy(PPCContext& ctx, uint8_t* base, const char* what) {
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, n = ctx.r5.u32;
  if (!n || dst < 0x40000000u || dst >= 0x80000000u) return;
  Watch& w = W();
  std::lock_guard<std::mutex> lock(w.mutex);
  if (w.live.empty()) return;
  const uint64_t end = uint64_t(dst) + n;
  uint32_t chunk = 0, usable_end = 0, header = 0;
  auto above = w.live.upper_bound(dst);
  if (above != w.live.begin()) {
    auto in = std::prev(above);
    const uint32_t limit = in->first + in->second.size - 4;
    if (dst >= in->first && dst < limit && end > limit) {
      chunk = in->first;
      usable_end = limit;
    }
  }
  if (!chunk && above != w.live.end() && dst < above->first - 4 && end > above->first - 4) {
    header = above->first;
  }
  if (!chunk && !header) return;
  if (w.reports >= w.max_reports) return;
  ++w.reports;
  Chain c = Capture(ctx, base);
  if (chunk) {
    fprintf(stderr, "dai_host: heapwatch OVERFLOW %s %08X <- %08X, %X bytes: runs %X bytes past "
            "live chunk %08X (usable to %08X)\n", what, dst, src, n, uint32_t(end - usable_end),
            chunk, usable_end);
    PrintChain("chunk allocated by", w.live[chunk].by);
  } else {
    fprintf(stderr, "dai_host: heapwatch OVERFLOW %s %08X <- %08X, %X bytes: covers the header of "
            "live chunk %08X\n", what, dst, src, n, header);
  }
  PrintChain("copy by", c);
  if (src >= 0x10000 && src < 0xF0000000u) DumpBytes(base, src, n < 48 ? ((n + 3) & ~3u) : 48);
}

}  // namespace

PPC_FUNC(DA3_Main_sub_844F0830) {
  if (CopyCheckOn()) CheckCopy(ctx, base, "memcpy");
  __imp__DA3_Main_sub_844F0830(ctx, base);
}

PPC_FUNC(DA3_Main_sub_844F0D60) {
  if (CopyCheckOn()) CheckCopy(ctx, base, "memmove");
  __imp__DA3_Main_sub_844F0D60(ctx, base);
}

// ---------------------------------------------------------------- race watch
//
// Run 28: two job threads freed garbage through the loader's hash tables (rehash
// 8356D5E8 and 8356B980) at the same moment, just before the heap handed out odd
// blocks. With DAI_HOST_RACEWATCH=1 each function below reports when a thread
// enters it for an object (r3) that another thread is still inside any of them for.

namespace {

struct RaceWatch {
  bool on = false;
  std::mutex mutex;
  struct Inside {
    long thread = 0;
    uint32_t fn = 0;
    int depth = 0;
    Chain entry;
  };
  std::map<uint32_t, Inside> inside;  // object -> who is in it
  std::atomic<int> reports{0};
};

RaceWatch& R() {
  static RaceWatch* r = [] {
    auto* r = new RaceWatch;
    const char* s = getenv("DAI_HOST_RACEWATCH");
    r->on = s && *s && strcmp(s, "0") != 0;
    if (r->on) fprintf(stderr, "dai_host: racewatch on\n");
    return r;
  }();
  return *r;
}

bool RaceEnter(PPCContext& ctx, uint8_t* base, uint32_t fn) {
  RaceWatch& r = R();
  if (!r.on) return false;
  const uint32_t obj = ctx.r3.u32;
  const long me = long(syscall(SYS_gettid));
  Chain c = Capture(ctx, base);
  std::lock_guard<std::mutex> lock(r.mutex);
  auto& in = r.inside[obj];
  if (in.depth > 0 && in.thread != me) {
    if (r.reports.fetch_add(1) < 30) {
      fprintf(stderr, "dai_host: racewatch SHARED object %08X: thread %ld enters %08X while "
              "thread %ld is inside %08X\n", obj, me, fn, in.thread, in.fn);
      PrintChain("now", c);
      PrintChain("inside since", in.entry);
    }
    return false;  // don't track the second one
  }
  if (in.depth++ == 0) {
    in.thread = me;
    in.fn = fn;
    in.entry = c;
  }
  return true;
}

void RaceLeave(uint32_t obj) {
  RaceWatch& r = R();
  std::lock_guard<std::mutex> lock(r.mutex);
  auto it = r.inside.find(obj);
  if (it != r.inside.end() && --it->second.depth <= 0) r.inside.erase(it);
}

}  // namespace

#define DAI_RACE_FN(addr)                                   \
  extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_##addr); \
  PPC_FUNC(DA3_Main_sub_##addr) {                           \
    const uint32_t obj = ctx.r3.u32;                        \
    const bool tracked = RaceEnter(ctx, base, 0x##addr);    \
    __imp__DA3_Main_sub_##addr(ctx, base);                  \
    if (tracked) RaceLeave(obj);                            \
  }

DAI_RACE_FN(8356D5E8)
DAI_RACE_FN(83571C48)
DAI_RACE_FN(8356B980)
DAI_RACE_FN(83574D40)
DAI_RACE_FN(835773A8)
DAI_RACE_FN(83576588)
