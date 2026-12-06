#!/usr/bin/env python3
"""
functions.py - how many functions an executable holds, as XenonRecomp first finds them.

XenonRecomp (XenonRecomp/recompiler.cpp) starts its function list from the image's
.pdata section - the exception table, one entry per function: start address, length in
instructions, flags - and then adds, by analysis, every target of a `bl` in a code
section that no .pdata function covers. This counts both. The first is the bulk of a
function map; the second is where a map needs hand work, so it sizes Phase 1.

The same count as the assessment app's core/Functions.java, written separately so the
tests can hold the two to each other.

It also surveys the exception handlers of the functions .pdata flags (`handlers`):
which handler each has, and for __C_specific_handler's (structured exception handling)
the scope tables - what the runtime's exception dispatch has to serve.

Usage:
  python3 tools/dai/functions.py "DAI disc 2.iso" --path DA3.Main.xex
  python3 tools/dai/functions.py default.xex
"""
import argparse
import bisect
import pathlib
import struct
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import xexlib  # noqa: E402
from xex_info import read_executable  # noqa: E402

SCN_CNT_CODE = 0x20


def sections(image):
    """[(name, rva, virtual size, is_code)] from the image's PE headers (little-endian)."""
    if image[:2] != b"MZ":
        raise ValueError("no PE image (no MZ header)")
    pe = struct.unpack_from("<I", image, 0x3C)[0]
    if image[pe:pe + 4] != b"PE\0\0":
        raise ValueError("no PE header")
    count, = struct.unpack_from("<H", image, pe + 6)
    optional, = struct.unpack_from("<H", image, pe + 20)
    out = []
    for i in range(count):
        h = pe + 24 + optional + 40 * i
        name = image[h:h + 8].split(b"\0")[0].decode("latin-1")
        size, rva = struct.unpack_from("<II", image, h + 8)
        flags, = struct.unpack_from("<I", image, h + 36)
        out.append((name, rva, size, bool(flags & SCN_CNT_CODE)))
    return out


