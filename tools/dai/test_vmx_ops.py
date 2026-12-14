#!/usr/bin/env python3
"""
test_vmx_ops.py - the instructions tools/patch_xenonrecomp.py's DAI Phase 1 group adds to
XenonRecomp, checked end to end against a big-endian model of the PowerPC.

For each instruction it writes a tiny big-endian ELF (one function per instruction, then
blr), has a built XenonRecomp translate it, compiles the C++ that comes out with a
harness, runs it on random and edge-case inputs, and compares every result with what
the PowerPC would give (the model below, written from the PowerPC and VMX128
descriptions, in the PowerPC's own element order). So it checks XenonRecomp's
byte-reversed vectors too: an element taken from the wrong end fails here.

No game code is used: the instructions are encoded here.

It needs a XenonRecomp built from the patched source and clang++ (DAI_CXX picks
another). Without XenonRecomp it says so and exits 0.

Usage:
  python3 tools/dai/test_vmx_ops.py [--xenonrecomp PATH] [--keep DIR] [--trials N]
  python3 tools/dai/test_vmx_ops.py --aarch64     the same code built for arm64 (simde's
                                                  NEON path), run under qemu-aarch64
"""
import argparse
import math
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
XENON = ROOT / "third_party" / "XenonRecomp"
BASE = 0x82000000
BLR = 0x4E800020
DEFAULT_RECOMP = [
    ROOT / "build" / "xenonrecomp" / "XenonRecomp" / "XenonRecomp",
    ROOT / "build" / "xenonrecomp" / "XenonRecomp" / "XenonRecomp.exe",
    ROOT / "build" / "xenonrecomp" / "XenonRecomp.exe",
]

# ---- encodings (the disassembler's own tables, thirdparty/disasm/ppc-dis.c) ----


def vx(xo, d=3, a=1, b=2):
    return (4 << 26) | (d << 21) | (a << 16) | (b << 11) | xo


def vxr(xo, rc, d=3, a=1, b=2):
    return (4 << 26) | (d << 21) | (a << 16) | (b << 11) | (rc << 10) | xo


def vx128(op, xo, d=3, a=1, b=2):
    return (op << 26) | (d << 21) | (a << 16) | (b << 11) | xo


def x_form(xo, t, a, b, rc=0):
    return (31 << 26) | (t << 21) | (a << 16) | (b << 11) | (xo << 1) | rc


def xl(xo, bt, ba, bb):
    return (19 << 26) | (bt << 21) | (ba << 16) | (bb << 11) | (xo << 1)


def mds(xo, rc, ra, rs, rb, me):
    return (30 << 26) | (rs << 21) | (ra << 16) | (rb << 11) | ((me & 0x1F) << 6) | (me & 0x20) | (xo << 1) | rc


# ---- the PowerPC model, on 16 big-endian bytes ----

def u8s(v): return list(v)
def s8s(v): return list(struct.unpack(">16b", v))
def u16s(v): return list(struct.unpack(">8H", v))
def s16s(v): return list(struct.unpack(">8h", v))
def u32s(v): return list(struct.unpack(">4I", v))
def s32s(v): return list(struct.unpack(">4i", v))
def f32s(v): return list(struct.unpack(">4f", v))
def p8(x): return bytes(e & 0xFF for e in x)
def p16(x): return struct.pack(">8H", *[e & 0xFFFF for e in x])
def p32(x): return struct.pack(">4I", *[e & 0xFFFFFFFF for e in x])
def clamp(x, lo, hi): return lo if x < lo else hi if x > hi else x


def lanes(get, put, f):
    return lambda a, b: put([f(x, y) for x, y in zip(get(a), get(b))])


def cr6_of(result, all_ones):
    return {"cr6": (int(result == all_ones), int(result == bytes(16)))}


