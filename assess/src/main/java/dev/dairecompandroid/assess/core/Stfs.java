package dev.dairecompandroid.assess.core;

import java.io.IOException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Xbox 360 content packages (CON / LIVE / PIRS): the header, and for STFS packages the
 * file table. A port of the inherited runtime's reader (app/src/main/cpp/warden_stfs.cc),
 * minus reading file contents, which the assessment does not need; test_dai_tools.py
 * holds the two to the same listing. SVOD packages (games on demand) are identified
 * from the header only.
 *
 * Inquisition's first disc carries the game's data as such packages under
 * Content/0000000000000000/45410997/.
 */
public final class Stfs {
    public interface ReadAt {
        byte[] read(long offset, int length) throws IOException;
    }

    public static final class File {
        public final String path;
        public final long size;

        File(String path, long size) {
            this.path = path;
            this.size = size;
        }
    }

    public static final class Package {
        public String magic;
        public int contentType;
        public String titleId, mediaId, displayName;
        public boolean svod;
        public boolean readOnly;
        public long totalBlocks;
        public List<File> files = new ArrayList<File>();
        public String error;  // header read but table not: why

        public String contentTypeName() {
            return Stfs.contentTypeName(contentType);
        }
    }

    public static final class StfsException extends Exception {
        StfsException(String message) {
            super(message);
        }
    }

    public static final int HEADER_READ = 0x1800;
    private static final int BLOCK = 0x1000;
    private static final long LEVEL0 = 170, LEVEL1 = 170 * 170, LEVEL2 = 170L * 170 * 170;
    private static final int MAX_TABLE_BLOCKS = 1024, MAX_DEPTH = 32, ENTRY = 0x40;

    private Stfs() {}

    /** True when these first bytes start a package. */
    public static boolean isPackage(byte[] head) {
        if (head.length < 4) return false;
        String m = new String(head, 0, 4, java.nio.charset.StandardCharsets.ISO_8859_1);
        return m.equals("CON ") || m.equals("LIVE") || m.equals("PIRS");
    }

    /**
     * Reads a package's header and, for a read-only STFS package, its file table. A
     * header that is not a package throws; a table that cannot be read leaves the header
     * fields and sets {@link Package#error}.
     */
    public static Package open(ReadAt in, long size) throws IOException, StfsException {
        if (size < HEADER_READ) throw new StfsException("not an Xbox 360 package (too short)");
        byte[] h = in.read(0, HEADER_READ);
        if (!isPackage(h)) throw new StfsException("not an Xbox 360 package");
        Package p = new Package();
        p.magic = new String(h, 0, 4, java.nio.charset.StandardCharsets.ISO_8859_1);
        long headerSize = be32(h, 0x340);
        p.contentType = (int) be32(h, 0x344);
        p.mediaId = Bytes.hex32(be32(h, 0x354));
        p.titleId = Bytes.hex32(be32(h, 0x360));
        StringBuilder name = new StringBuilder();
        for (int i = 0; i < 0x40; i++) {
            char c = (char) (((h[0x411 + 2 * i] & 0xFF) << 8) | (h[0x412 + 2 * i] & 0xFF));
            if (c == 0) break;
            name.append(c);
        }
        p.displayName = name.toString();
        int vd = 0x379;
        p.readOnly = (h[vd + 2] & 1) != 0;
        int tableBlocks = (h[vd + 3] & 0xFF) | ((h[vd + 4] & 0xFF) << 8);
        long tableBlock = le24(h, vd + 5);
        p.totalBlocks = be32(h, vd + 0x1C);
        p.svod = be32(h, 0x3A9) != 0;
        if (p.svod) {
            p.error = "an SVOD package (as games on demand are): header only";
            return p;
        }
        if (!p.readOnly) {
            p.error = "a writable package (as saves are): header only";
            return p;
        }
        long base = (headerSize + BLOCK - 1) / BLOCK * BLOCK;
        if (headerSize < 0x1000 || headerSize > 0x10000 || base > size) {
            p.error = "damaged (bad header size)";
            return p;
        }
        if (tableBlocks == 0 || tableBlocks > MAX_TABLE_BLOCKS || p.totalBlocks >= LEVEL2) {
            p.error = "damaged (bad volume descriptor)";
            return p;
        }
        try {
            readTable(in, size, base, p, tableBlocks, tableBlock);
        } catch (StfsException e) {
            p.files.clear();
            p.error = e.getMessage();
        }
        return p;
    }

    private static long blockOffset(long base, long index) {
        long block = index;
        long[] levels = {LEVEL0, LEVEL1, LEVEL2};
        for (long level : levels) {
            block += (index + level) / level;
            if (index < level) break;
        }
        return base + (block << 12);
    }