def count(image, base):
    secs = sections(image)
    pdata = next((s for s in secs if s[0] == ".pdata"), None)
    if pdata is None:
        raise ValueError("no .pdata section")
    code = [(base + rva, base + rva + size) for _n, rva, size, is_code in secs if is_code]
    funcs, handlers, largest = [], 0, 0
    for i in range(pdata[2] // 8):
        start, data = struct.unpack_from(">II", image, pdata[1] + 8 * i)
        if start == 0 and data == 0:
            continue
        length = ((data >> 8) & 0x3FFFFF) * 4
        handlers += data >> 31
        largest = max(largest, length)
        funcs.append((start, start + length))
    # union of the functions' spans
    spans = []
    for start, end in sorted(funcs):
        if spans and start <= spans[-1][1]:
            spans[-1][1] = max(spans[-1][1], end)
        else:
            spans.append([start, end])
    starts = [s for s, _e in spans]

    def covered(t):
        i = bisect.bisect_right(starts, t) - 1
        return i >= 0 and t < spans[i][1]

    targets = set()
    for _n, rva, size, is_code in secs:
        if not is_code:
            continue
        for off in range(rva, min(rva + size, len(image)) & ~3, 4):
            insn, = struct.unpack_from(">I", image, off)
            if insn >> 26 != 18 or not insn & 1:
                continue
            disp = insn & 0x03FFFFFC
            if disp & 0x02000000:
                disp -= 0x04000000
            t = base + off + disp
            if any(lo <= t < hi for lo, hi in code) and not covered(t):
                targets.add(t)
    return {
        "pdata_entries": len(funcs),
        "functions": len({s for s, _e in funcs}),
        "with_handler": handlers,
        "function_bytes": sum(e - s for s, e in spans),
        "code_bytes": sum(size for _n, _r, size, is_code in secs if is_code),
        "largest": largest,
        "call_targets": len(targets),
    }


C_SPECIFIC_HANDLER = ("xboxkrnl.exe", 0x01A5)  # __C_specific_handler
CXX_MAGICS = (0x19930520, 0x19930521, 0x19930522)  # the C++ compiler's FuncInfo
EXAMPLES = 8  # functions described one by one in the census


def handlers(image, base, imports, names=None):
    """The exception handlers of the functions .pdata flags, as the dispatcher would
    find them: the 8 bytes before a flagged function hold its handler and the handler's
    data (big-endian), as on other compact-.pdata targets. A handler that is a function
    import's thunk (a type 1 record's address) is named by library and ordinal; for
    __C_specific_handler the data is a scope table, {count, {begin, end, filter or
    finally function, target}[count]}, with addresses, a target of 0 marking a __finally;
    a handler in the image whose data starts with a C++ FuncInfo magic is the C++
    compiler's, with its try blocks counted.

    imports: [(library, ordinal, 'func'|'var', slot)] as xexlib.load_image gives them;
    names: {(library, ordinal): name} for the summary."""
    names = names or {}
    secs = sections(image)
    pdata = next((s for s in secs if s[0] == ".pdata"), None)
    if pdata is None:
        raise ValueError("no .pdata section")
    code = [(base + rva, base + rva + size) for _n, rva, size, is_code in secs if is_code]
    thunks = {slot: (lib, ordinal) for lib, ordinal, kind, slot in imports if kind == "func"}

    def word(address):
        off = address - base
        if off < 0 or off + 4 > len(image):
            return None
        return struct.unpack_from(">I", image, off)[0]

    flagged = {}
    for i in range(pdata[2] // 8):
        start, data = struct.unpack_from(">II", image, pdata[1] + 8 * i)
        if data >> 31 and start not in flagged:
            flagged[start] = start + ((data >> 8) & 0x3FFFFF) * 4
    out = {"with_handler": len(flagged), "by_handler": {}, "c_specific": 0, "scopes": 0,
           "except": 0, "finally": 0, "constant_filters": 0, "filter_functions": 0,
           "targets_inside": 0, "bad_tables": 0, "cxx": 0, "try_blocks": 0, "other": 0,
           "unreadable": 0, "examples": []}
    for start, end in sorted(flagged.items()):
        handler, data = word(start - 8), word(start - 4)
        if handler is None or data is None:
            out["unreadable"] += 1
            continue
        if handler in thunks:
            lib, ordinal = thunks[handler]
            label = names.get((lib, ordinal)) or "%s %04X" % (lib, ordinal)
        else:
            lib, ordinal = None, None
            label = "in the image"
        out["by_handler"][label] = out["by_handler"].get(label, 0) + 1
        example = {"function": start, "handler": label, "data": data}
        if (lib, ordinal) == C_SPECIFIC_HANDLER:
            count = word(data)
            if count is None or count > 0x400 or word(data + 16 * count) is None and count:
                out["bad_tables"] += 1
                example["scopes"] = None
            else:
                out["c_specific"] += 1
                scopes = []
                for k in range(count):
                    b, e, f, t = (word(data + 4 + 16 * k + 4 * j) for j in range(4))
                    scopes.append((b, e, f, t))
                    out["scopes"] += 1
                    if t == 0:
                        out["finally"] += 1
                        continue
                    out["except"] += 1
                    if f in (0, 1, 0xFFFFFFFF):
                        out["constant_filters"] += 1
                    elif any(lo <= f < hi for lo, hi in code):
                        out["filter_functions"] += 1
                    if start <= t < end:
                        out["targets_inside"] += 1
                example["scopes"] = scopes
        elif lib is None and word(data) in CXX_MAGICS:
            out["cxx"] += 1
            tries = word(data + 12)
            out["try_blocks"] += tries or 0
            example["try_blocks"] = tries
        else:
            out["other"] += 1
        if len(out["examples"]) < EXAMPLES:
            out["examples"].append(example)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("source", help="an executable, or a disc image holding one")
    ap.add_argument("--path", default="default.xex", help="executable inside a disc image")
    a = ap.parse_args()
    blob, label = read_executable(a.source, a.path)
    with tempfile.TemporaryDirectory() as tmp:
        xex = pathlib.Path(tmp) / "x.xex"
        xex.write_bytes(blob)
        fields, _imports = xexlib.load_image(xex, image_out=str(pathlib.Path(tmp) / "image.bin"))
        image = (pathlib.Path(tmp) / "image.bin").read_bytes()
    base = int(fields["base"], 16)
    c = count(image, base)
    names = {(lib, o): n for (lib, o), (n, _k) in xexlib.export_tables().items()}
    h = handlers(image, base, _imports, names)
    print("%s: %d functions in .pdata (%d entries, %d with exception handlers), %d of %d "
          "code bytes; %d call targets outside them; largest %d bytes"
          % (label, c["functions"], c["pdata_entries"], c["with_handler"], c["function_bytes"],
             c["code_bytes"], c["call_targets"], c["largest"]))
    print("exception handlers: %s" % ", ".join("%s %d" % kv for kv in sorted(h["by_handler"].items())))
    print("  __C_specific_handler: %d functions, %d scopes (%d __except: %d constant filters, "
          "%d filter functions, %d jumping inside their function; %d __finally), %d bad tables"
          % (h["c_specific"], h["scopes"], h["except"], h["constant_filters"],
             h["filter_functions"], h["targets_inside"], h["finally"], h["bad_tables"]))
    print("  C++ (FuncInfo): %d functions, %d try blocks; other %d; unreadable %d"
          % (h["cxx"], h["try_blocks"], h["other"], h["unreadable"]))
    for e in h["examples"]:
        print("  %08X %s data %08X %s" % (e["function"], e["handler"], e["data"],
                                           e.get("scopes", e.get("try_blocks", ""))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