def vec_case(name, word, fn, record=False, vb_same=False, floats=False):
    """fn(vA, vB) -> vD; record: CR6 too."""
    def model(i):
        d = fn(i["v1"], i["v2"])
        out = {"v3": d}
        if record:
            out.update(cr6_of(d, b"\xFF" * 16))
        return out
    return dict(name=name, word=word, model=model, vb_same=vb_same, floats=floats)


def vsl(a, b):
    sh = b[15] & 7
    return (int.from_bytes(a, "big") << sh & (1 << 128) - 1).to_bytes(16, "big")


def vslo(a, b):
    n = (b[15] >> 3) & 0xF
    return a[n:] + bytes(n)


def vsro(a, b):
    n = (b[15] >> 3) & 0xF
    return bytes(n) + a[:16 - n]


def rotl(x, s, bits):
    s %= bits
    m = (1 << bits) - 1
    return ((x << s) | (x >> (bits - s))) & m if s else x


def vctuxs(b, uimm):
    out = []
    for f in f32s(b):
        x = f * (1 << uimm)
        out.append(0 if math.isnan(x) or x <= 0 else 0xFFFFFFFF if x >= 4294967295.0 else int(x))
    return p32(out)


def vrfip(b):
    out = []
    for f in f32s(b):
        if math.isnan(f) or math.isinf(f):
            out.append(f)
        else:
            r = float(math.ceil(f))
            out.append(math.copysign(r, f) if r == 0 else r)
    return struct.pack(">4f", *out)


VECTOR_CASES = [
    vec_case("vandc", vx(1092), lambda a, b: bytes(x & ~y & 0xFF for x, y in zip(a, b))),
    vec_case("vnor", vx(1284), lambda a, b: bytes(~(x | y) & 0xFF for x, y in zip(a, b))),
    vec_case("vsububm", vx(1024), lanes(u8s, p8, lambda x, y: x - y)),
    vec_case("vsubuwm", vx(1152), lanes(u32s, p32, lambda x, y: x - y)),
    vec_case("vsubuws", vx(1664), lanes(u32s, p32, lambda x, y: max(x - y, 0))),
    vec_case("vaddsbs", vx(768), lanes(s8s, p8, lambda x, y: clamp(x + y, -128, 127))),
    vec_case("vavguh", vx(1090), lanes(u16s, p16, lambda x, y: (x + y + 1) >> 1)),
    vec_case("vmaxsh", vx(322), lanes(s16s, p16, max)),
    vec_case("vmaxub", vx(2), lanes(u8s, p8, max)),
    vec_case("vmaxuh", vx(66), lanes(u16s, p16, max)),
    vec_case("vminsh", vx(834), lanes(s16s, p16, min)),
    vec_case("vminsw", vx(898), lanes(s32s, p32, min)),
    vec_case("vminub", vx(514), lanes(u8s, p8, min)),
    vec_case("vminuh", vx(578), lanes(u16s, p16, min)),
    vec_case("vslh", vx(324), lanes(u16s, p16, lambda x, y: x << (y & 15))),
    vec_case("vsrh", vx(580), lanes(u16s, p16, lambda x, y: x >> (y & 15))),
    vec_case("vsrah", vx(836), lanes(s16s, p16, lambda x, y: x >> (y & 15))),
    vec_case("vsrb", vx(516), lanes(u8s, p8, lambda x, y: x >> (y & 7))),
    vec_case("vsrab", vx(772), lanes(s8s, p8, lambda x, y: x >> (y & 7))),
    vec_case("vrlh", vx(68), lanes(u16s, p16, lambda x, y: rotl(x, y & 15, 16))),
    vec_case("vrlw", vx(132), lanes(u32s, p32, lambda x, y: rotl(x, y & 31, 32))),
    vec_case("vrlw128", vx128(6, 80), lanes(u32s, p32, lambda x, y: rotl(x, y & 31, 32))),
    vec_case("vsl", vx(452), vsl, vb_same=True),
    vec_case("vslo", vx(1036), vslo),
    vec_case("vslo128", vx128(5, 912), vslo),
    vec_case("vsro", vx(1100), vsro),
    vec_case("vsro128", vx128(5, 976), vsro),
    vec_case("vpkshss", vx(398), lambda a, b: p8([clamp(x, -128, 127) for x in s16s(a) + s16s(b)])),
    vec_case("vpkshss128", vx128(5, 512), lambda a, b: p8([clamp(x, -128, 127) for x in s16s(a) + s16s(b)])),
    vec_case("vpkswus", vx(334), lambda a, b: p16([clamp(x, 0, 0xFFFF) for x in s32s(a) + s32s(b)])),
    vec_case("vpkswus128", vx128(5, 704), lambda a, b: p16([clamp(x, 0, 0xFFFF) for x in s32s(a) + s32s(b)])),
    vec_case("vpkuwus128", vx128(5, 960), lambda a, b: p16([min(x, 0xFFFF) for x in u32s(a) + u32s(b)])),
    vec_case("vpkuhus128", vx128(5, 832), lambda a, b: p8([min(x, 0xFF) for x in u16s(a) + u16s(b)])),
]
for _n, _xo, _get, _f in [("vcmpgtuw", 646, u32s, lambda x, y: x > y),
                          ("vcmpgtsw", 902, s32s, lambda x, y: x > y),
                          ("vcmpgtsh", 838, s16s, lambda x, y: x > y),
                          ("vcmpequh", 70, u16s, lambda x, y: x == y),
                          ("vcmpgtub", 518, u8s, lambda x, y: x > y),
                          ("vcmpgtuh", 582, u16s, lambda x, y: x > y)]:
    _put = {u32s: p32, s32s: p32, s16s: p16, u16s: p16, u8s: p8}[_get]
    _fn = lanes(_get, _put, lambda x, y, f=_f: -1 if f(x, y) else 0)
    VECTOR_CASES.append(vec_case(_n, vxr(_xo, 0), _fn))
    VECTOR_CASES.append(vec_case(_n + ".", vxr(_xo, 1), _fn, record=True))
