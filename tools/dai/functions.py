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
    c = count(image, int(fields["base"], 16))
    print("%s: %d functions in .pdata (%d entries, %d with exception handlers), %d of %d "
          "code bytes; %d call targets outside them; largest %d bytes"
          % (label, c["functions"], c["pdata_entries"], c["with_handler"], c["function_bytes"],
             c["code_bytes"], c["call_targets"], c["largest"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
