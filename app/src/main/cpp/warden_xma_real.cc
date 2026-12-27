// warden_xma_real.h over DAORecomp's XmaRealDecoder. Compiled with dao_compat/ first on
// the include path (CMakeLists.txt, warden_xma_decoder), so DAORecomp's headers find
// stand-ins for its precompiled header, log, guest memory and GPU host, and its decoder
// sources compile unmodified.

#include "warden_xma_real.h"

#include "stdafx.h"

#include "apu/xma_decoder.h"
#include "apu/xma_trace.h"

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
  if (!t.passes) {
    return std::string();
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
                     skips.empty() ? " none" : skips);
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
  decoder->decoder.Work(context, dao::apu::XmaBuffers{{input0, input1}, output},
                        &decoder->stats);
  Gather(decoder->stats);
}

void ResetRealDecoder(RealDecoder* decoder) { decoder->decoder.Reset(); }

}  // namespace warden::xma