for _s in (-16, -1, 0, 5, 15):
    VECTOR_CASES.append(dict(name="vspltish", word=vx(844, a=_s & 0x1F, b=0),
                             model=lambda i, s=_s: {"v3": p16([s] * 8)}))
for _u in (0, 3, 31):
    VECTOR_CASES.append(dict(name="vctuxs", word=vx(906, a=_u), floats=True,
                             model=lambda i, u=_u: {"v3": vctuxs(i["v2"], u)}))
VECTOR_CASES.append(dict(name="vrfip", word=vx(650, a=0), floats=True,
                         model=lambda i: {"v3": vrfip(i["v2"])}))
VECTOR_CASES.append(dict(name="vrfip128", word=vx128(6, 944, a=0) | 0, floats=True,
                         model=lambda i: {"v3": vrfip(i["v2"])}))



def half_upstream(bits):
    """A float's bits as XenonRecomp's float16_4 case makes a half (upstream's
    conversion: IEEE layout, no rounding, NaN and |x| > 65504 to 0x7FFF, denormals made)."""
    f = struct.unpack(">f", struct.pack(">I", bits & 0x7FFFFFFF))[0]
    e8 = 0xFF if math.isnan(f) or f > 65504.0 else (bits & 0x7F800000) >> 23
    m = (bits & 0x7FE000) >> 13 if e8 != 0xFF else 0
    if e8 == 0xFF:
        h = 0x7FFF
    elif e8 > 0x70:
        h = ((e8 - 0x70) << 10) + m
    else:
        h = 0 if 0x71 - e8 > 31 else (0x400 + m) >> (0x71 - e8)
    return (h | (bits & 0x80000000) >> 16) & 0xFFFF


