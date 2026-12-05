#!/usr/bin/env python3
"""
lzx_encode.py - a small LZX *encoder*, for testing decoders only.

Two decoders in this project read LZX: libmspack's lzxd (inside the app's native
loader, warden_xex.cc) and the assessment app's own Java one (assess/). Neither can be
checked against a real Inquisition executable here, because the repository holds no
game. So this makes LZX streams that use every feature a decoder has to get right -
verbatim, aligned-offset and uncompressed blocks, blocks that start mid-frame, repeated
offsets R0/R1/R2, length-tree matches up to 257 bytes, window wrap-around, the pretree's
run codes 17/18/19, and the E8 call translation - and the tests decode them with both.

libmspack is the reference: a stream it decodes back to the input is a valid stream,
whatever this encoder's own bugs. The Java decoder is then held to the same streams.

It aims for coverage, not ratio: greedy matching over a hash chain, Huffman codes
length-limited by flattening frequencies.

The format, as libmspack's lzxd.c reads it (MS-PATCH LZX, as in CAB and XEX):
  * bits are read MSB-first from 16-bit little-endian words;
  * a 1-bit header: E8 translation on (then a 32-bit file size) or off;
  * blocks: 3-bit type (1 verbatim, 2 aligned, 3 uncompressed), 24-bit length;
  * output runs in 32 KB frames, and the bit stream is realigned to a 16-bit word at
    each frame's end; no match may cross a frame end or a block end;
  * code lengths are sent as deltas from the previous block's, through a 20-symbol
    pretree whose own lengths are 4 bits each.
"""
import heapq
import struct

