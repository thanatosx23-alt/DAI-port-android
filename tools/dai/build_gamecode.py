#!/usr/bin/env python3
"""
build_gamecode.py - Inquisition's game code for the phone: libdaigame.so (Phase 3).

The four modules' translated code (tools/dai/recomp_setup.py recompile, in work/dai/ppc)
compiled with the Android NDK and linked into one library, as the Origins app's
libdaogame.so is built (app/src/main/cpp/CMakeLists.txt, the `daogame` target):

  - every file with the runtime's hooks.h force-included, C++17, -O2, warnings off;
  - a shim of its own (written here) that tells the runtime what it is loading:
    the ABI (warden_gamecode_abi.h, the same hooks), the title ("DAI"), and
    default.xex's layout as XenonRecomp translated it. The runtime then takes
    PPCFuncMappings_Default for the executable and each DLL's PPCFuncMappings_<prefix>
    for its call table (warden_game_library.cc, warden_runtime.cc);
  - linked against libwarden.so by name (a stub of that name here, so no APK build is
    needed first): the device's linker binds the game's calls to the runtime's imports
    in the app's own libwarden.so when the runtime loads this.

Every import the modules declare must be in that libwarden.so, implemented or as a
weak stub. This also writes the list of import names (docs/data/dai-imports.txt, disc
structure, fine to commit) from which tools/gen_import_stubs.py makes the stubs when
the APK is built where work/dai is not.

The library holds the game's code translated: it never goes in the repository or the
APK. It goes to the player's own phone (the app copies it in from its folder:
Android/data/dev.dairecompandroid.duo/files/gamecode/libdaigame.so).

    python3 tools/dai/build_gamecode.py [--jobs N] [--ndk DIR]

Dragon Age II (DA2 Mobile) the same way, from work/da2 (recomp_setup.py --work work/da2):
default.xex alone, title "DA2", build/da2/gamecode/libda2game.so and
docs/data/da2-imports.txt:

    python3 tools/dai/build_gamecode.py --title da2

Resumable: an object is kept until its source or the hooks change. Everything goes to
build/dai/gamecode/ (git ignores build/).
"""
import argparse
import concurrent.futures
import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
# Each title's folders, library, names list and modules (--title).
TITLES = {
    "dai": dict(work="dai", library="libdaigame.so", shim_title="DAI",
                game="Inquisition", modules=["Default", "DA3.Main", "DA3.Splash",
                                             "Engine.BuildInfo"]),
    "da2": dict(work="da2", library="libda2game.so", shim_title="DA2",
                game="Dragon Age II", modules=["default"]),
}
WORK_PPC = ROOT / "work" / "dai" / "ppc"
OUT = ROOT / "build" / "dai" / "gamecode"
LIBRARY = "libdaigame.so"
TITLE = TITLES["dai"]
HOOKS = ROOT / "app" / "src" / "main" / "assets" / "gamecode" / "hooks.h"
ABI_HEADER = ROOT / "app" / "src" / "main" / "cpp" / "warden_gamecode_abi.h"
SIMDE = ROOT / "third_party" / "XenonRecomp" / "thirdparty" / "simde"
NAMES = ROOT / "docs" / "data" / "dai-imports.txt"
API = 33
MODULES = TITLE["modules"]
DECLARATION = re.compile(r"^PPC_EXTERN_FUNC\(__imp__(\w+)\);", re.M)
GUEST_FUNCTION = re.compile(r"^(\w+_)?sub_[0-9A-Fa-f]{8}$")


def ndk_dirs(given):
    if given:
        yield pathlib.Path(given)
    for var in ("ANDROID_NDK_HOME", "ANDROID_NDK_ROOT"):
        if os.environ.get(var):
            yield pathlib.Path(os.environ[var])
    for sdk in (os.environ.get("ANDROID_HOME"), os.environ.get("ANDROID_SDK_ROOT"),
                os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "Sdk"),
                os.path.expanduser("~/Android/Sdk")):
        if sdk and (pathlib.Path(sdk) / "ndk").is_dir():
            yield from sorted((pathlib.Path(sdk) / "ndk").iterdir(), reverse=True)