# Xenia's permute table for vpkd3d128: per pack (1-3) and shift (0-3), each result word
# as (from the packed value?, which word).
D3D_PERMUTE = [
    [[0, 0, 0, 1, 0, 2, 1, 3], [0, 0, 0, 1, 1, 3, 0, 3], [0, 0, 1, 3, 0, 2, 0, 3], [1, 3, 0, 1, 0, 2, 0, 3]],
    [[0, 0, 0, 1, 1, 2, 1, 3], [0, 0, 1, 2, 1, 3, 0, 3], [1, 2, 1, 3, 0, 2, 0, 3], [1, 3, 0, 1, 0, 2, 0, 3]],
    [[0, 0, 0, 1, 1, 2, 1, 3], [0, 0, 1, 2, 1, 3, 0, 3], [1, 2, 1, 3, 0, 2, 0, 3], [0, 0, 0, 1, 0, 2, 1, 2]],
]


def vpkd3d_float16_4(d, b, pack, shift):
    x, y, z, w = [half_upstream(e) for e in u32s(b)]
    packed = [0, 0, x << 16 | y, z << 16 | w]
    old = u32s(d)
    control = D3D_PERMUTE[pack - 1][shift]
    return p32([packed[control[k * 2 + 1]] if control[k * 2] else old[control[k * 2 + 1]]
                for k in range(4)])


for _pack in (1, 2, 3):
    for _shift in (0, 1, 2, 3):
        VECTOR_CASES.append(dict(
            name="vpkd3d128", word=(6 << 26) | (3 << 21) | (5 << 18) | (_pack << 16) | (2 << 11)
            | (_shift << 6) | (1552 & 0x730), floats=True,
            model=lambda i, p=_pack, s=_shift: {"v3": vpkd3d_float16_4(i["v3"], i["v2"], p, s)}))

M64 = (1 << 64) - 1


def s64(x): return x - (1 << 64) if x >> 63 else x


def cr0_of(x):
    x = s64(x)
    return {"cr0": (int(x < 0), int(x > 0), int(x == 0))}


def mem64(i, ea): return int.from_bytes(i["mem"][ea:ea + 8], "big")


def mem16s(i, ea): return struct.unpack(">h", i["mem"][ea:ea + 2])[0]


def scalar_case(name, word, model, memory=False):
    return dict(name=name, word=word, model=model, scalar=True, memory=memory)


SCALAR_CASES = [
    scalar_case("ldux", x_form(53, 3, 4, 5), memory=True, model=lambda i: {
        "r3": mem64(i, (i["r4"] + i["r5"]) & 0xFFFFFFFF), "r4": (i["r4"] + i["r5"]) & 0xFFFFFFFF}),
    scalar_case("lhaux", x_form(375, 3, 4, 5), memory=True, model=lambda i: {
        "r3": mem16s(i, (i["r4"] + i["r5"]) & 0xFFFFFFFF) & M64, "r4": (i["r4"] + i["r5"]) & 0xFFFFFFFF}),
    scalar_case("mulhd", x_form(73, 3, 4, 5), lambda i: {
        "r3": (s64(i["r4"]) * s64(i["r5"]) >> 64) & M64}),
    scalar_case("mulhd.", x_form(73, 3, 4, 5, 1), lambda i: dict(
        r3=(s64(i["r4"]) * s64(i["r5"]) >> 64) & M64, **cr0_of(s64(i["r4"]) * s64(i["r5"]) >> 64 & M64))),
    scalar_case("mulhdu", x_form(9, 3, 4, 5), lambda i: {"r3": (i["r4"] * i["r5"]) >> 64}),
    scalar_case("mulhdu.", x_form(9, 3, 4, 5, 1), lambda i: dict(
        r3=(i["r4"] * i["r5"]) >> 64, **cr0_of((i["r4"] * i["r5"]) >> 64))),
]
for _me in (0, 31, 47, 63):
    _mask = ((1 << (_me + 1)) - 1) << (63 - _me)
    SCALAR_CASES.append(scalar_case("rldcr", mds(9, 0, 3, 4, 5, _me), lambda i, m=_mask: {
        "r3": rotl(i["r4"], i["r5"] & 63, 64) & m}))
    SCALAR_CASES.append(scalar_case("rldcr.", mds(9, 1, 3, 4, 5, _me), lambda i, m=_mask: dict(
        r3=rotl(i["r4"], i["r5"] & 63, 64) & m, **cr0_of(rotl(i["r4"], i["r5"] & 63, 64) & m))))


