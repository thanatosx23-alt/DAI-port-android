#!/usr/bin/env python3
"""
xexlib.py - shared XEX2 reading for the Inquisition assessment tools (tools/dai/).

Two levels, kept apart on purpose:

  * Headers, in pure Python. Everything in an XEX2 file's header region is plain
    big-endian data: the execution ID, the import libraries and their versions, the
    static libraries the title was linked with (the XDK build), TLS, flags. None of it
    needs a key or a decompressor, so it works on any executable, whatever its format.

  * The image, through the native loader the app itself uses (app/src/main/cpp/
    warden_xex.cc, built here as a host program by build_native_host()). An import's
    *ordinal* is not in the header - the header holds only the address of each import
    slot, and the slot's contents live in the encrypted, compressed image. Reading
    ordinals therefore exercises the same decrypt/decompress path the runtime will.

Ordinals become names through Xenia's export tables, which XenonRecomp vendors as
XenonUtils/xbox/{xboxkrnl,xam}_table.inc (BSD). They are read from the checkout that
tools/bootstrap.py places at third_party/XenonRecomp, never copied into this repo.
"""
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
XENON = ROOT / "third_party" / "XenonRecomp"
XENON_UTILS = XENON / "XenonUtils"
TINY_AES = XENON / "thirdparty" / "tiny-AES-c"
TINY_SHA1 = XENON / "thirdparty" / "TinySHA1"
MSPACK = XENON / "thirdparty" / "libmspack" / "libmspack" / "mspack"
BUILD = ROOT / "build" / "dai"

# Optional header keys (Xenia's xex2_header_keys). The low byte encodes the value's
# form: 0x00 or 0x01 means the value field holds the data itself; anything else means
# it is a file offset to a structure (0xFF: one whose first dword is its own size).
HEADER_NAMES = {
    0x000002FF: "resource info",
    0x000003FF: "file format info",
    0x00000405: "delta patch descriptor",
    0x000080FF: "base reference",
    0x00010001: "bounding path",
    0x00010100: "entry point",
    0x00010201: "image base address",
    0x000103FF: "import libraries",
    0x00018002: "checksum / timestamp",
    0x00018102: "enabled for callcap",
    0x00018200: "enabled for fastcap",
    0x000183FF: "original PE name",
    0x000200FF: "static libraries",
    0x00020104: "TLS info",
    0x00020200: "default stack size",
    0x00020301: "default filesystem cache size",
    0x00020401: "default heap size",
    0x00028002: "page heap size and flags",
    0x00030000: "system flags",
    0x00030100: "system flags 32",
    0x00030200: "system flags 64",
    0x00040006: "execution info",
    0x00040201: "title workspace size",
    0x00040310: "game ratings",
    0x00040404: "LAN key",
    0x000405FF: "Xbox 360 logo",
    0x000406FF: "multidisc media IDs",
    0x000407FF: "alternate title IDs",
    0x00040801: "additional title memory",
    0x00E10402: "exports by name",
}

ENCRYPTION = {0: "none", 1: "normal (AES-128-CBC)"}
COMPRESSION = {0: "none", 1: "basic (block list)", 2: "normal (LZX)", 3: "delta patch"}


def be32(b, o):
    return struct.unpack_from(">I", b, o)[0]


def be16(b, o):
    return struct.unpack_from(">H", b, o)[0]


def version_text(v):
    """An XEX version dword: major 4 bits, minor 4, build 16, qfe 8."""
    return "%d.%d.%d.%d" % (v >> 28, (v >> 24) & 0xF, (v >> 8) & 0xFFFF, v & 0xFF)


class XexError(Exception):
    pass


def optional_headers(blob):
    """[(key, raw value)] in file order."""
    count = be32(blob, 0x14)
    if count > 256 or 0x18 + count * 8 > len(blob):
        raise XexError("optional header table is implausible (%d entries)" % count)
    return [struct.unpack_from(">II", blob, 0x18 + i * 8) for i in range(count)]


def _at(blob, key, headers):
    for k, v in headers:
        if k == key:
            if (k & 0xFF) <= 1:
                return v  # the value itself
            if v >= len(blob):
                raise XexError("header 0x%08X points outside the file" % k)
            return v  # an offset
    return None


