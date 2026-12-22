#!/usr/bin/env python3
"""
recomp_setup.py - Phase 1's first step: Inquisition's executables, and a XenonRecomp
configuration to start from for each.

Origins' port starts from DAORecomp's finished configuration. Inquisition has none, so
this makes the starting point (docs/DAI-PLAN.md, Phase 1) from your own disc:

  extract  copies the game's executables off a disc image (or an extracted folder) into
           work/dai/xex/ - the launcher and its title modules: every .xex outside
           $SystemUpdate that carries the title's ID (Inquisition: Default.xex,
           DA3.Main.xex, DA3.Splash.xex, Engine.BuildInfo.xex) - and records each one's
           SHA-1, version and image range in work/dai/manifest.json.
  config   loads each executable with the app's own loader, finds the register save and
           restore helpers XenonRecomp needs by their instruction sequences, and writes
           work/dai/config/<module>.toml with every optimisation off and skip_lr off
           (the exception search, warden_seh.cc, reads the saved return addresses).
  analyse  runs XenonAnalyse on each executable for its jump tables
           (work/dai/config/<module>_switch_tables.toml).
  recompile  runs XenonRecomp on each configuration into work/dai/ppc/<module>/.
  compile  compiles each module's generated C++ (compile only, never linking) for a
           target and reports what the compiler rejects: arm64-win (clang-cl for
           aarch64-pc-windows-msvc against the xwin winsysroot - the same arm64 code
           through simde's NEON path, with no NDK needed), android (the NDK's
           aarch64-linux-android33-clang++, as tools/compile_check.py) or host
           (x86_64 Windows). Objects go to build/dai/compile/<target>/<module>/; a
           file whose object is newer is skipped, so an interrupted run resumes.
  status   says what is there and what is next; changes nothing.

Everything it writes is under work/, which git ignores: the executables are game
material, and the generated C++ is translated game code. Neither is ever committed.

What it cannot find by itself: longjmp and setjmp (the README of XenonRecomp: look for
the caller of RtlUnwind), and functions whose bounds the analysis gets wrong. Those are
the hand work of Phase 1, added to the configuration as recompiles fail.

Usage:
  python3 tools/dai/recomp_setup.py extract "DAI disc 2.iso"
  python3 tools/dai/recomp_setup.py config
  python3 tools/dai/recomp_setup.py analyse   --bin path/to/XenonAnalyse
  python3 tools/dai/recomp_setup.py recompile --bin path/to/XenonRecomp
  python3 tools/dai/recomp_setup.py compile --target arm64-win [--module DA3.Splash]
  python3 tools/dai/recomp_setup.py status
"""
import argparse
import concurrent.futures
import filecmp
import hashlib
import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
import xexlib  # noqa: E402
from disc_info import DiscSource  # noqa: E402
from functions import sections  # noqa: E402

ROOT = HERE.parent.parent
WORK = ROOT / "work" / "dai"
TITLE_ID = "45410997"  # Dragon Age: Inquisition (docs/data/dai-step0-findings.md)
PPC_CONTEXT = xexlib.XENON_UTILS / "ppc_context.h"


# ------------------------------------------------------------------ helpers by pattern
#
# The compiler's register save/restore helpers, as XenonRecomp's README describes them.
# Each is matched by its whole run of register moves, not only the first instruction,
# so that a stray word in data does not pass for one.

def _gpr_run(op):
    # std/ld rN, -(0x98 - 8*(N-14))(r1), N = 14..31
    return [op | n << 21 | 1 << 16 | ((-0x98 + 8 * (n - 14)) & 0xFFFC) for n in range(14, 32)]


def _fpr_run(op):
    # stfd/lfd fN, -(0x90 - 8*(N-14))(r12), N = 14..31
    return [op | n << 21 | 12 << 16 | ((-0x90 + 8 * (n - 14)) & 0xFFFF) for n in range(14, 32)]


