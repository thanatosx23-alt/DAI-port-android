# Step 0: first findings from real discs

From DAI Assess 0.1.0, run on a Galaxy Z Fold 5 against both discs of the Xbox 360
*Dragon Age: Inquisition* (World release, version 0.0.0.14, no title update). Structure
only: IDs, header fields, import names, file counts. The 0.1.0 report counted each
function import twice (see "Import gap" below); the numbers here are corrected, and a
0.2.0 run on the same discs produced the same ones directly.

The full 0.5.0 report, with every import, header and exception handler, and the
import gap as it stands now, is [`dai-xex-data.md`](dai-xex-data.md).

## Identity and layout

| | Disc 1 | Disc 2 |
|---|---|---|
| title ID | 45410997 | 45410997 |
| media ID | 4955B754 | 4C274E0C |
| image | 8.14 GiB, game partition at 0x2080000 | same |
| files | 161, 6.94 GiB | 272, 6.86 GiB |
| data | 10 files without an extension, 6.84 GiB | 57 `.sb` (6.69 GiB) + 58 `.toc` |
| executables | 28 `.xex`, 97.0 MiB | the same 28, same sizes and versions |

Both discs carry the same executables, so either disc can be used for them.

**Disc 2 is the play disc:** Frostbite superbundles in the open, under `Data/Xenon/`.
The largest are `loc/en.sb` (1.71 GiB, English voice and text), `locfacefx/en.sb`
(462 MiB, facial animation for it), and per-level superbundles under `da3/layouts/`
(Skyhold's `inquisitorbase2/mainbase` 439 MiB, the Hinterlands, Redcliffe, the Exalted
Plains, the Winter Palace, Adamant, the Arbor Wilds, ...).

**Disc 1 is the install disc:** 6.84 GiB in four files under
`Content/0000000000000000/45410997/00000002/` (1.89, 1.75, 1.72 and 1.41 GiB). That is
the console's own content layout (title 45410997, content type 2, "marketplace
content"): packages the console copies to its storage and mounts, as it does
downloadable content. So the game reads data from both discs: the installed packages
and the play disc.

DAI Assess 0.3.0 read all four: read-only STFS (`PIRS`), title 45410997, named
"Dragon Age: Inquisition - 1" to "- 4", every file table intact. Each holds a
`package.mft` (64 B) and an `install.dat` (8 B), and the rest is Frostbite data under the
same `Data/Xenon/` tree as the play disc:

| package | files | holds |
|---|---:|---|
| `...00000000` | 19 | `chunks0.sb` 1.45 GiB; creatures (four bundles, 219 MiB), character creation `chargen.sb` 50.5 MiB, `chargennpc`, `baseappearances`; the only `.cat` (16 B) |
| `...00000001` | 12 | `chunks1.sb` 1.34 GiB; `itemappearances.sb` 473 MiB (+ `_00`), `abilities.sb`, `ambientencounters.sb` |
| `...00000002` | 6 | `chunks2.sb` 1.29 GiB; `locfacefx/en.sb` 462.2 MiB |
| `...00000003` | 68 | 33 bundles, 1.40 GiB: the Frostback Mountains (Haven, its launch variant, the finale), four `thematiclevels/the_*_5x0` maps (storm coast, desert, bog, water ruins; probably multiplayer, not confirmed), `propsets_02` |

What this means:

- **One virtual tree, two sources.** Packages and play disc both fill `Data/Xenon/`;
  neither alone has the game. The Frostbite file system sees their union.
- **Some files are on both.** `locfacefx/en.sb` is in package 3 and on disc 2, at the
  same 462.2 MiB. Which copy wins when both exist is to be found (Phase 2).
- **The game mounts the packages itself.** `StfsCreateDevice` and `StfsControlDevice`,
  among the missing imports, are the kernel's package mount; with `IoCreateDevice`,
  `ObCreateSymbolicLink` and the share-access calls (all missing), that is the install
  path. The inherited runtime has a package reader (`warden_stfs.cc`, the one the app's
  is ported from) and mounts Origins' DLC (`warden_dlc.cc`): the reading exists, the
  kernel device calls do not.
- **`XamSwapDisc` and `XamSwapCancel`** (missing) are the disc swap. With both discs
  available as files there is nothing to swap: they can report the requested disc
  present.
