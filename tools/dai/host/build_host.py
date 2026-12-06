#!/usr/bin/env python3
"""
build_host.py - Phase 2's host program: Inquisition's translated code with the inherited
runtime's console layer, on a Linux x86-64 host (docs/DAI-PLAN.md, Phase 2).

What it links, each compiled once and kept until its source changes:

  the runtime tree     build/runtime-obj/linux, from tools/compile_runtime.py --target linux
  the console layer    app/src/main/cpp's warden_*.cc, less the Android-only files (window,
                       input, audio, GPU, upscalers, JNI) and the Origins game-code loader
  the host's own       tools/dai/host/*.cc: main, the game-code interface, the stand-ins
  import stubs         a weak stub for every import of the modules built, as
                       tools/gen_import_stubs.py makes them for Origins
  the game's code      work/dai/ppc/<module>, from tools/dai/recomp_setup.py recompile,
                       with the runtime's hooks.h force-included as on the phone

Everything goes to build/dai/host (git ignores build/). Nothing here is game material:
the program is linked from the player's own recompile, in work/.

    python3 tools/dai/host/build_host.py                       Default and Engine.BuildInfo
    python3 tools/dai/host/build_host.py --module DA3.Main     ... and a DLL (repeatable)
    build/dai/host/dai_host work/dai/xex --seconds 30
"""
import argparse
import concurrent.futures
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))

import compile_runtime  # noqa: E402
import gen_import_stubs  # noqa: E402

HOST = ROOT / "tools" / "dai" / "host"
APP = ROOT / "app" / "src" / "main" / "cpp"
HOOKS = ROOT / "app" / "src" / "main" / "assets" / "gamecode" / "hooks.h"
WORK = ROOT / "work" / "dai"
OUT = ROOT / "build" / "dai" / "host"
RUNTIME_OBJ = ROOT / "build" / "runtime-obj" / "linux"
XENON = ROOT / "third_party" / "XenonRecomp"

# The executable and the small DLL are always built; the large ones on request.
BASE_MODULES = ["Default", "Engine.BuildInfo"]

# Console-layer files that need Android, a GPU or a window, or that load Origins' code.
EXCLUDE = {
    "jni_bridge.cc",              # the Java side
    "warden_runtime.cc",          # the phone's boot: dai_host_main.cc repeats it
    "warden_app_context.cc", "warden_window.cc",
    "warden_gpu.cc", "warden_fsr3.cc", "warden_upscale.cc", "warden_lsfg.cc",
    "warden_frame_generation.cc", "warden_vulkan_loader.cc",
    "warden_game_library.cc",     # dlopen of libdaogame.so: dai_host_game.cc instead
    "dao_addin_android.cc", "dao_archive_android.cc", "dao_convert_android.cc",
    "warden_xma_real.cc",         # FFmpeg's XMA decoder, not built here
}

INCLUDES = ([HOST / "shim"] + list(compile_runtime.INCLUDES) + [APP] +
            [XENON / "thirdparty" / "simde", XENON / "XenonUtils",
             XENON / "thirdparty" / "TinySHA1", XENON / "thirdparty" / "tiny-AES-c",
             XENON / "thirdparty" / "libmspack" / "libmspack" / "mspack",
             XENON / "thirdparty" / "libmspack" / "libmspack",
             XENON / "thirdparty" / "fmt" / "include"])


# Sources the phone's warden library compiles beside its own (CMakeLists.txt), and
def extra_sources():
    gen = OUT / "gen" / "xex_patcher.cpp"
    gen.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([sys.executable, str(ROOT / "tools" / "gen_xex_patcher.py"), "--out", str(gen)],
                   check=True, capture_output=True)
    mspack = XENON / "thirdparty" / "libmspack" / "libmspack" / "mspack"
    return [XENON / "thirdparty" / "tiny-AES-c" / "aes.c", gen, mspack / "lzxd.c",
            mspack / "system.c"]


def c_command(src, obj):
    cc = os.environ.get("DAI_CC") or shutil.which("clang") or "clang"
    return [cc, "-c", "-O2", "-fPIC", "-w", "-I", str(src.parent), "-o", str(obj), str(src)]


def cxx():
    return os.environ.get("DAI_CXX") or shutil.which("clang++") or "clang++"


