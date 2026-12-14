// Phase 2 host build: force-included into the game's code after the runtime's hooks.h.
// An indirect call whose target has no translated function (an empty call-table slot)
// names the target and where it came from, instead of a jump to address 0.
#pragma once
extern "C" [[noreturn]] void dai_host_bad_indirect(uint32_t target, uint32_t lr);
#undef PPC_CALL_INDIRECT_FUNC
#define PPC_CALL_INDIRECT_FUNC(x)                                         \
  do {                                                                    \
    const uint32_t dai_target_ = uint32_t(x);                             \
    PPCFunc* dai_fn_ = PPC_LOOKUP_FUNC(base, dai_target_);                \
    if (!dai_fn_) dai_host_bad_indirect(dai_target_, uint32_t(ctx.lr));   \
    dai_fn_(ctx, base);                                                   \
  } while (0)