def find_compiler(given):
    for ndk in ndk_dirs(given):
        for host in ("windows-x86_64", "linux-x86_64", "darwin-x86_64"):
            bindir = ndk / "toolchains" / "llvm" / "prebuilt" / host / "bin"
            # clang++ itself with --target (the .cmd wrappers mangle response files).
            for name in ("clang++.exe", "clang++"):
                if (bindir / name).is_file():
                    sysroot = bindir.parent / "sysroot"
                    return bindir / name, sysroot
    raise SystemExit("error: no Android NDK found (give --ndk, or set ANDROID_NDK_HOME)")


def target_flags(sysroot):
    return ["--target=aarch64-linux-android%d" % API, "--sysroot=" + str(sysroot)]


def abi():
    m = re.search(r'#define WARDEN_GAMECODE_ABI "([0-9a-f]+)"', ABI_HEADER.read_text())
    if not m:
        raise SystemExit("error: no ABI in %s" % ABI_HEADER)
    return m.group(1)


def write_shim(path):
    text = (
        "// Written by tools/dai/build_gamecode.py: what the runtime looks for in\n"
        "// Inquisition's game code as it loads it (warden_game_library.cc).\n"
        "#include <cstdint>\n"
        "extern \"C\" __attribute__((visibility(\"default\"))) const char "
        "warden_gamecode_abi[] = \"%s\";\n"
        "extern \"C\" __attribute__((visibility(\"default\"))) const char "
        "warden_gamecode_title[] = \"%s\";\n"
        "// default.xex's layout as translated (Default's ppc_config.h).\n"
        "extern \"C\" __attribute__((visibility(\"default\"))) const uint64_t "
        "warden_gamecode_config[4] = {\n"
        "    PPC_IMAGE_BASE, PPC_IMAGE_SIZE, PPC_CODE_BASE, PPC_CODE_SIZE};\n"
        % (abi(), TITLE["shim_title"]))
    if not path.is_file() or path.read_text() != text:
        path.write_text(text, newline="\n")


def compile_command(cxx, sysroot, src, obj, gen):
    return ([str(cxx)] + target_flags(sysroot) +
            ["-c", "-std=c++17", "-O2", "-g0", "-w", "-fPIC", "-include", str(HOOKS),
             "-I", str(gen), "-I", str(SIMDE), "-o", str(obj), str(src)])


def stale(src, obj):
    if not obj.is_file():
        return True
    built = obj.stat().st_mtime
    # The module's ppc_config.h and ppc_context.h too: a recompile with other options
    # rewrites them, and objects built against another PPCContext shape must not be
    # linked with new ones (2026-12-17: half of v4 was v3's objects).
    headers = [src.parent / name for name in ("ppc_config.h", "ppc_context.h")]
    return any(p.stat().st_mtime > built
               for p in [src, HOOKS] + [h for h in headers if h.is_file()])


def import_names():
    names = set()
    for module in MODULES:
        header = WORK_PPC / module / "ppc_recomp_shared.h"
        if header.is_file():
            names.update(n for n in DECLARATION.findall(header.read_text(errors="replace"))
                         if not GUEST_FUNCTION.match(n))
    return sorted(names)


