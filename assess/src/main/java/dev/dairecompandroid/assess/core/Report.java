package dev.dairecompandroid.assess.core;

import java.util.ArrayList;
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
            if (!a.largest.isEmpty()) {
                s.append("\nLargest files:\n\n");
                for (Xdvdfs.FileEntry f : a.largest) {
                    s.append("- `").append(f.path).append("` ").append(Bytes.size(f.size)).append("\n");
                }
            }
            packages(s, a);
            Assessment same = sameExecutables(discs, a);
            if (same != null) {
                s.append("\nIts executables are the same as on ").append(same.sourceName)
                        .append(" (names, sizes, versions and image layout");
                if (!a.executables.isEmpty() && a.executables.get(0).headers != null) {
                    Xex.Headers h = a.executables.get(0).headers;
                    s.append("; this disc's launcher says media ").append(h.mediaId).append(", disc ")
                            .append(h.disc).append(" of ").append(h.discCount);
                }
                s.append(").\n");
                continue;
            }
            if (a.title != null) {
                s.append("\n### The game's imports\n\n");
                s.append("Launcher and title modules together, each import once: ")
                        .append(a.title.path).append(".\n");
                functions(s, a.title.functions);
                handlers(s, a.title.handlers, false);
                gap(s, a.title, "####");
            }
            List<Assessment.Executable> system = new ArrayList<Assessment.Executable>();
            for (Assessment.Executable e : a.executables) {
                if (e.role.equals(Assessment.SYSTEM)) {
                    system.add(e);
                } else {
                    executable(s, e, a.title == null || e.role.equals(Assessment.OTHER));
                }
            }
            if (!system.isEmpty()) {
                s.append("\n### Console system update (").append(system.size())
                        .append(" executables)\n\n");
                s.append("`$SystemUpdate/` holds the Xbox 360 dashboard update that ships on game discs. "
                        + "It is not part of the game and is not assessed; headers only.\n\n");
                s.append("| file | size | PE name | version |\n|---|---:|---|---|\n");
                for (Assessment.Executable e : system) {
                    Xex.Headers h = e.headers;
                    s.append("| `").append(e.path.substring(e.path.indexOf('/') + 1)).append("` | ")
                            .append(Bytes.size(e.size)).append(" | ")
                            .append(h != null && h.originalPeName != null ? h.originalPeName : "?").append(" | ")
                            .append(h != null && h.version != null ? h.version : "?").append(" |\n");
                }
            }
        }
        return s.toString();
    }

    private static void packages(StringBuilder s, Assessment a) {
        if (a.packages.isEmpty()) return;
        s.append("\n### Content packages (").append(a.packages.size()).append(")\n\n");
        s.append("| file | size | format | content type | title | name | files |\n|---|---:|---|---|---|---|---:|\n");
        for (Assessment.PackageInfo p : a.packages) {
            s.append("| `").append(p.path.substring(p.path.lastIndexOf('/') + 1)).append("` | ")
                    .append(Bytes.size(p.size)).append(" | ");
            if (p.header == null) {
                s.append(p.error).append(" | | | | |\n");
                continue;
            }
            Stfs.Package h = p.header;
            s.append(h.magic.trim()).append(h.svod ? " SVOD" : " STFS").append(" | ")
                    .append(h.contentTypeName()).append(" | ").append(h.titleId).append(" | ")
                    .append(h.displayName.replace("|", "/")).append(" | ")
                    .append(h.error != null ? h.error : String.valueOf(h.files.size())).append(" |\n");
        }
        for (Assessment.PackageInfo p : a.packages) {
            Assessment c = p.contents;
            if (c == null) continue;
            s.append("\n#### `").append(p.path.substring(p.path.lastIndexOf('/') + 1)).append("`: ")
                    .append(c.fileCount).append(" files, ").append(Bytes.size(c.totalBytes));
            for (Map.Entry<String, List<String>> e : c.engineMarkers.entrySet()) {
                s.append("; ").append(e.getKey()).append(" (").append(join(e.getValue())).append(")");
            }
            s.append("\n\n| type | files | size |\n|---|---:|---:|\n");
            for (int i = 0; i < Math.min(10, c.types.size()); i++) {
                Assessment.TypeStat t = c.types.get(i);
                s.append("| `").append(t.extension).append("` | ").append(t.files).append(" | ")
                        .append(Bytes.size(t.bytes)).append(" |\n");
            }
            s.append("\nLargest:\n\n");
            for (int i = 0; i < Math.min(8, c.largest.size()); i++) {
                Xdvdfs.FileEntry f = c.largest.get(i);
                s.append("- `").append(f.path).append("` ").append(Bytes.size(f.size)).append("\n");
            }
        }
    }

    /** An earlier disc whose executables match this one's, or null. */
    private static Assessment sameExecutables(List<Assessment> discs, Assessment a) {
        String mine = fingerprint(a);
        if (mine == null) return null;
        for (Assessment other : discs) {
            if (other == a) return null;
            if (other.error == null && mine.equals(fingerprint(other))) return other;
        }
        return null;
    }

    private static String fingerprint(Assessment a) {
        if (a.executables.isEmpty()) return null;
        StringBuilder s = new StringBuilder();
        for (Assessment.Executable e : a.executables) {
            s.append(e.path.toLowerCase(java.util.Locale.ROOT)).append(' ').append(e.size);
            if (e.headers != null) {
                s.append(' ').append(e.headers.titleId).append(' ').append(e.headers.version)
                        .append(' ').append(e.headers.imageBase).append(' ').append(e.headers.imageSize)
                        .append(' ').append(e.headers.entryPoint);
            }
            s.append(' ').append(e.gap.size()).append('\n');
        }
        return s.toString();
    }

    /** The function count, as XenonRecomp's first two passes would find them. */
    static void functions(StringBuilder s, Functions.Census f) {
        if (f == null) return;
        if (f.error != null) {
            s.append("- functions: not counted (").append(f.error).append(")\n");
            return;
        }
        s.append("- functions: **").append(f.functions).append("** in .pdata (")
                .append(f.withHandler).append(" with exception handlers), spanning ")
                .append(Bytes.size(f.functionBytes)).append(" of ").append(Bytes.size(f.codeBytes))
                .append(" code (").append(percent(f.functionBytes, f.codeBytes)).append("); ")
                .append(f.callTargets).append(" call targets outside them; largest ")
                .append(Bytes.size(f.largest)).append("\n");
    }

    /**
     * The exception handlers (structured exception handling): which handler the flagged
     * functions have, and what __C_specific_handler's scope tables ask of a dispatcher.
     */
    static void handlers(StringBuilder s, Handlers.Census h, boolean examples) {
        if (h == null) return;
        if (h.error != null) {
            s.append("- exception handlers: not surveyed (").append(h.error).append(")\n");
            return;
        }
        if (h.withHandler == 0) return;
        s.append("- exception handlers: ");
        boolean first = true;
        for (Map.Entry<String, Integer> e : h.byHandler.entrySet()) {
            s.append(first ? "" : ", ").append('`').append(e.getKey()).append("` ").append(e.getValue());
            first = false;
        }
        if (h.unreadable > 0) s.append(", unreadable ").append(h.unreadable);
        s.append("\n  - `__C_specific_handler`: ").append(h.cSpecific).append(" functions, ")
                .append(h.scopes).append(" scopes: ").append(h.except).append(" `__except` (")
                .append(h.constantFilters).append(" constant filters, ").append(h.filterFunctions)
                .append(" filter functions, ").append(h.targetsInside)
                .append(" jumping inside their function), ").append(h.fin).append(" `__finally`");
        if (h.badTables > 0) s.append("; ").append(h.badTables).append(" tables not read as scope tables");
        s.append("\n  - C++ (FuncInfo): ").append(h.cxx).append(" functions, ").append(h.tryBlocks)
                .append(" try blocks; other handlers: ").append(h.other).append("\n");
        if (!examples) return;
        for (Handlers.Example x : h.examples) {
            s.append("  - `").append(hex(x.function)).append("` ").append(x.handler)
                    .append(", data `").append(hex(x.data)).append('`');
            if (x.scopes != null) {
                for (long[] sc : x.scopes) {
                    s.append("; [").append(hex(sc[0])).append("-").append(hex(sc[1])).append(") ")
                            .append(sc[3] == 0 ? "finally " : "filter ").append(hex(sc[2]))
                            .append(sc[3] == 0 ? "" : " -> " + hex(sc[3]));
                }
            } else if (x.tryBlocks >= 0) {
                s.append("; ").append(x.tryBlocks).append(" try blocks");
            }
            s.append("\n");
        }
    }

    private static String hex(long v) {
        return String.format(java.util.Locale.ROOT, "%08X", v);
    }

    public static String percent(long part, long whole) {
        return whole <= 0 ? "-" : String.format(java.util.Locale.ROOT, "%.1f%%", 100.0 * part / whole);
    }

    private static void gap(StringBuilder s, Assessment.Executable e, String heading) {
        int implemented = e.implementedCount();
        int variables = 0;
        for (Assessment.GapRow r : e.gap) if (r.variable) variables++;
        s.append("\n**Import gap:** ").append(e.gap.size()).append(" imports (")
                .append(e.gap.size() - variables).append(" functions, ").append(variables)
                .append(" variables), ").append(implemented)
                .append(" implemented by the inherited runtime, ").append(e.gap.size() - implemented)
                .append(" missing.\n");
        for (Map.Entry<String, List<Assessment.GapRow>> g : e.missingByFamily().entrySet()) {
            s.append("\n").append(heading).append(" ").append(g.getKey()).append(" (")
                    .append(g.getValue().size()).append(")\n\n");
            for (Assessment.GapRow r : g.getValue()) {
                s.append("- `").append(r.name).append("` (").append(r.library).append(" ")
                        .append(String.format(java.util.Locale.ROOT, "%04X", r.ordinal))
                        .append(r.variable ? ", variable" : "").append(")\n");
            }
        }
    }

    private static void executable(StringBuilder s, Assessment.Executable e, boolean listGap) {
        s.append("\n### `").append(e.path).append("` (").append(Bytes.size(e.size));
        if (!e.role.equals(Assessment.OTHER)) {
            s.append(", ").append(e.role);
        }
        s.append(")\n\n");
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
        functions(s, e.functions);
        handlers(s, e.handlers, true);
        if (listGap) {
            gap(s, e, "####");
        } else {
            int implemented = e.implementedCount();
            s.append("- imports: ").append(e.gap.size()).append(", ").append(e.gap.size() - implemented)
                    .append(" missing (listed under the game's imports)\n");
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