def _vmx14_run(xo):
    # li r11, -0x120 + 0x10*k ; stvx/lvx v(14+k), r11, r12   k = 0..17
    out = []
    for k in range(18):
        out += [0x39600000 | ((-0x120 + 0x10 * k) & 0xFFFF),
                0x7C000000 | (14 + k) << 21 | 11 << 16 | 12 << 11 | xo << 1]
    return out


HELPERS = [  # (TOML key, what it is, the words it starts with)
    ("restgprlr_14_address", "__restgprlr_14", _gpr_run(0xE8000000)),
    ("savegprlr_14_address", "__savegprlr_14", _gpr_run(0xF8000000)),
    ("restfpr_14_address", "__restfpr_14", _fpr_run(0xC8000000)),
    ("savefpr_14_address", "__savefpr_14", _fpr_run(0xD8000000)),
    ("restvmx_14_address", "__restvmx_14", _vmx14_run(103)),
    ("savevmx_14_address", "__savevmx_14", _vmx14_run(231)),
    ("restvmx_64_address", "__restvmx_64", [0x3960FC00, 0x100B60CB]),
    ("savevmx_64_address", "__savevmx_64", [0x3960FC00, 0x100B61CB]),
]


def _vmx64_rest_ok(image, off):
    """The 64-register helpers: li r11 steps by 0x10 up to -0x10, each followed by a
    VMX128 (primary opcode 4) store or load. Register fields of VMX128 are split, so
    only the first pair is matched exactly (in HELPERS)."""
    for k in range(64):
        o = off + 8 * k
        if o + 8 > len(image):
            return False
        li, vmx = struct.unpack_from(">II", image, o)
        if li != 0x39600000 | ((-0x400 + 0x10 * k) & 0xFFFF) or vmx >> 26 != 4:
            return False
    return True


def code_kinds(image):
    """(floating-point words, vector words) in the code sections, by primary opcode:
    48-55, 59, 63 floating point; 4-6 VMX and VMX128. A module with none needs neither
    the fpr nor the vmx helpers, and has none."""
    fp = vmx = 0
    for _n, rva, size, is_code in sections(image):
        if not is_code:
            continue
        end = min(rva + size, len(image)) & ~3
        for (word,) in struct.iter_unpack(">I", image[rva:end]):
            op = word >> 26
            if 48 <= op <= 55 or op in (59, 63):
                fp += 1
            elif 4 <= op <= 6:
                vmx += 1
    return fp, vmx


def find_helpers(image, base):
    """{toml key: [addresses]} for every helper; more than one address is ambiguous."""
    found = {key: [] for key, _n, _w in HELPERS}
    code = [(rva, min(rva + size, len(image))) for _n, rva, size, is_code in sections(image)
            if is_code]
    for key, _name, words in HELPERS:
        first = struct.pack(">I", words[0])
        pattern = b"".join(struct.pack(">I", w) for w in words)
        for lo, hi in code:
            at = image.find(first, lo, hi)
            while at != -1:
                if at % 4 == 0 and image[at:at + len(pattern)] == pattern and \
                        (not key.endswith("vmx_64_address") or _vmx64_rest_ok(image, at)):
                    found[key].append(base + at)
                at = image.find(first, at + 1, hi)
    return found


def _function_start(image, at, lo, limit=40):
    """The start of the function holding offset `at`: the word after the nearest blr
    (or zero padding) before it, at most `limit` words back."""
    o = at
    for _ in range(limit):
        if o - 4 < lo:
            return o
        (prev,) = struct.unpack_from(">I", image, o - 4)
        if prev in (0x4E800020, 0):
            return o
        o -= 4
    return None


