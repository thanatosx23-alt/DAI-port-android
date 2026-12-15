# Inquisition: plan

Where this fork stands and what each phase would take.

## Step 0 - assessment (done)

**First results:** [`docs/data/dai-step0-findings.md`](data/dai-step0-findings.md). Both
discs read; the loader reads every executable. The game is a launcher plus three modules
(DA3.Main 31 MiB, DA3.Splash 17 MiB, Engine.BuildInfo), about 49 MiB of image in all;
162 imports missing from the inherited runtime, module loading (`XexLoadImage`) among
them. Phase 1 therefore maps four images, and Phase 2 starts with module loading.
**127,945 functions** in the executables' own tables (DA3.Main 121,460), plus 19,435 call
targets outside them for analysis to place: about 2.5 times Origins' 52,857.
Disc 1 is an install disc (four content packages, 6.8 GiB) and disc 2 the play disc
(superbundles), both filling the same `Data/Xenon/` tree; the game mounts the packages
itself through the kernel (`StfsCreateDevice`, missing), so the runtime must provide the
package device as well as serve the disc.

Run on your own disc(s): `tools/dai/disc_info.py`, `xex_info.py --image`,
`import_gap.py --compare <Origins>` (README, "Running the assessment").
Or on the phone, with the DAI Assess app (`assess/`), which asks the same questions
and shares the answer as Markdown. Record in
`docs/data/` and in this file:

1. **Identity.** Title ID, media ID, version, which disc holds `default.xex`, and
   whether a title update exists (a `.xexp` in an STFS package; `tools/check_stfs.py`
   and `verify_assets.py` from upstream read those).
2. **Format.** Encryption and compression. If the app's loader fails here, nothing
   downstream can work: fix that first (it now handles none, basic and LZX).
3. **XDK.** The static library versions. Origins was built with an older XDK; a newer
   one means kernel and XAM behaviour the runtime has never been exercised on.
4. **Import gap.** The count and the subsystems of missing imports. This is the first
   real size estimate of the console-layer work.
