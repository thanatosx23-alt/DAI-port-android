// warden_xma_real.h over DAORecomp's XmaRealDecoder. Compiled with dao_compat/ first on
// the include path (CMakeLists.txt, warden_xma_decoder), so DAORecomp's headers find
// stand-ins for its precompiled header, log, guest memory and GPU host, and its decoder
// sources compile unmodified.

#include "warden_xma_real.h"

#include "stdafx.h"

#include "apu/xma_decoder.h"
#include "apu/xma_trace.h"

#include <atomic>
#include <mutex>
#include "kernel/memory.h"

// The guest memory DAORecomp's decoder translates addresses through: base + address.
namespace dao::kernel {
GuestMemory g_memory;
}  // namespace dao::kernel

namespace warden::xma {

class RealDecoder {
 public:
  dao::apu::XmaRealDecoder decoder;
  // Counted on every pass (no trace lines: the event budget stays 0).
  dao::apu::XmaTraceStats stats;
};

namespace {
std::mutex g_counts_mutex;
// Passes that found input yet decoded nothing, shown in full: up to 16 a report.
std::atomic<int> g_dump_budget{16};
std::string g_dumps;  // under g_counts_mutex

void ContextDwords(uint32_t address, uint32_t* out) {
  const uint8_t* p = dao::kernel::g_memory.Translate<uint8_t>(address);
  for (uint32_t i = 0; i < 16; ++i) {
    out[i] = (uint32_t(p[4 * i]) << 24) | (uint32_t(p[4 * i + 1]) << 16) |
             (uint32_t(p[4 * i + 2]) << 8) | uint32_t(p[4 * i + 3]);
  }
}

std::string Bytes(uint32_t guest, uint32_t count) {
  if (!guest) {
    return "(none)";
  }
  const uint8_t* p = dao::kernel::g_memory.Translate<uint8_t>(guest);
  std::string out;
  for (uint32_t i = 0; i < count; ++i) {
    out += fmt::format("{:02X}", p[i]);
  }
  return out;
}
dao::apu::XmaTraceStats g_counts;  // summed from each decoder after its pass

void Gather(dao::apu::XmaTraceStats& t) {
  std::lock_guard<std::mutex> lock(g_counts_mutex);
  g_counts.passes += t.passes;
  for (size_t i = 0; i < size_t(dao::apu::XmaSkip::Count); ++i) {
    g_counts.skips[i] += t.skips[i];
    t.skips[i] = 0;
  }
  g_counts.swaps += t.swaps;
  g_counts.packets += t.packets;
  g_counts.frames += t.frames;
  g_counts.frameErrors += t.frameErrors;
  g_counts.blocks += t.blocks;
  t.passes = t.swaps = t.packets = t.frames = t.frameErrors = t.blocks = 0;
  t.kicks = t.validClears = t.suppressed = 0;
  t.samples[0] = t.samples[1] = 0;
  t.sumSquares[0] = t.sumSquares[1] = 0;
  t.budget = 0;
}
}  // namespace

std::string TakeRealDecoderCounts() {
  dao::apu::XmaTraceStats t;
  {
    std::lock_guard<std::mutex> lock(g_counts_mutex);
    t = g_counts;
    g_counts = dao::apu::XmaTraceStats();
  }
  std::string dumps;
  {
    std::lock_guard<std::mutex> lock(g_counts_mutex);
    dumps.swap(g_dumps);
  }
  g_dump_budget.store(16);
  if (!t.passes) {
    return dumps;
  }
  std::string skips;
  for (size_t i = 1; i < size_t(dao::apu::XmaSkip::Count); ++i) {
    if (t.skips[i]) {
      skips += fmt::format(" {}={}", dao::apu::XmaSkipName(dao::apu::XmaSkip(i)), t.skips[i]);
    }
  }
  return fmt::format("{} passes, {} packets, {} frames, {} frame errors, {} blocks, {} swaps; "
                     "passes with nothing done:{}",
                     t.passes, t.packets, t.frames, t.frameErrors, t.blocks, t.swaps,
                     skips.empty() ? " none" : skips) + dumps;
}

RealDecoder* CreateRealDecoder(uint8_t* guest_base) {
  dao::kernel::g_memory.base = guest_base;
  auto* real = new RealDecoder();
  real->stats.budget = 0;
  if (!real->decoder.Available()) {
    delete real;
    return nullptr;
  }
  return real;
}

void DestroyRealDecoder(RealDecoder* decoder) { delete decoder; }

void RunRealPass(RealDecoder* decoder, uint32_t context, uint32_t input0, uint32_t input1,
                 uint32_t output) {
  uint32_t before[16];
  ContextDwords(context, before);
  const uint32_t frames_before = decoder->stats.frames;
  decoder->decoder.Work(context, dao::apu::XmaBuffers{{input0, input1}, output},
                        &decoder->stats);
  const bool decoded = decoder->stats.frames != frames_before;
  const bool had_input = ((before[0] >> 20) & 3) != 0;
  Gather(decoder->stats);
  if (!decoded && had_input && g_dump_budget.fetch_sub(1) > 0) {
    uint32_t after[16];
    ContextDwords(context, after);
    std::string line = fmt::format(
        "\n  ctx {:08X} found input, decoded nothing; in0 {:08X} in1 {:08X} out {:08X}"
        "\n    before: {}\n    after:  {}\n    raw before:",
        context, input0, input1, output, dao::apu::XmaDescribe(before),
        dao::apu::XmaDescribe(after));
    for (uint32_t i = 0; i < 16; ++i) {
      line += fmt::format(" {:08X}", before[i]);
    }
    line += fmt::format("\n    in0 bytes {} | in1 bytes {}", Bytes(input0, 16), Bytes(input1, 16));
    std::lock_guard<std::mutex> lock(g_counts_mutex);
    g_dumps += line;
  }
}

void ResetRealDecoder(RealDecoder* decoder) { decoder->decoder.Reset(); }

}  // namespace warden::xma
