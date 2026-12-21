// A sampling profiler for one thread, on DAI_PROFILE=<microseconds> (warden_profiler.cc).
#pragma once

namespace warden {

// Samples the calling thread every DAI_PROFILE microseconds of its CPU time and logs
// the game functions it was in every 10 s. Does nothing without DAI_PROFILE.
void StartThreadProfiler();

}  // namespace warden