5. **Data layout.** File types and sizes. Expect Frostbite's (.toc/.sb/.cas/.cat);
   none of the inherited archive code reads those - but the game reads its own data
   through the kernel's file APIs, so the runtime may need only to serve files, not
   understand them (as for Origins' sound banks).
6. **Size.** Image size, and how many functions there are (Phase 1): `tools/dai/functions.py`,
   or DAI Assess 0.4.0's Executable page, count XenonRecomp's starting list. Origins'
   image is about 19 MB; a much larger one means proportionally longer device builds.

## Runtime work ahead of Phase 1 (started 2026-12)

What the runtime needs whatever Phase 1 finds, built and tested on synthetic inputs
while no translated code exists:

- **Module loading (done, host-tested).** `warden_modules.cc` registers default.xex and
  the DLLs at the top of the game's folder at boot. It gives each its own indirect-call
  table and a 16 MB window in `warden_module_windows`. It implements `XexLoadImage`,
  `XexUnloadImage`, `XexGetModuleHandle` and `XexGetProcedureAddress` as Xenia does:
  loader entries as handles, load counts, and DllMain on attach and detach. It also sets
  `XexExecutableModuleHandle`. The registry is tested by `test_module_registry`
  (`tools/modules_host.cc`). The runtime binding (`warden_imports_modules.cc`) is
  syntax-checked only: the runtime cannot be built without the Origins bootstrap.
  - **The game code and the runtime share one lookup.** The game code's `hooks.h` now
    carries `warden_module_table.h` (game code recipe ABI a8f3dd259303e221).
  - **Each DLL's translated code** fills its own table with
    `title_modules::FillTable` once Phase 1 makes it.
  - **A DLL's DllMain** that is not translated yet is logged and not called.
- **Install packages and the device calls (done; the installer host-tested).**
  - **They are two separate things.** Step 0 read `StfsCreateDevice` as how the game
    mounts its install packages. The only public analysis says otherwise. In xenia-canary
    issue 48 (Ecredes/xenia-canary), titles call `StfsCreateDevice(params, 0x58)` from a
    cache worker, to build a cache partition of their own. Next to it are a FATX
    formatter (`IoDismountVolumeByFileHandle`), `XeKeysConsolePrivateKeySign` and
    `XamTaskSchedule`: the set Inquisition imports. The callers include EA titles, through
    a shared EA library. When the call fails, those titles retry once and then read from
    disc.
  - **The device calls** (`warden_imports_devices.cc`) answer "not supported" and log
    their arguments. `IoCreateDevice` answers as Xenia does. There is no cache partition.
  - **The install disc's four packages** (content type 2, as downloadable content)
    reuse the inherited DLC installer. `warden_dlc.cc` now takes the title to install for
    and walks the disc to `Content/0000000000000000/45410997/00000002/`. Each package is
    extracted to the runtime's content folder under its content ID, which is where the
    runtime's XAM content calls list it. That is about 6.7 GiB on the phone, and reading
    the packages in place could later save that. `test_install_disc_packages`
    (`tools/dlc_host.cc`) installs a synthetic install disc. The app's install row still
    passes Origins' title: wiring the app for Inquisition is Phase 4's.
  - **To confirm in Phase 2:** that the title reaches the packages through XAM content
    calls, and that it goes on when the device calls are refused.
  - **`XamContentResolve` (done).** It returns the package's hard-drive path in
    Xenia's layout (`\Device\Harddisk0\Partition1\Content\<xuid>\<title>\<type>\<name>`),
    which the title then opens itself. `warden_fs.cc` now maps that path onto
    `files/content/<type>/<name>`.
    - **Root names:** with one, the root is mounted at the package's own folder and the
      path is returned as `<root>:`. (Xenia mounts the root at the whole partition
      instead.)
    - **Tests:** `warden_content_path.cc` builds and parses the path and checks package
      names. It is tested by `test_content_paths` (`tools/content_path_host.cc`), and
      every mutation tried is caught. The call and the file-system change are
      syntax-checked only.
- **Structured exception handling (`__C_specific_handler`, 169 functions): measuring
  first.**
  - **What the runtime does now:** it never dispatches a guest exception.
    `RtlRaiseException` returns for the debugger's set-thread-name raise and stops the
    guest thread for anything else (BUG-032), so `__C_specific_handler` is never reached.
  - **What dispatch would take:** for a raised exception, walk the guest frames and find
    each function's handler. For `__C_specific_handler`, test the scopes around the
    faulting address and run filters. Then either run `__finally` blocks and continue at
    an `__except` target, or go on searching. The hard part is that last step in
    translated code: XenonRecomp has no SEH support (only `setjmp` / `longjmp`), and an
    `__except` target is code that nothing branches to.
  - **The survey (DAI Assess 0.5.0, `tools/dai/functions.py`, `core/Handlers.java`):**
    for each flagged function, it reads the handler and data from the 8 bytes before it.
    It names a handler that is an import's thunk, reads `__C_specific_handler`'s scope
    tables, and recognises the C++ compiler's FuncInfo. It counts `__except` and
    `__finally` scopes, constant filters against filter functions, and targets inside
    their function. Those numbers decide between:
    - marking each `__except` target as a function in the function map, or
    - handling a small, mostly constant-filter set by hand.
  - **Tests:** `test_exception_handlers`, and the same image in the Java core's
    manifest. The two implementations agree, and boundary breakages are caught in both.
  - **Measured (0.5.0):** 61 `__except`, all with filter functions; 101 `__finally`;
    no `catch` (`docs/data/dai-step0-findings.md`).
  - **The search is done (`warden_seh.cc`, host-tested by `test_exception_search`).**
    For a raise, it walks the guest frames: the back chain at 0(r1), and the return
    address saved at back chain - 8. In each frame's function it tests
    `__C_specific_handler`'s scopes in table order. It names the `__except` whose filter
    dispatch would run, the `__finally` blocks on the way, and C++ frames with
    destructors. `RtlRaiseException` logs this before stopping the thread, so the first
    boot shows which of the 61 matter.
    - **Needs `skip_lr` off:** Inquisition's XenonRecomp configuration (Phase 1) must
      keep `skip_lr = false`, or the saved return addresses are not written.
  - **Dispatch itself (after Phase 2 names the scopes):**
    - each needed filter and `__except` target becomes an entry in the function map;
    - the target resumes in its establisher frame, through a host-side unwind to the
      translated function holding that frame;
    - the `__finally` blocks and C++ destructors on the way run in order.
- **The kernel's printf family (done, host-tested).** `sprintf`, `_snprintf` and
  `_vsnprintf` were missing. `warden_format.cc` formats the format string to MSVC's rules,
  reading guest memory and argument slots through callbacks:
  - **Format rules:** flags, `*` width and precision, the sizes `h`, `l`, `ll`, `w`,
    `I32` and `I64`, wide strings in UTF-16BE, `%p` as eight upper-case hex digits,
    and `%n`.
  - **Result rules:** `_snprintf` returns −1 when it cuts the text. When the text
    exactly fills the buffer, it returns the count and writes no NUL.

  `test_guest_format` (`tools/format_host.cc`) checks it against the C library's
  printf, and every mutation tried is caught. `warden_imports_strings.cc` binds it to
  the guest. Arguments sit in 64-bit slots, as Xenia reads them: from the first variadic
  register, then from the stack at r1 + 0x50 + 8(n − 8). A va_list is read as a list
  of 8-byte slots. The binding is syntax-checked only.
  - **How the glue is syntax-checked:** against stub headers and the fmt library, so
    every log line's format string is type-checked too.
  - **Where it differs from MSVC:** `%a` follows the host's library, which trims
    trailing zeros where MSVC prints 13 hex digits.
- **The Rtl string and compare routines (done, host-tested).** Nine were missing:
  `RtlInitUnicodeString`, `RtlFreeAnsiString`, `RtlUnicodeStringToAnsiString`,
  `RtlMultiByteToUnicodeN`, `RtlUnicodeToMultiByteN`, `RtlUpcaseUnicodeChar`,
  `RtlCompareStringN`, `RtlCompareMemoryUlong` and `RtlImageXexHeaderField`.
  `warden_rtl_strings.cc` implements them over guest memory, following Xenia's
  behaviour, with one change: every narrowing call uses Latin-1 and turns anything
  above U+00FF into '?'. (Xenia's `RtlUnicodeStringToAnsiString` writes UTF-8.)
  - **Upper case** comes from a table of its own. It covers Latin-1, Latin
    Extended-A, Greek, Cyrillic and full-width Latin, and the test checks those
    ranges against Unicode's simple upper case.
  - **Tests:** `test_rtl_strings` (`tools/rtl_host.cc`), with every mutation tried
    caught. The binding (`warden_imports_rtl.cc`) is syntax-checked only.
  - **Allocation:** the ANSI buffer that `RtlUnicodeStringToAnsiString` allocates
    comes from the kernel pool (below), and `RtlFreeAnsiString` returns it there.
- **The kernel pool (done, host-tested).** `ExAllocatePool`,
  `ExAllocatePoolTypeWithTag` and `ExFreePool` were missing. The guest heap hands out
  whole pages and never frees them, which suits `NtAllocateVirtualMemory` but not a
  pool the title allocates small blocks from and frees all game long. So
  `warden_pool.cc` takes 64 KB regions from the heap and keeps its own free list:
  - **Alignment:** blocks are 16-byte aligned, and blocks of a page or more are
    page-aligned.
  - **Reuse:** blocks are reused best fit, and freed neighbours merge.
  - **Bookkeeping** is kept host-side, so a title overrunning a block cannot corrupt it.
  - **Bad frees:** a stray or double free is refused and logged.
  - **Tests:** `test_guest_pool` (`tools/pool_host.cc`) runs a scripted case and three
    random runs, checked against a model for overlap, alignment, contents and
    fragmentation. Every mutation tried is caught, apart from one that changes speed
    only.
  - **Binding:** `warden_imports_pool.cc` is the binding, with one pool behind a lock
    (`warden_guest_pool.h`). It is syntax-checked only.
- **Small kernel calls (done).** These are in `warden_imports_misc.cc`, which is
  syntax-checked only:
  - **`XeCryptSha`:** SHA-1 over up to three buffers, cut to the output size
    (`warden_crypt.cc`, using the TinySHA1 the XEX reader already uses). It is checked
    against hashlib by `test_xecrypt_sha` (`tools/crypt_host.cc`).
  - **Calls with nothing to do here:**
    - `KeEnterCriticalRegion` and `KeLeaveCriticalRegion`: no kernel APCs are delivered.
    - `KeLockL2` and `KeUnlockL2`: host caches can't be locked.
    - `KeSetCurrentProcessType`: there is one process.
    - `KeEnableFpuExceptions`: translated code takes no traps.
  - **`KeQueryBasePriorityThread` / `KeSetBasePriorityThread`:** kept per thread
    object, so the title reads back what it set. Host scheduling is unchanged.
  - **`KeBugCheck` / `KeBugCheckEx`:** logged with the guest call chain, then the
    thread stops, as an uncaught raise does.
- **Kernel timers (done).** `NtCreateTimer`, `NtSetTimerEx` and `NtCancelTimer` were
  missing.
  - **The timer object:** `GuestTimer`, a dispatcher object, so the title waits on it
    with the waits the runtime already has. A notification timer stays signalled; a
    synchronization timer clears when a wait takes it.
  - **The schedule** (`warden_timer.cc`):
    - a negative due time is relative, a positive one is absolute system time, and a
      time already past means now;
    - deadlines are on the steady clock, so a wall-clock change doesn't move them;
    - a periodic timer fires again one period after each deadline, and periods missed
      while the process slept are skipped rather than fired in a burst.
  - **Tests:** `test_kernel_timers` (`tools/timer_host.cc`) uses a simulated clock.
    Every mutation tried is caught, apart from two equivalent ones; the line they
    touched was simplified.
  - **The binding** (`warden_imports_timer.cc`) runs one host thread that sleeps until
    the earliest deadline and signals what is due. It is syntax-checked only.
  - **Not delivered:** completion routines (APCs), because the runtime has none. They
    are logged, and the timer is still signalled.
- **XAM information, disc swap and object calls (done).** These are in
  `warden_imports_xam_info.cc`, which is syntax-checked only:
  - **`XamGetLanguage`:** the app's language option. `warden_locale.cc` now accepts
    every language the console has a code for, not only Origins' three, and
    `ExGetXConfigSetting` shares it (`test_language_codes`).
  - **`XamGetLocaleEx`:** the United States locale, matching the runtime's XConfig
    country.
  - **`XamGetExecutionId`:** the executable's 24-byte execution header, read from
    `default.xex` while the modules are registered and copied once into a pool block.
  - **`XamSwapDisc`:** completes at once, signalling the title's event. Both of
    Inquisition's discs are always present: the install disc is installed and the play
    disc is the game's folder. `XamSwapCancel` has nothing pending to cancel.
  - **`ObReferenceObject` / `ObIsTitleObject`:** nothing to count, and every object is
    the title's.
  - **`NtDuplicateObject`:** gives a second handle to the same object, and closes the
    source when asked. Pseudo-handles are refused and logged.
- **XAM tasks, memory, overlapped results and launch data (done).** These are in
  `warden_imports_xam_tasks.cc`, which is syntax-checked only:
  - **`XamTaskSchedule`:** runs callback(message) on a guest thread of its own, as
    Xenia does. The EA library's cache worker is scheduled this way. Thread creation
    now lives in `CreateGuestThread` (`warden_threads.h`), which `ExCreateThread` shares.
  - **`XamTaskShouldExit`** is never true; **`XamTaskCloseHandle`** closes the task's
    thread handle.
  - **`XamAlloc` / `XamFree`:** zeroed blocks from the kernel pool.
  - **`XamGetOverlappedResult`:** the result an XAM call left in its overlapped
    structure. These XAM calls complete before they return, so a call still pending is
    reported incomplete.
  - **`XamLoaderSetLaunchData` / `XamLoaderGetLaunchData`:** kept for the current run,
    up to 1 KB. A relaunch ends the process here, so nothing survives it.
- **Memory queries (done).** `NtQueryVirtualMemory`, `MmQueryAllocationSize`,
  `MmQueryAddressProtect`, `MmFreePhysicalMemory` and `MmMapIoSpace` were missing.
  - **The region map:** the guest heap now records every virtual and physical
    allocation, with its protection, in `warden_regions.cc`. It answers "which region
    holds this address" from the page asked about to the region's end, including the
    free space between allocations. Allocating over an existing allocation splits or
    trims it.
  - **Physical memory** is answered in whichever of the 0xA0000000, 0xC0000000 and
    0xE0000000 views the title asked through.
  - **Tests:** `test_memory_regions` (`tools/regions_host.cc`). Every mutation tried
    is caught, apart from two that behave identically.
  - **The binding** (`warden_imports_memory.cc`) is syntax-checked only.
  - **`MmFreePhysicalMemory`** keeps the memory, as `NtFreeVirtualMemory` does.
    **`MmMapIoSpace`** returns 0: there are no device registers.
- **Symbolic links, driver calls, DPCs and three video calls (done).**
  - **`ObCreateSymbolicLink` / `ObDeleteSymbolicLink`:** a title links a name of its
    own ("cache:") to a device path and opens files through it. `warden_symlinks.cc`
    keeps the table, with Xenia's canonical paths and a stripped `\??\`. Names are
    matched without case, the longest name covering a path wins, and links to links
    are followed up to 8 deep. `ParseGuestPath` (`warden_fs.cc`) resolves every path
    through the table before looking for its device.
    - **Tests:** `test_symbolic_links` (`tools/symlinks_host.cc`). Every mutation tried
      is caught, apart from four that behave identically.
  - **Share access, `IoCompleteRequest`, `IoInvalidDeviceRequest`:** only a title's own
    file system driver calls these, and this runtime sends no request to one. They are
    logged and answered as a driver with nothing open would be.
  - **`NtDeviceIoControlFile`:** as Xenia, the two disk queries the cache code makes,
    for Xenia's cache size. Any other code is refused.
  - **`KeInitializeDpc` / `KeInsertQueueDpc`:** queued DPCs run in order on a host
    thread attached to the guest, as the graphics interrupt is delivered. Queuing one
    already queued returns FALSE. **`KiApcNormalRoutineNop`** does nothing.
  - **`ExRegisterTitleTerminateNotification`:** routines are kept and logged but never
    called, because the process ends with the title.
  - **`ExEventObjectType`** and the mutant, semaphore and timer object types are
    exported variables. Each gets an address of its own, which is all a title compares.
  - **`VdCallGraphicsNotificationRoutines`, `VdEnableDisableClockGating`,
    `VdSetDisplayModeOverride`:** answered 0, as Xenia does.
  - **Still to do:** `NtQueueApcThread` needs APCs delivered at alertable waits,
    which the runtime does not have yet.
  - The bindings (`warden_imports_io.cc`, `warden_imports_dpc.cc`) are syntax-checked
    only.

## Phase 1 - a function map (the work DAORecomp did for Origins)

XenonRecomp needs a TOML configuration: the function boundaries, the jump tables, and
the places its analysis gets wrong. For Origins that came from DAORecomp. Here it must
be built: XenonAnalyse for the first pass, then iterating on recompile errors and
`tools/find_missed_switches.py`'s findings. Upstream's `tools/recompile.py` is the
driver to adapt (`config/DAO*.toml` become this title's).

**Started (2026-12): `tools/dai/recomp_setup.py`.** It makes the starting point from your
own disc, all under `work/dai/` (git ignores it; nothing there is ever committed):

1. `extract <disc.iso>` copies the title's executables (every `.xex` outside
   `$SystemUpdate` with title ID 45410997: `Default.xex`, `DA3.Main.xex`, `DA3.Splash.xex`,
   `Engine.BuildInfo.xex`) to `work/dai/xex/` and records their SHA-1s, versions and
   image ranges in `work/dai/manifest.json`. Overlapping image ranges are reported, since
   two modules would then share `sub_` names. Step 0 measured none.
2. `config` loads each with the app's loader and writes `work/dai/config/<module>.toml`.
   It finds the eight register save and restore helpers by their whole instruction runs,
   and lists the candidates when there is more than one. Every optimisation is off, and
   `skip_lr` stays off (the exception search above needs it). `longjmp` and `setjmp` are
   left for hand work.
3. `analyse --bin <XenonAnalyse>` writes each module's jump tables, and
   `recompile --bin <XenonRecomp>` writes `work/dai/ppc/<module>/`. XenonRecomp reads LZX
   executables itself.
4. `status` says which step is next.

Tested on a synthetic disc by `test_recomp_setup`, with stand-ins for the two programs.
XenonRecomp and XenonAnalyse are built as upstream's `docs/TOOLCHAIN.md` describes.

**First run on the real discs (2026-12-06).** Every step worked on all four modules.
Default and Engine.BuildInfo recompiled clean; DA3.Main left 2,511 instructions
unrecognized and DA3.Splash 4,702, about 60 forms in all, mostly VMX
([`data/dai-recompile-gaps.md`](data/dai-recompile-gaps.md)). The six helpers not
found in the two small modules are not referenced.

**Those instructions are now added** by `tools/patch_xenonrecomp.py`'s "DAI Phase 1
instructions" group (every form in the two tables, plus the CR6 result of `vcmpgtub.`
and `vcmpgtuh.`). `tools/dai/test_vmx_ops.py` checks each one end to end: it encodes the
instruction, has a built XenonRecomp translate it, compiles and runs the result, and
compares it with a big-endian PowerPC model on random and edge inputs (5,824 checks of 60
forms pass). The second recompile left no unrecognized instruction; a second group then
took its last warnings (55 `vpkd3d128` float16_4 packs with other pack/shift fields and
one `rlwimi.`), checked the same way, also built for arm64 and run under qemu
(`test_vmx_ops.py --aarch64`: the same 7,360 checks pass through simde's NEON path).

**Compiling it for arm64:** `recomp_setup.py compile --target arm64-win` compiles every
generated file (no linking) with clang-cl for aarch64-pc-windows-msvc against the xwin
winsysroot: the phone's instruction set and simde's NEON path, without the NDK.
`--target android` does the same with the NDK's clang once it is installed. An
interrupted run resumes. First run (2026-12-06): all 804 files of the four modules
compiled for arm64 at -O2 with no error, in about 6 minutes, and the same with the NDK
r28c (`--target android`): no error, about 7 minutes. Phase 1's "compiles for arm64" is
met. Still to do in it: `longjmp`/`setjmp`.

Done when: XenonRecomp emits C++ for the whole image and it compiles for arm64.

## Phase 2 - host boot (no Android)

Build the generated code with the inherited runtime's console layer on a desktop
(upstream did this on Windows against DAORecomp's reference build) and boot to the
first frame. Expect the work to be: imports reached at boot (from step 0's gap list),
thread and synchronisation behaviour under a heavier engine, and memory: Frostbite
manages its own heaps and is likely to use physical-memory APIs harder than Origins.

Done when: the title screen draws on the host.

**Where it stands (2026-12-11).** On the Linux host, with Xenia's Vulkan backend
running headless (`DAI_HOST_GPU=vulkan`, Mesa's software rasteriser), the game boots
from the launcher to the main menu, through character creation and the world state
screen, loads Frostback Mountains, plays the whole opening cinematic and reaches the
first in-game area. 25-minute runs finish with no crash, peak memory 3.3 GB. Phase 2's
"title screen draws" goal is passed. It is not on Android yet, and the picture is
wrong: lighting is far too dark and skin comes out blue (Phase 3).

How it got there, in order, with the bug each step fixed:

| Reached | Fix (shared runtime unless noted) |
|---|---|
| Frostbite's file system and settings | game data reads through the host's file layer; stand-in content packages |
| Main menu without random crashes | `NtDuplicateObject` now accepts the current-thread pseudo-handle: DA3.Main's 32 per-thread scratch arenas all fell to arena 0, so threads shared zlib and job memory (bcf3c4e) |
| Steady loading | PCRs below bit 15 so `mtmsrd r13,1` masks interrupts; interrupts respect masked sections (569b32a); real memory barriers and reservations (b777fe3, dd8911a) |
| Past the 135 s GPU stall | Vulkan mode with memexport readback that writes back only the dwords a draw changed (35063f8, 74235f7); the GPU write watch survives `vm.max_map_count` (4b6d804) |
| Flat memory, no stalls | the headless swap still closes each frame (12c2db8) |
| Video, sound calls | jump tables with a copied index (e70cc69); XMA input buffers, silent XMA (7e30b6e) |
| Character creation | decommitted guest pages come back zero-filled (c50a4cd) |
| **Frostback Mountains loads** | `KeTlsAlloc`/`KeTlsFree` clear the slot on every thread, not only the caller's: DA3.Main's small-block pools keep a per-thread cache in a TLS slot, and a new pool that got a dead pool's slot back found the dead pool's freed caches on the other threads, so two threads handed out the same blocks (069583f) |

Tools that found these, all in `tools/dai/host/` and off unless asked for:
`WARDEN_READ_LOG` + `pack_reads.py` (replay a run's file reads on another machine,
game data never leaves the player's machines except as that private pack),
`DAI_HOST_SHOT_EVERY` (headless screenshots), the DA3.Main heap checker
(`DAI_HOST_HEAPCHECK`), pool and allocator watches (`DAI_HOST_POOLWATCH`,
`DAI_HOST_ALLOCWATCH`), loader and race watches (`DAI_HOST_OPWATCH`,
`DAI_HOST_RACEWATCH`), `DAI_HOST_SNAPSHOT` (every guest thread's state at exit).

**Next:** the dark/blue lighting, from a replay of the opening cinematic, then playing
on into the level.

**Where it stood (2026-12-06).** The host is Linux x86-64 (`tools/dai/host/`,
`build_host.py`): the runtime tree, the console layer less its Android-only files, and
the four modules' code linked into one program, `dai_host <game folder>`, with no
window, GPU or sound yet. Imports nobody wrote are weak stubs that log their first call;
symbols of the parts left out are traps that name themselves if called.

- The launcher (default.xex) runs, loads DA3.Splash.xex through `XexLoadImage`, runs its
  DllMain and calls its entry. The splash starts its threads, polls the pads, sets up
  the ring buffer and presents frames (`VdSwap`, completed at the next vblank since
  there is no GPU), and its worker finishes its first job.
- Found and fixed on the way, all in shared code:
  - **Guest memory:** the 0xE0000000 view ran a page past the 4 GiB reservation and
    corrupted the host's heap (`warden_memory.cc`).
  - **FPU traps:** a new guest thread's FPSCR copy started at zero; on x86 that unmasked
    every FP exception (`warden_guest.cc`).
  - **Build check:** the launcher's entry points start with `mflr r12` at 44%, under
    the Origins threshold (`warden_boot.cc`).
  - **Jump tables:** XenonAnalyse found none in any module, because this compiler
    orders a table's instructions differently. A new group in
    `tools/patch_xenonrecomp.py` follows each `bctr` instead: Main 330 tables, Splash
    113, Default 1. XenonRecomp then merges the case blocks it had split into
    functions of their own back into their switch's function (1,535 in Main, 108 in
    Splash).
  - 35 `bctr`s with a bound are still not followed (Main 32, Splash 3).
- **Next:** the splash's JPEG decoder (libjpeg's `read_markers`) meets a marker it does
  not know, and calls its error handler through a null pointer. Then DA3.Main.

## Phase 3 - GPU

**Started on the host (2026-12-11).** Xenia's Vulkan backend draws the menus, the
loading screens and the cinematic correctly in shape, but in 3D scenes lighting is far
too dark and skin is blue. Not yet known whether it is a format, a resolve or a
software-rasteriser difference; a replay of the opening cinematic is being made so it
can be tested off the player's machine.

Xenia's Vulkan backend, as grafted by upstream (docs/GRAFT.md, EDRAM.md), with
Inquisition's render targets, formats and shaders. Upstream's per-area fixes do not
carry over; the method (frame captures, `compare_frames.py`) does.

**Drivers on the Fold 5.** The inherited app already takes imported Vulkan drivers
(libadrenotools `.zip` packages: a `meta.json` naming the library; Options -> Visual ->
Experimental, `VulkanDrivers.java`, `warden_vulkan_loader.cc`), and upstream measured
several Turnip builds on the same chip, Snapdragon 8 Gen 2 / Adreno 740
(`docs/DRIVERS.md`). The owner has an "ETK Turnip 26.1.3" package for this phase. Its
`meta.json` calls it an a6xx driver for the Adreno 650, but its device table includes
the Adreno 730/740/750 (FD740), so it is a candidate for the Adreno 740. It is measured
against the system driver once something draws, as `DRIVERS.md` did. Driver libraries
are never committed (`.so` is under the material rule).

**On the phone (started 2026-12-14).** The first Android run uses files copied from a
computer, not the on-device build:

- **Game code:** `tools/dai/build_gamecode.py` compiles the four modules with the NDK
  (hooks.h forced in, as `daogame`) and links `libdaigame.so`, which names itself
  (`warden_gamecode_title` "DAI"). The runtime loads it from `files/gamecode/`
  (`warden_game_library.cc`): `PPCFuncMappings_Default` for the executable, and each
  DLL's table filled after the modules are registered (`warden_runtime.cc`). The
  Origins functions the runtime names stay null, as on the host.
- **Imports:** every import the modules declare must be in `libwarden.so`.
  `tools/gen_import_stubs.py` now takes the names from `work/dai/ppc` or, without it,
  from `docs/data/dai-imports.txt`, which `build_gamecode.py` writes.
- **Lighting:** for Inquisition `warden_gpu.cc` turns on memexport readback and the two
  fixes the host has on by default (`DAO_HACK_READBACK_SMALL=8192`,
  `DAO_HACK_3D_SWAP_RB=1`).
- **Files on the phone** (the app's shared folder, `Android/data/<package>/files/`,
  which a computer reaches over USB): the play disc's files in `gamedata/`
  (default.xex, the three DLLs, `Data/`), the four install packages in
  `content/00000002/<content ID>/` with their `.name` files (the runtime points
  `WARDEN_PACKAGES_DIR` there), and `gamecode/libdaigame.so`, which the app copies into
  its private files (a library cannot load from the shared folder). With
  `gamedata/DA3.Main.xex` present the launcher skips the Origins disc, title update and
  Build steps (`GameData.isInquisition`).
- **The APK** builds without the player's executable: `tools/dai/default_headers.py`
  writes default.xex's three generated headers (layout, patched context, import names)
  into `work/dai/ppc/Default`, which the runtime is compiled against
  (`gen_cmake_sources.py`); then `./gradlew :app:assembleDebug`. First built
  2026-12-15 in the cloud (52 MB).

## Phase 4 - Android

The inherited app shell, the on-device toolchain (PLAN Phase 12 upstream: the APK
holds no game code and builds it on the device from the player's disc), input, audio
(XMA through the inherited decoder), and performance on a handheld GPU. Inquisition's
console version was already demanding on the Xbox 360; treat a playable frame rate on a
phone-class GPU as unknown until measured.

## Releases

The owner's decision (2026-12-06): only the completed game APK is published, as a
download attached to a GitHub Release, never committed. Assessment builds are handed
over directly and not released. The released APK holds no game code: as upstream's, it
builds the game's code on the device from the player's own discs.

## What is deliberately not carried over

- The companion deck (second screen), Origins' save browser, mod import (Eclipse
  formats), the glyph remapping tables, photo mode hooks, and every guest address in
  `warden_game.cc`: all written against Origins' executable or data. They stay in the
  tree until Phase 2 replaces them, because the build references them; the inventory
  (`docs/DAI-INVENTORY.md`) lists them.
- `app/src/main/assets/gamecode/sources.json`: hashes of Origins' recompiled sources,
  meaningless for another title. Regenerated by `tools/gen_gamecode_recipe.py --sources`
  once Phase 1 produces this title's.

## Rules inherited from upstream that still apply

- The repository and every APK hold no game material: no executables, data, extracted
  files or recompiled code. Before a commit this must print nothing:
  `git diff --cached --name-only | grep -Ei '\.(iso|xex|xexp|erf|gda|tlk|sb|toc|cas|cat|apk|so)$|^TU_|^build/|^recomp/|^work/'`
- No online functionality in the game runtime.
