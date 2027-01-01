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
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
import xexlib  # noqa: E402
import lzx_encode  # noqa: E402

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


def records(imports):
    """The import records an executable carries, as a real one does: a function has two,
    its address (type 0) and its thunk (type 1); a variable has one (type 0). So a type 0
    record alone does not make a variable - the bug the first real discs showed."""
    out = []
    for i, (lib, name, kind) in enumerate(imports):
        out.append((i, lib, name, 0))
        if kind == "func":
            out.append((i, lib, name, 1))
    return out


RECORDS = records(IMPORTS)


def aes_cbc_encrypt(key, data):
    enc = Cipher(algorithms.AES(key), modes.CBC(bytes(16))).encryptor()
    return enc.update(data) + enc.finalize()


def bl(at, target, link=1):
    return 0x48000000 | ((target - at) & 0x03FFFFFC) | link


# The PE layout and functions every synthetic image carries, and what functions.py and
# the app must count in it.
FUNCTIONS = [  # (start rva, length in instructions, exception handler)
    (0x2000, 0x40, True), (0x2100, 0x20, False), (0x2100, 0x10, False), (0x2400, 0x100, False)]
CALLS = [  # (rva of the instruction, target rva, link)
    (0x2010, 0x2108, 1),   # into a listed function: not counted
    (0x2020, 0x3000, 1),   # uncovered code: counted
    (0x2030, 0x3000, 1),   # the same target again: counted once
    (0x2040, 0x2300, 1),   # uncovered, between functions: counted
    (0x2420, 0x2200, 1),   # backwards, uncovered: counted
    (0x2050, 0x11000, 1),  # into data: not counted
    (0x2060, 0x2C00, 0),   # a plain branch, not a call: not counted
    (0x2070, 0x2180, 1),   # exactly where a function ends: uncovered, counted
    (0x2080, 0x217C, 1),   # its last instruction: covered, not counted
]
EXPECTED_FUNCTIONS = {"pdata_entries": 4, "functions": 3, "with_handler": 1,
                      "function_bytes": 0x580, "code_bytes": 0x3000, "largest": 0x400,
                      "call_targets": 4}


# Exception handlers: an image whose .pdata flags seven functions, with the records the
# dispatcher reads (handler and data in the 8 bytes before each) and their tables, and
# what functions.handlers and the app's core must find in it.
HANDLER_IMPORTS = [("xboxkrnl.exe", "KeTlsAlloc", "func"),
                   ("xboxkrnl.exe", "__C_specific_handler", "func"),
                   ("xboxkrnl.exe", "XboxHardwareInfo", "var")]
KETLS_THUNK, C_THUNK = BASE + SLOT_START + 8, BASE + SLOT_START + 0x18  # type 1 records
HANDLER_FUNCTIONS = [(0x2100, 0x40, True), (0x2200, 0x20, True), (0x2300, 0x10, True),
                     (0x2380, 0x10, True), (0x2400, 0x40, False), (0x2600, 0x10, True),
                     (0x2700, 0x10, True), (0x2800, 0x10, True)]


def handler_patches():
    def be(*words):
        return b"".join(struct.pack(">I", w) for w in words)
    b = BASE
    return {
        # __C_specific_handler, two __except scopes: a constant filter, a filter function
        0x20F8: be(C_THUNK, b + 0x10800),
        0x10800: be(2, b + 0x2108, b + 0x2120, 1, b + 0x2130,
                    b + 0x2110, b + 0x2118, b + 0x2400, b + 0x2138),
        # a __finally (target 0), its handler a function
        0x21F8: be(C_THUNK, b + 0x10840),
        0x10840: be(1, b + 0x2204, b + 0x2210, b + 0x2400, 0),
        # the C++ compiler's handler in the image: FuncInfo with three try blocks
        0x22F8: be(b + 0x2400, b + 0x10880),
        0x10880: be(0x19930522, 2, b + 0x108A0, 3, b + 0x108B0),
        # a handler in the image with data of no known kind
        0x2378: be(b + 0x2400, b + 0x108C0),
        0x108C0: be(0x12345678),
        # another import's thunk as the handler
        0x25F8: be(KETLS_THUNK, 0),
        # __C_specific_handler with a table that cannot be one
        0x26F8: be(C_THUNK, b + 0x108E0),
        0x108E0: be(0x5000),
        # a constant filter (continue execution) jumping just past its function's end
        0x27F8: be(C_THUNK, b + 0x10900),
        0x10900: be(1, b + 0x2800, b + 0x2808, 0xFFFFFFFF, b + 0x2840),
    }


EXPECTED_HANDLERS = {"with_handler": 7,
                     "by_handler": {"__C_specific_handler": 4, "in the image": 2, "KeTlsAlloc": 1},
                     "c_specific": 3, "scopes": 4, "except": 3, "finally": 1,
                     "constant_filters": 2, "filter_functions": 1, "targets_inside": 2,
                     "bad_tables": 1, "cxx": 1, "try_blocks": 3, "other": 2, "unreadable": 0}


