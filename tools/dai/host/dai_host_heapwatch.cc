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

#include <algorithm>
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
#include "warden_objects.h"
#include "warden_threads.h"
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
    uint32_t heap = 0;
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
  if ((p & 3) || p < 0x40000000u || p >= 0x80000000u) {
    static int bad = 0;
    if (bad++ < 10) {
      fprintf(stderr, "dai_host: heapwatch BAD POINTER free heap %08X ptr %08X (%s)\n", heap, p,
              how);
      PrintChain("by", c);
      const uint32_t regs[] = {ctx.r24.u32, ctx.r25.u32, ctx.r26.u32, ctx.r27.u32,
                               ctx.r28.u32, ctx.r29.u32, ctx.r30.u32, ctx.r31.u32};
      for (int i = 0; i < 8; ++i) {
        const uint32_t r = regs[i];
        if (r < 0x40000000u || r >= 0x80000000u) continue;
        fprintf(stderr, "dai_host: heapwatch   r%d = %08X", 24 + i, r);
        auto lv = w.live.upper_bound(r);
        if (lv != w.live.begin()) {
          --lv;
          fprintf(stderr, " %s live chunk %08X size %X", r < lv->first + lv->second.size ? "in" : "past",
                  lv->first, lv->second.size);
        }
        fprintf(stderr, "\n");
        if (lv != w.live.end() && r < lv->first + lv->second.size) PrintChain("  allocated by", lv->second.by);
        auto fr = w.freed.upper_bound(r);
        if (fr != w.freed.begin()) {
          --fr;
          if (r - fr->first < 0x400) {
            fprintf(stderr, "dai_host: heapwatch     freed pointer %08X below it\n", fr->first);
            PrintChain("  freed by", fr->second);
          }
        }
        DumpBytes(base, r & ~15u, 48);
      }
    }
  }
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
  {
    static std::mutex seen_mutex;
    static std::map<uint32_t, uint32_t> seen;  // heap -> lock pointer last reported
    const uint32_t cs = Load32(base, heap + 2276);
    std::lock_guard<std::mutex> lock(seen_mutex);
    auto it = seen.find(heap);
    if (it == seen.end() || it->second != cs) {
      seen[heap] = cs;
      fprintf(stderr, "dai_host: heapwatch heap %08X lock %08X flag %02X\n", heap, cs,
              base[heap + 2143]);
    }
  }
  if (p < 0x10000u || p > 0xFFFF0000u) {
    static int bad = 0;
    if (bad++ < 10) {
      fprintf(stderr, "dai_host: heapwatch BAD ALLOC heap %08X -> %08X request %X (%s)\n", heap, p,
              request, how);
      PrintChain("by", Capture(ctx, base));
      DumpBytes(base, heap, 128);
    }
    return;
  }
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
  // Live records inside the new block were freed by a path not wrapped here - unless
  // another heap owns them: then two heaps hand out the same memory.
  {
    static int overlaps = 0;
    auto first = w.live.upper_bound(p);
    if (first != w.live.begin()) {
      auto below = std::prev(first);
      if (below->first != p && below->first + below->second.size > p) first = below;
    }
    for (auto o = first; o != w.live.end() && o->first < end; ++o) {
      if (o->first == p || o->second.heap == heap || overlaps >= 20) continue;
      ++overlaps;
      fprintf(stderr, "dai_host: heapwatch OVERLAP %s heap %08X -> %08X size %X overlaps live "
              "chunk %08X size %X of heap %08X\n", how, heap, p, size, o->first, o->second.size,
              o->second.heap);
      PrintChain("now", Capture(ctx, base));
      PrintChain("other allocated by", o->second.by);
    }
  }
  w.live.erase(w.live.upper_bound(p), w.live.lower_bound(end));
  {
    auto above = w.live.upper_bound(p);
    if (above != w.live.end()) VerifyLocked(w, base, above->first, "next to an alloc");
  }
  Watch::Live rec;
  rec.size = size;
  rec.heap = heap;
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
thread_local uint32_t t_stage_reader = 0;  // reader being traced by this thread

