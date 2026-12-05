package dev.dairecompandroid.assess.core;

import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import javax.crypto.Cipher;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * An Xbox 360 executable (XEX2): its headers, which need no key, and its image, which
 * is decrypted and decompressed the way the app's native loader (warden_xex.cc) and
 * XenonRecomp do it. The same steps as tools/dai/xexlib.py, on the phone.
 */
public final class Xex {
    public static final int HEADER_FILE_FORMAT = 0x000003FF;
    public static final int HEADER_ENTRY_POINT = 0x00010100;
    public static final int HEADER_IMAGE_BASE = 0x00010201;
    public static final int HEADER_IMPORT_LIBRARIES = 0x000103FF;
    public static final int HEADER_ORIGINAL_PE_NAME = 0x000183FF;
    public static final int HEADER_STATIC_LIBRARIES = 0x000200FF;
    public static final int HEADER_TLS = 0x00020104;
    public static final int HEADER_STACK_SIZE = 0x00020200;
    public static final int HEADER_SYSTEM_FLAGS = 0x00030000;
    public static final int HEADER_EXECUTION = 0x00040006;

    private static final byte[] RETAIL_KEY = {(byte) 0x20, (byte) 0xB1, (byte) 0x85, (byte) 0xA5,
            (byte) 0x9D, (byte) 0x28, (byte) 0xFD, (byte) 0xC3, (byte) 0x40, (byte) 0x58,
            (byte) 0x3F, (byte) 0xBB, (byte) 0x08, (byte) 0x96, (byte) 0xBF, (byte) 0x91};

    public static final Map<Integer, String> HEADER_NAMES = new LinkedHashMap<Integer, String>();

    static {
        Object[][] names = {
                {0x000002FF, "resource info"}, {0x000003FF, "file format info"},
                {0x00000405, "delta patch descriptor"}, {0x000080FF, "base reference"},
                {0x00010001, "bounding path"}, {0x00010100, "entry point"},
                {0x00010201, "image base address"}, {0x000103FF, "import libraries"},
                {0x00018002, "checksum / timestamp"}, {0x00018102, "enabled for callcap"},
                {0x00018200, "enabled for fastcap"}, {0x000183FF, "original PE name"},
                {0x000200FF, "static libraries"}, {0x00020104, "TLS info"},
                {0x00020200, "default stack size"}, {0x00020301, "default filesystem cache size"},
                {0x00020401, "default heap size"}, {0x00028002, "page heap size and flags"},
                {0x00030000, "system flags"}, {0x00030100, "system flags 32"},
                {0x00030200, "system flags 64"}, {0x00040006, "execution info"},
                {0x00040201, "title workspace size"}, {0x00040310, "game ratings"},
                {0x00040404, "LAN key"}, {0x000405FF, "Xbox 360 logo"},
                {0x000406FF, "multidisc media IDs"}, {0x000407FF, "alternate title IDs"},
                {0x00040801, "additional title memory"}, {0x00E10402, "exports by name"},
        };
        for (Object[] n : names) {
            HEADER_NAMES.put((Integer) n[0], (String) n[1]);
        }
    }

    public static String encryptionName(int type) {
        return type == 0 ? "none" : type == 1 ? "normal (AES-128-CBC)" : "unknown (" + type + ")";
    }

    public static String compressionName(int type) {
        switch (type) {
            case 0: return "none";
            case 1: return "basic (block list)";
            case 2: return "normal (LZX)";
            case 3: return "delta patch";
            default: return "unknown (" + type + ")";
        }
    }

    public static final class XexException extends Exception {
        public XexException(String message) {
            super(message);
        }
    }

    public static final class Library {
        public String name;
        public String version;
        public String minVersion;
        public int records;
        public int[] slots;
    }

    public static final class StaticLibrary {
        public String name;
        public String version;
    }

    public static final class Import {
        public final String library;
        public final int ordinal;
        public final boolean variable;
        public final long slot;
        public String name;

        Import(String library, int ordinal, boolean variable, long slot) {
            this.library = library;
            this.ordinal = ordinal;
            this.variable = variable;
            this.slot = slot;
        }
    }

