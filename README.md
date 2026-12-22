# Dragon Age: Inquisition Recomp Android (assessment fork)

**Status: Phase 2 (desktop host).** On a Linux PC the translated game boots to the main
menu, gets through character creation, loads Frostback Mountains and plays the opening
cinematic into the first area (lighting still wrong). **Nothing runs on Android yet.**
See [`docs/DAI-PLAN.md`](docs/DAI-PLAN.md) for where each phase stands.

**Dragon Age II (DA2 Mobile, alpha):** plays on Android from your own Xbox 360 disc. See
[`docs/DA2-MOBILE.md`](docs/DA2-MOBILE.md) for the game version you need and how to set it up.

A fork of [Dragon Age Origins Recomp Android Duo](https://github.com/mabencs/Dragon-Age-Origins-Recomp-Android-Duo),
a static-recompilation port of the Xbox 360 *Dragon Age: Origins* to Android. This fork
asks whether the same approach can carry the Xbox 360 *Dragon Age: Inquisition*, and
holds the tools to find out from your own disc.

Neither this repository nor anything it builds contains any part of either game. You
supply your own discs; nothing here downloads, includes or redistributes game files.
Dragon Age belongs to BioWare and Electronic Arts; this project is not made, endorsed or
supported by them.

## Why this is not a quick re-target

The Origins port stands on [DAORecomp](https://github.com/96dot/Dragon-Age-Origins-Recomp),
a finished PC recompilation that already mapped Origins' executable: every function, its
jump tables, its fixes. Nothing equivalent exists for Inquisition. Inquisition also runs
on a different engine (Frostbite 3, where Origins is Eclipse), so the inherited runtime's
game-specific parts - Origins' archive formats, the companion deck, the save handling,
the per-area GPU fixes - do not apply. What can carry over is the console layer: kernel
and XAM imports, threads, memory, the XEX loader, Xenia's Vulkan GPU backend, the
on-device toolchain and the Android app shell. [`docs/DAI-PLAN.md`](docs/DAI-PLAN.md) has
the phases; [`docs/DAI-INVENTORY.md`](docs/DAI-INVENTORY.md) sorts the inherited code.

## What is here now

| | |
|---|---|
| `tools/dai/disc_info.py` | Surveys a disc image (or extracted folder): its executables and what each says it is, its data by file type and size, and which engine's layout it resembles. |
| `tools/dai/xex_info.py` | Everything an executable's headers say - identity, format, the XDK it was built with, import libraries - and with `--image`, loads it with the app's own loader and names every import. |
| `tools/dai/import_gap.py` | Which of the executable's imports the inherited runtime implements, which are missing, by subsystem; `--compare` marks those new relative to another executable (e.g. Origins'). |
| `tools/dai/functions.py` | How many functions an executable holds, as XenonRecomp first finds them: its `.pdata` table, and the `bl` targets outside it. |
| `tools/dai/recomp_setup.py` | Phase 1's start: copies the game's executables off your disc into `work/dai/` (never committed), writes a XenonRecomp configuration for each with the register helpers found, runs XenonAnalyse and XenonRecomp on them, and compiles the output for arm64 (`compile`). |
| `tools/dai/host/build_host.py` | Phase 2: builds `dai_host`, the title's translated code with the runtime's console layer on a Linux x86-64 host, from the player's own recompile in `work/`; headless, with Xenia's Vulkan backend when `DAI_HOST_GPU=vulkan`. |
| `tools/dai/test_vmx_ops.py` | Checks the instructions `tools/patch_xenonrecomp.py` adds for this title against a big-endian PowerPC model, through a built XenonRecomp (no game code). |
| `tools/dai/inventory.py` | Regenerates `docs/DAI-INVENTORY.md`. |
| `tools/dai/test_dai_tools.py` | Self-test on synthetic executables and a synthetic disc, no game needed. |
| `warden_xex.cc` | The inherited loader, now also reading LZX-compressed executables (Origins' is not LZX; many titles are). |
| `assess/` | **DAI Assess**, an Android app that runs the same assessment on the phone, laid out for the Galaxy Z Fold 5's inner screen in landscape ([`assess/README.md`](assess/README.md)). Build: `python3 tools/dai/build_assess_apk.py`. |
| `tools/dai/lzx_encode.py` | A small LZX encoder for the tests: streams libmspack decodes, which the app's own decoder must decode identically. |

The Android package ids are `dev.dairecompandroid.duo` (debug) and
`prod.dairecompandroid.duo` (release), so this never collides with the Origins app.
The assessment app is `dev.dairecompandroid.assess`.

## Running the assessment on your disc

```bash
# the XenonRecomp checkout the tools read (libmspack, tiny-AES-c, Xenia's export tables)
git clone --depth 1 https://github.com/hedge-dev/XenonRecomp.git third_party/XenonRecomp
git -C third_party/XenonRecomp submodule update --init --depth 1 \
    thirdparty/libmspack thirdparty/tiny-AES-c
# (python tools/bootstrap.py fetches it too, along with everything the full app build needs)

python3 -m pip install cryptography          # only for the self-test's AES cases
python3 tools/dai/test_dai_tools.py          # should print OK

python3 tools/dai/disc_info.py  "DAI disc 1.iso"
python3 tools/dai/disc_info.py  "DAI disc 2.iso"
python3 tools/dai/xex_info.py   "DAI disc 1.iso" --image
python3 tools/dai/import_gap.py "DAI disc 1.iso" --compare "Origins.iso" \
    --report docs/data/dai-import-gap.md
```

Needs Python 3.9+ and a C++20 compiler (clang++ or g++). The outputs are about your
disc's *structure* - IDs, headers, import names, file counts - and hold no game content,
so they are safe to commit; the disc and anything extracted from it are not (see below).

## Upstream material

The Origins port's history and manual are kept, unchanged, in
[`docs/upstream-dao/`](docs/upstream-dao/) (its README, STATUS, RESUMING, CHANGELOG and
CLAUDE.md), and its Origins-only test routes in `upstream-dao-tools/`. The rest of
`docs/` still describes the inherited runtime as it was written for Origins.

## Licence

GPL-3.0-or-later, as upstream ([`LICENSE`](LICENSE), [`THIRD_PARTY.md`](THIRD_PARTY.md)).