- **Storage:** about 6.7 GiB of packages and 6.9 GiB of play disc. Copied to the phone
  that is about 13.6 GiB before anything recompiled, the size the inherited app would
  ask for if it copied rather than read in place.

## The game is four modules, not one executable

`default.xex` is a 424 KiB launcher (`DA3.Launcher.exe`). The game is in modules with
the same title ID, which the launcher loads:

| file | original PE name | image base | image size | LZX blocks |
|---|---|---|---:|---:|
| `default.xex` | DA3.Launcher.exe | 0x82000000 | 640 KiB | 8 |
| `DA3.Main.xex` | DA3.Main.dll | 0x83000000 | 31.1 MiB | 195 |
| `DA3.Splash.xex` | DA3.Splash.dll | 0x88000000 | 17.0 MiB | 241 |
| `Engine.BuildInfo.xex` | Engine.BuildInfo.dll | 0x8B000000 | 640 KiB | 7 |

All four are AES-128 encrypted (retail key) and LZX-compressed (window 0x8000), and the
app's loader read all four (DA3.Main in 283 ms on the Snapdragon 8 Gen 2). XDK
2.0.21256 (XAPILIB, XBOXKRNL, D3D9, XAUDIO2, XMCORE, XONLINE, XHV2, ...); compiler
16.0.11886.

The other 24 executables are under `$SystemUpdate/`: the console's dashboard update
(version 2.0.16537), not the game.

What this means for the plan:

- **Phase 1 recompiles four images, not one**, together about 49 MiB of image (Origins'
  is about 19 MB), each with its own function map.
- **The runtime must load modules.** `XexLoadImage` and `XexUnloadImage` are missing; the
  launcher calls them to load DA3.Main. In a static recompilation that means binding
  recompiled modules into one address space at their fixed bases and resolving
  `XexGetProcedureAddress` (implemented) against them.

## Step 0, summarised

Answered: identity, format (all readable), XDK (2.0.21256), the import gap (162), the
data layout (Frostbite, split across install packages and play disc) and the image size
(four images, about 49 MiB), and the function count (below). Step 0 is done. The surprises against
the plan as first written: four modules where one was expected, the install disc, and
the game mounting packages through the kernel itself.

## Import gap (launcher and modules together)

A function import has two records in an XEX, its address (type 0) and its thunk
(type 1). 0.1.0 treated every type 0 record as a separate "variable" import and reported
most of them missing: of 781 "missing" entries across the four modules, 325 were the
address records of functions the runtime implements. Corrected:

Measured by 0.2.0, each import once: **335 imports in the whole game (322 functions, 13
variables), 173 implemented by the inherited runtime, 162 missing.**

| | really missing |
|---|---:|
| `default.xex` | 14 |
| `DA3.Main.xex` | 156 |
| `DA3.Splash.xex` | 49 |
| `Engine.BuildInfo.xex` | 10 |
| **whole game, each import once** | **162** |

By subsystem:

| subsystem | missing |
|---|---:|
| Network (the runtime answers as unplugged) | 43 |
| XAM: profiles, UI, content | 38 |
| Kernel: threads, sync, time | 12 |
| Kernel: runtime library | 11 |
| Other (`sprintf` family, `__C_specific_handler`, STFS devices, XMsg) | 11 |
| Kernel: I/O (`IoCreateDevice` and share access) | 9 |
| Kernel: files, memory, objects (timers, APCs, `NtDeviceIoControlFile`) | 8 |
| Audio (XAudio ducker) | 6 |
| Kernel: executive (pools, title-terminate notification) | 5 |
| Kernel: objects (symbolic links) | 4 |
| Kernel: memory manager | 4 |
| Video driver / GPU | 3 |
| Kernel: crypto / keys | 3 |
| Executable / modules (`XexLoadImage`, `XexUnloadImage`) | 2 |
| Audio decoder (`XMASetInputBuffer0/1`) | 2 |
| XAM notifications | 1 |

The 43 network imports, and much of XAM's UI, can answer "not available" as the Origins
port's do. The work is in the kernel rows, module loading, and `__C_specific_handler`
(structured exception handling, which recompiled code must support).