def rlwimi_model(sh, mb, me, record):
    def model(i):
        rot = rotl(i["r4"] & 0xFFFFFFFF, sh, 32)
        rot = rot | rot << 32
        mask = 0
        for bit in range(32):  # mb to me, wrapping; bit 0 is the word's top bit
            if (mb <= me and mb <= bit <= me) or (mb > me and (bit >= mb or bit <= me)):
                mask |= 1 << (31 - bit)
        r3 = (rot & mask) | (i["r3"] & ~mask & M64)
        # The low word only: with a wrapping mask the PowerPC's upper word takes the
        # rotated word too, which XenonRecomp (as upstream) leaves 0; the 360's 32-bit
        # code never reads it.
        out = {"r3lo": r3 & 0xFFFFFFFF}
        if record:
            low = r3 & 0xFFFFFFFF
            low = low - (1 << 32) if low >> 31 else low
            out["cr0"] = (int(low < 0), int(low > 0), int(low == 0))
        return out
    return model


for _sh, _mb, _me in ((0, 0, 31), (8, 16, 23), (31, 0, 0), (4, 28, 3)):
    for _rc in (0, 1):
        SCALAR_CASES.append(scalar_case("rlwimi." if _rc else "rlwimi",
                                        (20 << 26) | (4 << 21) | (3 << 16) | (_sh << 11) | (_mb << 6) | (_me << 1) | _rc,
                                        rlwimi_model(_sh, _mb, _me, _rc)))


def cr_or(bt, ba, bb, complement):
    def model(i):
        bits = list(i["cr"])
        bits[bt] = bits[ba] | (1 - bits[bb] if complement else bits[bb])
        return {"cr": tuple(bits)}
    return model


for _bt, _ba, _bb in ((0, 1, 2), (6, 25, 31), (31, 31, 0), (13, 13, 13)):
    SCALAR_CASES.append(scalar_case("cror" if _ba != _bb else "crmove", xl(449, _bt, _ba, _bb),
                                    cr_or(_bt, _ba, _bb, False)))
    SCALAR_CASES.append(scalar_case("crorc", xl(417, _bt, _ba, _bb), cr_or(_bt, _ba, _bb, True)))

CASES = VECTOR_CASES + SCALAR_CASES

# ---- inputs ----

MEM_SIZE = 0x10000


def rand_vec(rng):
    kind = rng.randrange(6)
    if kind == 0:
        return bytes(16)
    if kind == 1:
        return b"\xFF" * 16
    if kind == 2:  # the edges of each element size
        return bytes(rng.choice((0x00, 0x7F, 0x80, 0xFF, 0x01, 0xFE)) for _ in range(16))
    return bytes(rng.randrange(256) for _ in range(16))


def rand_float(rng):
    kind = rng.randrange(8)
    if kind == 0:
        return rng.choice((0.0, -0.0, 0.5, -0.5, 1.0, -1.0, 2.5, -2.5, 1e10, -1e10))
    if kind == 1:
        return rng.choice((float("inf"), float("-inf"), float("nan"), 4294967295.0, 4294967296.0, 3e9))
    sign = rng.choice((-1, 1))
    return sign * rng.uniform(0, 2.0 ** rng.randrange(-8, 34))


def rand_fvec(rng):
    return struct.pack(">4f", *[rand_float(rng) for _ in range(4)])


