package dev.dairecompandroid.assess.core;

import java.io.IOException;

/**
 * An LZX decoder for XEX "normal" compression, so the app can read an executable on the
 * phone without native code.
 *
 * The format is the one libmspack's lzxd reads for XEX (and XenonRecomp through it):
 * bits MSB-first from 16-bit little-endian words; a 1-bit E8 header; 32 KB output
 * frames with the bit stream realigned to a word at each frame's end; verbatim,
 * aligned-offset and uncompressed blocks; code lengths sent as deltas through a
 * pretree. Held to libmspack by the tests: tools/dai/test_dai_tools.py makes streams
 * that libmspack decodes back to their input, and this must do the same
 * (assess/src/test/.../CoreSelfTest.java).
 */
public final class Lzx {
    private static final int FRAME = 32768;
    private static final int NUM_CHARS = 256;
    private static final int MIN_MATCH = 2;
    private static final int NUM_PRIMARY_LENGTHS = 7;
    private static final int NUM_SECONDARY_LENGTHS = 249;
    private static final int VERBATIM = 1, ALIGNED = 2, UNCOMPRESSED = 3;

    private static final int[] EXTRA_BITS = new int[290];
    private static final int[] POSITION_BASE = new int[290];

    static {
        for (int i = 0; i < 290; i++) {
            EXTRA_BITS[i] = i < 4 ? 0 : Math.min(17, i / 2 - 1);
        }
        for (int i = 1; i < 290; i++) {
            POSITION_BASE[i] = POSITION_BASE[i - 1] + (1 << EXTRA_BITS[i - 1]);
        }
    }

    public static final class LzxException extends IOException {
        LzxException(String message) {
            super("LZX: " + message);
        }
    }

    /** A canonical Huffman code, decoded through one direct lookup table. */
    private static final class Huffman {
        final int[] lengths;
        int maxBits;
        int[] table;  // index: next maxBits bits; value: (symbol << 5) | length
        boolean empty;

        Huffman(int symbols) {
            lengths = new int[symbols];
        }

        void build(String name, boolean mayBeEmpty) throws LzxException {
            maxBits = 0;
            for (int l : lengths) {
                maxBits = Math.max(maxBits, l);
            }
            if (maxBits == 0) {
                if (!mayBeEmpty) {
                    throw new LzxException(name + " tree is empty");
                }
                empty = true;
                table = null;
                return;
            }
            empty = false;
            if (maxBits > 16) {
                throw new LzxException(name + " code longer than 16 bits");
            }
            table = new int[1 << maxBits];
            int code = 0;
            int filled = 0;
            for (int length = 1; length <= maxBits; length++) {
                for (int symbol = 0; symbol < lengths.length; symbol++) {
                    if (lengths[symbol] != length) {
                        continue;
                    }
                    int span = 1 << (maxBits - length);
                    int start = code << (maxBits - length);
                    if (start + span > table.length) {
                        throw new LzxException(name + " code is over-subscribed");
                    }
                    int value = (symbol << 5) | length;
                    for (int i = 0; i < span; i++) {
                        table[start + i] = value;
                    }
                    filled += span;
                    code++;
                }
                code <<= 1;
            }
            if (filled != table.length) {
                throw new LzxException(name + " code is incomplete");
            }
        }
    }

    // Input.
    private final byte[] in;
    private final int inEnd;
    private int inPos;
    private long bitBuffer;
    private int bitsLeft;
    private int zeroWordsFed;

    // State that lasts the whole stream.
    private final byte[] window;
    private final int windowSize;
    private final int numMainSymbols;
    private final Huffman pretree = new Huffman(20);
    private final Huffman main;
    private final Huffman length = new Huffman(NUM_SECONDARY_LENGTHS);
    private final Huffman aligned = new Huffman(8);
    private int r0 = 1, r1 = 1, r2 = 1;
    private boolean headerRead;
    private int intelFileSize;
    private boolean intelStarted;
    private int blockType;
    private int blockLength;
    private int blockRemaining;

    private Lzx(byte[] in, int inLength, int windowSize) throws LzxException {
        int windowBits = Integer.numberOfTrailingZeros(windowSize);
        if (Integer.bitCount(windowSize) != 1 || windowBits < 15 || windowBits > 21) {
            throw new LzxException("unsupported window size 0x" + Integer.toHexString(windowSize));
        }
        int[] slots = {30, 32, 34, 36, 38, 42, 50};
        this.in = in;
        this.inEnd = inLength;
        this.windowSize = windowSize;
        this.window = new byte[windowSize];
        this.numMainSymbols = NUM_CHARS + (slots[windowBits - 15] << 3);
        this.main = new Huffman(numMainSymbols);
    }