    /** Everything the header region says. */
    public static final class Headers {
        public int moduleFlags;
        public int headerSize;
        public int securityOffset;
        public List<int[]> optional = new ArrayList<int[]>();  // {key, value}
        public long imageSize = -1, loadAddress = -1, imageBase = -1, entryPoint = -1;
        public long stackSize = -1, systemFlags = -1;
        public int encryption = -1, compression = -1;
        public int lzxWindow, basicBlocks;
        public String titleId, mediaId, version, baseVersion;
        public int disc, discCount;
        public String originalPeName;
        public int tlsSlots = -1;
        public long tlsAddress, tlsDataSize;
        public List<StaticLibrary> staticLibraries = new ArrayList<StaticLibrary>();
        public List<Library> importLibraries = new ArrayList<Library>();
    }

    /** The image, and the imports read out of it. */
    public static final class Image {
        public byte[] data;
        public int blocks;
        public long compressedBytes;
        public List<Import> imports = new ArrayList<Import>();
    }

    private Xex() {}

    private static Integer lookup(byte[] b, List<int[]> headers, int key) throws XexException {
        for (int[] h : headers) {
            if (h[0] == key) {
                if ((key & 0xFF) > 1 && (h[1] < 0 || h[1] >= b.length)) {
                    throw new XexException(String.format("header 0x%08X points outside the file", key));
                }
                return h[1];
            }
        }
        return null;
    }

    public static Headers parseHeaders(byte[] b) throws XexException {
        if (b.length < 0x18 || b[0] != 'X' || b[1] != 'E' || b[2] != 'X' || b[3] != '2') {
            throw new XexException("not an XEX2 executable");
        }
        Headers h = new Headers();
        h.moduleFlags = Bytes.be32(b, 4);
        h.headerSize = Bytes.be32(b, 8);
        h.securityOffset = Bytes.be32(b, 0x10);
        int count = Bytes.be32(b, 0x14);
        if (count < 0 || count > 256 || 0x18 + count * 8 > b.length) {
            throw new XexException("optional header table is implausible (" + count + " entries)");
        }
        for (int i = 0; i < count; i++) {
            h.optional.add(new int[] {Bytes.be32(b, 0x18 + i * 8), Bytes.be32(b, 0x1C + i * 8)});
        }
        int sec = h.securityOffset;
        if (sec > 0 && sec + 0x180 <= b.length) {
            h.imageSize = Bytes.ube32(b, sec + 4);
            h.loadAddress = Bytes.ube32(b, sec + 0x110);
        }
        Integer v;
        if ((v = lookup(b, h.optional, HEADER_ENTRY_POINT)) != null) h.entryPoint = v & 0xFFFFFFFFL;
        v = lookup(b, h.optional, HEADER_IMAGE_BASE);
        h.imageBase = v != null ? v & 0xFFFFFFFFL : h.loadAddress;
        if ((v = lookup(b, h.optional, HEADER_STACK_SIZE)) != null) h.stackSize = v & 0xFFFFFFFFL;
        if ((v = lookup(b, h.optional, HEADER_SYSTEM_FLAGS)) != null) h.systemFlags = v & 0xFFFFFFFFL;

        if ((v = lookup(b, h.optional, HEADER_FILE_FORMAT)) != null) {
            int o = v;
            h.encryption = Bytes.be16(b, o + 4);
            h.compression = Bytes.be16(b, o + 6);
            if (h.compression == 2) {
                h.lzxWindow = Bytes.be32(b, o + 8);
            } else if (h.compression == 1) {
                h.basicBlocks = Bytes.be32(b, o) / 8 - 1;
            }
        }
        if ((v = lookup(b, h.optional, HEADER_EXECUTION)) != null && v + 24 <= b.length) {
            int o = v;
            h.mediaId = Bytes.hex32(Bytes.be32(b, o));
            h.version = Bytes.version(Bytes.be32(b, o + 4));
            h.baseVersion = Bytes.version(Bytes.be32(b, o + 8));
            h.titleId = Bytes.hex32(Bytes.be32(b, o + 12));
            h.disc = b[o + 18] & 0xFF;
            h.discCount = b[o + 19] & 0xFF;
        }
        if ((v = lookup(b, h.optional, HEADER_ORIGINAL_PE_NAME)) != null) {
            int size = Bytes.be32(b, v);
            h.originalPeName = Bytes.cString(b, v + 4, Math.max(0, size - 4));
        }
        if ((v = lookup(b, h.optional, HEADER_TLS)) != null && v + 16 <= b.length) {
            h.tlsSlots = Bytes.be32(b, v);
            h.tlsAddress = Bytes.ube32(b, v + 4);
            h.tlsDataSize = Bytes.ube32(b, v + 8);
        }
        if ((v = lookup(b, h.optional, HEADER_STATIC_LIBRARIES)) != null) {
            int size = Bytes.be32(b, v);
            for (int i = 0; i < (size - 4) / 16 && v + 4 + i * 16 + 16 <= b.length; i++) {
                int p = v + 4 + i * 16;
                StaticLibrary lib = new StaticLibrary();
                lib.name = Bytes.cString(b, p, 8);
                lib.version = Bytes.be16(b, p + 8) + "." + Bytes.be16(b, p + 10) + "."
                        + Bytes.be16(b, p + 12) + "." + (Bytes.be16(b, p + 14) & 0xFF);
                h.staticLibraries.add(lib);
            }
        }
        if ((v = lookup(b, h.optional, HEADER_IMPORT_LIBRARIES)) != null) {
            parseImportLibraries(b, v, h);
        }
        return h;
    }