PPC_FUNC(DA3_Main_sub_83572130) {
  OpWatch& o = O();
  t_stage_reader = 0;
  {
    // The stage copies reader+196..+244 (size, buffer, parsed header H, ...) into
    // the queue when queue+1156 is 0, then clears reader+196/+200. Entered again
    // before the reader has a new bundle, it copies size 0, buffer 0 and the old
    // H, whose buffer is already freed (runs 5, 11, 29).
    static const bool retry = [] {
      const char* s = getenv("DAI_HOST_STALE_BUNDLE_RETRY");
      return s && *s && strcmp(s, "0") != 0;
    }();
    const uint32_t loader = ctx.r3.u32, prio = ctx.r4.u32;
    if (prio < kLoaderQueues) {
      const uint32_t queue = loader + prio * kQueueStride + 4736;
      const uint32_t q = queue + 1136, reader = queue + 304;
      const uint32_t state = Load32(base, reader + 188);
      const bool stale = Load32(base, q + 20) == 0 && Load32(base, reader + 196) == 0 &&
                         Load32(base, reader + 204) != 0;
      if (stale && o.on) t_stage_reader = reader;
      if (stale && state != 1) {
        const uint32_t h = Load32(base, reader + 204);
        static std::atomic<int> seen{0};
        if (seen.fetch_add(1) < 40) {
          fprintf(stderr, "dai_host: stage sees old header %08X ([+16] %08X) loader %08X queue %u: "
                  "reader state %d flags %08X pos %08X%08X done %d (thread %ld)\n", h,
                  Load32(base, h + 16), loader, prio, int32_t(state), Load32(base, reader + 192),
                  Load32(base, reader + 304), Load32(base, reader + 308),
                  int(base[Load32(base, queue + 1144) + 3] & 8), long(syscall(SYS_gettid)));
        }
      }
      if (stale && state != 1 && int32_t(state) >= 0 &&
          // not finished (83565D78), not the other reader mode, and past the
          // start of a bundle (8353B4B0 reads a new size when the position is 0)
          !(base[Load32(base, queue + 1144) + 3] & 8) &&
          !(Load32(base, reader + 192) & 0x20000000u) &&
          (state == 0 || (Load32(base, reader + 304) | Load32(base, reader + 308)) != 0)) {
        static std::atomic<int> told{0};
        if (told.fetch_add(1) < 20) {
          const uint32_t pos_hi = Load32(base, reader + 304), pos_lo = Load32(base, reader + 308);
          fprintf(stderr, "dai_host: STALE BUNDLE loader %08X queue %u: reader state %d flags %08X "
                  "pos %08X%08X old header %08X (thread %ld)%s\n", loader, prio, int32_t(state),
                  Load32(base, reader + 192), pos_hi, pos_lo, Load32(base, reader + 204),
                  long(syscall(SYS_gettid)), retry ? " - retrying later" : "");
          PrintChain("stage called by", Capture(ctx, base));
        }
        if (retry) {
          ctx.r3.u64 = uint64_t(-1);
          return;
        }
      }
    }
  }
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

void CheckCopyIntoFreedPoolBlock(PPCContext& ctx, uint8_t* base, const char* what);

PPC_FUNC(DA3_Main_sub_844F0830) {
  CheckCopyIntoFreedPoolBlock(ctx, base, "memcpy");
  if (CopyCheckOn()) CheckCopy(ctx, base, "memcpy");
  __imp__DA3_Main_sub_844F0830(ctx, base);
}

PPC_FUNC(DA3_Main_sub_844F0D60) {
  CheckCopyIntoFreedPoolBlock(ctx, base, "memmove");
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

// ---------------------------------------------------------------- blob parse
//
// Runs 5 (cloud) and 29 (PC): the loader stage 83572130 hashes a bundle whose
// header H = [queue+1164] has 0x01000000 at +16 and no blob magic, and spins.
// H comes from 8353D908(out = reader+204, buffer, size, key 'pecm'), which checks
// the magic and fills out[0..36]. With DAI_HOST_OPWATCH=1 every parse is logged.

DAI_HEAP_FN(8353D908) {
  if (!O().on) {
    __imp__DA3_Main_sub_8353D908(ctx, base);
    return;
  }
  const uint32_t out = ctx.r3.u32, buffer = ctx.r4.u32, size = ctx.r5.u32;
  const uint32_t first = Load32(base, buffer);
  __imp__DA3_Main_sub_8353D908(ctx, base);
  const uint32_t h = Load32(base, out);
  fprintf(stderr, "dai_host: opwatch parse blob out %08X buffer %08X size %X first %08X -> %u, "
          "header %08X [+16] %08X (thread %ld)\n", out, buffer, size, first, ctx.r3.u32, h,
          h ? Load32(base, h + 16) : 0, long(syscall(SYS_gettid)));
}

// Trace the stage's reader steps while it runs with an old header (see 83572130).
namespace {
void ReaderLine(uint8_t* base, const char* what, uint32_t reader, int64_t result) {
  fprintf(stderr, "dai_host: stage-trace %s -> %lld: reader state %d flags %08X pos %08X%08X "
          "size %X buffer %08X header %08X sub %d/%d (thread %ld)\n", what, (long long)result,
          int32_t(Load32(base, reader + 188)), Load32(base, reader + 192),
          Load32(base, reader + 304), Load32(base, reader + 308), Load32(base, reader + 196),
          Load32(base, reader + 200), Load32(base, reader + 204),
          int32_t(Load32(base, reader + 264)), int32_t(Load32(base, reader + 456)),
          long(syscall(SYS_gettid)));
}
}  // namespace

#define DAI_TRACE_FN(addr, reg)                                            \
  extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_##addr);   \
  PPC_FUNC(DA3_Main_sub_##addr) {                                          \
    const uint32_t reader = ctx.reg.u32;                                   \
    const bool trace = t_stage_reader && reader == t_stage_reader;         \
    if (trace) ReaderLine(base, "before " #addr, reader, 0);               \
    __imp__DA3_Main_sub_##addr(ctx, base);                                 \
    if (trace) ReaderLine(base, "after " #addr, reader, int32_t(ctx.r3.u32)); \
  }

DAI_TRACE_FN(83568A38, r4)
DAI_TRACE_FN(8353E9A0, r3)
DAI_TRACE_FN(8353B4B0, r3)
DAI_TRACE_FN(8353B538, r3)
DAI_TRACE_FN(83568FF8, r3)
DAI_TRACE_FN(83566088, r3)

// The ring read behind 83568FF8's size read: out = {p1, p2, ?, ?, len1, len2}.
extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_8353EAE8);
PPC_FUNC(DA3_Main_sub_8353EAE8) {
  const uint32_t reader = ctx.r3.u32, out = ctx.r4.u32, want = ctx.r5.u32;
  const bool trace = t_stage_reader && reader == t_stage_reader;
  uint32_t sub[20] = {};
  if (trace) {
    for (int i = 0; i < 20; ++i) sub[i] = Load32(base, reader + 264 + 4 * i);
  }
  __imp__DA3_Main_sub_8353EAE8(ctx, base);
  if (trace) {
    const uint32_t p1 = Load32(base, out), p2 = Load32(base, out + 4);
    const uint32_t l1 = Load32(base, out + 16), l2 = Load32(base, out + 20);
    fprintf(stderr, "dai_host: stage-trace ring read %u -> %d: p1 %08X len %u, p2 %08X len %u; "
            "data %08X\n", want, int32_t(ctx.r3.u32), p1, l1, p2, l2,
            p1 && l1 >= 4 ? Load32(base, p1) : 0);
    fprintf(stderr, "dai_host: stage-trace   substream before:");
    for (int i = 0; i < 20; ++i) fprintf(stderr, " %08X", sub[i]);
    fprintf(stderr, "\n");
    if (p1) DumpBytes(base, p1 & ~15u, 32);
  }
}

// Run 26/27 (cloud): the sorted vector<u32> insert 83570D50(vec, where, value) grows a
// vector whose begin is the text "Xeno". Describe the vector when its fields are bad.
extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_83570D50);
PPC_FUNC(DA3_Main_sub_83570D50) {
  Watch& w = W();
  if (w.check) {
    const uint32_t vec = ctx.r3.u32;
    const uint32_t b = Load32(base, vec), e = Load32(base, vec + 4), cap = Load32(base, vec + 8);
    const bool bad = (b & 3) || (e & 3) || (cap & 3) || e < b || cap < e ||
                     (b && (b < 0x40000000u || b >= 0x80000000u));
    static int told = 0;
    if (bad && told++ < 5) {
      fprintf(stderr, "dai_host: heapwatch BAD VECTOR %08X: begin %08X end %08X cap %08X "
              "alloc %08X (thread %ld)\n", vec, b, e, cap, Load32(base, vec + 12),
              long(syscall(SYS_gettid)));
      PrintChain("insert by", Capture(ctx, base));
      DumpBytes(base, (vec & ~15u) - 64, 160);
      std::lock_guard<std::mutex> lock(w.mutex);
      auto lv = w.live.upper_bound(vec);
      if (lv != w.live.begin()) {
        --lv;
        fprintf(stderr, "dai_host: heapwatch   vector %s live chunk %08X size %X\n",
                vec < lv->first + lv->second.size ? "in" : "past", lv->first, lv->second.size);
        PrintChain("  allocated by", lv->second.by);
        if (vec >= lv->first + lv->second.size) {
          auto nx = std::next(lv);
          if (nx != w.live.end()) {
            fprintf(stderr, "dai_host: heapwatch   next live chunk %08X size %X\n", nx->first,
                    nx->second.size);
          }
        }
      }
      auto fr = w.freed.upper_bound(vec);
      if (fr != w.freed.begin()) {
        --fr;
        fprintf(stderr, "dai_host: heapwatch   freed pointer %08X below it (%X below)\n",
                fr->first, vec - fr->first);
        PrintChain("  freed by", fr->second);
      }
    }
  }
  __imp__DA3_Main_sub_83570D50(ctx, base);
}

// ---------------------------------------------------------------- allocator dispatch
//
// Cloud runs 29-32: bad frees of pointers into a second region (4CA50000+48 MB) that
// the mspace wrappers never see. With DAI_HOST_ALLOCWATCH=1 every allocation and free
// through the allocator dispatch (alloc 8354B4A0, free 8354B550: allocator object
// +4 type 1..11, +8 bit 0 = frees ignored) is tracked by allocator object, and these
// are reported: a block handed out while it overlaps a live block of ANOTHER allocator,
// a free of a pointer no allocator handed out, and a free through the wrong allocator.

namespace {

struct DispatchWatch {
  bool on = false;
  std::mutex mutex;
  struct Block {
    uint32_t size = 0;
    uint32_t allocator = 0;
    Chain by;
  };
  std::map<uint32_t, Block> live;
  std::map<uint32_t, Chain> freed;
  int reports = 0;
};

DispatchWatch& D() {
  static DispatchWatch* d = [] {
    auto* d = new DispatchWatch;
    const char* s = getenv("DAI_HOST_ALLOCWATCH");
    d->on = s && *s && strcmp(s, "0") != 0;
    if (d->on) fprintf(stderr, "dai_host: allocwatch on\n");
    return d;
  }();
  return *d;
}

}  // namespace

extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_8354B4A0);
PPC_FUNC(DA3_Main_sub_8354B4A0) {
  DispatchWatch& d = D();
  const uint32_t allocator = ctx.r3.u32, size = ctx.r4.u32;
  Chain c;
  if (d.on) c = Capture(ctx, base);
  __imp__DA3_Main_sub_8354B4A0(ctx, base);
  if (!d.on) return;
  const uint32_t p = ctx.r3.u32;
  if (!p || !size) return;
  const uint32_t type = Load32(base, allocator + 4);
  if ((p & 3) || p < 0x40000000u || p >= 0x80000000u) {
    static int bad = 0;
    if (bad++ < 20) {
      fprintf(stderr, "dai_host: allocwatch BAD ALLOC allocator %08X (type %u) size %X -> %08X\n",
              allocator, type, size, p);
      PrintChain("by", c);
      DumpBytes(base, allocator, 64);
    }
  }
  std::lock_guard<std::mutex> lock(d.mutex);
  d.freed.erase(d.freed.lower_bound(p), d.freed.lower_bound(p + size));
  auto first = d.live.lower_bound(p);
  if (first != d.live.begin()) {
    auto below = std::prev(first);
    if (below->first + below->second.size > p) first = below;
  }
  for (auto o = first; o != d.live.end() && o->first < p + size;) {
    if (o->second.allocator != allocator && d.reports < 30) {
      ++d.reports;
      fprintf(stderr, "dai_host: allocwatch OVERLAP allocator %08X (type %u) -> %08X size %X "
              "overlaps live %08X size %X of allocator %08X (type %u)\n", allocator, type, p, size,
              o->first, o->second.size, o->second.allocator,
              Load32(base, o->second.allocator + 4));
      PrintChain("now", c);
      PrintChain("other allocated by", o->second.by);
    }
    o = d.live.erase(o);
  }
  DispatchWatch::Block b;
  b.size = size;
  b.allocator = allocator;
  b.by = c;
  d.live[p] = b;
}

extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_8354B550);
PPC_FUNC(DA3_Main_sub_8354B550) {
  DispatchWatch& d = D();
  if (d.on && ctx.r4.u32 && !(Load32(base, ctx.r3.u32 + 8) & 1)) {
    const uint32_t allocator = ctx.r3.u32, p = ctx.r4.u32;
    Chain c = Capture(ctx, base);
    std::lock_guard<std::mutex> lock(d.mutex);
    auto it = d.live.find(p);
    if (it == d.live.end()) {
      if (d.reports < 30) {
        ++d.reports;
        auto fr = d.freed.find(p);
        auto lv = d.live.upper_bound(p);
        fprintf(stderr, "dai_host: allocwatch FREE %s %08X through allocator %08X (type %u)\n",
                fr != d.freed.end() ? "AGAIN of" : "of UNKNOWN", p, allocator,
                Load32(base, allocator + 4));
        PrintChain("now", c);
        if (fr != d.freed.end()) PrintChain("first freed by", fr->second);
        if (lv != d.live.begin()) {
          --lv;
          if (p < lv->first + lv->second.size) {
            fprintf(stderr, "dai_host: allocwatch   inside live %08X size %X of allocator %08X\n",
                    lv->first, lv->second.size, lv->second.allocator);
            PrintChain("  allocated by", lv->second.by);
          }
        }
      }
    } else {
      if (it->second.allocator != allocator && d.reports < 30) {
        ++d.reports;
        fprintf(stderr, "dai_host: allocwatch FREE %08X through allocator %08X (type %u) but "
                "allocated by allocator %08X (type %u)\n", p, allocator,
                Load32(base, allocator + 4), it->second.allocator,
                Load32(base, it->second.allocator + 4));
        PrintChain("now", c);
        PrintChain("allocated by", it->second.by);
      }
      d.live.erase(it);
      d.freed[p] = c;
    }
  }
  __imp__DA3_Main_sub_8354B550(ctx, base);
}

