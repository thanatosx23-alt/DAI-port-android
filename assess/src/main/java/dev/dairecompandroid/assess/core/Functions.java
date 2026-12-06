package dev.dairecompandroid.assess.core;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * How many functions an executable's image holds, counted the way XenonRecomp starts
 * (XenonRecomp/recompiler.cpp): every entry of the .pdata section (the exception table:
 * a start address and a length in instructions for each function), then every target of
 * a {@code bl} in a code section that no .pdata function covers, which it adds by
 * analysis. The second number is where a function map needs the most hand work.
 *
 * The image is the loaded one ({@link Xex.Image#data}): PE headers little-endian at its
 * start, sections at their virtual addresses, instructions and .pdata big-endian.
 * tools/dai/functions.py is the same count in Python; the tests hold the two together.
 */
public final class Functions {
    public static final class Section {
        public final String name;
        public final long address, size;
        public final boolean code;

        Section(String name, long address, long size, boolean code) {
            this.name = name;
            this.address = address;
            this.size = size;
            this.code = code;
        }
    }

    public static final class Census {
        public List<Section> sections = new ArrayList<Section>();
        public int pdataEntries;      // entries in .pdata
        public int functions;         // distinct start addresses among them
        public int withHandler;       // entries with the exception-handler flag
        public long functionBytes;    // bytes the distinct functions span (union)
        public long codeBytes;        // bytes in code sections
        public long largest;          // the longest function, in bytes
        public int callTargets;       // distinct bl targets in code outside every function
        public String error;          // why nothing was counted
    }

    private static final int SCN_CNT_CODE = 0x20;

    private Functions() {}

    public static Census count(byte[] image, long base) {
        Census c = new Census();
        try {
            sections(c, image);
        } catch (IndexOutOfBoundsException e) {
            c.error = "PE headers run past the image";
            return c;
        }
        if (c.error != null) return c;
        Section pdata = null;
        for (Section s : c.sections) {
            if (s.name.equals(".pdata")) pdata = s;
            if (s.code) c.codeBytes += s.size;
        }
        if (pdata == null) {
            c.error = "no .pdata section";
            return c;
        }
        if (pdata.address + pdata.size > image.length) {
            c.error = ".pdata runs past the image";
            return c;
        }

        // .pdata: {BeginAddress, Data}; Data's low 8 bits the prolog length, the next 22
        // the function length in instructions, then the 32-bit and exception flags.
        int n = (int) (pdata.size / 8);
        long[] begin = new long[n];
        long[] end = new long[n];
        int used = 0;
        for (int i = 0; i < n; i++) {
            int at = (int) pdata.address + 8 * i;
            long start = be32(image, at);
            long data = be32(image, at + 4);
            if (start == 0 && data == 0) continue;  // padding at the section's end
            c.pdataEntries++;
            if ((data & 0x80000000L) != 0) c.withHandler++;
            long length = ((data >>> 8) & 0x3FFFFF) * 4;
            begin[used] = start;
            end[used] = start + length;
            used++;
            c.largest = Math.max(c.largest, length);
        }
        // sort by start, keeping each start's end with it
        long[][] pairs = new long[used][];
        for (int i = 0; i < used; i++) pairs[i] = new long[] {begin[i], end[i]};
        Arrays.sort(pairs, new java.util.Comparator<long[]>() {
            @Override
            public int compare(long[] x, long[] y) {
                int k = Long.compare(x[0], y[0]);
                return k != 0 ? k : Long.compare(y[1], x[1]);
            }
        });
        // merged spans: distinct functions, the bytes they cover, a lookup for bl targets
        List<long[]> spans = new ArrayList<long[]>();
        long lastStart = -1;
        for (long[] p : pairs) {
            if (p[0] != lastStart) c.functions++;
            lastStart = p[0];
            long[] top = spans.isEmpty() ? null : spans.get(spans.size() - 1);
            if (top != null && p[0] <= top[1]) {
                top[1] = Math.max(top[1], p[1]);
            } else {
                spans.add(new long[] {p[0], p[1]});
            }
        }
        long[] spanStart = new long[spans.size()];
        long[] spanEnd = new long[spans.size()];
        for (int i = 0; i < spans.size(); i++) {
            spanStart[i] = spans.get(i)[0];
            spanEnd[i] = spans.get(i)[1];
            c.functionBytes += spanEnd[i] - spanStart[i];
        }

        Set<Long> targets = new HashSet<Long>();
        for (Section s : c.sections) {
            if (!s.code) continue;
            long stop = Math.min(s.address + s.size, image.length) & ~3L;
            for (long off = s.address; off + 4 <= stop; off += 4) {
                long insn = be32(image, (int) off);
                if ((insn >>> 26) != 18 || (insn & 1) == 0) continue;  // b with LK: bl
                long disp = insn & 0x03FFFFFC;
                if ((disp & 0x02000000) != 0) disp -= 0x04000000;
                long target = base + off + disp;
                if (!inCode(c, base, target) || covered(spanStart, spanEnd, target)) continue;
                targets.add(target);
            }
        }
        c.callTargets = targets.size();
        return c;
    }

    private static void sections(Census c, byte[] image) {
        if (image.length < 0x40 || image[0] != 'M' || image[1] != 'Z') {
            c.error = "no PE image (no MZ header)";
            return;
        }
        int pe = (int) le32(image, 0x3C);
        if (pe < 0x40 || pe + 24 > image.length || image[pe] != 'P' || image[pe + 1] != 'E'
                || image[pe + 2] != 0 || image[pe + 3] != 0) {
            c.error = "no PE header";
            return;
        }
        int count = le16(image, pe + 6);
        int optional = le16(image, pe + 20);
        int table = pe + 24 + optional;
        if (count > 96) {
            c.error = "implausible section count " + count;
            return;
        }
        for (int i = 0; i < count; i++) {
            int h = table + 40 * i;
            int len = 0;
            while (len < 8 && image[h + len] != 0) len++;
            String name = new String(image, h, len, java.nio.charset.StandardCharsets.ISO_8859_1);
            long size = le32(image, h + 8);
            long address = le32(image, h + 12);
            long flags = le32(image, h + 36);
            c.sections.add(new Section(name, address, size, (flags & SCN_CNT_CODE) != 0));
        }
    }

    private static boolean inCode(Census c, long base, long target) {
        for (Section s : c.sections) {
            if (s.code && target >= base + s.address && target < base + s.address + s.size) return true;
        }
        return false;
    }

    private static boolean covered(long[] start, long[] end, long target) {
        int i = Arrays.binarySearch(start, target);
        if (i >= 0) return true;
        i = -i - 2;  // the last span starting before the target
        return i >= 0 && target < end[i];
    }

    private static long be32(byte[] b, int o) {
        return ((b[o] & 0xFFL) << 24) | ((b[o + 1] & 0xFF) << 16) | ((b[o + 2] & 0xFF) << 8) | (b[o + 3] & 0xFF);
    }

    private static long le32(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8) | ((b[o + 2] & 0xFF) << 16) | ((b[o + 3] & 0xFFL) << 24);
    }

    private static int le16(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8);
    }
}
