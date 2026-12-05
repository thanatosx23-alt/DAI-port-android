#!/usr/bin/env python3
"""
test_dai_tools.py - self-test for tools/dai/ and the loader's LZX path, with no game.

Nobody can test against Inquisition's disc in this repository: it holds no game
material. So this builds synthetic inputs whose every field is known, and checks that
the tools and the app's own loader (warden_xex.cc, built as a host program) read back
exactly what was written:

  * XEX2 executables in all six combinations of encryption (none, AES-128-CBC with the
    retail key scheme) and compression (none, basic block list, LZX). The LZX variant
    is a real LZX stream - built from "uncompressed" LZX blocks, which need no encoder -
    split across several SHA-1-chained XEX blocks and many chunks, and decoded by
    libmspack's lzxd. A corrupted block must be refused, not decoded to noise.
  * a small XDVDFS disc image holding one of them, with Frostbite-style data files.

What it cannot show: that a real retail LZX image (Huffman-coded blocks) decodes. That
part is libmspack's, which XenonRecomp and Xenia already rely on for exactly this.

Usage:
  python tools/dai/test_dai_tools.py            (needs third_party/XenonRecomp and a
                                                 C++ compiler; python3 -m pip install
                                                 cryptography for the AES cases)
"""
import hashlib
import json
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
import xexlib  # noqa: E402

try:
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
except ImportError:  # the encrypted cases are skipped without it
    Cipher = None

RETAIL_KEY = bytes([0x20, 0xB1, 0x85, 0xA5, 0x9D, 0x28, 0xFD, 0xC3,
                    0x40, 0x58, 0x3F, 0xBB, 0x08, 0x96, 0xBF, 0x91])
BASE = 0x82000000
ENTRY = 0x82000400
IMAGE_SIZE = 0x18000  # three LZX frames, and larger than the 0x10000 window: it wraps
TITLE_ID, MEDIA_ID = 0x4541FFFE, 0x1234ABCD  # deliberately not any real title's

# (library, name, type) - names looked up in Xenia's tables, so ordinals are real ones.
IMPORTS = [
    ("xboxkrnl.exe", "NtAllocateVirtualMemory", "func"),
    ("xboxkrnl.exe", "KeTlsAlloc", "func"),
    ("xboxkrnl.exe", "XboxHardwareInfo", "var"),
    ("xboxkrnl.exe", "KeQueryPerformanceFrequency", "func"),
    ("xam.xex", "XamInputGetState", "func"),
    ("xam.xex", "XamShowSigninUI", "func"),
]
SLOT_START = 0x1000  # import slots live here in the image


def aes_cbc_encrypt(key, data):
    enc = Cipher(algorithms.AES(key), modes.CBC(bytes(16))).encryptor()
    return enc.update(data) + enc.finalize()


def make_image(ordinals):
    """A deterministic image: a recognisable pattern, PE-ish start, and import slots."""
    image = bytearray(hashlib.shake_256(b"dai-selftest").digest(IMAGE_SIZE))
    image[0:2] = b"MZ"
    image[0x8000:0x9000] = bytes(0x1000)  # a zero run, for the basic format's gaps
    slots = []
    for i, (lib, _name, kind) in enumerate(IMPORTS):
        off = SLOT_START + 8 * i
        value = ordinals[i] | ((1 if kind == "func" else 0) << 24)
        struct.pack_into(">I", image, off, value)
        slots.append(BASE + off)
    return bytes(image), slots


# ------------------------------------------------------------------ LZX (stored blocks)

class BitWriter:
    """LZX bit order: MSB-first within 16-bit little-endian words."""

    def __init__(self):
        self.out = bytearray()
        self.acc = 0
        self.n = 0

    def bits(self, value, count):
        for i in range(count - 1, -1, -1):
            self.acc = (self.acc << 1) | ((value >> i) & 1)
            self.n += 1
            if self.n == 16:
                self.out += struct.pack("<H", self.acc)
                self.acc, self.n = 0, 0

    def align_for_stored_block(self):
        # lzxd discards 1-16 bits here: a partial word's rest, or a whole word.
        self.bits(0, 16 - self.n if self.n else 16)


