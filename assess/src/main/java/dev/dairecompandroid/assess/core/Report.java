package dev.dairecompandroid.assess.core;

import java.util.List;
import java.util.Map;

/**
 * The assessment as Markdown, for sharing from the phone and committing under
 * docs/data/. It holds the disc's structure only - IDs, header fields, import names,
 * file counts - and no game content.
 */
public final class Report {
    private Report() {}

    public static String markdown(List<Assessment> discs, String appVersion) {
        StringBuilder s = new StringBuilder();
        s.append("# Inquisition assessment\n\n");
        s.append("Made on the device by the DAI assessment app ").append(appVersion)
                .append(" (docs/DAI-PLAN.md, step 0). Structure only: no game content.\n");
        for (Assessment a : discs) {
            s.append("\n## ").append(a.sourceName).append("\n\n");
            if (a.error != null) {
                s.append("**Error:** ").append(a.error).append("\n");
                continue;
            }
            if (a.isDisc) {
                s.append("- disc image, ").append(Bytes.size(a.sourceBytes))
                        .append("; game partition at 0x").append(Long.toHexString(a.partitionBase).toUpperCase())
                        .append("\n- ").append(a.fileCount).append(" files, ")
                        .append(Bytes.size(a.totalBytes)).append("\n");
                if (a.engineMarkers.isEmpty()) {
                    s.append("- engine markers: none of the known layouts\n");
                }
                for (Map.Entry<String, List<String>> e : a.engineMarkers.entrySet()) {
                    s.append("- engine markers: ").append(e.getKey()).append(" (")
                            .append(join(e.getValue())).append(")\n");
                }
                s.append("\n| type | files | size |\n|---|---:|---:|\n");
                for (int i = 0; i < Math.min(20, a.types.size()); i++) {
                    Assessment.TypeStat t = a.types.get(i);
                    s.append("| `").append(t.extension).append("` | ").append(t.files).append(" | ")
                            .append(Bytes.size(t.bytes)).append(" |\n");
                }
            }
            for (Assessment.Executable e : a.executables) {
                executable(s, e);
            }
        }
        return s.toString();
    }

    private static void executable(StringBuilder s, Assessment.Executable e) {
        s.append("\n### `").append(e.path).append("` (").append(Bytes.size(e.size)).append(")\n\n");
        if (e.headerError != null) {
            s.append("Headers unreadable: ").append(e.headerError).append("\n");
            return;
        }
        Xex.Headers h = e.headers;
        if (h.titleId != null) {
            s.append("- title ").append(h.titleId).append(", media ").append(h.mediaId)
                    .append(", version ").append(h.version).append(" (base ").append(h.baseVersion)
                    .append("), disc ").append(h.disc).append(" of ").append(h.discCount).append("\n");
        }
        if (h.originalPeName != null) {
            s.append("- original PE name `").append(h.originalPeName).append("`\n");
        }
        s.append("- image base 0x").append(Bytes.hex32(h.imageBase)).append(", entry 0x")
                .append(Bytes.hex32(h.entryPoint)).append(", size ").append(Bytes.size(h.imageSize)).append("\n");
        s.append("- encryption ").append(Xex.encryptionName(h.encryption)).append("; compression ")
                .append(Xex.compressionName(h.compression));
        if (h.compression == 2) {
            s.append(", window 0x").append(Integer.toHexString(h.lzxWindow).toUpperCase());
        }
        s.append("\n");
        if (h.tlsSlots >= 0) {
            s.append("- TLS ").append(h.tlsSlots).append(" slots, ").append(h.tlsDataSize).append(" bytes\n");
        }
        if (!h.staticLibraries.isEmpty()) {
            s.append("- static libraries (XDK):");
            for (Xex.StaticLibrary lib : h.staticLibraries) {
                s.append(" ").append(lib.name).append(" ").append(lib.version).append(";");
            }
            s.append("\n");
        }
        for (Xex.Library lib : h.importLibraries) {
            s.append("- imports from ").append(lib.name).append(" ").append(lib.version)
                    .append(" (min ").append(lib.minVersion).append("): ").append(lib.records)
                    .append(" records\n");
        }
        if (!e.loaded) {
            s.append("\n**The loader could not read the image:** ").append(e.loadError).append("\n");
            return;
        }
        s.append("- loaded in ").append(e.loadMillis).append(" ms (").append(e.image.blocks)
                .append(" blocks)\n");
        int implemented = e.implementedCount();
        s.append("\n**Import gap:** ").append(e.gap.size()).append(" imports, ").append(implemented)
                .append(" implemented by the inherited runtime, ").append(e.gap.size() - implemented)
                .append(" missing.\n");
        for (Map.Entry<String, List<Assessment.GapRow>> g : e.missingByFamily().entrySet()) {
            s.append("\n#### ").append(g.getKey()).append(" (").append(g.getValue().size()).append(")\n\n");
            for (Assessment.GapRow r : g.getValue()) {
                s.append("- `").append(r.name).append("` (").append(r.library).append(" ")
                        .append(String.format("%04X", r.ordinal)).append(r.variable ? ", variable" : "")
                        .append(")\n");
            }
        }
    }

    private static String join(List<String> items) {
        StringBuilder s = new StringBuilder();
        for (String i : items) {
            if (s.length() > 0) s.append(" ");
            s.append(i);
        }
        return s.toString();
    }
}