def rand_u64(rng):
    kind = rng.randrange(4)
    if kind == 0:
        return rng.choice((0, 1, M64, 1 << 63, (1 << 63) - 1, 0xFFFFFFFF, 1 << 32))
    if kind == 1:
        return rng.randrange(1 << 32)
    return rng.randrange(1 << 64)


def make_inputs(case, rng, mem):
    i = {"v1": rand_vec(rng), "v2": rand_vec(rng), "v3": rand_vec(rng),
         "r3": rand_u64(rng), "r4": rand_u64(rng), "r5": rand_u64(rng),
         "cr": tuple(rng.randrange(2) for _ in range(32)), "mem": mem}
    if case.get("floats"):
        i["v2"] = rand_fvec(rng)
    if case.get("vb_same"):
        i["v2"] = bytes([i["v2"][15]]) * 16
    if case.get("memory"):
        i["r4"] = rng.randrange(0x1000, 0x8000)
        i["r5"] = rng.randrange(0, 0x7000) & ~(1 if case["name"] == "lhaux" else 7)
    return i


# ---- the ELF, the config, the harness ----

def build_elf(words):
    code = b"".join(struct.pack(">I", w) for w in words)
    shstr = b"\0.text\0.shstrtab\0.pdata\0"
    off_code = 0x1000
    data = bytearray(off_code) + code
    off_shstr = len(data)
    data += shstr
    while len(data) % 4:
        data += b"\0"
    off_sh = len(data)

    def sh(name, typ, flags, addr, off, size):
        return struct.pack(">10I", name, typ, flags, addr, off, size, 0, 0, 4, 0)
    data += (sh(0, 0, 0, 0, 0, 0) + sh(1, 1, 6, BASE, off_code, len(code))
             + sh(7, 3, 0, 0, off_shstr, len(shstr)) + sh(17, 1, 2, BASE + len(code), off_shstr, 0))
    entry = BASE + len(code) - 4  # the last function: a lone blr
    data[0:52] = (b"\x7fELF\x01\x02\x01" + bytes(9)
                  + struct.pack(">HHIIIIIHHHHHH", 2, 20, 1, entry, 52, off_sh, 0, 52, 32, 1, 40, 4, 2))
    data[52:84] = struct.pack(">8I", 1, off_code, BASE, BASE, len(code), len(code), 5, 0x1000)
    return bytes(data)


def c_bytes(b):
    return "{" + ",".join("0x%02X" % x for x in b) + "}"