def lzx_stored(data):
    w = BitWriter()
    w.bits(0, 1)                 # no E8 translation header
    w.bits(3, 3)                 # block type: uncompressed
    w.bits(len(data) >> 8, 16)   # 24-bit block length, high 16 then low 8
    w.bits(len(data) & 0xFF, 8)
    w.align_for_stored_block()
    out = w.out + struct.pack("<III", 1, 1, 1) + data  # R0, R1, R2
    if len(data) & 1:
        out += b"\0"
    return bytes(out)


def xex_lzx_body(stream, chunk=0x1F00, per_block=5):
    """Split an LZX stream into SHA-1-chained XEX blocks of 2-byte-length chunks.
    Returns (first block size, first block hash, body)."""
    pieces = [stream[i:i + chunk] for i in range(0, len(stream), chunk)]
    groups = [pieces[i:i + per_block] for i in range(0, len(pieces), per_block)]
    payloads = [b"".join(struct.pack(">H", len(p)) + p for p in g) + b"\0\0" for g in groups]
    # Built backwards: each block starts with the next one's size and hash.
    blocks, next_size, next_hash = [], 0, bytes(20)
    for payload in reversed(payloads):
        block = struct.pack(">I", next_size) + next_hash + payload
        blocks.append(block)
        next_size, next_hash = len(block), hashlib.sha1(block).digest()
    blocks.reverse()
    return next_size, next_hash, b"".join(blocks)


# ------------------------------------------------------------------ XEX2 container