    private static long nextBlock(ReadAt in, long size, long base, long index)
            throws IOException, StfsException {
        long table;
        if (index < LEVEL0) {
            table = 0;
        } else {
            table = (index / LEVEL0) * (LEVEL0 + 1) + index / LEVEL1 + 1;
            if (index >= LEVEL1) table++;
        }
        long at = base + (table << 12) + (index % LEVEL0) * 0x18;
        if (at + 0x18 > size) throw new StfsException("damaged (truncated hash table)");
        return be32(in.read(at + 0x14, 4), 0) & 0xFFFFFF;
    }

    private static void readTable(ReadAt in, long size, long base, Package p, int tableBlocks,
                                  long block) throws IOException, StfsException {
        Map<Integer, String> folderPath = new HashMap<Integer, String>();
        Map<Integer, Integer> folderDepth = new HashMap<Integer, Integer>();
        folderPath.put(0xFFFF, "");
        folderDepth.put(0xFFFF, 0);
        Set<String> seen = new HashSet<String>();
        long total = 0;
        long capacity = Math.min(p.totalBlocks << 12, size - base);
        int index = 0;
        for (int i = 0; i < tableBlocks; i++) {
            if (block >= p.totalBlocks) throw new StfsException("damaged (block out of range)");
            long offset = blockOffset(base, block);
            if (offset + BLOCK > size) throw new StfsException("damaged (truncated)");
            byte[] data = in.read(offset, BLOCK);
            for (int j = 0; j < BLOCK / ENTRY; j++) {
                int e = j * ENTRY;
                if (data[e] == 0) break;
                int flags = data[e + 40] & 0xFF;
                int nameLength = Math.min(flags & 0x3F, 40);
                String name = new String(data, e, nameLength, java.nio.charset.StandardCharsets.ISO_8859_1);
                int parent = ((data[e + 50] & 0xFF) << 8) | (data[e + 51] & 0xFF);
                long length = be32(data, e + 52);
                if (!nameIsSafe(name)) throw new StfsException("contains an unusable file name");
                String folder = folderPath.get(parent);
                if (folder == null) throw new StfsException("damaged (entry before its folder)");
                int depth = folderDepth.get(parent);
                if (depth >= MAX_DEPTH) throw new StfsException("damaged (folders too deep)");
                String path = folder + name;
                if (!seen.add(path.toLowerCase(Locale.ROOT))) {
                    throw new StfsException("damaged (a file listed twice)");
                }
                if ((flags & 0x80) != 0) {
                    folderPath.put(index, path + "/");
                    folderDepth.put(index, depth + 1);
                } else {
                    total += length;
                    if (total > capacity) throw new StfsException("damaged (bad file size)");
                    p.files.add(new File(path, length));
                }
                index++;
            }
            block = nextBlock(in, size, base, block);
        }
    }

    private static boolean nameIsSafe(String name) {
        if (name.isEmpty() || name.equals(".") || name.equals("..")) return false;
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if (c < 32 || "<>:\"/\\|?*".indexOf(c) >= 0) return false;
        }
        char last = name.charAt(name.length() - 1);
        if (last == '.' || last == ' ') return false;
        int dot = name.indexOf('.');
        String stem = (dot >= 0 ? name.substring(0, dot) : name).toUpperCase(Locale.ROOT);
        for (String r : new String[] {"CON", "PRN", "AUX", "NUL"}) {
            if (stem.equals(r)) return false;
        }
        for (String r : new String[] {"CON", "PRN", "AUX", "NUL", "COM", "LPT"}) {
            // and any of them with one digit after it, as the C++ reader refuses
            if (stem.length() == 4 && stem.startsWith(r) && stem.charAt(3) >= '0' && stem.charAt(3) <= '9') {
                return false;
            }
        }
        return true;
    }

    /** Xenia's names for the content types (xcontent.h). */
    public static String contentTypeName(int type) {
        switch (type) {
            case 0x00000001: return "saved game";
            case 0x00000002: return "marketplace content";
            case 0x00000003: return "publisher";
            case 0x00001000: return "Xbox 360 title";
            case 0x00004000: return "installed game";
            case 0x00005000: return "Xbox title";
            case 0x00007000: return "games on demand";
            case 0x00008000: return "storage pack";
            case 0x00009000: return "avatar item";
            case 0x00010000: return "profile";
            case 0x00020000: return "gamer picture";
            case 0x00030000: return "theme";
            case 0x00040000: return "cache file";
            case 0x00050000: return "storage download";
            case 0x00080000: return "game demo";
            case 0x000A0000: return "game title";
            case 0x000B0000: return "installer (title update)";
            case 0x000D0000: return "arcade title";
            default: return "type " + Bytes.hex32(type & 0xFFFFFFFFL);
        }
    }

    private static long be32(byte[] b, int o) {
        return ((b[o] & 0xFFL) << 24) | ((b[o + 1] & 0xFF) << 16) | ((b[o + 2] & 0xFF) << 8) | (b[o + 3] & 0xFF);
    }

    private static long le24(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8) | ((b[o + 2] & 0xFF) << 16);
    }
}