// ---------------------------------------------------------------- small-block pool
//
// Cloud runs 38/41: allocator 84C536D0 (type 4) handed out 02E66781, 00000128,
// 00000007, FFFFFFFF for 8..A8-byte requests while the mspace behind it was fine. Small
// requests go to its small-block pool (allocator + 2384; mode [allocator+4080] 1:
// alloc 83524878(pool, size, align, out), free 83523950(pool, ptr)): 16 KiB pages of
// one block size (the page's first word), 48-byte buckets from pool + 16 with a lock
// at +0, the free list head at +32 (linked through each free block's first word).
// DAI_HOST_POOLWATCH=1 fills freed blocks (after the link word) with 0xFB and checks,
// when the block is handed out again, that the link word and the fill are untouched.

namespace {

struct PoolWatch {
  bool on = false;
  std::mutex mutex;
  struct Freed {
    uint32_t next = 0;
    uint32_t size = 0;
    uint32_t pool = 0;
    Chain by;
  };
  std::map<uint32_t, Freed> freed;
  int reports = 0;
};

PoolWatch& P() {
  static PoolWatch* p = [] {
    auto* p = new PoolWatch;
    const char* s = getenv("DAI_HOST_POOLWATCH");
    p->on = s && *s && strcmp(s, "0") != 0;
    if (p->on) fprintf(stderr, "dai_host: poolwatch on\n");
    return p;
  }();
  return *p;
}

uint32_t PoolBlockSize(uint8_t* base, uint32_t pool, uint32_t p) {
  const uint32_t start = Load32(base, pool), size = Load32(base, pool + 4);
  const uint32_t off = p - start;
  if (off >= size) return 0;
  return Load32(base, start + (off & ~0x3FFFu));
}

}  // namespace

extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_83523950);
PPC_FUNC(DA3_Main_sub_83523950) {
  PoolWatch& w = P();
  const uint32_t pool = ctx.r3.u32, p = ctx.r4.u32;
  uint32_t size = 0;
  Chain c;
  if (w.on && p) {
    c = Capture(ctx, base);
    size = PoolBlockSize(base, pool, p);
    // Fill before the block goes back on the list: until then it is still its owner's.
    if (size >= 8 && size <= 256) memset(base + p + 4, 0xFB, size - 4);
  }
  __imp__DA3_Main_sub_83523950(ctx, base);
  if (!w.on || !p || size < 8 || size > 256) return;
  std::lock_guard<std::mutex> lock(w.mutex);
  PoolWatch::Freed f;
  f.next = Load32(base, p);  // (a pop between the free and here can make this stale)
  f.size = size;
  f.pool = pool;
  f.by = c;
  w.freed[p] = f;
}

extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_83524878);
PPC_FUNC(DA3_Main_sub_83524878) {
  PoolWatch& w = P();
  __imp__DA3_Main_sub_83524878(ctx, base);
  if (!w.on) return;
  const uint32_t p = ctx.r3.u32;
  if (!p) return;
  std::lock_guard<std::mutex> lock(w.mutex);
  auto it = w.freed.find(p);
  const bool bad_address = (p & 3) || p < 0x40000000u || p >= 0x80000000u;
  if (it == w.freed.end()) {
    if (bad_address && w.reports < 30) {
      ++w.reports;
      fprintf(stderr, "dai_host: poolwatch BAD BLOCK %08X handed out (never freed here)\n", p);
      PrintChain("by", Capture(ctx, base));
    }
    return;
  }
  const PoolWatch::Freed f = it->second;
  w.freed.erase(it);
  const uint32_t next = Load32(base, p);
  uint32_t first_bad = 0, bad_count = 0;
  for (uint32_t i = 4; i < f.size; ++i) {
    if (base[p + i] != 0xFB) {
      if (!bad_count) first_bad = i;
      ++bad_count;
    }
  }
  // A page the pool rebuilds links its blocks in order again (next = p + size, or 0).
  // The pool also relinks free blocks; only a link that is no block of this size is bad.
  const bool link_bad = next != f.next && next != 0 &&
                        ((next & 3) || PoolBlockSize(base, f.pool, next) != f.size);
  if ((link_bad || bad_count) && w.reports < 30) {
    ++w.reports;
    fprintf(stderr, "dai_host: poolwatch WRITE AFTER FREE block %08X size %X: link %08X (was %08X), "
            "%u fill bytes changed from +%X\n", p, f.size, next, f.next, bad_count, first_bad);
    PrintChain("freed by", f.by);
    PrintChain("handed out again by", Capture(ctx, base));
    DumpBytes(base, p, f.size < 64 ? 64 : (f.size + 15) & ~15u);
  }
  // fill the block again so that a read of stale data stands out
}