def parse_headers(blob):
    """Every header field this project cares about, from the header region alone."""
    if blob[:4] != b"XEX2":
        raise XexError("not an XEX2 file (magic %r)" % blob[:4])
    info = {
        "module_flags": be32(blob, 0x04),
        "header_size": be32(blob, 0x08),
        "security_offset": be32(blob, 0x10),
    }
    headers = optional_headers(blob)
    info["headers"] = [(k, HEADER_NAMES.get(k, "unknown"), v) for k, v in headers]

    sec = info["security_offset"]
    if sec + 0x180 <= len(blob):
        info["image_size"] = be32(blob, sec + 0x04)
        info["image_flags"] = be32(blob, sec + 0x10C)
        info["load_address"] = be32(blob, sec + 0x110)
        info["game_regions"] = be32(blob, sec + 0x178)
        info["allowed_media"] = be32(blob, sec + 0x17C)

    v = _at(blob, 0x00010100, headers)
    if v is not None:
        info["entry_point"] = v
    v = _at(blob, 0x00010201, headers)
    info["image_base"] = v if v is not None else info.get("load_address")
    v = _at(blob, 0x00020200, headers)
    if v is not None:
        info["stack_size"] = v
    v = _at(blob, 0x00030000, headers)
    if v is not None:
        info["system_flags"] = v

    o = _at(blob, 0x000003FF, headers)
    if o is not None:
        info["encryption"] = be16(blob, o + 4)
        info["compression"] = be16(blob, o + 6)
        if info["compression"] == 2:
            info["lzx_window"] = be32(blob, o + 8)
        elif info["compression"] == 1:
            info["basic_blocks"] = be32(blob, o) // 8 - 1

    o = _at(blob, 0x00040006, headers)
    if o is not None and o + 24 <= len(blob):
        media, ver, bver, title = struct.unpack_from(">IIII", blob, o)
        plat, exe_type, disc, discs = struct.unpack_from(">BBBB", blob, o + 16)
        info["execution"] = {
            "media_id": "%08X" % media, "title_id": "%08X" % title,
            "version": version_text(ver), "base_version": version_text(bver),
            "platform": plat, "exe_type": exe_type, "disc": disc, "disc_count": discs,
        }

    o = _at(blob, 0x000183FF, headers)
    if o is not None:
        size = be32(blob, o)
        raw = blob[o + 4:o + size]
        info["original_pe_name"] = raw.split(b"\0", 1)[0].decode("ascii", "replace")

    o = _at(blob, 0x00020104, headers)
    if o is not None:
        slots, raw_addr, data_size, raw_size = struct.unpack_from(">IIII", blob, o)
        info["tls"] = {"slots": slots, "raw_address": raw_addr,
                       "data_size": data_size, "raw_size": raw_size}

    o = _at(blob, 0x000200FF, headers)
    if o is not None:
        size = be32(blob, o)
        libs = []
        for i in range((size - 4) // 16):
            p = o + 4 + i * 16
            name = blob[p:p + 8].split(b"\0", 1)[0].decode("ascii", "replace")
            major, minor, build = struct.unpack_from(">HHH", blob, p + 8)
            flags = be16(blob, p + 14)
            libs.append({"name": name,
                         "version": "%d.%d.%d.%d" % (major, minor, build, flags & 0xFF),
                         "approval": (flags >> 13) & 0x7})
        info["static_libraries"] = libs

    o = _at(blob, 0x000103FF, headers)
    if o is not None:
        info["import_libraries"] = parse_import_libraries(blob, o)
    return info


def parse_import_libraries(blob, o):
    """The import header: names, versions and slot addresses - but not ordinals."""
    string_size = be32(blob, o + 4)
    count = be32(blob, o + 8)
    strings = blob[o + 12:o + 12 + string_size]
    names = [s.decode("ascii", "replace") for s in strings.split(b"\0") if s]
    p = o + 12 + string_size
    libs = []
    for _ in range(count):
        size = be32(blob, p)
        version = be32(blob, p + 28)
        min_version = be32(blob, p + 32)
        name_index = be16(blob, p + 36)
        records = be16(blob, p + 38)
        slots = [be32(blob, p + 40 + 4 * r) for r in range(records)]
        libs.append({
            "name": names[name_index] if name_index < len(names) else "?",
            "version": version_text(version),
            "min_version": version_text(min_version),
            "records": records,
            "slots": slots,
        })
        if size < 40:
            raise XexError("import library block smaller than its header")
        p += size
    return libs


# ------------------------------------------------------------------ export names

_EXPORT = re.compile(r"XE_EXPORT\(\s*(\w+)\s*,\s*(0x[0-9A-Fa-f]+)\s*,\s*(\w+)\s*,\s*(\w+)\s*\)")


def export_tables():
    """{('xboxkrnl.exe'|'xam.xex', ordinal): (name, kind)} from Xenia's tables."""
    folder = XENON_UTILS / "xbox"
    tables = {}
    module_file = {"xboxkrnl": "xboxkrnl.exe", "xam": "xam.xex"}
    for inc in ("xboxkrnl_table.inc", "xam_table.inc"):
        path = folder / inc
        if not path.is_file():
            raise SystemExit("error: %s is missing - run python tools/bootstrap.py (it "
                             "fetches XenonRecomp into third_party/)" % path)
        for m in _EXPORT.finditer(path.read_text(encoding="utf-8", errors="replace")):
            module, ordinal, name, kind = m.groups()
            tables[(module_file.get(module, module), int(ordinal, 16))] = (name, kind)
    return tables


# ------------------------------------------------------------------ native host

def _compiler():
    """DAI_CXX if set (a name on PATH or a path), else clang++, else g++."""
    chosen = os.environ.get("DAI_CXX")
    if chosen:
        return shutil.which(chosen) or (chosen if os.path.isfile(chosen) else None)
    for name in ("clang++", "g++"):
        found = shutil.which(name)
        if found:
            return found
    return None


def _is_gcc(compiler):
    r = subprocess.run([compiler, "--version"], capture_output=True, text=True)
    return "clang" not in (r.stdout + r.stderr).lower()


# XenonRecomp's xbox.h puts be<uint32_t> fields (a type with constructors) in an anonymous
# struct inside a union (_XXOVERLAPPED). Clang accepts that as an extension; GCC refuses
# it. The loader only needs lzxDecompress from xex_patcher.cpp, which never touches the
# struct, so for GCC xex_patcher.cpp is built from a copy beside a copy of xbox.h (and of
# xex.h, which includes it: quoted includes look in the including file's folder first)
# with those two fields as plain uint32_t. Same size and layout; the checkout is untouched.
GCC_XBOX_FIX = ("            be<uint32_t> Error;\n            be<uint32_t> Length;\n",
                "            uint32_t Error;\n            uint32_t Length;\n")


def _gcc_shim():
    shim = BUILD / "gcc_shim"
    shim.mkdir(parents=True, exist_ok=True)
    text = (XENON_UTILS / "xbox.h").read_text(encoding="utf-8")
    if GCC_XBOX_FIX[0] not in text:
        raise SystemExit("error: XenonUtils/xbox.h changed: the g++ workaround no longer "
                         "applies (use clang++, or update GCC_XBOX_FIX in xexlib.py)")
    (shim / "xbox.h").write_text(text.replace(GCC_XBOX_FIX[0], GCC_XBOX_FIX[1]),
                                 encoding="utf-8")
    for name in ("xex.h", "xex_patcher.cpp"):
        shutil.copyfile(XENON_UTILS / name, shim / name)
    return shim / "xex_patcher.cpp"


def _need(paths):
    missing = [str(p) for p in paths if not p.exists()]
    if missing:
        raise SystemExit("error: missing (run python tools/bootstrap.py, or fetch "
                         "XenonRecomp with its libmspack and tiny-AES-c submodules into "
                         "third_party/XenonRecomp):\n  " + "\n  ".join(missing))


def build_native_host(quiet=False):
    """Build tools/xex_host.cc against the app's own warden_xex.cc (cached)."""
    cpp = ROOT / "app" / "src" / "main" / "cpp"
    sources = [cpp / "warden_xex.cc", ROOT / "tools" / "xex_host.cc",
               TINY_AES / "aes.c",
               XENON_UTILS / "xex_patcher.cpp", XENON_UTILS / "memory_mapped_file.cpp",
               MSPACK / "lzxd.c", MSPACK / "system.c"]
    includes = [cpp, XENON_UTILS, TINY_AES, TINY_SHA1, MSPACK, MSPACK.parent]
    _need(sources + includes)
    BUILD.mkdir(parents=True, exist_ok=True)
    exe = BUILD / ("xex_host.exe" if os.name == "nt" else "xex_host")
    newest = max(s.stat().st_mtime for s in sources)
    if exe.is_file() and exe.stat().st_mtime >= newest:
        return exe
    compiler = _compiler()
    if not compiler:
        raise SystemExit("error: no clang++ or g++ on PATH (or DAI_CXX)")
    if _is_gcc(compiler):
        sources = [_gcc_shim() if s.name == "xex_patcher.cpp" else s for s in sources]
    objects = []
    # C sources compile as C: tiny-AES-c and libmspack are C, and C++ rejects them.
    for src in sources:
        obj = BUILD / (src.stem + "_" + src.parent.name + ".o")
        is_c = src.suffix == ".c"
        cc = (shutil.which("clang") or shutil.which("gcc")) if is_c else compiler
        args = [cc, "-c", "-O2", "-w", "-DNOMINMAX"]
        args += (["-std=c11"] if is_c else ["-std=c++20"])
        args += ["-I%s" % i for i in includes] + ["-o", str(obj), str(src)]
        r = subprocess.run(args, capture_output=True, text=True)
        if r.returncode:
            sys.stderr.write(r.stderr[-6000:])
            raise SystemExit("error: compiling %s failed" % src.name)
        objects.append(str(obj))
    r = subprocess.run([compiler, "-o", str(exe)] + objects, capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(r.stderr[-6000:])
        raise SystemExit("error: linking xex_host failed")
    if not quiet:
        print("  built %s" % exe.relative_to(ROOT), file=sys.stderr)
    return exe


def load_image(xex_path, image_out=None):
    """Run the native loader. Returns (fields, imports); imports are
    [(library, ordinal, 'func'|'var', slot)]. Raises XexError on a load failure."""
    exe = build_native_host(quiet=True)
    out = image_out or str(BUILD / "image.bin")
    r = subprocess.run([str(exe), str(xex_path), out], capture_output=True, text=True)
    if r.returncode:
        raise XexError((r.stderr or r.stdout).strip() or "xex_host failed")
    fields, imports = {}, []
    for line in r.stdout.splitlines():
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "import" and len(parts) == 5:
            imports.append((parts[1], int(parts[2], 16), parts[3], int(parts[4], 16)))
        elif len(parts) == 2:
            fields[parts[0]] = parts[1]
    if image_out is None:
        try:
            os.remove(out)
        except OSError:
            pass
    return fields, imports