    /** Decodes {@code inLength} bytes of {@code in} to exactly {@code outLength} bytes. */
    public static byte[] decompress(byte[] in, int inLength, int outLength, int windowSize)
            throws LzxException {
        Lzx lzx = new Lzx(in, inLength, windowSize);
        byte[] out = new byte[outLength];
        lzx.run(out);
        return out;
    }

    // ------------------------------------------------------------------ bits

    private void ensure(int n) throws LzxException {
        while (bitsLeft < n) {
            int word;
            if (inPos + 1 < inEnd) {
                word = (in[inPos] & 0xFF) | ((in[inPos + 1] & 0xFF) << 8);
                inPos += 2;
            } else {
                // Past the end: a decoder may look ahead a little, never read real data.
                if (++zeroWordsFed > 2) {
                    throw new LzxException("input ran out");
                }
                word = 0;
            }
            bitBuffer = (bitBuffer << 16) | word;
            bitsLeft += 16;
        }
    }

    private int peek(int n) {
        return (int) ((bitBuffer >>> (bitsLeft - n)) & ((1L << n) - 1));
    }

    private void remove(int n) {
        bitsLeft -= n;
        bitBuffer &= (1L << bitsLeft) - 1;
    }

    private int bits(int n) throws LzxException {
        if (n == 0) {
            return 0;
        }
        ensure(n);
        int v = peek(n);
        remove(n);
        return v;
    }

    private int symbol(Huffman h) throws LzxException {
        ensure(16);
        int entry = h.table[peek(h.maxBits)];
        remove(entry & 31);
        return entry >>> 5;
    }

    private int rawByte() throws LzxException {
        if (inPos >= inEnd) {
            throw new LzxException("input ran out in an uncompressed block");
        }
        return in[inPos++] & 0xFF;
    }

    // ------------------------------------------------------------------ blocks

    private void readLengths(int[] lengths, int first, int last) throws LzxException {
        for (int i = 0; i < 20; i++) {
            pretree.lengths[i] = bits(4);
        }
        pretree.build("pretree", false);
        int x = first;
        while (x < last) {
            int z = symbol(pretree);
            if (z == 17) {
                int run = bits(4) + 4;
                x = fill(lengths, x, last, run, 0);
            } else if (z == 18) {
                int run = bits(5) + 20;
                x = fill(lengths, x, last, run, 0);
            } else if (z == 19) {
                int run = bits(1) + 4;
                int delta = symbol(pretree);
                int value = lengths[x] - delta;
                if (value < 0) {
                    value += 17;
                }
                x = fill(lengths, x, last, run, value);
            } else {
                int value = lengths[x] - z;
                if (value < 0) {
                    value += 17;
                }
                lengths[x++] = value;
            }
        }
    }

    private static int fill(int[] lengths, int x, int last, int run, int value)
            throws LzxException {
        if (x + run > last) {
            throw new LzxException("code length run past the end of its tree");
        }
        for (int i = 0; i < run; i++) {
            lengths[x + i] = value;
        }
        return x + run;
    }

    private void startBlock() throws LzxException {
        if (blockType == UNCOMPRESSED && (blockLength & 1) != 0) {
            rawByte();  // an odd-sized stored block is padded to a word
        }
        blockType = bits(3);
        int high = bits(16);
        int low = bits(8);
        blockRemaining = blockLength = (high << 8) | low;
        switch (blockType) {
            case ALIGNED:
                for (int i = 0; i < 8; i++) {
                    aligned.lengths[i] = bits(3);
                }
                aligned.build("aligned", false);
                // fall through: the rest of the header is a verbatim block's
            case VERBATIM:
                readLengths(main.lengths, 0, NUM_CHARS);
                readLengths(main.lengths, NUM_CHARS, numMainSymbols);
                main.build("main", false);
                if (main.lengths[0xE8] != 0) {
                    intelStarted = true;
                }
                readLengths(length.lengths, 0, NUM_SECONDARY_LENGTHS);
                length.build("length", true);
                break;
            case UNCOMPRESSED:
                intelStarted = true;
                // Align to the byte stream: drop the partial word, or a whole word.
                if (bitsLeft == 0) {
                    ensure(16);
                }
                bitsLeft = 0;
                bitBuffer = 0;
                r0 = rawLe32();
                r1 = rawLe32();
                r2 = rawLe32();
                break;
            default:
                throw new LzxException("bad block type " + blockType);
        }
    }

    private int rawLe32() throws LzxException {
        return rawByte() | (rawByte() << 8) | (rawByte() << 16) | (rawByte() << 24);
    }

    // ------------------------------------------------------------------ frames