def runtime_command(src, obj, gen):
    # The console layer: as warden's own flags (CMakeLists.txt), with the game-code
    # interface force-included and the executable's generated headers on the path.
    args = [cxx(), "-c", "-std=c++20", "-O1", "-g", "-fPIC", "-fexceptions", "-frtti",
            "-march=x86-64-v3", "-w", "-include", str(APP / "warden_game_library.h"),
            "-I", str(gen)]
    for inc in INCLUDES:
        args += ["-I", str(inc)]
    return args + ["-o", str(obj), str(src)]


def game_command(src, obj, gen, opt):
    # The game's code: hooks.h force-included, as libdaogame.so is built.
    return [cxx(), "-c", "-std=c++17", "-" + opt, "-fPIC", "-march=x86-64-v3", "-w",
            "-include", str(HOOKS), "-include", str(HOST / "dai_host_hooks.h"),
            "-I", str(gen), "-I", str(XENON / "thirdparty" / "simde"),
            "-o", str(obj), str(src)]


def stale(src, obj, extra=()):
    if not obj.is_file():
        return True
    built = obj.stat().st_mtime
    # The game's code also depends on the two headers forced into it.
    extra = list(extra) + ([HOOKS, HOST / "dai_host_hooks.h"] if src.suffix == ".cpp" else [])
    return any(p.stat().st_mtime > built for p in [src, *extra])


def compile_all(jobs, label, work):
    """work: [(src, obj, command)]; compiles what is stale, returns the failures."""
    todo = [(s, o, c) for s, o, c in work if stale(s, o)]
    print("%-14s %d sources, %d to compile" % (label, len(work), len(todo)), flush=True)
    failed = []

    def one(item):
        src, obj, command = item
        obj.parent.mkdir(parents=True, exist_ok=True)
        r = subprocess.run(command, capture_output=True, text=True)
        if r.returncode != 0:
            obj.unlink(missing_ok=True)
            return src, r.stderr
        return src, None

    done = 0
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for src, err in pool.map(one, todo):
            done += 1
            if err is not None:
                failed.append((src, err))
                print("  FAILED %s\n%s" % (src.name, "\n".join(err.splitlines()[:6])), flush=True)
            elif done % 50 == 0:
                print("  %d/%d" % (done, len(todo)), flush=True)
    return failed


def write_stubs(modules):
    names = set()
    for module in modules:
        gen_import_stubs.SHARED_HEADER = WORK / "ppc" / module / "ppc_recomp_shared.h"
        names.update(gen_import_stubs.read_imports())
    names = sorted(names)
    text = gen_import_stubs.generate(names, gen_import_stubs.classify_all(names))
    out = OUT / "gen" / "import_stubs.cc"
    out.parent.mkdir(parents=True, exist_ok=True)
    if not out.is_file() or out.read_text(encoding="utf-8") != text:
        out.write_text(text, encoding="utf-8", newline="\n")
    print("import stubs   %d imports across %s" % (len(names), ", ".join(modules)))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[1])
    ap.add_argument("--module", action="append", default=[],
                    help="a DLL to build in as well (DA3.Main, DA3.Splash)")
    ap.add_argument("--opt", default="O1", help="the game code's optimisation (default O1)")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    a = ap.parse_args()

    modules = BASE_MODULES + [m for m in a.module if m not in BASE_MODULES]
    for module in modules:
        if not (WORK / "ppc" / module / "ppc_func_mapping.cpp").is_file():
            raise SystemExit("error: no recompiled %s in work/dai/ppc (recomp_setup.py recompile)" % module)
    runtime_objs = sorted(RUNTIME_OBJ.glob("*.o"))
    if not runtime_objs:
        raise SystemExit("error: no runtime objects in %s "
                         "(python3 tools/compile_runtime.py --target linux --scope android)"
                         % RUNTIME_OBJ.relative_to(ROOT))

    default_gen = WORK / "ppc" / "Default"
    work = []
    for src in sorted(APP.glob("*.cc")):
        if src.name not in EXCLUDE:
            work.append((src, OUT / "obj" / "warden" / (src.stem + ".o"),
                         runtime_command(src, OUT / "obj" / "warden" / (src.stem + ".o"), default_gen)))
    for src in sorted(HOST.glob("*.cc")):
        work.append((src, OUT / "obj" / "host" / (src.stem + ".o"),
                     runtime_command(src, OUT / "obj" / "host" / (src.stem + ".o"), default_gen)))
    for src in extra_sources():
        obj = OUT / "obj" / "extra" / (src.stem + ".o")
        command = c_command(src, obj) if src.suffix == ".c" else runtime_command(src, obj, default_gen)
        work.append((src, obj, command))
    stubs = write_stubs(modules)
    stub_obj = OUT / "obj" / "host" / "import_stubs.o"
    stub_cmd = runtime_command(stubs, stub_obj, default_gen)
    stub_cmd[stub_cmd.index("-include") + 1] = str(HOOKS)
    work.append((stubs, stub_obj, stub_cmd))
    failed = compile_all(a.jobs, "console layer", work)

    game_objs = []
    for module in modules:
        gen = WORK / "ppc" / module
        sources = sorted(gen.glob("ppc_recomp.*.cpp"), key=lambda p: int(p.stem.split(".")[1]))
        sources.append(gen / "ppc_func_mapping.cpp")
        items = []
        for src in sources:
            obj = OUT / "obj" / module / (src.stem + ".o")
            items.append((src, obj, game_command(src, obj, gen, a.opt)))
            game_objs.append(obj)
        failed += compile_all(a.jobs, module, items)
    if failed:
        print("%d sources failed" % len(failed))
        return 1

    objs = [o for _, o, _ in work] + game_objs + runtime_objs
    # What is still unresolved belongs to the parts the host leaves out (the GPU's and
    # upscalers' callbacks, input, the real XMA decoder): one more link names it, and
    # each gets a stub that says which and stops the program if it is ever called.
    unresolved = link(objs, OUT / "probe", demangle=False)
    trap_src = write_traps(unresolved)
    trap_obj = OUT / "obj" / "host" / "unresolved_traps.o"
    subprocess.run([cxx(), "-c", "-o", str(trap_obj), str(trap_src)], check=True)
    objs.append(trap_obj)
    program = OUT / "dai_host"
    undefined = link(objs, program)
    if undefined:
        print("link FAILED: %d undefined symbols (build/dai/host/link.log)" % len(undefined))
        for name in undefined[:40]:
            print("  " + name)
        return 1
    print("linked %s (%.1f MB), %d unresolved symbols trapped"
          % (program.relative_to(ROOT), program.stat().st_size / 1e6, len(unresolved)))
    return 0