def find_jumps(image, base):
    """{"setjmp_address": [..], "longjmp_address": [..]}: the C runtime's, found by the
    run that saves (setjmp: stfd f14..f20 at 0..48 off r3) or restores (longjmp: lfd
    f14..f20 at 0..48 off one register, and later ld r1 off it) the non-volatile
    floating-point registers; each address is the start of the function holding it."""
    found = {"setjmp_address": [], "longjmp_address": []}
    code = [(rva, min(rva + size, len(image))) for _n, rva, size, is_code in sections(image)
            if is_code]
    for lo, hi in code:
        for at in range(lo, hi - 28, 4):
            (word,) = struct.unpack_from(">I", image, at)
            op = word >> 26
            if op not in (50, 54) or (word >> 21) & 31 != 14 or word & 0xFFFF:
                continue  # lfd/stfd f14,0(rX)
            ra = (word >> 16) & 31
            run = struct.unpack_from(">7I", image, at)
            if any(run[k] != (op << 26 | (14 + k) << 21 | ra << 16 | 8 * k) for k in range(7)):
                continue
            if op == 54:
                if ra != 3:
                    continue
                key = "setjmp_address"
            else:
                ld_r1 = 58 << 26 | 1 << 21 | ra << 16  # ld r1,d(rX), d a multiple of 4
                tail = image[at:min(at + 0x400, hi)]
                if not any(w & 0xFFFF0003 == ld_r1 for (w,) in struct.iter_unpack(">I", tail[:len(tail) & ~3])):
                    continue
                key = "longjmp_address"
            start = _function_start(image, at, lo)
            if start is not None and base + start not in found[key]:
                found[key].append(base + start)
    return found


def _is_bdzlr(word):
    """bclr with BO "decrement ctr, branch if zero" (18, 19, 26 or 27 with the hints)."""
    return word & 0xFC1FFFFF == 0x4C000020 and (word >> 21) & 31 in (18, 19, 26, 27)


def find_memsets(image, base):
    """[(address, size)] of the C runtime's memset: XenonRecomp ends a function at its
    first conditional return when nothing branches past it, and this memset ends
    "stb r4,0(r6); bdzlr; stb r4,1(r6); bdzlr; stb r4,2(r6); blr" - so its last two
    byte stores became separate functions nothing calls, and every memset whose tail
    after word alignment is 2 or 3 bytes left 1-2 bytes unwritten (Dragon Age II's
    sound engine crashed on a bitmap byte left holding an allocator link). Found by its
    start (addi r0,r5,1; mtctr r0; ori r6,r3,0) and that tail; the size goes in the
    TOML's functions list."""
    start = struct.pack(">3I", 0x38050001, 0x7C0903A6, 0x60660000)
    found = []
    for _n, rva, size, is_code in sections(image):
        if not is_code:
            continue
        hi = min(rva + size, len(image))
        at = image.find(start, rva, hi)
        while at >= 0:
            # the tail within 0x100 bytes: stb r4,0(r6) / bdzlr / stb 1 / bdzlr / stb 2 / blr
            for end in range(at + 12, min(at + 0x100, hi - 20), 4):
                w = struct.unpack_from(">6I", image, end)
                if (w[0] == 0x98860000 and w[2] == 0x98860001 and w[4] == 0x98860002
                        and w[5] == 0x4E800020 and _is_bdzlr(w[1]) and _is_bdzlr(w[3])):
                    found.append((base + at, end + 24 - at))
                    break
            at = image.find(start, at + 4, hi)
    return found


# ------------------------------------------------------------------ extract

def sha1(data):
    return hashlib.sha1(data).hexdigest()


def game_executables(source, title_id):
    """[(path on disc, headers)] for the title's own executables."""
    out = []
    for rel, _size in sorted(source.walk()):
        parts = pathlib.PurePosixPath(rel)
        if parts.suffix.lower() != ".xex" or any(p.lower() == "$systemupdate"
                                                  for p in parts.parts):
            continue
        try:
            info = xexlib.parse_headers(source.read(rel, limit=0x40000))
        except Exception:  # noqa: BLE001 - a header too large for the first read
            info = xexlib.parse_headers(source.read(rel))
        if info.get("execution", {}).get("title_id") == title_id:
            out.append((rel, info))
    return out