    private static void parseImportLibraries(byte[] b, int o, Headers h) throws XexException {
        int stringSize = Bytes.be32(b, o + 4);
        int count = Bytes.be32(b, o + 8);
        if (stringSize < 0 || o + 12 + stringSize > b.length || count < 0 || count > 64) {
            throw new XexException("import library header is implausible");
        }
        List<String> names = new ArrayList<String>();
        int p = o + 12;
        int end = p + stringSize;
        while (p < end) {
            String s = Bytes.cString(b, p, end - p);
            if (!s.isEmpty()) {
                names.add(s);
            }
            p += s.length() + 1;
        }
        p = end;
        for (int i = 0; i < count; i++) {
            if (p + 40 > b.length) {
                throw new XexException("import library block outside the file");
            }
            int size = Bytes.be32(b, p);
            Library lib = new Library();
            lib.version = Bytes.version(Bytes.be32(b, p + 28));
            lib.minVersion = Bytes.version(Bytes.be32(b, p + 32));
            int nameIndex = Bytes.be16(b, p + 36);
            lib.records = Bytes.be16(b, p + 38);
            lib.name = nameIndex < names.size() ? names.get(nameIndex) : "?";
            if (p + 40 + lib.records * 4 > b.length || size < 40) {
                throw new XexException("import records outside the file");
            }
            lib.slots = new int[lib.records];
            for (int r = 0; r < lib.records; r++) {
                lib.slots[r] = Bytes.be32(b, p + 40 + r * 4);
            }
            h.importLibraries.add(lib);
            p += size;
        }
    }

    // ------------------------------------------------------------------ the image

    /** Decrypt and assemble the image, then read every import's ordinal from it. */
    public static Image load(byte[] file, Headers h) throws XexException {
        if (h.headerSize <= 0 || h.headerSize > file.length) {
            throw new XexException("header size outside the file");
        }
        if (h.securityOffset <= 0 || h.securityOffset + 0x160 > file.length) {
            throw new XexException("security info outside the file");
        }
        Integer formatOffset = lookup(file, h.optional, HEADER_FILE_FORMAT);
        if (formatOffset == null) {
            throw new XexException("no file format info header");
        }
        byte[] body = Arrays.copyOfRange(file, h.headerSize, file.length);
        if (h.encryption == 1) {
            if (body.length % 16 != 0) {
                throw new XexException("encrypted body is not a multiple of the AES block size");
            }
            byte[] imageKey = aes(RETAIL_KEY,
                    Arrays.copyOfRange(file, h.securityOffset + 0x150, h.securityOffset + 0x160));
            body = aes(imageKey, body);
        } else if (h.encryption != 0) {
            throw new XexException("unknown encryption type " + h.encryption);
        }

        Image image = new Image();
        int fo = formatOffset;
        switch (h.compression) {
            case 0:
                if (h.imageSize > body.length) {
                    throw new XexException("image size larger than the file body");
                }
                image.data = Arrays.copyOf(body, (int) h.imageSize);
                image.blocks = 1;
                break;
            case 1:
                loadBasic(file, fo, body, image);
                break;
            case 2:
                loadLzx(file, fo, body, h, image);
                break;
            default:
                throw new XexException("compression type " + h.compression
                        + " is not supported (only none, basic and LZX)");
        }
        readImports(h, image);
        return image;
    }