// ---------------------------------------------------------------- small-block pool, mode 2
//
// Mode 2 ([allocator+4080] == 2) keeps a cache (280 B) per thread and pool, found through
// KeTlsGetValue(slot table 84C32328[pool+1136]); 12-byte lists {head, tail, count} at
// cache + 8. Alloc 83525528(pool, size, align, out size) returns the block; free
// 835256D8(pool, ptr) pushes it on the calling thread's list (a full list goes back to
// the pool via 83523DC8). Same fill-and-check as mode 1, plus: a cache must only ever
// be used by one thread ("CACHE SHARED").

namespace {

uint32_t PoolCacheOfThisThread(uint8_t* base, uint32_t pool) {
  const uint32_t tls = warden::CurrentGuestTls();
  if (!tls) return 0;
  const uint32_t index = Load32(base, pool + 1136);
  if (index >= 64) return 0;
  const uint32_t slot = Load32(base, 0x84C32328u + index * 4);
  if (slot >= warden::GuestTlsSlotCount()) return 0;
  return Load32(base, tls + warden::GuestTlsDataSize() + slot * 4);
}

std::map<uint32_t, long>& CacheOwners() {
  static std::map<uint32_t, long> owners;
  return owners;
}

void NoteCache(PPCContext& ctx, uint8_t* base, PoolWatch& w, uint32_t pool, const char* op) {
  const uint32_t cache = PoolCacheOfThisThread(base, pool);
  if (!cache) return;
  const long tid = syscall(SYS_gettid);
  auto [it, added] = CacheOwners().emplace(cache, tid);
  if (added) {
    const uint32_t index = Load32(base, pool + 1136);
    fprintf(stderr, "dai_host: poolwatch cache %08X pool %08X thread %ld (%s) tls %08X slot %u "
            "r13 %08X tls_ptr %08X\n", cache, pool, tid, warden::CurrentGuestThreadName().c_str(),
            warden::CurrentGuestTls(), Load32(base, 0x84C32328u + index * 4), ctx.r13.u32,
            Load32(base, ctx.r13.u32));
  } else if (it->second != tid && w.reports < 30) {
    ++w.reports;
    fprintf(stderr, "dai_host: poolwatch CACHE SHARED %08X pool %08X: thread %ld (%s) %s, "
            "owner thread %ld; tls %08X slot %u r13 %08X\n", cache, pool, tid,
            warden::CurrentGuestThreadName().c_str(), op, it->second, warden::CurrentGuestTls(),
            Load32(base, 0x84C32328u + Load32(base, pool + 1136) * 4), ctx.r13.u32);
    PrintChain("by", Capture(ctx, base));
    it->second = tid;
  }
}

}  // namespace

extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_835256D8);
PPC_FUNC(DA3_Main_sub_835256D8) {
  PoolWatch& w = P();
  const uint32_t pool = ctx.r3.u32, p = ctx.r4.u32;
  uint32_t size = 0;
  Chain c;
  if (w.on && p) {
    c = Capture(ctx, base);
    size = PoolBlockSize(base, pool, p);
    if (size >= 8 && size <= 256) memset(base + p + 4, 0xFB, size - 4);
  }
  __imp__DA3_Main_sub_835256D8(ctx, base);
  if (!w.on || !p || size < 8 || size > 256) return;
  std::lock_guard<std::mutex> lock(w.mutex);
  NoteCache(ctx, base, w, pool, "free");
  PoolWatch::Freed f;
  f.next = Load32(base, p);
  f.size = size;
  f.pool = pool;
  f.by = c;
  auto [it, added] = w.freed.emplace(p, f);
  if (!added) {
    if (w.reports < 30) {
      ++w.reports;
      fprintf(stderr, "dai_host: poolwatch DOUBLE FREE block %08X size %X pool %08X\n", p, size, pool);
      PrintChain("freed before by", it->second.by);
      PrintChain("freed again by", c);
    }
    it->second = f;
  }
}

extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_83525528);
PPC_FUNC(DA3_Main_sub_83525528) {
  PoolWatch& w = P();
  const uint32_t pool = ctx.r3.u32;
  // The list this request pops from, and its head before the call.
  uint32_t entry = 0, head_before = 0, count_before = 0;
  uint8_t cache_before[280];
  uint32_t cache = 0;
  if (w.on) {
    const uint32_t align = ctx.r5.u32 ? ctx.r5.u32 : 1;
    const uint32_t rounded = (ctx.r4.u32 + align - 1) & ~(align - 1);
    if (rounded && rounded <= 256) {
      const uint32_t idx = rounded < 29 ? (rounded - 1) >> 2 : ((rounded - 1) >> 4) + 6;
      cache = PoolCacheOfThisThread(base, pool);
      if (cache) {
        entry = cache + 8 + idx * 12;
        head_before = Load32(base, entry);
        count_before = Load32(base, entry + 8);
        memcpy(cache_before, base + cache, sizeof(cache_before));
      }
    }
  }
  __imp__DA3_Main_sub_83525528(ctx, base);
  if (!w.on) return;
  const uint32_t p = ctx.r3.u32;
  if (!p) return;
  std::lock_guard<std::mutex> lock(w.mutex);
  NoteCache(ctx, base, w, pool, "alloc");
  if (entry && p == head_before) {
    // The block just popped carried the list on: its link is the new head. With the count
    // at zero the link must be 0, else something wrote it while the block was free.
    const uint32_t head_after = Load32(base, entry), count_after = Load32(base, entry + 8);
    const bool bad = head_after && (count_after == 0 || count_after > 0x10000 ||
                                    (head_after & 3) || head_after < 0x40000000u ||
                                    head_after >= 0x80000000u);
    if (bad && w.reports < 30) {
      ++w.reports;
      auto f = w.freed.find(p);
      fprintf(stderr, "dai_host: poolwatch SMASHED LINK block %08X (pool %08X cache %08X list %08X): "
              "link %08X, count now %u; block %s\n", p, pool, cache, entry, head_after, count_after,
              f == w.freed.end() ? "not freed through the hooks" : "freed through the hooks");
      if (f != w.freed.end()) {
        fprintf(stderr, "dai_host:   freed with link %08X size %X\n", f->second.next, f->second.size);
        PrintChain("freed by", f->second.by);
      }
      PrintChain("handed out by", Capture(ctx, base));
      DumpBytes(base, p, 64);
    }
  }
  if (entry && head_before && p != head_before && w.reports < 30) {
    ++w.reports;
    fprintf(stderr, "dai_host: poolwatch NOT THE HEAD: pool %08X cache %08X list %08X head was "
            "%08X (count %u), handed out %08X\n", pool, cache, entry, head_before, count_before, p);
  }
  if (entry && head_before && ((head_before & 3) || head_before < 0x40000000u ||
                               head_before >= 0x80000000u) && w.reports < 30) {
    ++w.reports;
    fprintf(stderr, "dai_host: poolwatch BAD HEAD %08X in cache %08X list %08X (count %u)\n",
            head_before, cache, entry, count_before);
    for (uint32_t i = 0; i < 280; i += 16) {
      fprintf(stderr, "dai_host:   cache +%03X:", i);
      for (uint32_t j = i; j < i + 16 && j < 280; j += 4) {
        fprintf(stderr, " %02X%02X%02X%02X", cache_before[j], cache_before[j + 1],
                cache_before[j + 2], cache_before[j + 3]);
      }
      fprintf(stderr, "\n");
    }
  }
  const bool bad_address = (p & 3) || p < 0x40000000u || p >= 0x80000000u;
  auto it = w.freed.find(p);
  if (it == w.freed.end()) {
    if (bad_address && w.reports < 30) {
      ++w.reports;
      fprintf(stderr, "dai_host: poolwatch BAD BLOCK %08X handed out by mode 2 pool %08X\n", p, pool);
      PrintChain("by", Capture(ctx, base));
    }
    return;
  }
  const PoolWatch::Freed f = it->second;
  w.freed.erase(it);
  const uint32_t next = Load32(base, p);
  uint32_t first_bad = 0, bad_count = 0;
  for (uint32_t i = 4; i < f.size; ++i) {
    if (base[p + i] != 0xFB) {
      if (!bad_count) first_bad = i;
      ++bad_count;
    }
  }
  const bool link_bad = next != f.next && next != 0 &&
                        ((next & 3) || PoolBlockSize(base, f.pool, next) != f.size);
  if ((link_bad || bad_count) && w.reports < 30) {
    ++w.reports;
    fprintf(stderr, "dai_host: poolwatch WRITE AFTER FREE (mode 2) block %08X size %X: link %08X "
            "(was %08X), %u fill bytes changed from +%X\n", p, f.size, next, f.next, bad_count,
            first_bad);
    PrintChain("freed by", f.by);
    PrintChain("handed out again by", Capture(ctx, base));
    DumpBytes(base, p, f.size < 64 ? 64 : (f.size + 15) & ~15u);
  }
}