## Functions (DAI Assess 0.4.0)

Counted as XenonRecomp first finds them: the `.pdata` exception table (a start and a
length per function), then the targets of `bl` calls in code that no `.pdata` function
covers, which XenonRecomp adds by its own analysis.

| | functions in `.pdata` | with exception handlers | code they span | call targets outside them | largest |
|---|---:|---:|---|---:|---:|
| `default.xex` | 233 | 22 | 49.8 of 56.6 KiB (87.9%) | 114 | 2.8 KiB |
| `DA3.Main.xex` | 121,460 | 79 | 21.7 of 24.0 MiB (90.5%) | 17,872 | 40.5 KiB |
| `DA3.Splash.xex` | 6,193 | 58 | 3.6 of 3.7 MiB (95.0%) | 1,410 | 47.0 KiB |
| `Engine.BuildInfo.xex` | 59 | 10 | 14.8 of 17.9 KiB (82.7%) | 39 | 2.1 KiB |
| **whole game** | **127,945** | **169** | **25.3 of 27.8 MiB (91.1%)** | **19,435** | 47.0 KiB |

DA3.Main is almost all of it. DA3.Splash's 17 MiB image is mostly data: 3.7 MiB of it
is code.

Against Origins (upstream's STATUS: 52,857 functions translated, 540 MB of generated
C++, a 160 MB library, about 4.5 minutes to compile the 208 units on the host, 251
kernel imports):

- **About 2.4 to 2.8 times the functions**: 127,945 from the table alone, up to about
  147,000 if every outside call target turns out to be a function of its own (some will
  be inside functions the table lists badly, or tail calls). The comparison is
  approximate: Origins' figure is the final translated count, these are the starting
  list.
- **Scaled the same way**, roughly 1.3 to 1.5 GB of generated C++, a library of about
  400 MB, and 11 to 13 minutes of host compile; on-device builds (upstream's Phase 12)
  scale with them. Estimates by proportion, to be replaced by measurement in Phase 1.
- **19,435 call targets outside the table** are the hand-work indicator: each is a
  place where XenonRecomp's analysis, not the executable, decides where a function
  starts and ends. Upstream's `find_missed_switches.py` and recompile errors are how
  such places get fixed.
- **169 functions have exception handlers** (structured exception handling): few, but
  each needs `__C_specific_handler`, which is missing, to behave as on the console.
- 335 kernel imports against Origins' 251.

## Exception handlers (DAI Assess 0.5.0)

Each function `.pdata` flags has its handler and the handler's data in the 8 bytes
before it. Measured on the same discs:

| | flagged | `__C_specific_handler` | its scopes | `__except` | `__finally` | C++ (FuncInfo) | other |
|---|---:|---:|---:|---:|---:|---:|---:|
| `default.xex` | 22 | 21 | 24 | 7 | 17 | 0 | 1 |
| `DA3.Main.xex` | 79 | 64 | 68 | 20 | 48 | 11 | 4 |
| `DA3.Splash.xex` | 58 | 55 | 61 | 30 | 31 | 0 | 3 |
| `Engine.BuildInfo.xex` | 10 | 9 | 9 | 4 | 5 | 0 | 1 |
| **whole game** | **169** | **149** | **162** | **61** | **101** | **11** | **9** |

What this means:

- **No `catch` anywhere.** The 11 C++ functions have FuncInfo with no try blocks, so they
  only run destructors while unwinding. C++ exceptions are not part of the game's
  normal flow.
- **Nothing is caught by a constant.** Every one of the 61 `__except` scopes has a filter
  function, and every target is inside its own function. A caught exception means
  calling a filter, then resuming partway into a translated function.
- **The `__finally` blocks (101)** also run on the normal path, so they only matter while
  unwinding.
- **The launcher's entry point** (`82010448`) is one of them: one `__except`, the
  C runtime startup's unhandled-exception filter. The DLL entry points are probably the
  same, not confirmed.
- **The 9 "other" handlers** include 2 whose "data" word is `4E800020`, a `blr`
  instruction. For those, the 8 bytes before the function are the end of the previous
  function, not a handler record. What their flag means there is not yet known.

The scope addresses are absolute guest addresses, as on other compact-`.pdata` targets:
they fall inside the image and inside their functions.