def write_names(names):
    text = ("# %s's imports, %s (tools/dai/build_gamecode.py).\n"
            % (TITLE["game"], "all four modules" if len(MODULES) > 1 else "default.xex") +
            "# tools/gen_import_stubs.py makes libwarden.so's weak stubs from this list.\n" +
            "".join(n + "\n" for n in names))
    if not NAMES.is_file() or NAMES.read_text() != text:
        NAMES.write_text(text, newline="\n")
        print("wrote %s (%d imports)" % (NAMES.relative_to(ROOT), len(names)))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    ap.add_argument("--ndk", help="the NDK's folder (default: found under the SDK)")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--names-only", action="store_true",
                    help="only write the imports list (docs/data/<title>-imports.txt)")
    ap.add_argument("--title", choices=sorted(TITLES), default="dai",
                    help="dai (Inquisition, the default) or da2 (Dragon Age II)")
    a = ap.parse_args()
    global WORK_PPC, OUT, NAMES, MODULES, LIBRARY, TITLE
    TITLE = TITLES[a.title]
    WORK_PPC = ROOT / "work" / TITLE["work"] / "ppc"
    OUT = ROOT / "build" / TITLE["work"] / "gamecode"
    NAMES = ROOT / "docs" / "data" / ("%s-imports.txt" % a.title)
    MODULES = TITLE["modules"]
    LIBRARY = TITLE["library"]

    missing = [m for m in MODULES if not (WORK_PPC / m / "ppc_config.h").is_file()]
    if missing:
        raise SystemExit("error: no generated code for %s in %s (recomp_setup.py recompile)"
                         % (", ".join(missing), WORK_PPC))
    write_names(import_names())
    if a.names_only:
        return 0
    if not SIMDE.is_dir():
        raise SystemExit("error: %s missing (the XenonRecomp checkout)" % SIMDE)
    cxx, sysroot = find_compiler(a.ndk)
    print("compiler %s" % cxx)

    work = []
    for module in MODULES:
        gen = WORK_PPC / module
        sources = sorted(gen.glob("ppc_recomp.*.cpp"), key=lambda p: int(p.stem.split(".")[1]))
        sources.append(gen / "ppc_func_mapping.cpp")
        for src in sources:
            obj = OUT / "obj" / module / (src.stem + ".o")
            work.append((src, obj, gen))
    shim = OUT / "dai_shim.cpp"
    OUT.mkdir(parents=True, exist_ok=True)
    write_shim(shim)
    work.append((shim, OUT / "obj" / "dai_shim.o", WORK_PPC / MODULES[0]))

    todo = [w for w in work if stale(w[0], w[1])]
    print("%d files, %d to compile" % (len(work), len(todo)), flush=True)
    started = time.time()
    failed = []

    def one(item):
        src, obj, gen = item
        obj.parent.mkdir(parents=True, exist_ok=True)
        r = subprocess.run(compile_command(cxx, sysroot, src, obj, gen),
                           capture_output=True, text=True, errors="replace")
        if r.returncode != 0:
            obj.unlink(missing_ok=True)
            return src, r.stderr
        return src, None

    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        for done, (src, err) in enumerate(pool.map(one, todo), 1):
            if err is not None:
                failed.append(src)
                print("  FAILED %s\n%s" % (src, "\n".join(err.splitlines()[:6])), flush=True)
            elif done % 25 == 0 or done == len(todo):
                print("  [%d/%d] %.0f min" % (done, len(todo), (time.time() - started) / 60),
                      flush=True)
    if failed:
        raise SystemExit("error: %d files failed to compile" % len(failed))

    # libwarden.so by name only: an empty library with its soname.
    stub_dir = OUT / "stub"
    stub_dir.mkdir(exist_ok=True)
    stub_src = stub_dir / "warden_stub.c"
    stub_src.write_text("// Only the name: the device binds to the app's own libwarden.so.\n")
    r = subprocess.run([str(cxx)] + target_flags(sysroot) +
                       ["-x", "c", "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libwarden.so",
                        "-o", str(stub_dir / "libwarden.so"), str(stub_src)],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit("error: the libwarden.so stub did not link:\n" + r.stderr)

    library = OUT / LIBRARY
    objects = [w[1] for w in work]
    rsp = OUT / "link.rsp"
    rsp.write_text("\n".join('"%s"' % str(o).replace("\\", "/") for o in objects) + "\n")
    link = ([str(cxx)] + target_flags(sysroot) +
            ["-shared", "-o", str(library), "@" + str(rsp),
             # The game's calls among its own functions bound inside it, as daogame.
             "-Wl,-Bsymbolic", "-Wl,-soname," + LIBRARY,
             "-Wl,-z,max-page-size=16384",
             # The app's C++ library (ANDROID_STL=c++_shared), not a copy of its own.
             "-nostdlib++", "-lc++_shared",
             "-L" + str(stub_dir), "-Wl,--no-as-needed", "-lwarden", "-lm", "-ldl"])
    print("linking %d objects" % len(objects), flush=True)
    r = subprocess.run(link, capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        raise SystemExit("error: the link failed:\n" + "\n".join(r.stderr.splitlines()[:30]))
    digest = hashlib.sha256(library.read_bytes()).hexdigest()
    print("built %s, %.1f MB, SHA-256 %s" % (library, library.stat().st_size / 1e6, digest))
    print("next: copy it to the phone's Android/data/%s/files/gamecode/"
          % ("dev.da2recompandroid.duo" if TITLE["work"] == "da2" else "dev.dairecompandroid.duo"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