def build_xex(encrypted, compression, ordinals, corrupt=False):
    image, slots = make_image(ordinals)

    if compression == 0:
        body = image
        format_info = struct.pack(">IHH", 8, 1 if encrypted else 0, 0)
    elif compression == 1:
        # Two data runs with a zero gap: the 0x8000-0x9000 zeros are left out.
        blocks = [(0x8000, 0x1000), (IMAGE_SIZE - 0x9000, 0)]
        body = image[:0x8000] + image[0x9000:]
        format_info = struct.pack(">IHH", 8 + 8 * (len(blocks) + 1), 1 if encrypted else 0, 1)
        for d, z in blocks + [(0, 0)]:
            format_info += struct.pack(">II", d, z)
    else:
        first_size, first_hash, body = xex_lzx_body(lzx_stored(image))
        if corrupt:
            b = bytearray(body)
            b[len(b) // 2] ^= 0xFF
            body = bytes(b)
        format_info = struct.pack(">IHHII", 12 + 4 + 20, 1 if encrypted else 0, 2,
                                  0x10000, first_size) + first_hash

    if len(body) % 16:
        body += bytes(16 - len(body) % 16)
    image_key = hashlib.md5(b"image key").digest()
    if encrypted:
        body = aes_cbc_encrypt(image_key, body)

    # Optional header payloads, laid out after the table.
    names = b"xboxkrnl.exe\0xam.xex\0\0\0"  # padded to 4
    libs = b""
    for li, lib in enumerate(("xboxkrnl.exe", "xam.xex")):
        recs = [s for (l, _n, _k), s in zip(IMPORTS, slots) if l == lib]
        block = struct.pack(">I", 40 + 4 * len(recs)) + bytes(20)
        block += struct.pack(">IIIHH", 0, 0x20000000 | (0x5000 << 8), 0x20000000, li, len(recs))
        block += b"".join(struct.pack(">I", r) for r in recs)
        libs += block
    imports = struct.pack(">III", 12 + len(names) + len(libs), len(names), 2) + names + libs
    static = struct.pack(">I", 4 + 16 * 2)
    static += b"XAPILIB\0" + struct.pack(">HHHH", 2, 0, 20871, 0x4000 | 2)
    static += b"D3D9\0\0\0\0" + struct.pack(">HHHH", 2, 0, 20871, 0x4000 | 2)
    pe = b"dai_selftest.exe\0"
    pe = struct.pack(">I", 4 + len(pe)) + pe + bytes(-(4 + len(pe)) % 4)
    execution = struct.pack(">IIIIBBBBI", MEDIA_ID, 0x10000400, 0x10000000, TITLE_ID,
                            0, 1, 1, 2, 0)
    tls = struct.pack(">IIII", 64, BASE + 0x2000, 0x100, 0x80)

    inline = [(0x00010100, ENTRY), (0x00010201, BASE), (0x00020200, 0x40000)]
    by_offset = [(0x000003FF, format_info), (0x000103FF, imports), (0x000200FF, static),
                 (0x000183FF, pe), (0x00040006, execution), (0x00020104, tls)]
    count = len(inline) + len(by_offset)
    table_end = 0x18 + count * 8
    cursor = (table_end + 15) & ~15
    payload = bytearray()
    entries = list(inline)
    for key, data in by_offset:
        entries.append((key, cursor + len(payload)))
        payload += data + bytes(-len(data) % 8)
    security_offset = cursor + len(payload)
    security = bytearray(0x180)
    struct.pack_into(">II", security, 0, 0x180, IMAGE_SIZE)
    struct.pack_into(">I", security, 0x110, BASE)
    security[0x150:0x160] = aes_cbc_encrypt(RETAIL_KEY, image_key) if encrypted else bytes(16)
    header_size = (security_offset + len(security) + 0xFFF) & ~0xFFF

    head = bytearray(header_size)
    struct.pack_into(">4sIIIII", head, 0, b"XEX2", 1, header_size, 0, security_offset, count)
    for i, (k, v) in enumerate(entries):
        struct.pack_into(">II", head, 0x18 + i * 8, k, v)
    head[cursor:cursor + len(payload)] = payload
    head[security_offset:security_offset + len(security)] = security
    return bytes(head) + body, image


# ------------------------------------------------------------------ XDVDFS image

def build_disc(files):
    """A minimal XDVDFS image: files is {path: bytes}, at most one folder level."""
    SECTOR = 2048
    sectors = {}  # sector -> bytes
    next_sector = [34]  # after the volume descriptor at sector 32

    def alloc(data):
        s = next_sector[0]
        sectors[s] = data
        next_sector[0] += max(1, (len(data) + SECTOR - 1) // SECTOR)
        return s

    def directory(entries):
        # A right-leaning tree: each entry's right child is the next entry.
        out = bytearray()
        offsets = []
        for name, *_ in entries:
            offsets.append(len(out))
            out += bytes((14 + len(name) + 3) & ~3)
        for i, (name, start, size, attr) in enumerate(entries):
            right = offsets[i + 1] // 4 if i + 1 < len(entries) else 0
            struct.pack_into("<HHIIBB", out, offsets[i], 0, right, start, size, attr, len(name))
            out[offsets[i] + 14:offsets[i] + 14 + len(name)] = name.encode()
        return bytes(out)

    tree = {}
    for path, data in files.items():
        parts = path.split("/")
        tree.setdefault(parts[0] if len(parts) == 2 else "", {})[parts[-1]] = data
    root = []
    for folder in sorted(k for k in tree if k):
        entries = [(n, alloc(d), len(d), 0x80) for n, d in sorted(tree[folder].items())]
        listing = directory(entries)
        root.append((folder, alloc(listing), len(listing), 0x10))
    for name, data in sorted(tree.get("", {}).items()):
        root.append((name, alloc(data), len(data), 0x80))
    root.sort(key=lambda e: e[0].lower())
    listing = directory(root)
    root_sector = alloc(listing)

    out = bytearray(next_sector[0] * SECTOR)
    out[0x10000:0x10000 + 20] = b"MICROSOFT*XBOX*MEDIA"
    struct.pack_into("<II", out, 0x10000 + 20, root_sector, len(listing))
    for s, data in sectors.items():
        out[s * SECTOR:s * SECTOR + len(data)] = data
    return bytes(out)


# ------------------------------------------------------------------ the tests

class DaiTools(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.dir = pathlib.Path(cls.tmp.name)
        names = xexlib.export_tables()
        by_name = {(lib, n): o for (lib, o), (n, _k) in names.items()}
        cls.ordinals = [by_name[(lib, n)] for lib, n, _k in IMPORTS]
        xexlib.build_native_host()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def write(self, name, data):
        p = self.dir / name
        p.write_bytes(data)
        return p

    def check_variant(self, encrypted, compression):
        if encrypted and Cipher is None:
            self.skipTest("python cryptography is not installed")
        blob, image = build_xex(encrypted, compression, self.ordinals)
        path = self.write("v%d%d.xex" % (encrypted, compression), blob)

        info = xexlib.parse_headers(blob)
        self.assertEqual(info["execution"]["title_id"], "%08X" % TITLE_ID)
        self.assertEqual(info["execution"]["media_id"], "%08X" % MEDIA_ID)
        self.assertEqual((info["execution"]["disc"], info["execution"]["disc_count"]), (1, 2))
        self.assertEqual(info["image_base"], BASE)
        self.assertEqual(info["entry_point"], ENTRY)
        self.assertEqual(info["encryption"], 1 if encrypted else 0)
        self.assertEqual(info["compression"], compression)
        self.assertEqual(info["original_pe_name"], "dai_selftest.exe")
        self.assertEqual([l["name"] for l in info["static_libraries"]], ["XAPILIB", "D3D9"])
        self.assertEqual(info["static_libraries"][0]["version"], "2.0.20871.2")
        self.assertEqual([(l["name"], l["records"]) for l in info["import_libraries"]],
                         [("xboxkrnl.exe", 4), ("xam.xex", 2)])
        self.assertEqual(info["tls"]["slots"], 64)

        out = self.dir / "image.bin"
        fields, imports = xexlib.load_image(path, image_out=str(out))
        self.assertEqual(out.read_bytes(), image, "assembled image differs from the source")
        self.assertEqual(int(fields["base"], 16), BASE)
        self.assertEqual(int(fields["entry"], 16), ENTRY)
        got = [(lib, o, t) for lib, o, t, _s in imports]
        want = [(lib, o, k) for (lib, _n, k), o in zip(IMPORTS, self.ordinals)]
        self.assertEqual(got, want)

    def test_plain_none(self): self.check_variant(False, 0)
    def test_plain_basic(self): self.check_variant(False, 1)
    def test_plain_lzx(self): self.check_variant(False, 2)
    def test_aes_none(self): self.check_variant(True, 0)
    def test_aes_basic(self): self.check_variant(True, 1)
    def test_aes_lzx(self): self.check_variant(True, 2)

    def test_lzx_corrupt_block_is_refused(self):
        blob, _ = build_xex(False, 2, self.ordinals, corrupt=True)
        path = self.write("corrupt.xex", blob)
        with self.assertRaises(xexlib.XexError) as e:
            xexlib.load_image(path)
        self.assertIn("SHA-1", str(e.exception))

    def run_tool(self, *args):
        r = subprocess.run([sys.executable, str(HERE / args[0])] + [str(a) for a in args[1:]],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr + r.stdout)
        return r.stdout

    def test_disc_info_and_xex_info_on_a_disc(self):
        blob, _ = build_xex(False, 2, self.ordinals)
        disc = build_disc({
            "default.xex": blob,
            "Data/initfs_Xenon": b"\0" * 100,
            "Data/layout.toc": b"\0" * 300,
            "Data/Win32.sb": b"\0" * 5000,
            "Data/cas_01.cas": b"\0" * 9000,
        })
        iso = self.write("selftest.iso", disc)

        survey = json.loads(self.run_tool("disc_info.py", iso, "--json"))
        self.assertEqual(survey["file_count"], 5)
        self.assertEqual(survey["executables"][0]["title_id"], "%08X" % TITLE_ID)
        self.assertEqual(survey["executables"][0]["compression"], "normal (LZX)")
        self.assertEqual(survey["engine_markers"], {"Frostbite": [".cas", ".sb", ".toc"]})

        text = self.run_tool("xex_info.py", iso, "--image")
        self.assertIn("normal (LZX), window 0x10000", text)
        self.assertIn("XamShowSigninUI", text)
        self.assertNotIn("FAILED", text)

    def test_import_gap(self):
        blob, _ = build_xex(False, 0, self.ordinals)
        path = self.write("gap.xex", blob)
        report = self.dir / "gap.md"
        self.run_tool("import_gap.py", path, "--compare", path, "--report", report)
        text = report.read_text()
        self.assertIn("imports: **6** (5 functions, 1 variables)", text)
        self.assertIn("0 new", text)
        # The runtime implements NtAllocateVirtualMemory; the report must say so.
        implemented = text.split("## Implemented", 1)[1]
        self.assertIn("`NtAllocateVirtualMemory`", implemented)


if __name__ == "__main__":
    unittest.main(verbosity=2)
