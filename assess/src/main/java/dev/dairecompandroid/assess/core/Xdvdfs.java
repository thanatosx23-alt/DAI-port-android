package dev.dairecompandroid.assess.core;

import java.io.FileNotFoundException;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * Read-only view of the game partition of an Xbox 360 disc image (XGD2/XGD3), a port of
 * tools/dao_iso.py's reader, which upstream has checked against real discs.
 */
public final class Xdvdfs {
    public static final int SECTOR = 2048;
    public static final int ATTR_DIRECTORY = 0x10;
    private static final byte[] MAGIC = "MICROSOFT*XBOX*MEDIA".getBytes(
            java.nio.charset.StandardCharsets.US_ASCII);
    /** Known game-partition base offsets: raw, ISO9660-ish, XGD2, XGD3 variants. */
    private static final long[] PARTITION_OFFSETS = {0x0L, 0x10000L, 0xFD90000L, 0x18300000L,
            0x2080000L};

    public static final class Entry {
        public final String name;
        public final long sector;
        public final long size;
        public final int attributes;

        Entry(String name, long sector, long size, int attributes) {
            this.name = name;
            this.sector = sector;
            this.size = size;
            this.attributes = attributes;
        }

        public boolean isDirectory() {
            return (attributes & ATTR_DIRECTORY) != 0;
        }
    }

    /** A file, by its full '/'-separated path. */
    public static final class FileEntry {
        public final String path;
        public final long size;

        FileEntry(String path, long size) {
            this.path = path;
            this.size = size;
        }
    }

    private final Source source;
    private final long base;
    private final long rootSector;
    private final long rootSize;

    private Xdvdfs(Source source, long base, long rootSector, long rootSize) {
        this.source = source;
        this.base = base;
        this.rootSector = rootSector;
        this.rootSize = rootSize;
    }

    /** Null when the source holds no XDVDFS volume at any known offset. */
    public static Xdvdfs open(Source source) throws IOException {
        long size = source.size();
        byte[] magic = new byte[MAGIC.length + 8];
        for (long offset : PARTITION_OFFSETS) {
            if (offset + 0x10000 + magic.length > size) {
                continue;
            }
            source.readFully(offset + 0x10000, magic, 0, magic.length);
            if (Arrays.equals(Arrays.copyOf(magic, MAGIC.length), MAGIC)) {
                long sector = Bytes.le32(magic, MAGIC.length) & 0xFFFFFFFFL;
                long rootSize = Bytes.le32(magic, MAGIC.length + 4) & 0xFFFFFFFFL;
                return new Xdvdfs(source, offset, sector, rootSize);
            }
        }
        return null;
    }

    public long base() {
        return base;
    }

    /** One directory table: a binary tree of entries addressed in 4-byte units. */
    public List<Entry> readDirectory(long sector, long size) throws IOException {
        if (size <= 0 || size > 64L << 20) {
            return Collections.emptyList();
        }
        byte[] data = source.read(base + sector * SECTOR, (int) size);
        List<Entry> out = new ArrayList<Entry>();
        Set<Integer> seen = new HashSet<Integer>();
        ArrayList<Integer> stack = new ArrayList<Integer>();
        stack.add(0);
        while (!stack.isEmpty()) {
            int p = stack.remove(stack.size() - 1);
            if (seen.contains(p) || p >= data.length - 14) {
                continue;
            }
            seen.add(p);
            int left = Bytes.le16(data, p);
            int right = Bytes.le16(data, p + 2);
            if (left == 0xFFFF && right == 0xFFFF) {
                continue;
            }
            long start = Bytes.le32(data, p + 4) & 0xFFFFFFFFL;
            long fileSize = Bytes.le32(data, p + 8) & 0xFFFFFFFFL;
            int attributes = data[p + 12] & 0xFF;
            int nameLength = data[p + 13] & 0xFF;
            if (p + 14 + nameLength <= data.length && nameLength > 0) {
                String name = new String(data, p + 14, nameLength,
                        java.nio.charset.StandardCharsets.US_ASCII);
                out.add(new Entry(name, start, fileSize, attributes));
            }
            if (left != 0) {
                stack.add(left * 4);
            }
            if (right != 0) {
                stack.add(right * 4);
            }
        }
        Collections.sort(out, new Comparator<Entry>() {
            @Override
            public int compare(Entry a, Entry b) {
                return a.name.compareToIgnoreCase(b.name);
            }
        });
        return out;
    }

    public List<Entry> root() throws IOException {
        return readDirectory(rootSector, rootSize);
    }

    /** Resolve a path case-insensitively, as the console does; null if absent. */
    /** Random access inside one file, for the package reader. */
    public Stfs.ReadAt reader(String path) throws IOException {
        final Entry e = resolve(path);
        if (e == null || e.isDirectory()) {
            throw new FileNotFoundException(path);
        }
        final long start = base + e.sector * SECTOR;
        final long size = e.size;
        return new Stfs.ReadAt() {
            @Override
            public byte[] read(long offset, int length) throws IOException {
                if (offset < 0 || length < 0 || offset + length > size) {
                    throw new IOException("read past the end of " + e.name);
                }
                return source.read(start + offset, length);
            }
        };
    }

    public Entry resolve(String path) throws IOException {
        String[] parts = path.replace('\\', '/').split("/");
        long sector = rootSector;
        long size = rootSize;
        Entry entry = new Entry("", sector, size, ATTR_DIRECTORY);
        List<String> clean = new ArrayList<String>();
        for (String part : parts) {
            if (!part.isEmpty()) {
                clean.add(part);
            }
        }
        for (int i = 0; i < clean.size(); i++) {
            Entry match = null;
            for (Entry e : readDirectory(sector, size)) {
                if (e.name.equalsIgnoreCase(clean.get(i))) {
                    match = e;
                    break;
                }
            }
            if (match == null) {
                return null;
            }
            entry = match;
            if (match.isDirectory()) {
                sector = match.sector;
                size = match.size;
            } else if (i != clean.size() - 1) {
                return null;
            }
        }
        return entry;
    }

    public List<Entry> list(String path) throws IOException {
        Entry e = path.isEmpty() ? new Entry("", rootSector, rootSize, ATTR_DIRECTORY)
                : resolve(path);
        if (e == null || !e.isDirectory()) {
            return null;
        }
        return readDirectory(e.sector, e.size);
    }

    /** The first {@code limit} bytes of a file (all of it when limit is 0). */
    public byte[] readFile(String path, long limit) throws IOException {
        Entry e = resolve(path);
        if (e == null || e.isDirectory()) {
            throw new FileNotFoundException(path);
        }
        long n = limit > 0 ? Math.min(limit, e.size) : e.size;
        if (n > Integer.MAX_VALUE - 8) {
            throw new IOException(path + " is too large to read whole");
        }
        return source.read(base + e.sector * SECTOR, (int) n);
    }

    /** Every file on the disc, depth first. */
    public List<FileEntry> walk() throws IOException {
        List<FileEntry> out = new ArrayList<FileEntry>();
        walk("", rootSector, rootSize, out, 0);
        return out;
    }

    private void walk(String prefix, long sector, long size, List<FileEntry> out, int depth)
            throws IOException {
        if (depth > 32) {
            return;  // a malformed disc with a directory loop
        }
        for (Entry e : readDirectory(sector, size)) {
            String path = prefix.isEmpty() ? e.name : prefix + "/" + e.name;
            if (e.isDirectory()) {
                walk(path, e.sector, e.size, out, depth + 1);
            } else {
                out.add(new FileEntry(path, e.size));
            }
        }
    }
}
