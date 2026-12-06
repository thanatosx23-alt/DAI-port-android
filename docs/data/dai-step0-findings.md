# Step 0: first findings from real discs

From DAI Assess 0.1.0, run on a Galaxy Z Fold 5 against both discs of the Xbox 360
*Dragon Age: Inquisition* (World release, version 0.0.0.14, no title update). Structure
only: IDs, header fields, import names, file counts. The 0.1.0 report counted each
function import twice (see "Import gap" below); the numbers here are corrected, and a
0.2.0 run on the same discs produced the same ones directly.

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
(four images, about 49 MiB). Still open: the function count, which sizes Phase 1. The surprises against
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