def harness(cases, trials, mem):
    lines = ['#include "ppc_recomp_shared.h"', "#include <cstdio>", "#include <cstdlib>", "",
             "static void setv(PPCVRegister& v, const uint8_t* be) { for (int i = 0; i < 16; i++) v.u8[15 - i] = be[i]; }",
             "static void putv(const PPCVRegister& v) { for (int i = 0; i < 16; i++) printf(\"%02X\", v.u8[15 - i]); }",
             "static void setcr(PPCContext& c, const char* s) {",
             "  PPCCRRegister* f[8] = { &c.cr0, &c.cr1, &c.cr2, &c.cr3, &c.cr4, &c.cr5, &c.cr6, &c.cr7 };",
             "  for (int i = 0; i < 8; i++) { f[i]->lt = s[i*4] - '0'; f[i]->gt = s[i*4+1] - '0'; f[i]->eq = s[i*4+2] - '0'; f[i]->so = s[i*4+3] - '0'; } }",
             "static void putcr(const PPCContext& c) {",
             "  const PPCCRRegister* f[8] = { &c.cr0, &c.cr1, &c.cr2, &c.cr3, &c.cr4, &c.cr5, &c.cr6, &c.cr7 };",
             "  for (int i = 0; i < 8; i++) printf(\"%d%d%d%d\", f[i]->lt, f[i]->gt, f[i]->eq, f[i]->so); }",
             "static const uint8_t MEM[%d] = %s;" % (len(mem), c_bytes(mem)),
             "struct In { uint8_t v1[16], v2[16], v3[16]; uint64_t r3, r4, r5; const char* cr; };",
             ""]
    body = []
    for k, (case, ins) in enumerate(zip(cases, trials)):
        lines.append("static const In IN_%d[] = {" % k)
        for i in ins:
            lines.append("  { %s, %s, %s, 0x%XULL, 0x%XULL, 0x%XULL, \"%s\" }," % (
                c_bytes(i["v1"]), c_bytes(i["v2"]), c_bytes(i["v3"]), i["r3"], i["r4"], i["r5"],
                "".join(map(str, i["cr"]))))
        lines.append("};")
        body.append("  for (const In& t : IN_%d) { PPCContext c{}; memcpy(base, MEM, sizeof(MEM));" % k)
        body.append("    setv(c.v1, t.v1); setv(c.v2, t.v2); setv(c.v3, t.v3); c.r3.u64 = t.r3; c.r4.u64 = t.r4; c.r5.u64 = t.r5; setcr(c, t.cr); c.fpscr.loadFromHost();")
        body.append("    sub_%X(c, base); printf(\"%d \"); putv(c.v3); printf(\" %%016llX %%016llX %%016llX \", (unsigned long long)c.r3.u64, (unsigned long long)c.r4.u64, (unsigned long long)c.r5.u64); putcr(c); printf(\"\\n\"); }" % (BASE + 4 * 2 * k, k))
    lines.append("alignas(0x1000) static uint8_t MEMORY[0x10000];")
    lines.append("int main() {")
    lines.append("  uint8_t* base = MEMORY;")
    lines += body
    lines.append("  return 0;")
    lines.append("}")
    return "\n".join(lines) + "\n"