// With DAI_HOST_POOLWATCH=1 a memcpy/memmove whose destination lies in a pool block
// that is on a free list (freed and not handed out again) is reported: "COPY INTO FREE".
void CheckCopyIntoFreedPoolBlock(PPCContext& ctx, uint8_t* base, const char* what) {
  PoolWatch& w = P();
  if (!w.on) return;
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, n = ctx.r5.u32;
  if (!n || dst < 0x40000000u || dst >= 0x80000000u) return;
  std::lock_guard<std::mutex> lock(w.mutex);
  auto above = w.freed.upper_bound(dst + n - 1);
  if (above == w.freed.begin()) return;
  auto in = std::prev(above);
  if (uint64_t(in->first) + in->second.size <= dst) return;
  if (w.reports >= 30) return;
  ++w.reports;
  fprintf(stderr, "dai_host: poolwatch COPY INTO FREE %s %08X <- %08X, %X bytes: free block %08X "
          "size %X pool %08X\n", what, dst, src, n, in->first, in->second.size, in->second.pool);
  PrintChain("freed by", in->second.by);
  PrintChain("copy by", Capture(ctx, base));
  if (src >= 0x10000 && src < 0xF0000000u) DumpBytes(base, src, n < 48 ? ((n + 3) & ~3u) : 48);
}

