package dev.dairecompandroid.assess.core;

/** Big- and little-endian field access. XEX2 is big-endian; XDVDFS and LZX little. */
public final class Bytes {
    private Bytes() {}

    public static int be32(byte[] b, int o) {
        return ((b[o] & 0xFF) << 24) | ((b[o + 1] & 0xFF) << 16) | ((b[o + 2] & 0xFF) << 8)
                | (b[o + 3] & 0xFF);
    }

    public static long ube32(byte[] b, int o) {
        return be32(b, o) & 0xFFFFFFFFL;
    }

    public static int be16(byte[] b, int o) {
        return ((b[o] & 0xFF) << 8) | (b[o + 1] & 0xFF);
    }

    public static int le32(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8) | ((b[o + 2] & 0xFF) << 16)
                | ((b[o + 3] & 0xFF) << 24);
    }

    public static int le16(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8);
    }

    public static void putLe32(byte[] b, int o, int v) {
        b[o] = (byte) v;
        b[o + 1] = (byte) (v >>> 8);
        b[o + 2] = (byte) (v >>> 16);
        b[o + 3] = (byte) (v >>> 24);
    }

    public static String hex32(long v) {
        return String.format(java.util.Locale.ROOT, "%08X", v & 0xFFFFFFFFL);
    }

    /** An XEX version dword: major 4 bits, minor 4, build 16, qfe 8. */
    public static String version(int v) {
        return ((v >>> 28) & 0xF) + "." + ((v >>> 24) & 0xF) + "." + ((v >>> 8) & 0xFFFF) + "."
                + (v & 0xFF);
    }

    public static String cString(byte[] b, int o, int max) {
        int end = o;
        while (end < o + max && end < b.length && b[end] != 0) {
            end++;
        }
        return new String(b, o, end - o, java.nio.charset.StandardCharsets.US_ASCII);
    }

    public static String size(long bytes) {
        if (bytes >= 1L << 30) {
            return String.format(java.util.Locale.ROOT, "%.2f GiB", bytes / 1073741824.0);
        }
        if (bytes >= 1L << 20) {
            return String.format(java.util.Locale.ROOT, "%.1f MiB", bytes / 1048576.0);
        }
        if (bytes >= 1L << 10) {
            return String.format(java.util.Locale.ROOT, "%.1f KiB", bytes / 1024.0);
        }
        return bytes + " B";
    }
}