def same_vec(case, got, want):
    if got == want:
        return True
    if case["name"].startswith("vrfip"):  # any NaN for a NaN
        g, w = f32s(got), f32s(want)
        return all(a == b and math.copysign(1, a) == math.copysign(1, b) or (math.isnan(a) and math.isnan(b))
                   for a, b in zip(g, w))
    return False


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[1])
    ap.add_argument("--xenonrecomp", help="the built XenonRecomp (default: build/xenonrecomp/...)")
    ap.add_argument("--keep", help="work in this folder and leave it")
    ap.add_argument("--trials", type=int, default=64)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--aarch64", action="store_true",
                    help="build for aarch64-linux-gnu (static) and run under qemu-aarch64")
    args = ap.parse_args()

    recomp = Path(args.xenonrecomp or os.environ.get("DAI_XENONRECOMP", "")) if (
        args.xenonrecomp or os.environ.get("DAI_XENONRECOMP")) else next(
        (p for p in DEFAULT_RECOMP if p.is_file()), None)
    if recomp is None or not recomp.is_file():
        print("SKIP: no built XenonRecomp (give --xenonrecomp PATH or set DAI_XENONRECOMP)")
        return 0
    cxx = os.environ.get("DAI_CXX", "clang++")
    if not shutil.which(cxx):
        print("SKIP: %s not found (set DAI_CXX)" % cxx)
        return 0

    rng = random.Random(args.seed)
    mem = bytes(rng.randrange(256) for _ in range(MEM_SIZE))
    trials = [[make_inputs(c, rng, mem) for _ in range(args.trials)] for c in CASES]

    work = Path(args.keep) if args.keep else Path(tempfile.mkdtemp(prefix="dai_vmx_"))
    work.mkdir(parents=True, exist_ok=True)
    out = work / "out"
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir()
    words = []
    for c in CASES:
        words += [c["word"], BLR]
    words.append(BLR)
    (work / "t.elf").write_bytes(build_elf(words))
    funcs = ",".join("{address=0x%X,size=8}" % (BASE + 8 * k) for k in range(len(CASES)))
    (work / "t.toml").write_text('[main]\nfile_path = "t.elf"\nout_directory_path = "out"\n'
                                 "functions = [%s]\n" % funcs)
    r = subprocess.run([str(recomp), "t.toml", str(XENON / "XenonUtils" / "ppc_context.h")],
                       cwd=work, capture_output=True, text=True)
    log = r.stdout + r.stderr
    failures = []
    if r.returncode != 0:
        print(log)
        print("FAIL: XenonRecomp exited %d" % r.returncode)
        return 1
    for line in log.splitlines():
        if "Unrecognized" in line or "RC bit" in line:
            failures.append("XenonRecomp: " + line)

    # Each function's comment must name the instruction it was meant to be.
    generated = "".join(p.read_text() for p in sorted(out.glob("ppc_recomp.*.cpp")))
    named = re.findall(r"\n\t// (\S+)", generated)
    named = [n for n in named if n != "blr"]
    for c, n in zip(CASES, named):
        if n != c["name"]:
            failures.append("encoding: %s decoded as %s" % (c["name"], n))
    if len(named) != len(CASES):
        failures.append("decoded %d instructions, wanted %d" % (len(named), len(CASES)))

    (work / "harness.cpp").write_text(harness(CASES, trials, mem))
    simde = XENON / "thirdparty" / "simde"
    exe = work / ("harness.exe" if os.name == "nt" else "harness")
    sources = [str(work / "harness.cpp")] + [str(p) for p in sorted(out.glob("ppc_recomp.*.cpp"))]
    cross = ["--target=aarch64-linux-gnu", "-static", "-fuse-ld=lld"] if args.aarch64 else []
    if args.aarch64 and not shutil.which("qemu-aarch64"):
        print("SKIP: qemu-aarch64 not found")
        return 0
    cc = subprocess.run([cxx] + cross + ["-std=c++20", "-O1", "-w", "-I", str(out), "-I", str(simde),
                         "-I", str(simde / "simde"), "-o", str(exe)] + sources,
                        capture_output=True, text=True)
    if cc.returncode != 0:
        print(cc.stdout + cc.stderr[-6000:])
        print("FAIL: the generated code did not compile")
        return 1
    run = subprocess.run((["qemu-aarch64"] if args.aarch64 else []) + [str(exe)],
                         capture_output=True, text=True)
    if run.returncode != 0:
        print(run.stdout[-2000:] + run.stderr[-2000:])
        print("FAIL: the harness exited %d" % run.returncode)
        return 1

    rows = run.stdout.split("\n")
    rows = [r for r in rows if r]
    index = 0
    checked = 0
    for k, c in enumerate(CASES):
        for i in trials[k]:
            fields = rows[index].split()
            index += 1
            got = {"v3": bytes.fromhex(fields[1]), "r3": int(fields[2], 16), "r4": int(fields[3], 16),
                   "r5": int(fields[4], 16), "cr": tuple(int(ch) for ch in fields[5])}
            got["cr0"] = got["cr"][0:3]
            got["r3lo"] = got["r3"] & 0xFFFFFFFF
            got["cr6"] = (got["cr"][24], got["cr"][26])
            want = c["model"](i)
            for key, value in want.items():
                ok = same_vec(c, got[key], value) if key == "v3" else got[key] == value
                checked += 1
                if not ok:
                    show = (lambda x: x.hex()) if key == "v3" else (lambda x: x)
                    failures.append("%s (0x%08X) %s: got %s, want %s  (v1 %s v2 %s r4 %X r5 %X)" % (
                        c["name"], c["word"], key, show(got[key]), show(value),
                        i["v1"].hex(), i["v2"].hex(), i["r4"], i["r5"]))
    if not args.keep:
        shutil.rmtree(work, ignore_errors=True)
    names = sorted(set(c["name"] for c in CASES))
    if failures:
        for f in failures[:40]:
            print("  " + f)
        print("FAIL: %d of %d checks (%d instructions)" % (len(failures), checked, len(names)))
        return 1
    print("OK: %d checks of %d instruction forms (%s)" % (checked, len(names), ", ".join(names)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