// The pool's cache reclaim (83524A18(pool)): logs every cache it takes off the pool's
// list (+1140, linked at cache+272), with the thread that used it.
extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_83524A18);
PPC_FUNC(DA3_Main_sub_83524A18) {
  PoolWatch& w = P();
  const uint32_t pool = ctx.r3.u32;
  std::vector<std::pair<uint32_t, uint32_t>> before;  // cache, handle
  if (w.on) {
    for (uint32_t c = Load32(base, pool + 1140), n = 0; c && n < 4096; c = Load32(base, c + 272), ++n) {
      before.push_back({c, Load32(base, c + 276)});
    }
  }
  __imp__DA3_Main_sub_83524A18(ctx, base);
  if (!w.on) return;
  std::vector<uint32_t> after;
  for (uint32_t c = Load32(base, pool + 1140), n = 0; c && n < 4096; c = Load32(base, c + 272), ++n) {
    after.push_back(c);
  }
  std::lock_guard<std::mutex> lock(w.mutex);
  for (const auto& [c, h] : before) {
    if (std::find(after.begin(), after.end(), c) != after.end()) continue;
    auto o = CacheOwners().find(c);
    fprintf(stderr, "dai_host: poolwatch RECLAIM pool %08X cache %08X handle %08X, used by thread %ld "
            "(%zu caches before, %zu after)\n", pool, c, h,
            o == CacheOwners().end() ? -1L : o->second, before.size(), after.size());
    if (o != CacheOwners().end()) CacheOwners().erase(o);
  }
}

// ---------------------------------------------------------------- thread exit codes
//
// The small-block pool in mode 2 keeps a cache per thread (TLS) and reclaims the cache
// of a thread that GetExitCodeThread (833BAB50: reads the thread body's signal state
// at +4 low byte, exit status at +320, else 259) says has ended (83524A18). A live
// thread reported as ended would lose its cache while still using it. With
// DAI_HOST_POOLWATCH=1 every answer other than 259 is logged.
extern "C" __attribute__((weak)) PPC_FUNC(__imp__DA3_Main_sub_833BAB50);
PPC_FUNC(DA3_Main_sub_833BAB50) {
  const uint32_t handle = ctx.r3.u32, out = ctx.r4.u32;
  __imp__DA3_Main_sub_833BAB50(ctx, base);
  if (!P().on) return;
  const uint32_t code = out ? Load32(base, out) : 0;
  static std::atomic<int> told{0};
  if ((ctx.r3.u32 == 0 || code != 259) && told.fetch_add(1) < 40) {
    auto thread = warden::LookupObject<warden::GuestThread>(handle,
                                                            warden::KernelObject::Type::kThread);
    const uint32_t body = thread ? thread->guest_body : 0;
    fprintf(stderr, "dai_host: poolwatch GetExitCodeThread(%08X) -> %u, code %u (thread %ld); "
            "object %s finished %d exit %X block %08X body %08X [+4] %08X [+320] %08X\n",
            handle, ctx.r3.u32, code, long(syscall(SYS_gettid)),
            thread ? thread->name.c_str() : "-", thread ? int(thread->finished) : -1,
            thread ? thread->exit_code : 0, thread ? thread->guest_block : 0, body,
            body ? Load32(base, body + 4) : 0, body ? Load32(base, body + 320) : 0);
    PrintChain("asked by", Capture(ctx, base));
  }
}