    private void run(byte[] out) throws LzxException {
        int windowPos = 0;
        long produced = 0;  // bytes of output before the current frame
        int frameIndex = 0;
        while (produced < out.length) {
            if (!headerRead) {
                if (bits(1) == 1) {
                    int high = bits(16);
                    int low = bits(16);
                    intelFileSize = (high << 16) | low;
                }
                headerRead = true;
            }
            int frameSize = (int) Math.min(FRAME, out.length - produced);
            int framePos = windowPos;
            int todo = frameSize;
            while (todo > 0) {
                if (blockRemaining == 0) {
                    startBlock();
                }
                int run = Math.min(blockRemaining, todo);
                todo -= run;
                blockRemaining -= run;
                if (blockType == UNCOMPRESSED) {
                    if (inPos + run > inEnd) {
                        throw new LzxException("input ran out in an uncompressed block");
                    }
                    System.arraycopy(in, inPos, window, windowPos, run);
                    inPos += run;
                    windowPos += run;
                    continue;
                }
                while (run > 0) {
                    int element = symbol(main);
                    if (element < NUM_CHARS) {
                        window[windowPos++] = (byte) element;
                        run--;
                        continue;
                    }
                    element -= NUM_CHARS;
                    int matchLength = element & NUM_PRIMARY_LENGTHS;
                    if (matchLength == NUM_PRIMARY_LENGTHS) {
                        if (length.empty) {
                            throw new LzxException("length symbol needed, but the tree is empty");
                        }
                        matchLength += symbol(length);
                    }
                    matchLength += MIN_MATCH;

                    int slot = element >>> 3;
                    int offset;
                    if (slot == 0) {
                        offset = r0;
                    } else if (slot == 1) {
                        offset = r1;
                        r1 = r0;
                        r0 = offset;
                    } else if (slot == 2) {
                        offset = r2;
                        r2 = r0;
                        r0 = offset;
                    } else {
                        int extra = slot >= 36 ? 17 : EXTRA_BITS[slot];
                        offset = POSITION_BASE[slot] - 2;
                        if (extra >= 3 && blockType == ALIGNED) {
                            if (extra > 3) {
                                offset += bits(extra - 3) << 3;
                            }
                            offset += symbol(aligned);
                        } else if (extra > 0) {
                            offset += bits(extra);
                        }
                        r2 = r1;
                        r1 = r0;
                        r0 = offset;
                    }

                    if (windowPos + matchLength > windowSize) {
                        throw new LzxException("match runs over the window's end");
                    }
                    long decoded = produced + (windowPos - framePos);
                    if (offset <= 0 || offset > decoded || offset > windowSize) {
                        throw new LzxException("match offset " + offset + " outside the data");
                    }
                    int from = windowPos - offset;
                    if (from < 0) {
                        from += windowSize;  // the match starts in the wrapped window
                    }
                    for (int i = 0; i < matchLength; i++) {
                        window[windowPos++] = window[from];
                        from = (from + 1 == windowSize) ? 0 : from + 1;
                    }
                    run -= matchLength;
                }
                if (run < 0) {
                    // A match ran past this run: it ate into the rest of the block.
                    if (-run > blockRemaining) {
                        throw new LzxException("match ran past the end of its block");
                    }
                    blockRemaining += run;
                }
            }
            if (windowPos - framePos != frameSize) {
                throw new LzxException("frame decoded to " + (windowPos - framePos)
                        + " bytes, not " + frameSize);
            }
            // Realign to a 16-bit word at the frame's end.
            if (bitsLeft > 0) {
                ensure(16);
            }
            if ((bitsLeft & 15) != 0) {
                remove(bitsLeft & 15);
            }

            int at = (int) produced;
            System.arraycopy(window, framePos, out, at, frameSize);
            if (intelStarted && intelFileSize != 0 && frameIndex < 32768 && frameSize > 10) {
                untranslateE8(out, at, frameSize, intelFileSize);
            }
            produced += frameSize;
            frameIndex++;
            if (windowPos == windowSize) {
                windowPos = 0;
            }
        }
    }

    /** Undo the E8 (x86 CALL) translation in one output frame. */
    private static void untranslateE8(byte[] data, int start, int size, int fileSize) {
        int end = start + size - 10;
        int curPos = start;
        int i = start;
        while (i < end) {
            if ((data[i++] & 0xFF) != 0xE8) {
                curPos++;
                continue;
            }
            int absolute = Bytes.le32(data, i);
            if (absolute >= -curPos && absolute < fileSize) {
                int relative = absolute >= 0 ? absolute - curPos : absolute + fileSize;
                Bytes.putLe32(data, i, relative);
            }
            i += 4;
            curPos += 5;
        }
    }
}
