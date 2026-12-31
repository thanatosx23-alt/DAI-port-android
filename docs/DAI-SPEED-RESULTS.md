# DAI on the phone: speed test results

What each speed idea did on the test phone (Galaxy Z Fold 5, Snapdragon 8 Gen 2,
Adreno 740, system GPU driver), measured in Haven unless noted. Newest first.
Settings named here are environment variables read by the runtime; "default" is
what a build does when the variable isn't set.

**Goal:** a steady 15 to 20 fps. **Now:** about 12 fps with the phone kept cool,
about 10 once it heats up.

## Main finding: the phone is heat-bound

- Uncooled, the CPU reaches about 90 °C and Android cuts its clock from 2.6 to
  3.36 GHz down to about 1.6 GHz. fps falls from 12 to 16 at first to about 10.
- With a phone cooler (CPU 64 to 79 °C, 1.84 to 2.2 GHz) it holds a steady ~12 fps.
- The GPU is only ~70% busy. The limit is CPU work: about 500% CPU in all, with
  the game's main thread ~91%, the GPU command thread ~85%, one worker ~81% and
  four workers 40 to 48%.
- So the useful direction is less CPU work (or spinning) per frame, so the CPU
  stays cooler and keeps its clock.

## Results

| Idea | Setting | Result | Status |
|---|---|---|---|
| Hints v4: session over the busiest of ALL the app's threads (v1 to v3 missed the main thread at 92% and the GPU thread at 80%) | `DAI_PERF_HINTS=1` | Awaiting a run from a cold phone | Testing |
| Split test: fence spin capped at 5 ms + fence thread off prime, hints at the normal 83 ms over 8 threads, texture preload | `DAI_FENCE_SPIN_US=5000`, `DAI_PERF_HINTS=1` | 8 to 10 fps uncooled from a warm phone (Android heat "moderate"), 10 to 12 cooled: same as the texture build, so neutral | Neutral; default stays 100000 |
| Combined "tuner" test: hints aimed at 105 ms over the 3 busiest threads, fence spin capped at 5 ms, fence thread off the prime core, texture preload | `DAI_PERF_HINT_TARGET_MS=105`, `DAI_PERF_HINT_THREADS=3`, `DAI_FENCE_SPIN_US=5000` | Slower: 12 fps briefly, then 6 to 8 fps for most of the run. The CPU sat at ~1.6 GHz even at only 64 to 69 °C (heat "moderate"). The session picked the wrong 3 threads (not the main thread at 94% nor the GPU thread), and a 105 ms target tells Android it can slow the CPU down. | Dead end: keep 83 ms, 8 threads, 100 ms fence spin |
| Android performance hints (ADPF session over the 8 busiest threads, power-efficient) | `DAI_PERF_HINTS=1`, `DAI_PERF_HINT_TARGET_MS` (83) | v2: CPU peaked at 3.36 GHz, then ~12 fps at 1.84 GHz, heat "none" for ~2 min; throttled after a few minutes. v3 (busiest 8 threads) awaiting a 10-minute uncooled run | Testing, default off |
| Eco shading (variable-rate shading) | Options > Eco shading | Not yet tested on DAI | To test |
| Texture preload (texture uploads recorded ahead, at submission start) | `DAI_TEXTURE_PRELOAD=1` | Clean; same frame time when standing still (~99 ms at ~1,735 draws); looks sharper; the tester prefers it | Default ON since fb1c945: no stray trees on any preload build |
| Shorter fence-wait spin | `DAI_FENCE_SPIN_US=200` | GPU thread busy 85% → 53%, but slower: 6 to 8 fps vs 10 | Dead end, default stays 100000 |
| Android game category | `android:appCategory="game"` | Recognised as game mode "standard"; no speed change; Samsung Game Booster still doesn't list it | Dropped |
| Sustained performance mode | Window API | Not supported on this phone | n/a |
| Memexport readback read straight from the shared mapping | `DAI_READBACK_FROM_MAPPING` | Smoother, less input lag, sharper; same fps | Default on |
| Host-mapped shared memory (guest memory written straight into a mapped GPU buffer) | `DAI_SHARED_HOST_MAPPED` | Fixed bent legs and animation glitches; same fps per draw | Default on |
| Previous-frame exposure reuse (ReXGlue style) | `DAI_READBACK_SMALL_PREVIOUS=1` | Scrambled textures, no speed gain | Dropped, default off |
| Deferred light-tile readback | `DAI_READBACK_LISTED_DEFER=1` | Held-back copy-out test: no fps gain, stray trees returned | Default off; may retest on the shared-memory build |
| Drawn-area ("tall strip") change | — | Broken picture, no gain | Dropped |
| Submission split after job-pool export draws | `DAI_SUBMIT_AFTER_JOB_EXPORT` | About 10% faster | Default on |
| GPU reports progress after every command | read pointer change | 6.5 to 7.5 fps vs ~6.5 at the time | Default on |
| Job-signal change | — | ~10 to 15% faster (~150 vs ~175 ms frames) | Default on |
| Optimised XenonRecomp settings (recompile) | recompile options | No fps gain | Dropped |
| Debugging Mode (guest call trace) off | Options | Small cost only (4 to 10 fps vs 5 to 7) | Play with it off |
| Turnip GPU drivers | Options > Experimental | All ran worse or glitched (one peaked at 17 fps with snow-like glitches) | Stay on the system driver |

## Ideas not yet tried

- Cut the game's own spinning: the main thread polls the job system most of the
  time (~91%), which heats the CPU without doing work.