def cmd_extract(a):
    source = DiscSource(a.source)
    found = game_executables(source, a.title_id)
    if not found:
        raise SystemExit("error: no executable with title ID %s on %s (is it the right "
                         "disc? python3 tools/dai/disc_info.py lists them)"
                         % (a.title_id, a.source))
    xex_dir = a.work / "xex"
    xex_dir.mkdir(parents=True, exist_ok=True)
    manifest = {"title_id": a.title_id, "modules": []}
    names = set()
    for rel, info in found:
        name = pathlib.PurePosixPath(rel).name
        if name.lower() in names:
            raise SystemExit("error: two executables named %s on the disc" % name)
        names.add(name.lower())
        blob = source.read(rel)
        (xex_dir / name).write_bytes(blob)
        ex = info["execution"]
        manifest["modules"].append({
            "name": name, "disc_path": rel, "sha1": sha1(blob), "bytes": len(blob),
            "version": ex["version"], "media_id": ex["media_id"],
            "dll": bool(info["module_flags"] & 0x08),
            "image_base": "%08X" % info["image_base"],
            "image_size": "%X" % info.get("image_size", 0),
            "compression": xexlib.COMPRESSION.get(info.get("compression"), "?"),
        })
        print("  %-22s %8.1f MiB  sha1 %s  base %08X" % (name, len(blob) / 1048576.0,
                                                        sha1(blob)[:12], info["image_base"]))
    overlaps = check_ranges(manifest["modules"])
    for o in overlaps:
        print("  !! %s" % o)
    (a.work / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print("%d executables -> %s (git ignores work/: never commit them)"
          % (len(found), rel_to_root(xex_dir)))
    return 1 if overlaps else 0


def check_ranges(modules):
    """Overlapping image ranges would give two modules the same sub_ names."""
    spans = sorted((int(m["image_base"], 16), int(m["image_size"], 16), m["name"])
                   for m in modules)
    return ["%s and %s overlap" % (spans[i][2], spans[i + 1][2])
            for i in range(len(spans) - 1) if spans[i][0] + spans[i][1] > spans[i + 1][0]]


# ------------------------------------------------------------------ config

def load_manifest(work):
    path = work / "manifest.json"
    if not path.is_file():
        raise SystemExit("error: %s missing - run extract first" % rel_to_root(path))
    return json.loads(path.read_text())


def rel_to_root(path):
    try:
        return path.resolve().relative_to(ROOT).as_posix()
    except ValueError:
        return str(path)


def stem(name):
    return name[:-4] if name.lower().endswith(".xex") else name


# Function bounds XenonRecomp's analysis gets wrong that find_memsets can't find, by
# module SHA-1 (prefix): written into the module's TOML functions list.
KNOWN_FUNCTIONS = {
    # Dragon Age II default.xex
    "f5970c78": [
        (0x82A44DD8, 0x30, "dispatcher + tail-call stubs; else undeclared labels"),
    ],
    # Dragon Age II patched by Title Update 3 (0.0.3.2): the same dispatcher, moved.
    "4902c800": [
        (0x82A476C8, 0x30, "dispatcher + tail-call stubs; else undeclared labels"),
    ],
}


def known_functions(sha1_hex):
    for prefix, entries in KNOWN_FUNCTIONS.items():
        if sha1_hex.lower().startswith(prefix):
            return entries
    return []


def toml_for(module, helpers, config_dir, xex_path, out_dir, kinds=(1, 1), jumps=None,
             memsets=()):
    jumps = jumps or {}
    rel = lambda p: os.path.relpath(p, config_dir).replace(os.sep, "/")  # noqa: E731
    lines = [
        "# %s: a starting configuration made by tools/dai/recomp_setup.py config." % module["name"],
        "# sha1 %s, version %s, image %s + 0x%s." % (module["sha1"], module["version"],
                                                    module["image_base"], module["image_size"]),
        "# Phase 1 (docs/DAI-PLAN.md) corrects it by hand as recompiles fail.",
        "[main]",
        'file_path = "%s"' % rel(xex_path),
        'out_directory_path = "%s"' % rel(out_dir),
        'switch_table_file_path = "%s_switch_tables.toml"' % stem(module["name"]),
        "",
        "# All off until a recompilation runs. skip_lr stays off for good: the exception",
        "# search (warden_seh.cc) reads the return addresses translated code saves.",
    ]
    for key in ("skip_lr", "skip_msr", "ctr_as_local", "xer_as_local", "reserved_as_local",
                "cr_as_local", "non_argument_as_local", "non_volatile_as_local"):
        lines.append("%s = false" % key)
    lines += ["", "# Register save and restore helpers, found by their instruction runs."]
    for key, name, _w in HELPERS:
        addrs = helpers[key]
        if len(addrs) == 1:
            lines.append("%s = 0x%08X" % (key, addrs[0]))
        elif addrs:
            lines.append("# %s = ?  # %s: %d candidates, pick one: %s"
                         % (key, name, len(addrs), ", ".join("0x%08X" % x for x in addrs)))
        elif ("fpr" in key and kinds[0] == 0) or ("vmx" in key and kinds[1] == 0):
            lines.append("# %s: absent - the module has no %s code" % (
                key, "floating-point" if "fpr" in key else "vector"))
        else:
            lines.append("# %s = ?  # %s: not found" % (key, name))
    lines += ["", "# The C runtime's setjmp and longjmp (find_jumps): XenonRecomp makes calls to them"
              "", "# host setjmp/longjmp on a jmp_buf in guest memory."]
    for key in ("setjmp_address", "longjmp_address"):
        addrs = jumps.get(key, [])
        if len(addrs) == 1:
            lines.append("%s = 0x%08X" % (key, addrs[0]))
        elif addrs:
            lines.append("# %s = ?  # %d candidates: %s" % (key, len(addrs), ", ".join("0x%08X" % x for x in addrs)))
        else:
            lines.append("# %s: none - the module has no %s" % (key, key.split("_")[0]))
    known = [k for k in known_functions(module["sha1"]) if k[0] not in {m[0] for m in memsets}]
    if memsets or known:
        lines += ["", "# The C runtime's memset with its whole tail (find_memsets): left to itself"
                  " XenonRecomp", "# stops at the first bdzlr and drops the last byte stores."
                  " Plus bounds it gets wrong (KNOWN_FUNCTIONS).", "functions = ["]
        lines += ["    { address = 0x%08X, size = 0x%X }, # memset" % m for m in memsets]
        lines += ["    { address = 0x%08X, size = 0x%X }, # %s" % k for k in known]
        lines.append("]")
    lines += [
        "",
        "invalid_instructions = [",
        "    { data = 0x00000000, size = 4 }, # padding",
        "]",
        "",
    ]
    return "\n".join(lines)


def cmd_config(a):
    manifest = load_manifest(a.work)
    config_dir = a.work / "config"
    config_dir.mkdir(parents=True, exist_ok=True)
    missing_total = 0
    for module in manifest["modules"]:
        xex_path = a.work / "xex" / module["name"]
        blob = xex_path.read_bytes()
        if sha1(blob) != module["sha1"]:
            raise SystemExit("error: %s changed since extract (sha1)" % module["name"])
        with tempfile.TemporaryDirectory() as tmp:
            image_path = pathlib.Path(tmp) / "image.bin"
            fields, _imports = xexlib.load_image(xex_path, image_out=str(image_path))
            image = image_path.read_bytes()
        base = int(fields["base"], 16)
        helpers = find_helpers(image, base)
        kinds = code_kinds(image)
        jumps = find_jumps(image, base)
        memsets = find_memsets(image, base)
        out_dir = a.work / "ppc" / stem(module["name"])
        path = config_dir / ("%s.toml" % stem(module["name"]))
        path.write_text(toml_for(module, helpers, config_dir, xex_path, out_dir, kinds, jumps,
                                 memsets))
        unresolved = [n for k, n, _w in HELPERS if len(helpers[k]) != 1
                      and not ("fpr" in k and kinds[0] == 0)
                      and not ("vmx" in k and kinds[1] == 0)]
        missing_total += len(unresolved)
        jmp = "/".join("%s %s" % (k.split("_")[0], "0x%08X" % v[0] if len(v) == 1 else
                                  ("%d candidates" % len(v) if v else "none"))
                       for k, v in sorted(jumps.items(), reverse=True))
        print("  %-22s helpers %d/%d%s, %s -> %s"
              % (module["name"], len(HELPERS) - len(unresolved), len(HELPERS),
                 " (to resolve: %s)" % ", ".join(unresolved) if unresolved else "",
                 jmp, rel_to_root(path)))
    return 0


# ------------------------------------------------------------------ analyse / recompile

def run_tool(a, label, command_for):
    manifest = load_manifest(a.work)
    if not pathlib.Path(a.bin).is_file():
        raise SystemExit("error: %s not found: %s" % (label, a.bin))
    logs = a.work / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    failed = 0
    for module in manifest["modules"]:
        command, log_name = command_for(module)
        log = logs / log_name
        with open(log, "w", encoding="utf-8", errors="replace") as fh:
            r = subprocess.run(command, stdout=fh, stderr=subprocess.STDOUT,
                               cwd=str(a.work / "config"))
        print("  %-22s %s  (log %s)" % (module["name"], "ok" if r.returncode == 0
                                        else "FAILED, exit %d" % r.returncode,
                                        rel_to_root(log)))
        failed += r.returncode != 0
    return 1 if failed else 0


def cmd_analyse(a):
    def command(module):
        s = stem(module["name"])
        return ([a.bin, str(a.work / "xex" / module["name"]),
                 str(a.work / "config" / ("%s_switch_tables.toml" % s))],
                "analyse_%s.log" % s)
    return run_tool(a, "XenonAnalyse", command)


def symbol_prefix(name):
    """DA3.Main.xex -> DA3_Main: the module's symbol prefix in the generated code."""
    return "".join(c if c.isalnum() else "_" for c in stem(name))


def cmd_recompile(a):
    def command(module):
        s = stem(module["name"])
        out = a.work / "ppc" / s
        out.mkdir(parents=True, exist_ok=True)  # XenonRecomp won't
        # A run that splits the code into fewer files leaves the old run's last files
        # behind, and they define the same functions again: move them aside first (a
        # file that comes out the same gets its old time back below, so builds that
        # go by file times do not compile it again).
        previous = out / ".previous"
        shutil.rmtree(previous, ignore_errors=True)
        previous.mkdir()
        for old in out.glob("ppc_recomp.*.cpp"):
            old.rename(previous / old.name)
        # Each module's symbols carry its own prefix (patch_xenonrecomp.py, PLAN 12.4):
        # the four are linked into one program, and each has a _xstart, a
        # PPCFuncMappings and its own helpers. Imports (__imp__) keep their names.
        return ([a.bin, str(a.work / "config" / ("%s.toml" % s)), str(PPC_CONTEXT),
                 symbol_prefix(module["name"])],
                "recompile_%s.log" % s)
    result = run_tool(a, "XenonRecomp", command)
    for previous in (a.work / "ppc").glob("*/.previous"):
        for old in previous.glob("ppc_recomp.*.cpp"):
            new = previous.parent / old.name
            if new.is_file() and filecmp.cmp(old, new, shallow=False):
                stat = old.stat()
                os.utime(new, ns=(stat.st_atime_ns, stat.st_mtime_ns))
        shutil.rmtree(previous, ignore_errors=True)
    return result


# ------------------------------------------------------------------ compile

SIMDE = ROOT / "third_party" / "XenonRecomp" / "thirdparty" / "simde"
WINSYSROOT = ROOT / "toolchain" / "winsysroot"
COMPILE_OUT = ROOT / "build" / "dai" / "compile"


def find_clang_cl():
    names = ["clang-cl.exe", "clang-cl"]
    dirs = [pathlib.Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "LLVM" / "bin"]
    dirs += sorted(pathlib.Path.home().glob("LLVM-*/LLVM/bin"), reverse=True)
    for d in dirs:
        for n in names:
            if (d / n).is_file():
                return str(d / n)
    for n in names:
        found = shutil.which(n)
        if found:
            return found
    return None


def compile_command(target, cxx, src, obj, gen, opt):
    if target == "android":
        return [cxx, "-c", "-std=c++17", "-" + opt, "-w", "-fPIC",
                "-I", str(gen), "-I", str(SIMDE), "-o", str(obj), str(src)]
    # clang-cl: /arch:AVX on x86_64 (compile_check.py says why); arm64 has FRINTN.
    command = [cxx]
    if target == "arm64-win":
        command.append("--target=aarch64-pc-windows-msvc")
    command += ["/c", "/std:c++17", "/EHsc", "/" + opt, "/W0", "-winsysroot", str(WINSYSROOT),
                "/I", str(gen), "/I", str(SIMDE), "/Fo" + str(obj), str(src)]
    if target == "host":
        command.insert(command.index("/c"), "/arch:AVX")
    return command


def cmd_compile(a):
    manifest = load_manifest(a.work)
    cxx = a.cxx
    if not cxx:
        if a.target == "android":
            import compile_check
            found = compile_check.android_compiler()
            cxx = str(found) if found else None
        else:
            cxx = find_clang_cl()
    if not cxx or not pathlib.Path(cxx).is_file() and not shutil.which(cxx):
        raise SystemExit("error: no compiler for %s (give --cxx)" % a.target)
    if a.target != "android" and not WINSYSROOT.is_dir():
        raise SystemExit("error: no winsysroot at %s (tools/setup_winsysroot.py)" % rel_to_root(WINSYSROOT))
    logs = a.work / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    print("compiler %s (%s, -%s)" % (cxx, a.target, a.opt))
    failed_modules = 0
    for module in manifest["modules"]:
        s = stem(module["name"])
        if a.module and s not in a.module and module["name"] not in a.module:
            continue
        gen = a.work / "ppc" / s
        sources = sorted(gen.glob("ppc_recomp.*.cpp"), key=lambda p: int(p.stem.split(".")[1]))
        if (gen / "ppc_func_mapping.cpp").is_file():
            sources.append(gen / "ppc_func_mapping.cpp")
        if a.limit:
            sources = sources[:a.limit]
        if not sources:
            print("  %-22s no generated code (recompile first)" % module["name"])
            failed_modules += 1
            continue
        out = a.out / a.target / s
        out.mkdir(parents=True, exist_ok=True)
        ext = ".o" if a.target == "android" else ".obj"
        todo, skipped = [], 0
        for src in sources:
            obj = out / (src.stem + ext)
            if obj.is_file() and obj.stat().st_mtime >= src.stat().st_mtime:
                skipped += 1
            else:
                todo.append((src, obj))
        print("  %-22s %d files (%d already compiled)" % (module["name"], len(sources), skipped))

        def one(job):
            src, obj = job
            started = time.time()
            r = subprocess.run(compile_command(a.target, cxx, src, obj, gen, a.opt),
                               capture_output=True, text=True, errors="replace")
            if r.returncode != 0 and obj.is_file():
                obj.unlink()
            return src, r.returncode, (r.stdout or "") + (r.stderr or ""), time.time() - started

        started = time.time()
        failures = []
        log = logs / ("compile_%s_%s.log" % (a.target, s))
        with open(log, "w", encoding="utf-8", errors="replace") as fh, \
                concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as pool:
            done = 0
            for src, code, output, seconds in pool.map(one, todo):
                done += 1
                fh.write("%s exit %d %.1fs\n%s\n" % (src.name, code, seconds, output))
                fh.flush()
                if code:
                    failures.append((src, output))
                if code or done % 25 == 0 or done == len(todo):
                    print("    [%d/%d] %s%s  (%.0f min)" % (done, len(todo), src.name,
                          "  FAILED" if code else "", (time.time() - started) / 60), flush=True)
        print("  %-22s %s: %d of %d compiled, %d failed  (log %s)" % (
            module["name"], "ok" if not failures else "FAILED", len(sources) - len(failures),
            len(sources), len(failures), rel_to_root(log)))
        for src, output in failures[:5]:
            errors = [l for l in output.splitlines() if "error" in l.lower()]
            for line in (errors or output.splitlines())[:4]:
                print("      %s: %s" % (src.name, line.strip()[:200]))
        failed_modules += bool(failures)
    return 1 if failed_modules else 0


# ------------------------------------------------------------------ status

def cmd_status(a):
    path = a.work / "manifest.json"
    if not path.is_file():
        print("no executables yet: python3 tools/dai/recomp_setup.py extract <disc.iso>")
        return 1
    manifest = json.loads(path.read_text())
    next_step = None
    for module in manifest["modules"]:
        s = stem(module["name"])
        xex = a.work / "xex" / module["name"]
        config = a.work / "config" / ("%s.toml" % s)
        tables = a.work / "config" / ("%s_switch_tables.toml" % s)
        out = a.work / "ppc" / s
        state = {
            "xex": xex.is_file() and sha1(xex.read_bytes()) == module["sha1"],
            "config": config.is_file(),
            "helpers": config.is_file() and "= ?" not in config.read_text(),
            "switch tables": tables.is_file(),
            "recompiled": out.is_dir() and any(out.glob("*.cpp")),
        }
        print("  %-22s %s" % (module["name"], "  ".join(
            "%s %s" % (k, "yes" if v else "no") for k, v in state.items())))
        for step, key in (("extract", "xex"), ("config", "config"),
                          ("resolve helpers by hand in the TOML", "helpers"),
                          ("analyse --bin <XenonAnalyse>", "switch tables"),
                          ("recompile --bin <XenonRecomp>", "recompiled")):
            if not state[key]:
                next_step = next_step or step
                break
    print("next: %s" % (next_step or "compile --target arm64-win (then android, with "
                        "the NDK), and fix what the compiler rejects"))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--work", type=pathlib.Path, default=WORK,
                    help="working folder (default work/dai, which git ignores)")
    sub = ap.add_subparsers(dest="command", required=True)
    e = sub.add_parser("extract", help="copy the game's executables off a disc")
    e.add_argument("source", help="a disc image, or a folder extracted from one")
    e.add_argument("--title-id", default=TITLE_ID, help="title ID to take (hex)")
    sub.add_parser("config", help="write a starting XenonRecomp configuration per module")
    for name in ("analyse", "recompile"):
        p = sub.add_parser(name, help="run XenonAnalyse / XenonRecomp on every module")
        p.add_argument("--bin", required=True, help="path to the program")
    c = sub.add_parser("compile", help="compile the generated C++ (no linking)")
    c.add_argument("--target", default="arm64-win", choices=["arm64-win", "android", "host"])
    c.add_argument("--cxx", help="the compiler (default: clang-cl, or the NDK's for android)")
    c.add_argument("--module", action="append", help="only this module (repeatable)")
    c.add_argument("--limit", type=int, default=0, help="only the first N files per module")
    c.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2))
    c.add_argument("--opt", default="O2", help="optimisation level (default O2)")
    c.add_argument("--out", type=pathlib.Path, default=COMPILE_OUT,
                   help="where the objects go (default build/dai/compile)")
    sub.add_parser("status", help="what is there and what is next")
    a = ap.parse_args()
    a.work = a.work.resolve()
    if a.command == "extract":
        a.title_id = a.title_id.upper()
    return {"extract": cmd_extract, "config": cmd_config, "analyse": cmd_analyse,
            "recompile": cmd_recompile, "compile": cmd_compile, "status": cmd_status}[a.command](a)


if __name__ == "__main__":
    sys.exit(main())