def add_pe(image, functions=FUNCTIONS):
    struct.pack_into("<I", image, 0x3C, 0x80)
    image[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HH", image, 0x84, 0x01F2, 3)
    struct.pack_into("<H", image, 0x94, 0xE0)
    table = 0x80 + 24 + 0xE0
    for i, (name, rva, size, flags) in enumerate([(b".text", 0x2000, 0x3000, 0x60000020),
                                                  (b".pdata", 0x9800, 0x40, 0x40000040),
                                                  (b".rdata", 0x10000, 0x1000, 0x40000040)]):
        h = table + 40 * i
        image[h:h + 8] = name.ljust(8, b"\0")
        struct.pack_into("<IIII", image, h + 8, size, rva, size, rva)
        struct.pack_into("<I", image, h + 36, flags)
    image[0x2000:0x5000] = struct.pack(">I", 0x60000000) * (0x3000 // 4)  # nop
    for at, target, link in CALLS:
        struct.pack_into(">I", image, at, bl(at, target, link))
    image[0x9800:0x9840] = bytes(0x40)
    assert len(functions) <= 8  # the .pdata section is 0x40 bytes
    for i, (rva, length, handler) in enumerate(functions):
        struct.pack_into(">II", image, 0x9800 + 8 * i, BASE + rva,
                         (int(handler) << 31) | (1 << 30) | (length << 8) | 4)


def make_image(ordinals, structured=False, recs=None, functions=FUNCTIONS):
    """A deterministic image with import slots: random bytes (incompressible), or
    structured, compressible data for the Huffman-coded LZX cases."""
    if structured:
        image = bytearray(lzx_encode.test_corpus(IMAGE_SIZE))
    else:
        image = bytearray(hashlib.shake_256(b"dai-selftest").digest(IMAGE_SIZE))
    image[0:2] = b"MZ"
    add_pe(image, functions)
    image[0x8000:0x9000] = bytes(0x1000)  # a zero run, for the basic format's gaps
    slots = []
    for n, (i, _lib, _name, rtype) in enumerate(recs or RECORDS):
        off = SLOT_START + 8 * n
        struct.pack_into(">I", image, off, ordinals[i] | (rtype << 24))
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

XEX_EXPORTS_RVA = 0x10000  # in .rdata: the XEX export table
PE_EXPORTS_RVA = 0x10400   # and the PE export directory


def add_exports(image, base, exports):
    """Writes a module's export tables into its image. exports: {"xex": (first ordinal,
    [offset or 0 for an unused ordinal]), "pe": [(name, rva)]}, either or both, and
    "xex_base", the address the XEX table's offsets count from (the image base when
    left out; the table carries its own, which the reader must use). Returns the
    XEX table's guest address (0 without one) and the PE directory's (rva, size) or None."""
    table = 0
    if "xex" in exports:
        first, rvas = exports["xex"]
        t = XEX_EXPORTS_RVA
        image[t:t + 0x2C + 4 * len(rvas)] = bytes(0x2C + 4 * len(rvas))
        struct.pack_into(">III", image, t + 0x20, exports.get("xex_base", base) >> 16,
                         len(rvas), first)
        for i, rva in enumerate(rvas):
            struct.pack_into(">I", image, t + 0x2C + 4 * i, rva)
        table = base + t
    directory = None
    if "pe" in exports:
        names = exports["pe"]
        d, n = PE_EXPORTS_RVA, len(names)
        functions, name_ptrs, ordinals = 0x40, 0x40 + 4 * n, 0x40 + 8 * n
        strings = ordinals + 2 * n
        body = bytearray(strings)
        struct.pack_into("<IIIII", body, 0x14, n, n, functions, name_ptrs, ordinals)
        for i, (name, rva) in enumerate(names):
            struct.pack_into("<I", body, functions + 4 * i, rva)
            struct.pack_into("<I", body, name_ptrs + 4 * i, len(body))
            struct.pack_into("<H", body, ordinals + 2 * i, i)
            body += name.encode() + b"\0"
        image[d:d + len(body)] = body
        directory = (d, len(body))
    return table, directory


def build_xex(encrypted, compression, ordinals, corrupt=False, lzx=None, imports=None,
              title_id=TITLE_ID, pe_name="dai_selftest.exe", base=BASE, entry=None,
              module_flags=1, exports=None, functions=FUNCTIONS, patches=None):
    """lzx: None for stored LZX blocks, or a dict of lzx_encode.encode() options
    (window_bits, block_plan, e8_filesize) for a Huffman-coded stream. imports: another
    [(library, name, kind)] than IMPORTS, with ordinals to match. base, entry,
    module_flags (0x08: a DLL) and exports (add_exports) make the modules of a title.
    functions replaces FUNCTIONS in .pdata; patches, {rva: bytes}, are written into the
    image last (exception handler records and their tables)."""
    recs = records(imports or IMPORTS)
    image, slots = make_image(ordinals, structured=lzx is not None, recs=recs,
                              functions=functions)
    slots = [s - BASE + base for s in slots]
    entry = ENTRY - BASE + base if entry is None else entry
    export_table, export_directory = 0, None
    if exports or patches:
        image = bytearray(image)
        if exports:
            export_table, export_directory = add_exports(image, base, exports)
        for rva, data in (patches or {}).items():
            image[rva:rva + len(data)] = data
        image = bytes(image)
    window_bits = (lzx or {}).get("window_bits", 16)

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
        stream = lzx_stored(image) if lzx is None else lzx_encode.encode(image, **lzx)
        first_size, first_hash, body = xex_lzx_body(stream)
        if corrupt:
            b = bytearray(body)
            b[len(b) // 2] ^= 0xFF
            body = bytes(b)
        format_info = struct.pack(">IHHII", 12 + 4 + 20, 1 if encrypted else 0, 2,
                                  1 << window_bits, first_size) + first_hash

    if len(body) % 16:
        body += bytes(16 - len(body) % 16)
    image_key = hashlib.md5(b"image key").digest()
    if encrypted:
        body = aes_cbc_encrypt(image_key, body)

    # Optional header payloads, laid out after the table.
    names = b"xboxkrnl.exe\0xam.xex\0\0\0"  # padded to 4
    libs = b""
    for li, lib in enumerate(("xboxkrnl.exe", "xam.xex")):
        mine = [s for (_i, l, _n, _t), s in zip(recs, slots) if l == lib]
        block = struct.pack(">I", 40 + 4 * len(mine)) + bytes(20)
        block += struct.pack(">IIIHH", 0, 0x20000000 | (0x5000 << 8), 0x20000000, li, len(mine))
        block += b"".join(struct.pack(">I", r) for r in mine)
        libs += block
    imports = struct.pack(">III", 12 + len(names) + len(libs), len(names), 2) + names + libs
    static = struct.pack(">I", 4 + 16 * 2)
    static += b"XAPILIB\0" + struct.pack(">HHHH", 2, 0, 20871, 0x4000 | 2)
    static += b"D3D9\0\0\0\0" + struct.pack(">HHHH", 2, 0, 20871, 0x4000 | 2)
    pe = pe_name.encode() + b"\0"
    pe = struct.pack(">I", 4 + len(pe)) + pe + bytes(-(4 + len(pe)) % 4)
    execution = struct.pack(">IIIIBBBBI", MEDIA_ID, 0x10000400, 0x10000000, title_id,
                            0, 1, 1, 2, 0)
    tls = struct.pack(">IIII", 64, base + 0x2000, 0x100, 0x80)

    inline = [(0x00010100, entry), (0x00010201, base), (0x00020200, 0x40000)]
    by_offset = [(0x000003FF, format_info), (0x000103FF, imports), (0x000200FF, static),
                 (0x000183FF, pe), (0x00040006, execution), (0x00020104, tls)]
    if export_directory:
        by_offset.append((0x00E10402, struct.pack(">II", *export_directory)))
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
    struct.pack_into(">I", security, 0x110, base)
    struct.pack_into(">I", security, 0x160, export_table)
    security[0x150:0x160] = aes_cbc_encrypt(RETAIL_KEY, image_key) if encrypted else bytes(16)
    header_size = (security_offset + len(security) + 0xFFF) & ~0xFFF

    head = bytearray(header_size)
    struct.pack_into(">4sIIIII", head, 0, b"XEX2", module_flags, header_size, 0, security_offset, count)
    for i, (k, v) in enumerate(entries):
        struct.pack_into(">II", head, 0x18 + i * 8, k, v)
    head[cursor:cursor + len(payload)] = payload
    head[security_offset:security_offset + len(security)] = security
    return bytes(head) + body, image


# ------------------------------------------------------------------ XDVDFS image

def build_disc(files):
    """A minimal XDVDFS image: files is {path: bytes}, folders to any depth."""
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
        node = tree
        parts = path.split("/")
        for part in parts[:-1]:
            node = node.setdefault(part, {})
        node[parts[-1]] = data

    def write(node):
        entries = []
        for name in sorted(k for k, v in node.items() if isinstance(v, dict)):
            listing = write(node[name])
            entries.append((name, alloc(listing), len(listing), 0x10))
        for name, data in sorted((k, v) for k, v in node.items() if not isinstance(v, dict)):
            entries.append((name, alloc(data), len(data), 0x80))
        entries.sort(key=lambda e: e[0].lower())
        return directory(entries)

    listing = write(tree)
    root_sector = alloc(listing)

    out = bytearray(next_sector[0] * SECTOR)
    out[0x10000:0x10000 + 20] = b"MICROSOFT*XBOX*MEDIA"
    struct.pack_into("<II", out, 0x10000 + 20, root_sector, len(listing))
    for s, data in sectors.items():
        out[s * SECTOR:s * SECTOR + len(data)] = data
    return bytes(out)


# ------------------------------------------------------------------ STFS packages

STFS_BASE = 0xA000  # header size 0x971A, rounded up to a block


def stfs_block_offset(index):
    """The file position of data block `index` (warden_stfs.cc's BlockOffset)."""
    block = index
    for level in (170, 170 * 170, 170 ** 3):
        block += (index + level) // level
        if index < level:
            break
    return STFS_BASE + (block << 12)


def stfs_hash_table(index):
    if index < 170:
        return 0
    t = (index // 170) * 171 + index // (170 * 170) + 1
    return t + 1 if index >= 170 * 170 else t


def build_stfs(files, table_blocks_at=(200, 5), total_blocks=420, content_type=2,
               name="DAI selftest content", volume_type=0, orphan=False, contents=None,
               title_id=TITLE_ID, magic=b"LIVE", content_id=bytes(20)):
    """A read-only STFS package whose file table lists `files` [(path, size)], folders
    created as needed, over len(table_blocks_at) table blocks chained through the hash
    tables - the first past the first level-0 group, so the offset arithmetic of both
    levels is used. contents, {path: bytes}, stores those files' data as contiguous runs
    from block 210 (the first crosses the level-0 boundary at 340); others hold none."""
    contents = contents or {}
    files = list(files) + [(path, len(data)) for path, data in contents.items()]
    starts, block = {}, 210
    for path, data in contents.items():
        starts[path] = block
        block += max(1, (len(data) + 0xFFF) // 0x1000)
    total_blocks = max(total_blocks, block + 1)
    entries, folders = [], {"": 0xFFFF}
    for path, size in files:
        parts = path.split("/")
        for depth in range(1, len(parts)):
            folder = "/".join(parts[:depth])
            if folder not in folders:
                entries.append((parts[depth - 1], True, folders["/".join(parts[:depth - 1])], 0, 0))
                folders[folder] = len(entries) - 1
        entries.append((parts[-1], False, folders["/".join(parts[:-1])], size,
                        starts.get(path, 300)))
    if orphan:
        entries.append(("lost.bin", False, 0x7777, 10, 300))
    assert len(entries) <= 64 * len(table_blocks_at)
    size = stfs_block_offset(total_blocks) + 0x1000
    pkg = bytearray(size)
    pkg[0:4] = magic
    struct.pack_into(">IIII", pkg, 0x340, 0x971A, content_type, 0, 0)
    struct.pack_into(">I", pkg, 0x354, MEDIA_ID)
    struct.pack_into(">I", pkg, 0x360, title_id)
    pkg[0x32C:0x32C + 20] = content_id
    vd = 0x379
    pkg[vd] = 0x24
    pkg[vd + 2] = 1  # read-only
    struct.pack_into("<H", pkg, vd + 3, len(table_blocks_at))
    pkg[vd + 5:vd + 8] = table_blocks_at[0].to_bytes(3, "little")
    struct.pack_into(">I", pkg, vd + 0x1C, total_blocks)
    struct.pack_into(">I", pkg, 0x3A9, volume_type)
    pkg[0x411:0x411 + 2 * len(name)] = name.encode("utf-16-be")
    for n, block in enumerate(table_blocks_at):
        nxt = table_blocks_at[n + 1] if n + 1 < len(table_blocks_at) else 0xFFFFFF
        at = STFS_BASE + (stfs_hash_table(block) << 12) + (block % 170) * 0x18
        struct.pack_into(">I", pkg, at + 0x14, 0x80000000 | nxt)
        off = stfs_block_offset(block)
        for j, (ename, is_dir, parent, fsize, first) in enumerate(entries[64 * n:64 * (n + 1)]):
            e = off + j * 0x40
            raw = ename.encode()
            pkg[e:e + len(raw)] = raw
            pkg[e + 40] = len(raw) | (0x80 if is_dir else 0x40)
            pkg[e + 47:e + 50] = first.to_bytes(3, "little")
            struct.pack_into(">HI", pkg, e + 50, parent, fsize)
    for path, data in contents.items():
        for k in range(0, len(data), 0x1000):
            at = stfs_block_offset(starts[path] + k // 0x1000)
            pkg[at:at + len(data[k:k + 0x1000])] = data[k:k + 0x1000]
    return bytes(pkg)


def stfs_files():
    """Frostbite-like contents, more entries than one table block holds."""
    files = [("Data/layout.toc", 6000), ("Data/initfs_Xenon", 900)]
    for i in range(40):
        files.append(("Data/Win32/da3/level_%02d.sb" % i, 1000 + 37 * i))
        files.append(("Data/Win32/da3/level_%02d.toc" % i, 200 + i))
    return files


def build_stfs_host():
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "stfs_host"
    sources = [xexlib.ROOT / "tools" / "stfs_host.cc", cpp / "warden_stfs.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-I", str(cpp), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


def build_modules_host():
    """tools/modules_host.cc with the app's module registry and XEX loader (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "modules_host"
    cxx = [xexlib.ROOT / "tools" / "modules_host.cc", cpp / "warden_modules.cc",
           cpp / "warden_xex.cc", xexlib.XENON_UTILS / "xex_patcher.cpp",
           xexlib.XENON_UTILS / "memory_mapped_file.cpp"]
    c = [xexlib.TINY_AES / "aes.c", xexlib.MSPACK / "lzxd.c", xexlib.MSPACK / "system.c"]
    headers = [cpp / "warden_modules.h", cpp / "warden_module_table.h", cpp / "warden_xex.h"]
    if exe.is_file() and exe.stat().st_mtime >= max(x.stat().st_mtime for x in cxx + c + headers):
        return exe
    includes = ["-I%s" % i for i in (cpp, xexlib.XENON_UTILS, xexlib.TINY_AES,
                                      xexlib.TINY_SHA1, xexlib.MSPACK, xexlib.MSPACK.parent)]
    objects = []
    for src in c:
        obj = xexlib.BUILD / ("modules_" + src.stem + ".o")
        cc = shutil.which("clang") or shutil.which("gcc")
        r = subprocess.run([cc, "-c", "-O1", "-w", "-std=c11"] + includes + ["-o", str(obj), str(src)],
                           capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
        objects.append(str(obj))
    compiler = shutil.which("clang++") or shutil.which("g++")
    r = subprocess.run([compiler, "-std=c++20", "-O1", "-Wall", "-DNOMINMAX"] + includes
                       + ["-o", str(exe)] + [str(x) for x in cxx] + objects + ["-lpthread"],
                       capture_output=True, text=True)
    if r.returncode:
        raise AssertionError(r.stderr[-4000:])
    return exe


def build_dlc_host():
    """tools/dlc_host.cc with the app's package installer and its readers (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "dlc_host"
    sources = [xexlib.ROOT / "tools" / "dlc_host.cc", cpp / "warden_dlc.cc",
               cpp / "warden_stfs.cc", cpp / "warden_xdvdfs.cc"]
    headers = [cpp / "warden_dlc.h", cpp / "warden_stfs.h", cpp / "warden_xdvdfs.h"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + headers):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp),
                            "-I", str(xexlib.ROOT / "tools" / "host_stubs"), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


def build_seh_host():
    """tools/seh_host.cc with the app's exception dispatcher search (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "seh_host"
    sources = [xexlib.ROOT / "tools" / "seh_host.cc", cpp / "warden_seh.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + [cpp / "warden_seh.h"]):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


def build_format_host():
    """tools/format_host.cc with the app's printf formatting (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "format_host"
    sources = [xexlib.ROOT / "tools" / "format_host.cc", cpp / "warden_format.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + [cpp / "warden_format.h"]):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


def double_slot(value):
    """A double as the console passes it: its 64-bit pattern in a slot."""
    return struct.unpack(">Q", struct.pack(">d", value))[0]


def build_rtl_host():
    """tools/rtl_host.cc with the app's Rtl string routines (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "rtl_host"
    sources = [xexlib.ROOT / "tools" / "rtl_host.cc", cpp / "warden_rtl_strings.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + [cpp / "warden_rtl_strings.h"]):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


# Where UpcaseUnicodeChar claims Unicode's simple upper case (the rest is left unchanged).
UPCASE_RANGES = [(0x0000, 0x017F), (0x0386, 0x03CE), (0x0400, 0x04FF), (0xFF21, 0xFF5A)]


def build_pool_host():
    """tools/pool_host.cc with the app's kernel pool (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "pool_host"
    sources = [xexlib.ROOT / "tools" / "pool_host.cc", cpp / "warden_pool.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + [cpp / "warden_pool.h"]):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


def build_content_path_host():
    """tools/content_path_host.cc with the app's content package paths (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "content_path_host"
    sources = [xexlib.ROOT / "tools" / "content_path_host.cc", cpp / "warden_content_path.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + [cpp / "warden_content_path.h"]):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


def build_crypt_host():
    """tools/crypt_host.cc with the app's XeCryptSha (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    sha = xexlib.ROOT / "third_party" / "XenonRecomp" / "thirdparty" / "TinySHA1"
    exe = xexlib.BUILD / "crypt_host"
    sources = [xexlib.ROOT / "tools" / "crypt_host.cc", cpp / "warden_crypt.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + [cpp / "warden_crypt.h"]):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp), "-I", str(sha),
                            "-o", str(exe)] + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


def build_timer_host():
    """tools/timer_host.cc with the app's kernel timer schedule (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "timer_host"
    sources = [xexlib.ROOT / "tools" / "timer_host.cc", cpp / "warden_timer.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + [cpp / "warden_timer.h"]):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


def build_locale_host():
    """tools/locale_host.cc with the app's language codes (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "locale_host"
    sources = [xexlib.ROOT / "tools" / "locale_host.cc", cpp / "warden_locale.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + [cpp / "warden_locale.h"]):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


def build_regions_host():
    """tools/regions_host.cc with the app's guest heap region map (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "regions_host"
    sources = [xexlib.ROOT / "tools" / "regions_host.cc", cpp / "warden_regions.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + [cpp / "warden_regions.h"]):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


def build_symlinks_host():
    """tools/symlinks_host.cc with the app's symbolic-link table (cached)."""
    cpp = xexlib.ROOT / "app" / "src" / "main" / "cpp"
    exe = xexlib.BUILD / "symlinks_host"
    sources = [xexlib.ROOT / "tools" / "symlinks_host.cc", cpp / "warden_symlinks.cc"]
    if not exe.is_file() or exe.stat().st_mtime < max(x.stat().st_mtime for x in sources + [cpp / "warden_symlinks.h"]):
        compiler = shutil.which("clang++") or shutil.which("g++")
        r = subprocess.run([compiler, "-std=c++17", "-O1", "-Wall", "-I", str(cpp), "-o", str(exe)]
                           + [str(x) for x in sources], capture_output=True, text=True)
        if r.returncode:
            raise AssertionError(r.stderr[-4000:])
    return exe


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
                         [("xboxkrnl.exe", 7), ("xam.xex", 4)])
        self.assertEqual(info["tls"]["slots"], 64)

        out = self.dir / "image.bin"
        fields, imports = xexlib.load_image(path, image_out=str(out))
        self.assertEqual(out.read_bytes(), image, "assembled image differs from the source")
        self.assertEqual(int(fields["base"], 16), BASE)
        self.assertEqual(int(fields["entry"], 16), ENTRY)
        got = [(lib, o, t) for lib, o, t, _s in imports]
        want = [(lib, self.ordinals[i], "func" if t else "var") for i, lib, _n, t in RECORDS]
        self.assertEqual(got, want)
        import functions
        self.assertEqual(functions.count(out.read_bytes(), BASE), EXPECTED_FUNCTIONS)

    def test_plain_none(self): self.check_variant(False, 0)
    def test_plain_basic(self): self.check_variant(False, 1)
    def test_plain_lzx(self): self.check_variant(False, 2)
    def test_aes_none(self): self.check_variant(True, 0)
    def test_aes_basic(self): self.check_variant(True, 1)
    def test_aes_lzx(self): self.check_variant(True, 2)

    def check_lzx(self, encrypted=False, **options):
        if encrypted and Cipher is None:
            self.skipTest("python cryptography is not installed")
        blob, image = build_xex(encrypted, 2, self.ordinals, lzx=options)
        path = self.write("huff.xex", blob)
        out = self.dir / "huff.bin"
        fields, imports = xexlib.load_image(path, image_out=str(out))
        self.assertEqual(out.read_bytes(), image, "libmspack decoded something else")
        # Huffman coding must actually have compressed the structured image.
        self.assertLess(int(fields["data"]), IMAGE_SIZE * 3 // 4)
        self.assertEqual(len(imports), len(RECORDS))
        return blob, image

    V, A, U = lzx_encode.VERBATIM, lzx_encode.ALIGNED, lzx_encode.UNCOMPRESSED

    def test_lzx_huffman_default_plan(self):
        self.check_lzx()

    def test_lzx_huffman_mixed_blocks(self):
        # Blocks of every type, starting mid-frame, an odd-sized stored block.
        self.check_lzx(block_plan=[(self.V, 5000), (self.U, 777), (self.A, 40000),
                                   (self.U, 32768), (self.V, None)])

    def test_lzx_huffman_small_window_wraps(self):
        self.check_lzx(window_bits=15)

    def test_lzx_huffman_large_window(self):
        self.check_lzx(window_bits=21, block_plan=[(self.A, None)])

    def test_lzx_huffman_e8_translation(self):
        self.check_lzx(e8_filesize=12000000)

    def test_lzx_huffman_encrypted(self):
        self.check_lzx(encrypted=True, block_plan=[(self.A, 30000), (self.V, None)])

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


    def test_exception_handlers(self):
        """The handlers of the functions .pdata flags (functions.handlers): which each is,
        __C_specific_handler's scope tables, the C++ compiler's FuncInfo."""
        by_name = {(lib, n): o for (lib, o), (n, _k) in xexlib.export_tables().items()}
        ordinals = [by_name[(lib, n)] for lib, n, _k in HANDLER_IMPORTS]
        blob, image = build_xex(False, 0, ordinals, imports=HANDLER_IMPORTS,
                                functions=HANDLER_FUNCTIONS, patches=handler_patches())
        path = self.write("handlers.xex", blob)
        out = self.dir / "handlers.bin"
        _fields, imports = xexlib.load_image(path, image_out=str(out))
        self.assertIn(("xboxkrnl.exe", 0x01A5, "func", C_THUNK), imports)
        import functions
        names = {(lib, o): n for (lib, o), (n, _k) in xexlib.export_tables().items()}
        got = functions.handlers(out.read_bytes(), BASE, imports, names)
        examples = got.pop("examples")
        self.assertEqual(got, EXPECTED_HANDLERS)
        self.assertEqual(examples[0], {
            "function": BASE + 0x2100, "handler": "__C_specific_handler", "data": BASE + 0x10800,
            "scopes": [(BASE + 0x2108, BASE + 0x2120, 1, BASE + 0x2130),
                       (BASE + 0x2110, BASE + 0x2118, BASE + 0x2400, BASE + 0x2138)]})
        self.assertEqual(examples[2]["try_blocks"], 3)
        self.assertEqual(len(examples), 7)

    def test_exception_search(self):
        """The dispatcher's search (warden_seh.cc) over a synthetic guest stack: back chain
        at 0(r1), return addresses at back chain - 8; __C_specific_handler's scopes tested
        in table order; __finally scopes passed recorded; where the walk ends."""
        by_name = {(lib, n): o for (lib, o), (n, _k) in xexlib.export_tables().items()}
        ordinals = [by_name[(lib, n)] for lib, n, _k in HANDLER_IMPORTS]
        _blob, image = build_xex(False, 0, ordinals, imports=HANDLER_IMPORTS,
                                 functions=HANDLER_FUNCTIONS, patches=handler_patches())
        path = self.write("seh.bin", image)
        b = BASE
        s0, s1, s2 = 0x70001000, 0x70001100, 0x70001200
        script = "\n".join([
            "table",
            # a raise in the plain function at 0x2400, called from F2 (inside its
            # __finally scope), called from F1 (inside both its __except scopes)
            "word %X %X" % (s0, s1), "word %X %X" % (s1 - 8, b + 0x220C),
            "word %X %X" % (s1, s2), "word %X %X" % (s2 - 8, b + 0x2118),
            "word %X 0" % s2,
            "find %X %X" % (b + 0x2410, s0),
            # directly in F8's scope: caught in frame 0
            "find %X %X" % (b + 0x2804, s2),
            # in F1 but past its scopes, the stack ending there
            "find %X %X" % (b + 0x2124, s2),
            # a back chain that goes down the stack
            "word %X %X" % (0x70002000, 0x70001F00),
            "find %X %X" % (b + 0x2410, 0x70002000),
            # a frame's end is outside it: F8 ends at 0x2840
            "find %X %X" % (b + 0x2840, s2),
            # and a scope's end is outside the scope: F8's ends at 0x2808
            "find %X %X" % (b + 0x2808, s2),
        ]) + "\n"
        r = subprocess.run([str(build_seh_host()), str(path), "%X" % b, "%X" % C_THUNK],
                           input=script, capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        out = r.stdout
        # F1, F2, F6 is skipped (no scope table), F3 C++, F4 and F5 other, F8
        self.assertIn("function %08X-%08X kind 0 scopes 2" % (b + 0x2100, b + 0x2200), out)
        self.assertIn("function %08X-%08X kind 1 scopes 0" % (b + 0x2300, b + 0x2340), out)
        self.assertNotIn("function %08X" % (b + 0x2700), out)
        self.assertEqual(sum(l.startswith("function ") for l in out.splitlines()), 6, out)
        self.assertIn("3 frames; caught in frame 2, function %08X at %08X: __except [%08X-%08X) "
                      "filter 00000001 -> %08X, establisher %08X; __finally %08X in frame 1"
                      % (b + 0x2100, b + 0x2114, b + 0x2108, b + 0x2120, b + 0x2130, s2,
                         b + 0x2400), out)
        self.assertIn("  frame pc %08X sp %08X function 00000000" % (b + 0x2410, s0), out)
        self.assertIn("  frame pc %08X sp %08X function %08X" % (b + 0x2208, s1, b + 0x2200), out)
        self.assertIn("1 frames; caught in frame 0, function %08X at %08X: __except [%08X-%08X) "
                      "filter FFFFFFFF -> %08X" % (b + 0x2800, b + 0x2804, b + 0x2800, b + 0x2808,
                                                    b + 0x2840), out)
        self.assertIn("1 frames; not caught: the stack's back chain ends", out)
        self.assertIn("1 frames; not caught: the back chain does not go up the stack (70001F00)", out)
        self.assertEqual(out.count("not caught: the stack's back chain ends"), 3, out)
        self.assertIn("  frame pc %08X sp %08X function 00000000\n" % (b + 0x2840, s2), out)
        self.assertIn("1 frames; not caught: the stack's back chain ends\n"
                      "  frame pc %08X sp %08X function %08X\n" % (b + 0x2808, s2, b + 0x2800), out)

    def test_guest_format(self):
        """The kernel's sprintf family (warden_format.cc): MSVC's format language over
        64-bit argument slots and guest memory, numbers checked against Python's (C's)
        printf; the sprintf / _snprintf result and NUL conventions."""
        STR, WIDE, BAD, OUT = 0x8000, 0x8100, 0x8200, 0x9000
        lines = ["bytes %X %s" % (STR, b"Dragon\0".hex()),
                 "bytes %X %s" % (WIDE, "Hi!\0".encode("utf-16-be").hex()),
                 "bytes %X %s" % (BAD, "a\u0141\0".encode("utf-16-be").hex())]
        m32 = 0xFFFFFFFF
        cases = [
            # (format, slots, expected text or None for an error, slots used)
            ("%d", [m32], "-1", 1),
            ("%i|%u", [0xFFFFFFFE, m32], "-2|4294967295", 2),
            ("%u", [0x100000005], "5", 1),
            ("%5d|%-5d|%05d|%+d|% d", [42] * 5, "%5d|%-5d|%05d|%+d|% d" % ((42,) * 5), 5),
            ("%I64d|%lld|%I64x", [2**64 - 1, 2**32, 2**40], "-1|4294967296|10000000000", 3),
            ("%I32x|%lx", [0x10000000A, 0x10000000B], "a|b", 2),
            ("%hd|%hu|%hx", [0x18000, 0x1FFFF, 0x12345], "-32768|65535|2345", 3),
            ("%#x %#o %X %o", [255, 8, 0xABC, 8], "0xff 010 ABC 10", 4),  # C's %#o, not Python's 0o
            ("[%*d][%-*d][%*d]", [6, 7, 6, 7, (-6) & m32, 7], "[%6d][%-6d][%-6d]" % (7, 7, 7), 6),
            ("%.*f|%.*f", [2, double_slot(3.14159), (-1) & m32, double_slot(3.14159)],
             "%.2f|%f" % (3.14159, 3.14159), 4),
            ("%*.*e", [12, 3, double_slot(-1234.5)], "%12.3e" % -1234.5, 3),
            ("%e|%E|%f|%g|%G|%10.4f|%-10.2f|%+.1f",
             [double_slot(x) for x in (1e-5, 6.02e23, 2.5, 1e-5, 1e20, 3.14159, 2.0, 0.25)],
             "%e|%E|%f|%g|%G|%10.4f|%-10.2f|%+.1f" % (1e-5, 6.02e23, 2.5, 1e-5, 1e20, 3.14159, 2.0, 0.25), 8),
            ("%p|%10p|%-10p|", [0x1234, 0xBEEF, 0x82000000], "00001234|  0000BEEF|82000000  |", 3),
            ("%s|%.3s|%-8s|%8s|", [STR] * 4, "Dragon|Dra|Dragon  |  Dragon|", 4),
            ("%s|%.2s|%hs", [0, 0, STR], "(null)|(n|Dragon", 3),
            ("%S|%ls|%ws|%-4.2S|", [WIDE] * 4, "Hi!|Hi!|Hi!|Hi  |", 4),
            ("ok %S", [BAD], None, 1),
            ("%.1S", [BAD], "a", 1),
            ("%c%c|%C|%hC|%3c|%-3c|", [0x41, 0x142, 0x42, 0x143, 0x44, 0x45], "AB|B|C|  D|E  |", 6),
            ("%lc", [0x100], None, 1),
            ("%wc%C", [0x46, 0x47], "FG", 2),
            ("%wc", [0x141], None, 1),
            ("%n%hn", [0, 0], "", 2),  # a null pointer: nothing written
            ("100%% %y%", [], "100% y", 0),
            ("abc%n.%hn!", [OUT, OUT + 8], "abc.!", 2),
        ]
        for i, (fmt, slots, _e, _u) in enumerate(cases):
            at = 0x1000 + 0x100 * i
            lines.append("bytes %X %s" % (at, fmt.encode("latin-1").hex() + "00"))
            lines.append("format %X %s" % (at, " ".join("%X" % s for s in slots)))
        lines.append("dump %X C" % OUT)  # counts are hex
        lines.append("dump 0 4")
        # the kernel's results: sprintf, then _snprintf at sizes around the text's length
        hello = 0x3000
        lines.append("bytes %X %s" % (hello, b"hello\0".hex()))
        lines.append("bytes %X %s" % (hello + 0x10, b"x%Sy\0".hex()))
        buffers = []
        for n, (size, fmt) in enumerate([(None, hello), (10, hello), (6, hello), (5, hello), (3, hello),
                                         (0, hello), (8, hello + 0x10), (None, hello + 0x10),
                                         (0, hello + 5), (-1, hello), (0, hello + 0x10)]):
            buf = 0xA000 + 0x40 * n
            buffers.append(buf)
            if size is None:
                lines.append("sprintf %X %X %X" % (buf, fmt, BAD))
            else:
                lines.append("snprintf %X %X %X %X" % (buf, size & m32, fmt, BAD))
            lines.append("dump %X 8" % buf)
        r = subprocess.run([str(build_format_host())], input="\n".join(lines) + "\n",
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout.splitlines()
        formats = [x for x in out if x.startswith("count ")]
        self.assertEqual(len(formats), len(cases), r.stdout)
        for line, (fmt, slots, expected, used) in zip(formats, cases):
            words = line.split()
            count, text, got_used = int(words[1]), bytes.fromhex(words[3] if len(words) > 5 else ""), int(words[-1])
            if expected is None:
                self.assertEqual(count, -1, (fmt, line))
            else:
                self.assertEqual((count, text.decode("latin-1")), (len(expected), expected), fmt)
            self.assertEqual(got_used, used, fmt)
        dumps = [x.split()[1] for x in out if x.startswith("dump ")]
        # %n: a 32-bit big-endian count at OUT; %hn: 16 bits at OUT + 8
        self.assertEqual(dumps[0], "00000003--------0004----")
        self.assertEqual(dumps[1], "--------")
        results = [int(x.split()[1]) for x in out if x.startswith("result ")]
        self.assertEqual(results, [5, 5, 5, 5, -1, -1, -1, -1, 0, 5, -1])
        self.assertEqual(dumps[2:], [
            "68656c6c6f00----",  # sprintf: the text and a NUL
            "68656c6c6f00----",  # room to spare: a NUL
            "68656c6c6f00----",  # just room for the NUL
            "68656c6c6f------",  # exactly fills it: the count, unterminated (MSVC)
            "68656c----------",  # cut
            "----------------",  # size 0: nothing written
            "00--------------",  # a wide string that cannot be narrowed: empty, -1
            "00--------------",  # sprintf too
            "----------------",  # size 0, empty text: 0, nothing written
            "68656c6c6f00----",  # a size_t: "-1" is no limit
            "----------------",  # an error with size 0: still nothing written
        ])

    def test_rtl_strings(self):
        """The kernel's Rtl string routines (warden_rtl_strings.cc) on guest memory:
        counted strings, narrowing and widening, case folding (against Python's Unicode
        tables where claimed), comparisons, XEX header fields."""
        def be16(text):
            return text.encode("utf-16-be")
        W, A, S1, S2, D, U, X = 0x1000, 0x2000, 0x3000, 0x3100, 0x4000, 0x5000, 0x6000
        script = [
            "bytes %X %s" % (W, (be16("Caf\u00e9 \u0141\u00f3d\u017a") + b"\0\0").hex()),
            # RtlInitUnicodeString: lengths in bytes; a null source zeroes it
            "bytes %X %s" % (U, "ff" * 16),
            "init %X %X" % (U, W), "dump %X 8" % U,
            "init %X 0" % (U + 8), "dump %X 8" % (U + 8),
            # RtlUnicodeStringToAnsiString, allocating: Latin-1, '?' beyond it
            "u2a %X %X 1" % (A, U), "dump %X 8" % A, "dump 50000000 B",
            # into the destination's buffer: room for all; room for 4 (+ NUL); none
            "bytes %X %s" % (A + 8, "0000001100004000"), "u2a %X %X 0" % (A + 8, U), "dump %X 4" % (A + 8),
            "dump 4000 11",
            "bytes %X %s" % (A + 16, "0000000500004100"), "u2a %X %X 0" % (A + 16, U), "dump %X 4" % (A + 16),
            "dump 4100 6",
            "bytes %X %s" % (A + 24, "1234000000004200"), "u2a %X %X 0" % (A + 24, U), "dump %X 4" % (A + 24),
            "dump 4200 1",
            "bytes %X %s" % (A + 40, "000000090000430a"), "u2a %X %X 0" % (A + 40, U), "dump %X 4" % (A + 40),
            "dump 430A A",
            "nomem 1", "u2a %X %X 1" % (A + 32, U), "nomem 0",
            # RtlFreeAnsiString: the buffer back, the structure zeroed; an empty one left alone
            "free %X" % A, "dump %X 8" % A, "free %X" % A,
            # MultiByteToUnicodeN / UnicodeToMultiByteN: the smaller length; written bytes
            "bytes %X %s" % (S1, b"ab\xe9cd".hex()),
            "mb2u %X 6 %X %X 5" % (D + 0x200, D + 0x300, S1), "dump %X 8" % (D + 0x200), "dump %X 4" % (D + 0x300),
            "mb2u %X 20 0 %X 2" % (D + 0x210, S1), "dump %X 6" % (D + 0x210),
            "u2mb %X 4 %X %X 12" % (D + 0x220, D + 0x304, W), "dump %X 5" % (D + 0x220), "dump %X 4" % (D + 0x304),
            "u2mb %X 20 0 %X D" % (D + 0x230, W + 10), "dump %X 7" % (D + 0x230),
            "bytes %X %s" % (D + 0x400, (be16("\u00ff\u0100")).hex()),
            "u2mb %X 2 0 %X 4" % (D + 0x240, D + 0x400), "dump %X 2" % (D + 0x240),
            # RtlCompareStringN
            "bytes %X %s" % (S1, b"Hello\xe9\0".hex()), "bytes %X %s" % (S2, b"hELLO\xc9x\0".hex()),
            "cmp %X 5 %X 5 0" % (S1, S2), "cmp %X 6 %X 6 1" % (S1, S2), "cmp %X FFFFFFFF %X FFFFFFFF 1" % (S1, S2),
            "cmp %X 3 %X 5 1" % (S1, S2), "cmp %X 6 %X 7 0" % (S1, S1), "cmp %X 0 %X 0 0" % (S1, S2),
            # RtlCompareMemoryUlong: whole big-endian words only
            "bytes %X %s" % (S1 + 0x40, "deadbeef" * 3 + "deadbe00"),
            "cmpul %X 10 DEADBEEF" % (S1 + 0x40), "cmpul %X B DEADBEEF" % (S1 + 0x40),
            "cmpul %X 8 DEADBEEF" % (S1 + 0x40), "cmpul %X 10 EFBEADDE" % (S1 + 0x40),
            # RtlImageXexHeaderField: value, address of value, address of data; missing
            "bytes %X %s" % (X + 0x14, "00000003" "00010000" "82000000" "00020001" "0000A000"
                                        "00040006" "00000100"),
            "field %X 10000" % X, "field %X 20001" % X, "field %X 40006" % X, "field %X 30000" % X,
            "bytes 14 %s" % ("00000001" "00010000" "0000BEEF"),  # never read: a null header
            "field 0 10000",
            "bytes %X %s" % (X + 0x114, "00000000"), "field %X 10000" % (X + 0x100),
            "upper", "upcase",
        ]
        r = subprocess.run([str(build_rtl_host())], input="\n".join(script) + "\n",
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout.splitlines()
        dumps = [x.split()[1] for x in out if x.startswith("dump ")]
        res = {}
        for x in out:
            name, _, value = x.partition(" ")
            res.setdefault(name, []).append(value)
        self.assertEqual(res["init"], ["%X" % U, "%X" % (U + 8)])
        ansi = "Caf\u00e9 ?\u00f3d?".encode("latin-1")
        self.assertEqual(dumps[0], "0012001400001000")              # 9 characters
        self.assertEqual(dumps[1], "0000000000000000")
        self.assertEqual(res["u2a"], ["0", "0", "80000005", "80000005", "80000005", "C0000017"])
        self.assertEqual(dumps[2], "0009000a50000000")
        self.assertEqual(dumps[3], (ansi + b"\0").hex() + "--")
        self.assertEqual(dumps[4], "00090011")
        self.assertEqual(dumps[5], (ansi + b"\0").hex() + "--" * 7)
        self.assertEqual(dumps[6], "00040005")
        self.assertEqual(dumps[7], (ansi[:4] + b"\0").hex() + "--")
        self.assertEqual(dumps[8], "12340000")                      # no room: untouched
        self.assertEqual(dumps[9], "--")
        self.assertEqual(dumps[10], "00080009")                     # one short of the NUL
        self.assertEqual(dumps[11], (ansi[:8] + b"\0").hex() + "--")
        dumps = dumps[:10] + dumps[12:]
        self.assertEqual(res["alloc"], ["A 50000000", "A 0"])
        self.assertEqual(res["release"], ["50000000"])
        self.assertEqual(dumps[10], "0000000000000000")
        self.assertEqual(dumps[11], "0061006200e9----")             # 6 bytes: 3 characters
        self.assertEqual(dumps[12], "00000006")
        self.assertEqual(dumps[13], "00610062----")               # 2 source bytes
        self.assertEqual(dumps[14], "436166e9--")                   # 4 destination bytes
        self.assertEqual(dumps[15], "00000004")
        self.assertEqual(dumps[16], "3ff3643f0000--")               # 13 bytes: 6 characters
        self.assertEqual(dumps[17], "ff3f")                         # U+00FF fits; U+0100 does not
        # case-sensitive: H - h; folded, the Latin-1 e acute too: equal; to the NUL: equal
        # prefixes order by length; a 3-byte prefix of 5; 6 of 7 bytes; nothing
        self.assertEqual(res["cmp"], [str(ord("H") - ord("h")), "0", "-1", "-2", "-1", "0"])
        self.assertEqual(res["cmpul"], ["C", "8", "8", "0"])
        self.assertEqual(res["field"], ["82000000", "%X" % (X + 0x18 + 8 + 4), "%X" % (X + 0x100), "0", "0", "0"])
        upper = bytes.fromhex(res["upper"][0])
        for c in range(256):
            expect = c
            u = chr(c).upper()
            if len(u) == 1 and ord(u) < 256 and c != 0xB5:
                expect = ord(u)
            if c == 0xFF:
                expect = ord("?")
            self.assertEqual(upper[c], expect, hex(c))
        table = bytes.fromhex(res["upcase"][0])
        for c in range(0x10000):
            got = int.from_bytes(table[2 * c:2 * c + 2], "big")
            if any(lo <= c <= hi for lo, hi in UPCASE_RANGES):
                u = chr(c).upper() if not 0xD800 <= c < 0xE000 else chr(c)
                expect = ord(u) if len(u) == 1 else c
            else:
                expect = c
            self.assertEqual(got, expect, hex(c))

    def test_guest_pool(self):
        """The kernel's pool (warden_pool.cc): 16-byte blocks, page-aligned ones of a page
        or more, best-fit reuse, merging of freed neighbours (adjacent regions included),
        stray and double frees refused, growth and its failure; and random runs checked
        against a model for overlap, alignment, contents and fragmentation."""
        script = [
            "alloc 10 41414141", "alloc 1 42424242", "alloc 20 42424242",
            "free 40000010", "free 40000010", "free 12345",
            "alloc 8 43434343",        # the 16-byte hole, not the region's tail
            "alloc 1000 41414141",     # a page: page aligned, leaving a hole below it
            "alloc 30 41414141",       # best fit: that hole, not the tail
            "size 40001000", "size 40000020", "size 40000024", "report",
            "free 40000000", "free 40000010", "free 40000020", "free 40000040",
            "alloc 10 47474747", "report", "free 40000000",  # the peak stays above use
            "alloc 1000 44444444",     # the four merged with the hole: a page at the start
            "alloc 20000 45454545",    # grows; the new region lands next to the first: merged
            "gap 10000", "alloc 20000 45454545",  # grows again, not adjacent
            "free 40002000",           # merges with the free runs on both sides
            "alloc 30000 46464646",    # so this fits without growing
            "fail 1", "alloc 100000 0", "alloc 0 0", "alloc 7FFFFFFF 0", "fail 0",
            "stress 1 7D0", "stress 7 BB8", "stress 2A 1388",
        ]
        r = subprocess.run([str(build_pool_host())], input="\n".join(script) + "\n",
                           capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout.splitlines()
        stress = [x for x in out if x.startswith("stress ")]
        self.assertEqual(out[:len(out) - len(stress)], [
            "grow 10000 40000000", "alloc 40000000", "alloc 40000010", "alloc 40000020",
            "free 1", "free 0", "free 0",
            "alloc 40000010", "alloc 40001000", "alloc 40000040",
            "size 1000", "size 20", "size 0",
            "report 5 blocks, 4208 bytes in use (peak 4208) in 1 regions; "
            "top tags: AAAA 3, BBBB 1, CCCC 1",
            "free 1", "free 1", "free 1", "free 1",
            "alloc 40000000",
            "report 2 blocks, 4112 bytes in use (peak 4208) in 1 regions; top tags: AAAA 1, GGGG 1",
            "free 1",
            "alloc 40000000",
            "grow 30000 40010000", "alloc 40002000",
            "grow 30000 40050000", "alloc 40050000",
            "free 1", "alloc 40002000",
            "grow 110000 0", "alloc 0", "alloc 0", "alloc 0",
        ])
        self.assertEqual(len(stress), 3)
        for line in stress:
            words = line.split()
            self.assertEqual(words[1], "ok", line)
            peak, grown = int(words[3], 16), int(words[4], 16)
            # fragmentation: never more than twice the peak taken from the heap
            self.assertLessEqual(grown, 2 * peak + 0x40000, line)

    def test_content_paths(self):
        """Content package paths (warden_content_path.cc): the hard-drive path
        XamContentResolve gives (Xenia's layout: the XUID for saves only), parsed back to
        type, package and the rest (either separator, any case), malformed
        paths refused; package names a folder can have."""
        bs = "\\"
        dev = bs.join(["", "Device", "Harddisk0", "Partition1", "Content"])
        pkg = "0123456789ABCDEF0123456789ABCDEF01234567"
        cases = [
            ("path B13EBABEBABEBABE 45410997 2 " + pkg,
             "path " + bs.join([dev, "0000000000000000", "45410997", "00000002", pkg])),
            ("path B13EBABEBABEBABE 45410997 1 Save01",
             "path " + bs.join([dev, "B13EBABEBABEBABE", "45410997", "00000001", "Save01"])),
            ("parse " + bs.join([dev, "0000000000000000", "45410997", "00000002", pkg, "Data", "a.sb"]),
             "parse 00000002 %s Data|a.sb" % pkg),
            ("parse " + bs.join([dev, "0000000000000000", "45410997", "00000002", pkg]),
             "parse 00000002 %s -" % pkg),
            ("parse " + bs.join([dev, "0000000000000000", "45410997", "0000000a"]),
             "parse 0000000A - -"),
            ("parse " + dev.lower() + "/b13ebabebabebabe/45410997/00000001/s//x/",
             "parse 00000001 s x"),
            ("parse " + bs.join([dev, "0000000000000000", "45410997"]), "parse none"),
            ("parse " + "/".join([dev.replace(bs, "/"), "0" * 16, "45410997", "00000003"]),
             "parse 00000003 - -"),
            ("parse " + dev + "0" * 16 + bs + "45410997" + bs + "00000002", "parse none"),
            ("parse " + bs.join([dev, "000000000000000", "45410997", "00000002"]), "parse none"),
            ("parse " + bs.join([dev, "0000000000000000", "4541099", "00000002"]), "parse none"),
            ("parse " + bs.join([dev, "0000000000000000", "45410997", "0000002"]), "parse none"),
            ("parse " + bs.join([dev, "000000000000000G", "45410997", "00000002"]), "parse none"),
            ("parse " + bs.join([dev, "0000000000000000", "45410997", "00000002", pkg, ".."]), "parse none"),
            ("parse " + bs.join([dev, "0000000000000000", "45410997", "00000002", "."]), "parse none"),
            ("parse " + dev + "s" + bs + "0000000000000000" + bs + "45410997" + bs + "00000002", "parse none"),
            ("parse " + bs.join(["", "Device", "Harddisk0", "Partition0", "Content", "0" * 16, "45410997", "00000002"]),
             "parse none"),
            ("parse D:" + bs + "content", "parse none"),
            ("name " + b"Save01".hex(), "name Save01"),
            ("name " + (b"x" * 42).hex(), "name " + "x" * 42),
            ("name " + b"a/b".hex(), "name none"),
            ("name " + b"a:b".hex(), "name none"),
            ("name " + b"a\x1fb".hex(), "name none"),
            ("name " + b"a\x7fb".hex(), "name none"),
            ("name " + b"..".hex(), "name none"),
            ("name " + b".".hex(), "name none"),
            ("name ", "name none"),
            ("name " + b"..a".hex(), "name ..a"),
        ]
        r = subprocess.run([str(build_content_path_host())],
                           input="\n".join(c for c, _ in cases) + "\n",
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [e for _, e in cases])

    def test_xecrypt_sha(self):
        """XeCryptSha (warden_crypt.cc): SHA-1 over three buffers in turn, null or empty
        ones skipped, the digest cut to the output size (at most 20 bytes), against
        hashlib - across block boundaries."""
        rng = __import__("random").Random(5)
        cases = []
        for a_len, b_len, c_len, out in [(0, 0, 0, 20), (3, 0, 0, 20), (55, 1, 0, 20), (56, 0, 8, 20),
                                         (63, 1, 64, 20), (64, 64, 64, 20), (100, 27, 1000, 20),
                                         (5, 5, 5, 8), (5, 5, 5, 0), (5, 5, 5, 32)]:
            a, b, c = (bytes(rng.randrange(256) for _ in range(n)) for n in (a_len, b_len, c_len))
            cases.append((a, b, c, out, a_len == 0))
        lines = []
        for a, b, c, out, null_a in cases:
            hexes = ["-" if (null_a and x is a) else (x.hex() or "-") for x in (a, b, c)]
            lines.append("sha %s %s %s %d" % (hexes[0], hexes[1], hexes[2], out))
        # a null buffer with a size is skipped (the console would fault)
        lines.append("sha null9 %s - 20" % b"abc".hex())
        r = subprocess.run([str(build_crypt_host())], input="\n".join(lines) + "\n",
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        got = r.stdout.splitlines()
        self.assertEqual(len(got), len(cases) + 1)
        self.assertEqual(got[-1], "sha " + hashlib.sha1(b"abc").hexdigest() + "ee" * 4)
        for line, (a, b, c, out, _n) in zip(got, cases):
            digest = hashlib.sha1(a + b + c).digest()
            written = min(out, 20)
            expected = digest[:written] + b"\xee" * (out + 4 - written)
            self.assertEqual(line, "sha " + expected.hex(), (len(a), len(b), len(c), out))

    def test_kernel_timers(self):
        """Kernel timers (warden_timer.cc) on a simulated clock: due times relative,
        absolute and past; overflow clamped; periodic re-arming that skips missed periods;
        the queue's order, re-arming and cancelling."""
        big = 2**63 - 1
        cases = [
            ("first -50000 1000 200", "first 50200"),          # relative
            ("first 0 1000 200", "first 200"),                 # now
            ("first 900 1000 200", "first 200"),               # absolute, past
            ("first 1000 1000 200", "first 200"),              # absolute, exactly now
            ("first 1500 1000 200", "first 700"),              # absolute, ahead
            ("first %d 0 5" % -(2**63), "first %d" % big),     # INT64_MIN: never
            ("first %d 0 10" % -big, "first %d" % big),        # clamped
            ("first %d 0 10" % big, "first %d" % big),
            ("first -1 0 %d" % (big - 1), "first %d" % big),
            ("next 1000 1 1000", "next 11000"),
            ("next 1000 1 10999", "next 11000"),
            ("next 1000 1 11000", "next 21000"),               # a deadline now is not ahead
            ("next 1000 1 35000", "next 41000"),               # missed periods skipped
            ("next 1000 0 1000", "next %d" % big),
            ("arm 1 100 0", None), ("arm 2 50 1", None), ("arm 3 100 0", None),
            ("wake", "wake 50"),
            ("fire 49", "fire -"),
            ("fire 50", "fire 2"),
            ("armed 2", "armed 1"),                            # periodic: re-armed
            ("wake", "wake 100"),
            ("fire 100", "fire 1,3"),                          # deadline order, then id
            ("armed 1", "armed 0"),
            ("wake", "wake 10050"),
            ("arm 2 500 0", None),                             # arming again replaces
            ("wake", "wake 500"),
            ("fire 10050", "fire 2"),
            ("armed 2", "armed 0"),
            ("wake", "wake none"),
            ("cancel 2", "cancel 0"),
            ("arm 4 10 1", None),
            ("fire 50000", "fire 4"),                          # once, however late
            ("wake", "wake 50010"),
            ("cancel 4", "cancel 1"),
            ("wake", "wake none"),
            ("arm 7 100 0", None), ("arm 5 100 0", None), ("arm 6 90 0", None),
            ("fire 100", "fire 6,5,7"),
        ]
        r = subprocess.run([str(build_timer_host())], input="\n".join(c for c, _ in cases) + "\n",
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [e for _, e in cases if e is not None])

    def test_language_codes(self):
        """The language option's words (warden_locale.cc) as the console's codes; any
        case; anything unknown, and nothing, is English."""
        expected = {"en": 1, "ja": 2, "de": 3, "fr": 4, "es": 5, "it": 6, "ko": 7, "zh": 8,
                    "zh-tw": 8, "pt": 9, "pt-br": 9, "zh-cn": 10, "pl": 11, "ru": 12,
                    "FR": 4, "Pt-BR": 9, "xx": 1, "-": 1, "english": 1, "e": 1, "frr": 1}
        r = subprocess.run([str(build_locale_host())], input="\n".join(expected) + "\n",
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), ["%s %d" % kv for kv in expected.items()])

    def test_memory_regions(self):
        """The guest heap's region map (warden_regions.cc): allocations and the free space
        between them as NtQueryVirtualMemory reports them, from the asked-for page to the
        region's end; sizes and protections; allocations over allocations; physical views."""
        E = "70000000"
        cases = [
            ("add 10000 4000 4", None), ("add 20000 10000 404", None),
            ("query FFFF " + E, "query F000 0 0 1000 10000 1 0"),
            ("query 10000 " + E, "query 10000 10000 4 4000 1000 4 20000"),
            ("query 12345 " + E, "query 12000 10000 4 2000 1000 4 20000"),
            ("query 13FFF " + E, "query 13000 10000 4 1000 1000 4 20000"),
            ("query 14000 " + E, "query 14000 0 0 C000 10000 1 0"),
            ("query 30000 " + E, "query 30000 0 0 6FFD0000 10000 1 0"),
            ("query 6FFFFFFF " + E, "query 6FFFF000 0 0 1000 10000 1 0"),
            ("query 70000000 " + E, "query none"),
            ("query 0 8000", "query 0 0 0 8000 10000 1 0"),
            ("size 10000", "size 4000"), ("size 10001", "size 0"), ("size 20000", "size 10000"),
            ("protect 2FFFF", "protect 404"), ("protect 30000", "protect 0"),
            ("protect 1FFFF", "protect 0"), ("protect 10000", "protect 4"),
            # over the middle of one: split in three
            ("add 22000 2000 1", None),
            ("query 21000 " + E, "query 21000 20000 404 1000 1000 404 20000"),
            ("query 23000 " + E, "query 23000 22000 1 1000 1000 1 20000"),
            ("query 25000 " + E, "query 25000 24000 404 B000 1000 404 20000"),
            ("size 24000", "size C000"),
            # over several, from before the first to inside the last
            ("add 1F000 6000 2", None),
            ("query 1F800 " + E, "query 1F000 1F000 2 6000 1000 2 20000"),
            ("size 25000", "size B000"), ("size 24000", "size 0"), ("size 22000", "size 0"),
            ("protect 24FFF", "protect 2"), ("protect 25000", "protect 404"),
            # inside a bigger one that starts before it
            ("add 10800 800 2", None),
            ("size 10000", "size 800"), ("size 11000", "size 3000"), ("protect 10C00", "protect 2"),
            ("protect 117FF", "protect 4"),
            # exactly over one
            ("add 11000 3000 8", None), ("size 11000", "size 3000"), ("protect 13FFF", "protect 8"),
            ("add 40000 0 4", None), ("size 40000", "size 0"),
            ("query 30000 " + E, "query 30000 0 0 6FFD0000 10000 1 0"),  # no empty region
            ("physical A0000000", "physical 0"),
            ("physical A0001000", "physical 1000"), ("physical E1234567", "physical 1234567"),
            ("physical 9FFFFFFF", "physical none"), ("physical C0000000", "physical 0"),
        ]
        r = subprocess.run([str(build_regions_host())], input="\n".join(c for c, _ in cases) + "\n",
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [e for _, e in cases if e is not None])

    def test_symbolic_links(self):
        """The kernel's symbolic links (warden_symlinks.cc): canonical names and targets,
        the longest link covering a path, links to links, cycles stopped, relinking and
        removal, names without case."""
        cases = [
            (r"canonical \??\cache:", r"canonical cache:"),
            (r"canonical cache:/a//b\\", r"canonical cache:\a\b"),
            (r"canonical \Device\Harddisk0\.\Partition1\..\Cache0", r"canonical \Device\Harddisk0\Cache0"),
            (r"canonical \??", r"canonical \??"),
            (r"canonical \??\\", "canonical \\"),
            (r"canonical D:\..", "canonical none"),
            (r"canonical D:\a\..\..", "canonical none"),
            (r"canonical \D:\a\..", r"canonical \D:"),
            (r"canonical //", "canonical \\"),
            (r"canonical a", "canonical a"),
            (r"canonical \?x\a", r"canonical \?x\a"), (r"canonical .", "canonical "),
            (r"resolve cache:\x", r"resolve cache:\x"),
            (r"resolve D:\..\x", "resolve none"),
            (r"add \??\CACHE: \Device\Harddisk0\Cache0", "add ok"),
            (r"resolve cache:\data\x.bin", r"resolve \Device\Harddisk0\Cache0\data\x.bin"),
            (r"resolve Cache:", r"resolve \Device\Harddisk0\Cache0"),
            (r"resolve \??\cache:/y", r"resolve \Device\Harddisk0\Cache0\y"),
            (r"resolve cachex:\y", r"resolve cachex:\y"),
            (r"resolve cache:\a\..\y", r"resolve \Device\Harddisk0\Cache0\y"),
            (r"resolve cache:\..\y", "resolve none"),
            # the longest name wins
            (r"add cache:\sub D:\other", "add ok"),
            (r"resolve cache:\sub\f", r"resolve D:\other\f"),
            (r"resolve cache:\subx", r"resolve \Device\Harddisk0\Cache0\subx"),
            # a link to a link
            (r"add tmp: cache:\t", "add ok"),
            (r"resolve tmp:\f", r"resolve \Device\Harddisk0\Cache0\t\f"),
            # relinking
            (r"add TMP: D:\tmp", "add ok"), ("size", "size 3"),
            (r"resolve tmp:\f", r"resolve D:\tmp\f"),
            # a cycle stops after kMaxDepth steps
            (r"add a: b:", "add ok"), (r"add b: a:", "add ok"),
            (r"resolve a:\f", r"resolve a:\f"),
            (r"resolve b:", r"resolve b:"),
            # refused
            (r"add \??\\ D:", "add fail"), (r"add // D:", "add fail"),
            (r"add x: \??\\", "add fail"), (r"add x: D:\..", "add fail"),
            (r"add D:\.. x:", "add fail"), (r"add . D:", "add fail"), (r"add x: .", "add fail"),
            ("size", "size 5"),
            # a path that climbs out of a link's name
            (r"add up: D:", "add ok"), (r"resolve up:\..", "resolve none"),
            # removal
            (r"remove \??\Cache:", "remove ok"), (r"remove cache:", "remove fail"),
            (r"remove D:\..", "remove fail"), (r"remove nothing:", "remove fail"),
            (r"resolve cache:\sub\f", r"resolve D:\other\f"),
            (r"resolve cache:\x", r"resolve cache:\x"), ("size", "size 5"),
        ]
        r = subprocess.run([str(build_symlinks_host())], input="\n".join(c for c, _ in cases) + "\n",
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [e for _, e in cases])

    def test_install_disc_packages(self):
        """Inquisition's install disc (warden_dlc.cc): the packages under
        Content/0000000000000000/45410997/00000002/ installed into the content folder as
        the console names them, byte for byte, and nothing of another title's."""
        dai, dao = 0x45410997, 0x454108C0
        big = hashlib.shake_256(b"chunks0").digest(0x90000)  # crosses the level-0 boundary
        packages = {
            "Content/0000000000000000/45410997/00000002/00000000": dict(
                title_id=dai, content_id=bytes([1]) * 20, name="DAI selftest - 1", magic=b"PIRS",
                contents={"Data/Xenon/chunks0.sb": big, "package.mft": bytes(range(64)),
                          "install.dat": b"\x01\x02\x03\x04\x05\x06\x07\x08"}),
            "Content/0000000000000000/45410997/00000002/00000001": dict(
                title_id=dai, content_id=bytes([2]) * 20, name="DAI selftest - 2", magic=b"PIRS",
                contents={"Data/Xenon/chunks1.sb": b"one" * 3000,
                          "Data/Xenon/loc/en.sb": b"two" * 100}),
            "Content/0000000000000000/454108C0/00000002/AAAA": dict(
                title_id=dao, content_id=bytes([3]) * 20, name="Origins selftest DLC",
                contents={"addins/x.erf": b"dlc" * 50}),
            "Content/0000000000000000/45410997/00000001/save": dict(
                title_id=dai, content_id=bytes([5]) * 20, name="a save", content_type=0x00000001,
                contents={"save.dat": b"save" * 40}),
            "Content/0000000000000000/45410997/000B0000/update": dict(
                title_id=dai, content_id=bytes([4]) * 20, name="an update", content_type=0x000B0000,
                contents={"default.xexp": b"patch" * 40}),
        }
        disc = {path: build_stfs([], **options) for path, options in packages.items()}
        disc["default.xex"] = hashlib.shake_256(b"launcher").digest(4096)
        iso = self.write("install-disc.iso", build_disc(disc))
        content = self.dir / "content-00000002"
        exe = str(build_dlc_host())

        def install(title):
            r = subprocess.run([exe, str(iso), str(content), "%08X" % title],
                               capture_output=True, text=True, timeout=60)
            self.assertEqual(r.returncode, 0, r.stderr)
            return r.stdout

        out = install(dai)
        self.assertIn("Installed DAI selftest - 1. Installed DAI selftest - 2.", out)
        self.assertNotIn("Origins", out)
        total = sum(len(v) for v in disc.values() if v[:4] in (b"LIVE", b"PIRS"))
        self.assertIn("progress %d/%d" % (total, total), out)
        one, two = "01" * 20, "02" * 20
        for cid, options in ((one, packages["Content/0000000000000000/45410997/00000002/00000000"]),
                             (two, packages["Content/0000000000000000/45410997/00000002/00000001"])):
            for path, data in options["contents"].items():
                self.assertEqual((content / cid / path).read_bytes(), data, path)
            name = (content / (cid + ".name")).read_bytes()
            self.assertEqual(len(name), 256)
            self.assertEqual(name.decode("utf-16-be").rstrip("\0"), options["name"])
        self.assertEqual(sorted(p.name for p in content.iterdir()),
                         sorted([one, two, one + ".name", two + ".name"]))

        self.assertIn("DAI selftest - 1 is installed already. DAI selftest - 2 is installed already.",
                      install(dai))
        out = install(dao)  # Origins' installer on the same disc: only its own package
        self.assertIn("Installed Origins selftest DLC.", out)
        self.assertNotIn("DAI selftest", out)
        self.assertEqual((content / ("03" * 20) / "addins" / "x.erf").read_bytes(), b"dlc" * 50)

    def test_module_registry(self):
        """Inquisition's modules on the console's terms (warden_modules.cc): a launcher
        and DLLs at their own bases, each with its own indirect-call table and window,
        loaded once with DllMain at the first load and the last unload, procedures by
        ordinal from the XEX table (else the PE directory) and by name from the PE one."""
        d = self.dir / "modules"
        d.mkdir(exist_ok=True)
        main = 0x83000000
        modules = {
            # Its table counts from 80000000 (the field holds the top 16 bits), not from
            # its image base: the reader must use the table's own.
            "default.xex": dict(exports={"xex": (1, [0x02002010, 0, 0x02002400]),
                                         "xex_base": 0x80000000}),
            "DA3.Main.xex": dict(base=main, module_flags=0x08, entry=main + 0x2400,
                                 exports={"xex": (1, [0x2100]),
                                          "pe": [("ModuleInit", 0x2100), ("ModuleTick", 0x2400)]}),
            "Engine.BuildInfo.xex": dict(base=0x8B000000, module_flags=0x08, entry=0,
                                         exports={"pe": [("GetBuildInfo", 0x2000)]}),
            "Overlap.xex": dict(base=0x82010000, module_flags=0x08),
            "Clash.xex": dict(base=0x83800000, module_flags=0x08),
            "High.xex": dict(base=0x8FFF0000, module_flags=0x08),
        }
        for name, options in modules.items():
            blob, _image = build_xex(False, 0, self.ordinals, **options)
            (d / name).write_bytes(blob)
        (d / "names.txt").write_text("\n".join(modules) + "\n")
        script = "\n".join([
            "add %s %s" % (d, n) for n in modules] + [
            "publish", "exec",
            "handle -", "handle da3.main.xex",
            "load game:\\DA3.Main.xex", "load game:\\da3.main.xex",
            "proc da3.main.xex 1", "proc da3.main.xex 2",
            "procname da3.main.xex ModuleTick", "procname da3.main.xex Nope",
            "proc - 3", "proc - 1", "proc - 2",
            "slot 0x82002000", "slot 0x83002400", "slot 0x8B004FFC", "slot 0x8B005000",
            "slot 0x82001000", "slot 0x84000000", "slot 0x83802000",
            "ldr da3.main.xex",
            "unload da3.main.xex", "unload da3.main.xex", "unload da3.main.xex",
            "proc da3.main.xex 1",
            "load game:\\DA3.Main.xex",
            "load d:\\Engine.BuildInfo.xex",
            "proc engine.buildinfo.xex 0", "proc engine.buildinfo.xex 1",
            "procname engine.buildinfo.xex GetBuildInfo",
            "load game:\\Missing.xex", "load game:\\Overlap.xex",
            "unload default.xex", "handle -",
        ]) + "\n"
        r = subprocess.run([str(build_modules_host())], input=script, capture_output=True,
                           text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        out = r.stdout
        expected = [
            "layout default.xex exe 1 dll 0 base 82000000 size 18000 entry 82000400 code 82002000+3000 exports 2/0",
            "added default.xex table 82020000",
            "layout da3.main.xex exe 0 dll 1 base 83000000 size 18000 entry 83002400 code 83002000+3000 exports 1/2",
            "added da3.main.xex table 83020000",
            "layout engine.buildinfo.xex exe 0 dll 1 base 8B000000 size 18000 entry 00000000 code 8B002000+3000 exports 1/1",
            "added engine.buildinfo.xex table 8B020000",
            "add overlap.xex: overlap.xex (82010000-82036000) overlaps default.xex (82000000-82026000)",
            "add clash.xex: clash.xex and da3.main.xex: code in the same 16 MB window",
            "add high.xex: high.xex: its image and call table do not fit 80000000-8FFFFFFF",
            "published",
            "exec handle set count 1",
            "handle - -> 00000000 set",
            "handle da3.main.xex -> C000000F none",
            # The first load: the image, its variables, then DllMain(handle, ATTACH, 0) -
            # with the count already 1 and its own handle found, no lock held.
            "bind 11 records, 6 type 0",
            "call 83002400 (", ", 1, 0) count 1, own handle matches",
            "load game:\\DA3.Main.xex -> 00000000 count 1",
            "load game:\\da3.main.xex -> 00000000 count 2",
            "proc da3.main.xex 1 -> 00000000 83002100",
            "proc da3.main.xex 2 -> C0000263 00000000",
            "procname da3.main.xex ModuleTick -> 00000000 83002400",
            "procname da3.main.xex Nope -> C0000263 00000000",
            "proc - 3 -> 00000000 82002400",
            "proc - 1 -> 00000000 82002010",
            "proc - 2 -> C0000263 00000000",
            "slot 82002000 -> 82020000",
            "slot 83002400 -> 83020800",
            "slot 8B004FFC -> 8B025FF8",
            "slot 8B005000 -> null",
            "slot 82001000 -> null",
            "slot 84000000 -> null",
            "slot 83802000 -> null",
            "base 83000000 size 18000 entry 83002400 count 2 name da3.main.xex self-linked 1",
            "unload da3.main.xex -> 00000000 count 1",
            # The last unload: DllMain(handle, DETACH, 0) while the module is still there.
            ", 0, 0) count 0, own handle matches",
            "unload da3.main.xex -> 00000000 count 0",
            "unload da3.main.xex -> C0000008 count 0",
            "proc da3.main.xex 1 -> C0000008 00000000",
            "load d:\\Engine.BuildInfo.xex -> 00000000 count 1",
            "proc engine.buildinfo.xex 0 -> 00000000 8B002000",
            "proc engine.buildinfo.xex 1 -> C0000263 00000000",
            "procname engine.buildinfo.xex GetBuildInfo -> 00000000 8B002000",
            "load game:\\Missing.xex -> C000000F count 0",
            "load game:\\Overlap.xex -> C000000F count 0",
            "unload default.xex -> 00000000 count 1",
        ]
        at = 0
        for line in expected:
            found = out.find(line, at)
            self.assertGreaterEqual(found, 0, "%r not after offset %d in:\n%s" % (line, at, out))
            at = found + len(line)
        # Loaded again after the last unload: read afresh, attached again, same entry.
        self.assertEqual(out.count("1, 0) count 1, own handle matches"), 2, out)
        lines = out.splitlines()
        # Bound on each image load (Main twice, BuildInfo once); DllMain called for Main's
        # two attaches and one detach, never for BuildInfo, which has no entry point.
        self.assertEqual(sum(l.startswith("bind ") for l in lines), 3, out)
        self.assertEqual(sum(l.startswith("call ") for l in lines), 3, out)

    def test_recomp_setup(self):
        """Phase 1's starting point (recomp_setup.py): the title's executables off a
        disc, $SystemUpdate's and other titles' left, and a configuration for each with
        the register helpers found by their whole instruction runs - not by a lone first
        word, not in data, and not chosen when there are two."""
        import recomp_setup as rs
        if os.name == "nt":
            self.skipTest("the stand-in programs are shell scripts")
        words = {key: w for key, _n, w in rs.HELPERS}

        def run(at, ws):
            return {at: b"".join(struct.pack(">I", w) for w in ws)}

        def vmx64(store):
            out = []
            for k in range(64):
                out += [0x39600000 | ((-0x400 + 0x10 * k) & 0xFFFF),
                        (0x100B61CB if store else 0x100B60CB) if k == 0 else 0x10000003]
            return out
        patches = {}
        for at, key in ((0x3100, "savegprlr_14_address"), (0x3200, "restgprlr_14_address"),
                        (0x3300, "savefpr_14_address"), (0x3400, "restfpr_14_address"),
                        (0x3500, "savevmx_14_address"), (0x3600, "restvmx_14_address"),
                        (0x4400, "savevmx_14_address")):  # twice: ambiguous
            patches.update(run(at, words[key]))
        patches.update(run(0x3800, vmx64(True)))
        patches.update(run(0x3A00, vmx64(False)))
        patches.update(run(0x4000, words["restfpr_14_address"][:1]))  # a lone first word
        patches.update(run(0x10100, words["restgprlr_14_address"]))   # in .rdata, not code
        broken = vmx64(True)
        broken[2 * 40] = 0x39600000  # its li r11 steps break off at register 104
        patches.update(run(0x4800, broken))
        # the C runtime's memset: its start, then its byte-store tail 0x88 bytes on
        patches.update(run(0x4B00, [0x38050001, 0x7C0903A6, 0x60660000] + [0x60000000] * 31
                           + [0x98860000, 0x4E400020, 0x98860001, 0x4E400020, 0x98860002,
                              0x4E800020]))

        main_base = 0x83000000
        default, _ = build_xex(False, 2, self.ordinals, patches=patches)
        module, _ = build_xex(False, 0, self.ordinals, base=main_base, module_flags=0x08,
                              patches=patches)
        other, _ = build_xex(False, 0, self.ordinals, title_id=0x4541FFFD)
        disc = build_disc({"default.xex": default, "DA3.Main.xex": module,
                           "$SystemUpdate/su.xex": default, "Tools/other.xex": other,
                           "Data/a.sb": b"\0" * 10})
        iso = self.write("recomp.iso", disc)
        work = self.dir / "recomp_work"
        tid = "%08X" % TITLE_ID

        def tool(*args, code=0):
            r = subprocess.run([sys.executable, str(HERE / "recomp_setup.py"), "--work",
                                str(work)] + [str(x) for x in args],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, code, r.stderr + r.stdout)
            return r.stdout

        self.assertIn("next: extract", tool("status", code=1).replace(
            "no executables yet: python3 tools/dai/recomp_setup.py extract", "next: extract"))
        tool("extract", iso, "--title-id", tid.lower())
        manifest = json.loads((work / "manifest.json").read_text())
        self.assertEqual([(m["name"], m["image_base"], m["dll"]) for m in manifest["modules"]],
                         [("DA3.Main.xex", "83000000", True), ("default.xex", "82000000", False)])
        self.assertEqual((work / "xex" / "DA3.Main.xex").read_bytes(), module)
        self.assertEqual(manifest["modules"][1]["sha1"], hashlib.sha1(default).hexdigest())
        self.assertIn("next: config", tool("status"))

        out = tool("config")
        self.assertIn("helpers 7/8 (to resolve: __savevmx_14)", out)
        for name, base in (("default", BASE), ("DA3.Main", main_base)):
            text = (work / "config" / ("%s.toml" % name)).read_text()
            want = {"savegprlr_14_address": 0x3100, "restgprlr_14_address": 0x3200,
                    "savefpr_14_address": 0x3300, "restfpr_14_address": 0x3400,
                    "restvmx_14_address": 0x3600, "savevmx_64_address": 0x3800,
                    "restvmx_64_address": 0x3A00}
            for key, rva in want.items():
                self.assertIn("\n%s = 0x%08X\n" % (key, base + rva), text)
            self.assertIn("# savevmx_14_address = ?  # __savevmx_14: 2 candidates, pick one: "
                          "0x%08X, 0x%08X" % (base + 0x3500, base + 0x4400), text)
            self.assertIn('file_path = "../xex/%s.xex"' % name, text)
            self.assertIn("    { address = 0x%08X, size = 0xA0 }, # memset" % (base + 0x4B00), text)
            self.assertIn('out_directory_path = "../ppc/%s"' % name, text)
            self.assertIn('switch_table_file_path = "%s_switch_tables.toml"' % name, text)
            self.assertIn("\nskip_lr = false\n", text)
        self.assertIn("next: resolve helpers", tool("status"))

        # Resolve by hand, as a person would; then the stand-in programs.
        for name, base in (("default", BASE), ("DA3.Main", main_base)):
            path = work / "config" / ("%s.toml" % name)
            text = path.read_text().splitlines()
            text = ["savevmx_14_address = 0x%08X" % (base + 0x3500)
                    if l.startswith("# savevmx_14_address") else l for l in text]
            path.write_text("\n".join(text) + "\n")
        self.assertIn("next: analyse", tool("status"))
        analyse = self.dir / "fake_analyse.sh"
        analyse.write_text('#!/bin/sh\necho "# tables of $1" > "$2"\n')
        recomp = self.dir / "fake_recomp.sh"
        recomp.write_text('#!/bin/sh\ngrep -q "skip_lr = false" "$1" || exit 3\n'
                          'out=$(sed -n \'s/^out_directory_path = "\\(.*\\)"/\\1/p\' "$1")\n'
                          'echo "// $2" > "$out/ppc_recomp.0.cpp"\n')
        for p in (analyse, recomp):
            p.chmod(0o755)
        tool("analyse", "--bin", analyse)
        self.assertIn("tables of %s" % (work / "xex" / "default.xex"),
                      (work / "config" / "default_switch_tables.toml").read_text())
        self.assertIn("next: recompile", tool("status"))
        tool("recompile", "--bin", recomp)
        self.assertTrue((work / "ppc" / "DA3.Main" / "ppc_recomp.0.cpp").is_file())
        self.assertIn("next: compile --target arm64-win", tool("status"))

        # compile: every generated file through the compiler, objects resumed, a
        # rejected file reported and its object not kept.
        cxx = self.dir / "fake_cxx.sh"
        cxx.write_text('#!/bin/sh\nfor a; do [ "$prev" = -o ] && out="$a"; prev="$a"; '
                       'src="$a"; done\ngrep -q BAD "$src" && { echo "error: bad" >&2; '
                       'echo x > "$out"; exit 1; }\necho obj > "$out"\n')
        cxx.chmod(0o755)
        objs = self.dir / "objs"
        compile_args = ("compile", "--target", "android", "--cxx", cxx, "--out", objs)
        out = tool(*compile_args)
        self.assertIn("ok: 1 of 1 compiled", out)
        self.assertTrue((objs / "android" / "DA3.Main" / "ppc_recomp.0.o").is_file())
        self.assertIn("(1 already compiled)", tool(*compile_args))
        (work / "ppc" / "DA3.Main" / "ppc_recomp.1.cpp").write_text("BAD\n")
        r = subprocess.run([sys.executable, str(HERE / "recomp_setup.py"), "--work", str(work)]
                           + [str(x) for x in compile_args], capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn("1 failed", r.stdout)
        self.assertIn("error: bad", r.stdout)
        self.assertFalse((objs / "android" / "DA3.Main" / "ppc_recomp.1.o").exists())

        # A changed executable is refused, not configured.
        (work / "xex" / "default.xex").write_bytes(default[:-16])
        r = subprocess.run([sys.executable, str(HERE / "recomp_setup.py"), "--work", str(work),
                            "config"], capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("changed since extract", r.stderr)

        # Overlapping modules are reported.
        self.assertEqual(rs.check_ranges([
            {"name": "a", "image_base": "82000000", "image_size": "20000"},
            {"name": "b", "image_base": "82010000", "image_size": "1000"}]), ["a and b overlap"])


class JavaCore(unittest.TestCase):
    """The assessment app's pure-Java core (assess/), on the desktop JVM, held to the
    same inputs and the same answers as libmspack, the native loader and the tools."""

    def test_java_core(self):
        import shutil
        javac, java = shutil.which("javac"), shutil.which("java")
        if not javac or not java:
            self.skipTest("no JDK on PATH")
        if Cipher is None:
            self.skipTest("python cryptography is not installed")
        import assess_assets
        import import_gap
        names = xexlib.export_tables()
        by_name = {(lib, n): o for (lib, o), (n, _k) in names.items()}
        ordinals = [by_name[(lib, n)] for lib, n, _k in IMPORTS]
        expected_imports = "\n".join("%s %04X %s" % (lib, ordinals[i], "func" if t else "var")
                                      for i, lib, _n, t in RECORDS) + "\n"

        with tempfile.TemporaryDirectory() as tmp:
            d = pathlib.Path(tmp)
            assets = d / "assets"
            assess_assets.generate(assets)
            manifest = []
            V, A, U = lzx_encode.VERBATIM, lzx_encode.ALIGNED, lzx_encode.UNCOMPRESSED
            cases = [("plain-%d" % c, False, c, None) for c in (0, 1, 2)]
            cases += [("aes-%d" % c, True, c, None) for c in (0, 1, 2)]
            cases += [
                ("huff-default", False, 2, {}),
                ("huff-mixed", False, 2, {"block_plan": [(V, 5000), (U, 777), (A, 40000),
                                                         (U, 32768), (V, None)]}),
                ("huff-w15", False, 2, {"window_bits": 15}),
                ("huff-w21", False, 2, {"window_bits": 21, "block_plan": [(A, None)]}),
                ("huff-e8", False, 2, {"e8_filesize": 12000000}),
                ("huff-aes", True, 2, {"block_plan": [(A, 30000), (V, None)]}),
            ]
            (d / "imports.txt").write_text(expected_imports)
            census = ";".join(str(EXPECTED_FUNCTIONS[k]) for k in (
                "pdata_entries", "functions", "with_handler", "function_bytes", "code_bytes",
                "largest", "call_targets"))
            for name, enc, comp, lzx in cases:
                blob, image = build_xex(enc, comp, ordinals, lzx=lzx)
                # The native loader is the reference: it must agree before Java is asked.
                (d / (name + ".xex")).write_bytes(blob)
                (d / (name + ".bin")).write_bytes(image)
                _f, native = xexlib.load_image(d / (name + ".xex"), image_out=str(d / "n.bin"))
                self.assertEqual((d / "n.bin").read_bytes(), image, name)
                manifest.append("xex\t%s.xex\t%s.bin\timports.txt\t%s"
                                % (name, name, census))
            # Exception handlers: functions.py is the reference for both counts.
            import functions
            h_ordinals = [by_name[(lib, n)] for lib, n, _k in HANDLER_IMPORTS]
            blob, image = build_xex(False, 2, h_ordinals, imports=HANDLER_IMPORTS,
                                    functions=HANDLER_FUNCTIONS, patches=handler_patches())
            (d / "handlers.xex").write_bytes(blob)
            (d / "handlers.bin").write_bytes(image)
            (d / "handlers-imports.txt").write_text("\n".join(
                "%s %04X %s" % (lib, h_ordinals[i], "func" if t else "var")
                for i, lib, _n, t in records(HANDLER_IMPORTS)) + "\n")
            fc = functions.count(image, BASE)
            h_census = ";".join(str(fc[k]) for k in (
                "pdata_entries", "functions", "with_handler", "function_bytes", "code_bytes",
                "largest", "call_targets"))
            eh = EXPECTED_HANDLERS
            h_line = ";".join([str(eh["with_handler"])]
                              + ["%s=%d" % kv for kv in sorted(eh["by_handler"].items())]
                              + [str(eh[k]) for k in (
                                  "c_specific", "scopes", "except", "finally", "constant_filters",
                                  "filter_functions", "targets_inside", "bad_tables", "cxx",
                                  "try_blocks", "other", "unreadable")])
            manifest.append("xex\thandlers.xex\thandlers.bin\thandlers-imports.txt\t%s\t%s"
                            % (h_census, h_line))

            blob, _ = build_xex(False, 2, ordinals, corrupt=True)
            (d / "corrupt.xex").write_bytes(blob)
            manifest.append("xex-error\tcorrupt.xex\t-\tSHA-1")

            # Raw LZX streams, beyond what fits an XEX: long zero runs (pretree code
            # 18), a stream ending mid-frame, many small blocks.
            corpus = lzx_encode.test_corpus(0x2A345, seed=b"raw")
            zeros = bytes(70000) + corpus[:30000] + bytes(5000)
            raws = [
                ("raw-many", corpus, 16, [(V, 3000), (A, 2500), (U, 1)] * 20 + [(V, None)]),
                ("raw-zeros", zeros, 17, None),
                ("raw-w21", corpus, 21, [(A, None)]),
            ]
            for name, data, bits, plan in raws:
                stream = lzx_encode.encode(data, window_bits=bits, block_plan=plan)
                (d / (name + ".lzx")).write_bytes(stream)
                (d / (name + ".bin")).write_bytes(data)
                manifest.append("lzx\t%s.lzx\t%s.bin\t%d" % (name, name, 1 << bits))

            # Content packages: the inherited C++ reader is the reference listing.
            host = build_stfs_host()
            for name, pkg, want in [("pkg", build_stfs(stfs_files()), None),
                                    ("pkg-orphan", build_stfs(stfs_files(), orphan=True),
                                     "entry before its folder"),
                                    ("pkg-svod", build_stfs(stfs_files(), volume_type=1), "SVOD")]:
                (d / (name + ".bin")).write_bytes(pkg)
                r = subprocess.run([str(host), str(d / (name + ".bin"))], capture_output=True, text=True)
                if want is None:
                    self.assertEqual(r.returncode, 0, r.stderr)
                    (d / (name + ".txt")).write_text(r.stdout)
                    manifest.append("stfs\t%s.bin\t-\t%s.txt" % (name, name))
                else:
                    self.assertNotEqual(r.returncode, 0)
                    self.assertIn(want, r.stderr)
                    manifest.append("stfs-error\t%s.bin\t-\t%s" % (name, want))

            # As on Inquisition's discs: a launcher, a title module it loads (same title
            # ID, one import of its own), and the console's dashboard update.
            blob, _ = build_xex(True, 2, ordinals, lzx={})
            module_imports = IMPORTS[:3] + [("xam.xex", "XamContentCreateEx", "func")]
            module_ordinals = [by_name[(lib, n)] for lib, n, _k in module_imports]
            module, _ = build_xex(True, 2, module_ordinals, lzx={}, imports=module_imports,
                                  pe_name="Game.Main.dll")
            dash, _ = build_xex(False, 0, ordinals, title_id=0xFFFE07D1, pe_name="dash.exe")
            disc = build_disc({"default.xex": blob, "Game.Main.xex": module,
                               "$SystemUpdate/dash.xex": dash,
                               "Content/4541FFFE00000000":  # one folder level: build_disc's limit
                              
                                   build_stfs(stfs_files()),
                               "Data/initfs_Xenon": b"\0" * 100,
                               "Data/layout.toc": b"\0" * 300, "Data/Win32.sb": b"\0" * 5000,
                               "Data/cas_01.cas": b"\0" * 9000})
            (d / "disc.iso").write_bytes(disc)
            functions, variables = import_gap.runtime_provides()
            have = lambda n, k: n in (variables if k == "var" else functions)
            implemented = sum(1 for _lib, n, k in IMPORTS if have(n, k))
            title = set(IMPORTS) | set(module_imports)
            title_done = sum(1 for _lib, n, k in title if have(n, k))
            manifest.append("disc\tdisc.iso\t-\t8;%08X;[Frostbite];%d;%d;%s;%d;%d"
                            % (TITLE_ID, implemented, len(IMPORTS) - implemented,
                               "launcher,title module,system update",
                               title_done, len(title) - title_done))
            (d / "manifest.tsv").write_text("\n".join(manifest) + "\n")

            root = xexlib.ROOT / "assess" / "src"
            sources = sorted(str(p) for p in (root / "main" / "java").rglob("core/*.java"))
            sources += sorted(str(p) for p in (root / "test" / "java").rglob("*.java"))
            classes = d / "classes"
            # Java 8 level: the app is dexed by dx, which reads Java 8 class files.
            r = subprocess.run([javac, "--release", "8", "-Xlint:-options", "-d", str(classes)]
                               + sources, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            r = subprocess.run([java, "-cp", str(classes),
                                "dev.dairecompandroid.assess.core.CoreSelfTest", str(d), str(assets)],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("ALL PASS", r.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
