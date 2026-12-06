package dev.dairecompandroid.assess.core;

import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * The exception handlers of the functions .pdata flags, as the dispatcher finds them:
 * the 8 bytes before a flagged function hold its handler and the handler's data
 * (big-endian). A handler that is a function import's thunk (a type 1 record's address)
 * is named by the catalog; for __C_specific_handler (structured exception handling) the
 * data is a scope table, {count, {begin, end, filter or finally function, target}[count]},
 * a target of 0 marking a __finally; a handler in the image whose data starts with a C++
 * FuncInfo magic is the C++ compiler's, its try blocks counted.
 *
 * What the runtime's exception dispatch has to serve. tools/dai/functions.py's
 * {@code handlers} is the same survey in Python; the tests hold the two together.
 */
public final class Handlers {
    public static final int EXAMPLES = 8;
    private static final String C_SPECIFIC_LIBRARY = "xboxkrnl.exe";
    private static final int C_SPECIFIC_ORDINAL = 0x01A5;

    /** One flagged function, described. */
    public static final class Example {
        public long function, data;
        public String handler;
        public long[][] scopes;  // {begin, end, filter, target}; null when not a scope table
        public long tryBlocks = -1;
    }

    public static final class Census {
        public int withHandler;
        public Map<String, Integer> byHandler = new TreeMap<String, Integer>();
        public int cSpecific, scopes, except, fin, constantFilters, filterFunctions,
                targetsInside, badTables, cxx, other, unreadable;
        public long tryBlocks;
        public List<Example> examples = new ArrayList<Example>();
        public String error;
    }

    private Handlers() {}

    public static Census survey(byte[] image, long base, List<Xex.Import> imports, Catalog catalog) {
        Census c = new Census();
        Functions.Census sections = new Functions.Census();
        try {
            Functions.sections(sections, image);
        } catch (IndexOutOfBoundsException e) {
            c.error = "PE headers run past the image";
            return c;
        }
        if (sections.error != null) {
            c.error = sections.error;
            return c;
        }
        Functions.Section pdata = null;
        for (Functions.Section s : sections.sections) {
            if (s.name.equals(".pdata")) pdata = s;
        }
        if (pdata == null || pdata.address + pdata.size > image.length) {
            c.error = pdata == null ? "no .pdata section" : ".pdata runs past the image";
            return c;
        }
        Map<Long, Xex.Import> thunks = new TreeMap<Long, Xex.Import>();
        for (Xex.Import i : imports) {
            if (!i.variable) thunks.put(i.slot, i);
        }

        // flagged functions, by start, the first entry of each start
        Map<Long, Long> flagged = new TreeMap<Long, Long>();
        for (int i = 0; i < pdata.size / 8; i++) {
            int at = (int) pdata.address + 8 * i;
            long start = be32(image, at);
            long data = be32(image, at + 4);
            if ((data & 0x80000000L) != 0 && !flagged.containsKey(start)) {
                flagged.put(start, start + ((data >>> 8) & 0x3FFFFF) * 4);
            }
        }
        c.withHandler = flagged.size();
        for (Map.Entry<Long, Long> f : flagged.entrySet()) {
            long start = f.getKey(), end = f.getValue();
            long handler = word(image, base, start - 8), data = word(image, base, start - 4);
            if (handler < 0 || data < 0) {
                c.unreadable++;
                continue;
            }
            Xex.Import thunk = thunks.get(handler);
            String label = thunk == null ? "in the image" : catalog.name(thunk.library, thunk.ordinal);
            Integer n = c.byHandler.get(label);
            c.byHandler.put(label, n == null ? 1 : n + 1);
            Example e = new Example();
            e.function = start;
            e.handler = label;
            e.data = data;
            boolean cSpecific = thunk != null && thunk.ordinal == C_SPECIFIC_ORDINAL
                    && thunk.library.equalsIgnoreCase(C_SPECIFIC_LIBRARY);
            if (cSpecific) {
                long count = word(image, base, data);
                if (count < 0 || count > 0x400 || (count > 0 && word(image, base, data + 16 * count) < 0)) {
                    c.badTables++;
                } else {
                    c.cSpecific++;
                    e.scopes = new long[(int) count][];
                    for (int k = 0; k < count; k++) {
                        long[] s = new long[4];
                        for (int j = 0; j < 4; j++) s[j] = word(image, base, data + 4 + 16 * k + 4 * j);
                        e.scopes[k] = s;
                        c.scopes++;
                        if (s[3] == 0) {
                            c.fin++;
                            continue;
                        }
                        c.except++;
                        if (s[2] == 0 || s[2] == 1 || s[2] == 0xFFFFFFFFL) {
                            c.constantFilters++;
                        } else if (Functions.inCode(sections, base, s[2])) {
                            c.filterFunctions++;
                        }
                        if (s[3] >= start && s[3] < end) c.targetsInside++;
                    }
                }
            } else if (thunk == null && isCxxMagic(word(image, base, data))) {
                c.cxx++;
                long tries = word(image, base, data + 12);
                e.tryBlocks = Math.max(tries, 0);
                c.tryBlocks += e.tryBlocks;
            } else {
                c.other++;
            }
            if (c.examples.size() < EXAMPLES) c.examples.add(e);
        }
        return c;
    }

    /** The counts as one line, the same order the tests compare. */
    public static String line(Census c) {
        StringBuilder b = new StringBuilder();
        b.append(c.withHandler);
        for (Map.Entry<String, Integer> e : c.byHandler.entrySet()) {
            b.append(';').append(e.getKey()).append('=').append(e.getValue());
        }
        long[] counts = {c.cSpecific, c.scopes, c.except, c.fin, c.constantFilters, c.filterFunctions,
                c.targetsInside, c.badTables, c.cxx, c.tryBlocks, c.other, c.unreadable};
        for (long v : counts) b.append(';').append(v);
        return b.toString();
    }

    /** Sums another executable's census into this one (the whole game's). */
    public static void add(Census into, Census c) {
        into.withHandler += c.withHandler;
        for (Map.Entry<String, Integer> e : c.byHandler.entrySet()) {
            Integer n = into.byHandler.get(e.getKey());
            into.byHandler.put(e.getKey(), (n == null ? 0 : n) + e.getValue());
        }
        into.cSpecific += c.cSpecific;
        into.scopes += c.scopes;
        into.except += c.except;
        into.fin += c.fin;
        into.constantFilters += c.constantFilters;
        into.filterFunctions += c.filterFunctions;
        into.targetsInside += c.targetsInside;
        into.badTables += c.badTables;
        into.cxx += c.cxx;
        into.tryBlocks += c.tryBlocks;
        into.other += c.other;
        into.unreadable += c.unreadable;
    }

    private static boolean isCxxMagic(long v) {
        return v == 0x19930520L || v == 0x19930521L || v == 0x19930522L;
    }

    /** The big-endian word at a guest address, or -1 outside the image. */
    private static long word(byte[] image, long base, long address) {
        long off = address - base;
        if (off < 0 || off + 4 > image.length) return -1;
        return be32(image, (int) off);
    }

    private static long be32(byte[] b, int at) {
        return ((b[at] & 0xFFL) << 24) | ((b[at + 1] & 0xFFL) << 16) | ((b[at + 2] & 0xFFL) << 8)
                | (b[at + 3] & 0xFFL);
    }
}