def link(objs, program, demangle=True):
    """Links; returns the undefined symbols (none: linked)."""
    rsp = OUT / "link.rsp"
    rsp.write_text("\n".join(str(o) for o in objs) + "\n", encoding="utf-8")
    command = [cxx(), "-fuse-ld=lld", "-o", str(program), "@" + str(rsp),
               "-Wl,--error-limit=0", "-lz", "-lpthread", "-ldl", "-lm"]
    if not demangle:
        command.append("-Wl,--no-demangle")
    if os.environ.get("DAI_HOST_STATIC") == "1":
        # One self-contained program (no shared libraries), to run on any x86-64
        # Linux, such as a bare WSL image.
        command.append("-static")
    r = subprocess.run(command, capture_output=True, text=True)
    pathlib.Path(program).with_suffix(".unlinked").unlink(missing_ok=True)
    if r.returncode == 0:
        if not demangle:
            pathlib.Path(program).unlink(missing_ok=True)
        return []
    (OUT / "link.log").write_text(r.stderr, encoding="utf-8")
    if "undefined symbol: " not in r.stderr:
        raise SystemExit("link failed (build/dai/host/link.log):\n" + r.stderr[-2000:])
    return sorted({line.split("undefined symbol: ", 1)[1].strip()
                   for line in r.stderr.splitlines() if "undefined symbol: " in line})


def write_traps(names):
    # Assembly, so that any symbol - a C++ method, a C function - can be defined by its
    # mangled name without its declaration.
    out = OUT / "gen" / "unresolved_traps.S"
    lines = ["// Generated by tools/dai/host/build_host.py: symbols the host build leaves out.",
             "\t.section .rodata"]
    for i, name in enumerate(names):
        lines.append(".Lname%d: .asciz \"%s\"" % (i, name))
    lines.append("\t.text")
    for i, name in enumerate(names):
        lines += ["\t.globl %s" % name, "\t.type %s, @function" % name, "%s:" % name,
                  "\tleaq .Lname%d(%%rip), %%rdi" % i, "\tjmp dai_host_unresolved@PLT"]
    out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("unresolved     %d symbols trapped (%s)" % (len(names), out.relative_to(ROOT)))
    return out


if __name__ == "__main__":
    sys.exit(main())