FRAME = 32768
MIN_MATCH, MAX_MATCH = 2, 257
NUM_CHARS = 256
NUM_SECONDARY_LENGTHS = 249
POSITION_SLOTS = {15: 30, 16: 32, 17: 34, 18: 36, 19: 38, 20: 42, 21: 50}
EXTRA_BITS = [0, 0, 0, 0] + [min(17, i // 2 - 1) for i in range(4, 290)]
POSITION_BASE = [0]
for _i in range(1, 290):
    POSITION_BASE.append(POSITION_BASE[-1] + (1 << EXTRA_BITS[_i - 1]))

VERBATIM, ALIGNED, UNCOMPRESSED = 1, 2, 3


class BitWriter:
    """MSB-first within 16-bit little-endian words."""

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

    def word_align(self):
        """The frame-end realignment: drop the rest of a partly used word."""
        if self.n:
            self.bits(0, 16 - self.n)

    def stored_align(self):
        """Before an uncompressed block's R0-R2: lzxd discards 1-16 bits."""
        self.bits(0, 16 - self.n if self.n else 16)

    def raw(self, data):
        assert self.n == 0
        self.out += data


# ------------------------------------------------------------------ Huffman

def code_lengths(freqs, limit):
    """Huffman code lengths, no longer than `limit`, for a *complete* code: every
    used symbol gets a length, and at least two symbols are used (lzxd refuses an
    incomplete table)."""
    freqs = list(freqs)
    used = [i for i, f in enumerate(freqs) if f]
    if not used:
        return [0] * len(freqs)
    if len(used) == 1:
        other = 0 if used[0] != 0 else 1
        freqs[other] = 1
    while True:
        heap = [(f, i, (i,)) for i, f in enumerate(freqs) if f]
        heapq.heapify(heap)
        lengths = [0] * len(freqs)
        tick = len(freqs)
        while len(heap) > 1:
            f1, _a, s1 = heapq.heappop(heap)
            f2, _b, s2 = heapq.heappop(heap)
            for s in s1 + s2:
                lengths[s] += 1
            heapq.heappush(heap, (f1 + f2, tick, s1 + s2))
            tick += 1
        if max(lengths) <= limit:
            return lengths
        freqs = [(f + 1) // 2 if f else 0 for f in freqs]  # flatten and retry


def canonical_codes(lengths):
    """Canonical codes as lzxd's make_decode_table assigns them: by length, then
    by symbol."""
    codes = [0] * len(lengths)
    code = 0
    for length in range(1, 17):
        for sym, l in enumerate(lengths):
            if l == length:
                codes[sym] = code
                code += 1
        code <<= 1
    return codes


class Tree:
    def __init__(self, freqs, limit):
        self.lengths = code_lengths(freqs, limit)
        self.codes = canonical_codes(self.lengths)

    def put(self, w, sym):
        assert self.lengths[sym], "symbol %d has no code" % sym
        w.bits(self.codes[sym], self.lengths[sym])


def write_lengths(w, prev, new, first, last):
    """One READ_LENGTHS call: a pretree, then lengths[first:last] as pretree codes.
    `prev` is updated in place, as lzxd's persistent length arrays are."""
    ops = []  # (pretree symbol, extra bits value, extra bit count, follow-up symbol)
    x = first
    while x < last:
        run = 1
        while x + run < last and new[x + run] == new[x]:
            run += 1
        if new[x] == 0 and run >= 20:
            n = min(run, 20 + 31)
            ops.append((18, n - 20, 5, None))
            x += n
        elif new[x] == 0 and run >= 4:
            n = min(run, 4 + 15)
            ops.append((17, n - 4, 4, None))
            x += n
        elif run >= 4:
            n = min(run, 5)
            ops.append((19, n - 4, 1, (prev[x] - new[x]) % 17))
            x += n
        else:
            ops.append(((prev[x] - new[x]) % 17, 0, 0, None))
            x += 1
    freqs = [0] * 20
    for sym, _v, _c, follow in ops:
        freqs[sym] += 1
        if follow is not None:
            freqs[follow] += 1
    pre = Tree(freqs, 15)
    for length in pre.lengths:
        w.bits(length, 4)
    for sym, value, count, follow in ops:
        pre.put(w, sym)
        if count:
            w.bits(value, count)
        if follow is not None:
            pre.put(w, follow)
    prev[first:last] = new[first:last]


# ------------------------------------------------------------------ E8

def e8_forward(data, filesize):
    """The inverse of lzxd's per-frame E8 translation, applied to the input."""
    out = bytearray(data)
    for frame_start in range(0, len(out), FRAME):
        frame_size = min(FRAME, len(out) - frame_start)
        if frame_start // FRAME >= 32768 or frame_size <= 10:
            continue
        i, end = frame_start, frame_start + frame_size - 10
        while i < end:
            if out[i] != 0xE8:
                i += 1
                continue
            curpos = i
            rel = struct.unpack_from("<i", out, i + 1)[0]
            if -curpos <= rel < filesize:
                absolute = rel + curpos if rel < filesize - curpos else rel - filesize
                struct.pack_into("<i", out, i + 1, absolute)
            i += 5
    return bytes(out)


# ------------------------------------------------------------------ matching

def find_matches(data, start, end, window_size, block_end, reps):
    """Greedy parse of data[start:end] into ('lit', byte) / ('match', len, dist)."""
    head = {}
    prev_pos = {}
    out = []
    i = start
    # Seed the hash chain with what precedes this block, so matches reach back.
    for p in range(max(0, start - window_size + 3), start):
        key = data[p:p + 3]
        if len(key) == 3:
            prev_pos[p] = head.get(key)
            head[key] = p
    r0, r1, r2 = reps
    while i < end:
        limit = min(MAX_MATCH, end - i, block_end - i,
                    FRAME - (i % FRAME))  # no frame or block crossing
        best_len, best_dist = 0, 0
        if limit >= MIN_MATCH:
            # Repeated offsets first: they are cheaper, and they exercise R0-R2.
            for dist in (r0, r1, r2):
                if 0 < dist <= i and dist <= window_size - 3:
                    n = 0
                    while n < limit and data[i + n] == data[i + n - dist]:
                        n += 1
                    if n >= MIN_MATCH and n > best_len:
                        best_len, best_dist = n, dist
            key = data[i:i + 3]
            cand = head.get(key) if len(key) == 3 else None
            tries = 0
            while cand is not None and tries < 24:
                dist = i - cand
                if dist > window_size - 3:
                    break
                n = 0
                while n < limit and data[i + n] == data[cand + n]:
                    n += 1
                if n > best_len + 1:  # prefer repeats unless clearly longer
                    best_len, best_dist = n, dist
                cand = prev_pos.get(cand)
                tries += 1
        if best_len >= 3 or (best_len == 2 and best_dist in (r0, r1, r2)):
            out.append(("match", best_len, best_dist))
            step = best_len
        else:
            out.append(("lit", data[i]))
            step = 1
        for p in range(i, min(i + step, len(data) - 2)):
            key = data[p:p + 3]
            prev_pos[p] = head.get(key)
            head[key] = p
        if out[-1][0] == "match":
            d = out[-1][2]
            if d == r0:
                pass
            elif d == r1:
                r0, r1 = r1, r0
            elif d == r2:
                r0, r2 = r2, r0
            else:
                r0, r1, r2 = d, r0, r1
        i += step
    return out, (r0, r1, r2)


def match_symbol(length, dist, reps):
    """(main symbol, length-tree symbol or None, slot, verbatim offset bits) and the
    new repeat state, exactly as lzxd will update it."""
    r0, r1, r2 = reps
    if dist == r0:
        slot, new = 0, (r0, r1, r2)
    elif dist == r1:
        slot, new = 1, (r1, r0, r2)
    elif dist == r2:
        slot, new = 2, (r2, r1, r0)
    else:
        formatted = dist + 2
        slot = 3
        while slot + 1 < len(POSITION_BASE) and POSITION_BASE[slot + 1] <= formatted:
            slot += 1
        new = (dist, r0, r1)
    header = min(length - MIN_MATCH, 7)
    footer = (length - MIN_MATCH - 7) if header == 7 else None
    offset_bits = (dist + 2 - POSITION_BASE[slot]) if slot >= 3 else None
    return NUM_CHARS + (slot << 3) + header, footer, slot, offset_bits, new


# ------------------------------------------------------------------ the encoder

def encode(data, window_bits=16, block_plan=None, e8_filesize=0):
    """LZX-compress `data`. `block_plan` is a list of (type, size) - the last size may
    be None for "the rest"; by default verbatim and aligned blocks alternate every
    20000 bytes, so blocks start mid-frame. Returns the stream bytes."""
    window_size = 1 << window_bits
    num_main = NUM_CHARS + (POSITION_SLOTS[window_bits] << 3)
    if e8_filesize:
        data = e8_forward(data, e8_filesize)
    if block_plan is None:
        block_plan, t = [], VERBATIM
        for _ in range(0, len(data), 20000):
            block_plan.append((t, 20000))
            t = ALIGNED if t == VERBATIM else VERBATIM
    w = BitWriter()
    if e8_filesize:
        w.bits(1, 1)
        w.bits(e8_filesize >> 16, 16)
        w.bits(e8_filesize & 0xFFFF, 16)
    else:
        w.bits(0, 1)

    main_prev = [0] * num_main
    length_prev = [0] * NUM_SECONDARY_LENGTHS
    reps = (1, 1, 1)
    pos = 0
    for kind, size in block_plan:
        if pos >= len(data):
            break
        size = len(data) - pos if size is None else min(size, len(data) - pos)
        end = pos + size

        def frame_check(at):
            if at % FRAME == 0 and at != 0:
                w.word_align()

        w.bits(kind, 3)
        w.bits(size >> 8, 16)
        w.bits(size & 0xFF, 8)

        if kind == UNCOMPRESSED:
            w.stored_align()
            w.raw(struct.pack("<III", *reps))
            w.raw(data[pos:end])
            if size & 1:
                w.raw(b"\0")
            pos = end
            continue

        tokens, reps_after = find_matches(data, pos, end, window_size, end, reps)
        main_f = [0] * num_main
        len_f = [0] * NUM_SECONDARY_LENGTHS
        al_f = [0] * 8
        r = reps
        encoded = []
        for tok in tokens:
            if tok[0] == "lit":
                main_f[tok[1]] += 1
                encoded.append(tok)
                continue
            sym, footer, slot, obits, r = match_symbol(tok[1], tok[2], r)
            main_f[sym] += 1
            if footer is not None:
                len_f[footer] += 1
            extra = EXTRA_BITS[slot] if slot >= 3 else 0
            if kind == ALIGNED and extra >= 3:
                al_f[obits & 7] += 1
            encoded.append(("match", tok[1], sym, footer, slot, obits))
        assert r == reps_after
        if e8_filesize:
            main_f[0xE8] += 1  # keeps intel_started set from the first block on
        main = Tree(main_f, 16)
        lengths = Tree(len_f, 16)
        aligned = Tree([f + 1 for f in al_f], 7) if kind == ALIGNED else None

        if kind == ALIGNED:
            for l in aligned.lengths:
                w.bits(l, 3)
        write_lengths(w, main_prev, main.lengths, 0, NUM_CHARS)
        write_lengths(w, main_prev, main.lengths, NUM_CHARS, num_main)
        write_lengths(w, length_prev, lengths.lengths, 0, NUM_SECONDARY_LENGTHS)

        at = pos
        for tok in encoded:
            if tok[0] == "lit":
                main.put(w, tok[1])
                at += 1
            else:
                _, mlen, sym, footer, slot, obits = tok
                main.put(w, sym)
                if footer is not None:
                    lengths.put(w, footer)
                if slot >= 3:
                    extra = EXTRA_BITS[slot]
                    if kind == ALIGNED and extra >= 3:
                        if extra > 3:
                            w.bits(obits >> 3, extra - 3)
                        aligned.put(w, obits & 7)
                    elif extra:
                        w.bits(obits, extra)
                at += mlen
            frame_check(at)
        reps = reps_after
        pos = end
    w.word_align()
    return bytes(w.out)


def test_corpus(size, seed=b"lzx"):
    """Structured, compressible data: code-like words, strings, zero runs, noise,
    E8 bytes followed by plausible call offsets, long repeats."""
    import hashlib
    out = bytearray()
    rnd = hashlib.shake_256(seed).digest(size * 2)
    k = 0
    words = [struct.pack(">I", 0x7C0802A6 + 0x10000 * i) for i in range(24)]
    while len(out) < size:
        choice = rnd[k] % 7
        k += 1
        if choice == 0:
            out += b"".join(words[rnd[k + j] % len(words)] for j in range(8))
        elif choice == 1:
            out += b"Inquisition assessment test string %d\0" % (rnd[k] % 50)
        elif choice == 2:
            out += bytes(rnd[k] % 300)
        elif choice == 3:
            out += rnd[k:k + 1 + rnd[k] % 40]
        elif choice == 4:
            out += b"\xE8" + struct.pack("<i", (rnd[k] << 8) - 20000)
        elif choice == 5 and len(out) > 600:
            back = 1 + (rnd[k] << 2) % (len(out) - 1)
            n = min(3 + rnd[k + 1] % 290, back)
            out += out[len(out) - back:len(out) - back + n]
        else:
            out += bytes([rnd[k]]) * (2 + rnd[k + 1] % 12)
        k += 2
        if k > len(rnd) - 64:
            k = 0
    return bytes(out[:size])