    private static byte[] aes(byte[] key, byte[] data) throws XexException {
        try {
            Cipher c = Cipher.getInstance("AES/CBC/NoPadding");
            c.init(Cipher.DECRYPT_MODE, new SecretKeySpec(key, "AES"), new IvParameterSpec(new byte[16]));
            return c.doFinal(data);
        } catch (GeneralSecurityException e) {
            throw new XexException("AES: " + e.getMessage());
        }
    }

    private static void loadBasic(byte[] file, int fo, byte[] body, Image image) throws XexException {
        int infoSize = Bytes.be32(file, fo);
        int count = infoSize / 8 - 1;
        long total = 0;
        for (int i = 0; i < count; i++) {
            total += (Bytes.be32(file, fo + 8 + i * 8) & 0xFFFFFFFFL)
                    + (Bytes.be32(file, fo + 12 + i * 8) & 0xFFFFFFFFL);
        }
        if (total <= 0 || total > 0x40000000L) {
            throw new XexException("implausible assembled image size");
        }
        byte[] out = new byte[(int) total];
        int src = 0, dst = 0;
        for (int i = 0; i < count; i++) {
            int dataSize = Bytes.be32(file, fo + 8 + i * 8);
            int zeroSize = Bytes.be32(file, fo + 12 + i * 8);
            if (dataSize < 0 || src + dataSize > body.length || dst + dataSize + zeroSize > total) {
                throw new XexException("block list runs outside the file");
            }
            System.arraycopy(body, src, out, dst, dataSize);
            src += dataSize;
            dst += dataSize + zeroSize;
        }
        image.data = out;
        image.blocks = count;
    }

    private static void loadLzx(byte[] file, int fo, byte[] body, Headers h, Image image)
            throws XexException {
        int window = Bytes.be32(file, fo + 8);
        int blockSize = Bytes.be32(file, fo + 12);
        byte[] hash = Arrays.copyOfRange(file, fo + 16, fo + 36);
        byte[] stream = new byte[body.length];
        int streamLength = 0;
        int position = 0;
        int blocks = 0;
        MessageDigest sha1;
        try {
            sha1 = MessageDigest.getInstance("SHA-1");
        } catch (GeneralSecurityException e) {
            throw new XexException("SHA-1: " + e.getMessage());
        }
        while (blockSize != 0) {
            if (blockSize < 24 || position + blockSize > body.length || blockSize < 0) {
                throw new XexException("LZX block runs outside the file");
            }
            sha1.reset();
            sha1.update(body, position, blockSize);
            if (!Arrays.equals(sha1.digest(), hash)) {
                throw new XexException("LZX block " + blocks
                        + " fails its SHA-1 (wrong key, or not this format)");
            }
            int nextSize = Bytes.be32(body, position);
            hash = Arrays.copyOfRange(body, position + 4, position + 24);
            int chunk = position + 24;
            int blockEnd = position + blockSize;
            while (true) {
                if (chunk + 2 > blockEnd) {
                    throw new XexException("LZX chunk list runs past its block");
                }
                int length = Bytes.be16(body, chunk);
                chunk += 2;
                if (length == 0) {
                    break;
                }
                if (chunk + length > blockEnd) {
                    throw new XexException("LZX chunk runs past its block");
                }
                System.arraycopy(body, chunk, stream, streamLength, length);
                streamLength += length;
                chunk += length;
            }
            position = blockEnd;
            blockSize = nextSize;
            blocks++;
        }
        if (h.imageSize <= 0 || h.imageSize > 0x40000000L) {
            throw new XexException("implausible image size for an LZX image");
        }
        try {
            image.data = Lzx.decompress(stream, streamLength, (int) h.imageSize, window);
        } catch (Lzx.LzxException e) {
            throw new XexException(e.getMessage());
        }
        image.blocks = blocks;
        image.compressedBytes = streamLength;
    }

    /** Each import slot holds (type << 24) | ordinal; type 0 is a variable. */
    private static void readImports(Headers h, Image image) {
        long base = h.imageBase;
        for (Library lib : h.importLibraries) {
            for (int slot : lib.slots) {
                long address = slot & 0xFFFFFFFFL;
                long offset = address - base;
                if (address < base || offset + 4 > image.data.length) {
                    continue;
                }
                int value = Bytes.be32(image.data, (int) offset);
                image.imports.add(new Import(lib.name, value & 0xFFFF, (value >>> 24) == 0, address));
            }
        }
    }
}
