package dev.dairecompandroid.assess.core;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;

/**
 * Step 0 of docs/DAI-PLAN.md for one disc: what the disc holds, what each executable
 * says it is, whether the loader reads it, and the import gap against the inherited
 * runtime. The same questions as tools/dai/{disc_info,xex_info,import_gap}.py.
 */
public final class Assessment {
    public interface Progress {
        /** Called from the analysis thread; {@code fraction} in [0, 1]. */
        void update(String stage, float fraction);

        boolean cancelled();
    }

    public static final class TypeStat {
        public final String extension;
        public int files;
        public long bytes;

        TypeStat(String extension) {
            this.extension = extension;
        }
    }

    public static final class GapRow {
        public String name;
        public String library;
        public int ordinal;
        public boolean variable;
        public boolean implemented;
        public boolean knownName;
        public String family;
    }

    public static final class Executable {
        public String path;
        public long size;
        public Xex.Headers headers;
        public String headerError;
        public boolean loaded;
        public String loadError;
        public long loadMillis;
        public Xex.Image image;  // data dropped after analysis; imports kept
        public List<GapRow> gap = new ArrayList<GapRow>();

        public int implementedCount() {
            int n = 0;
            for (GapRow r : gap) {
                if (r.implemented) n++;
            }
            return n;
        }

        /** Missing imports grouped by subsystem, largest group first. */
        public LinkedHashMap<String, List<GapRow>> missingByFamily() {
            Map<String, List<GapRow>> groups = new HashMap<String, List<GapRow>>();
            for (GapRow r : gap) {
                if (!r.implemented) {
                    List<GapRow> list = groups.get(r.family);
                    if (list == null) {
                        groups.put(r.family, list = new ArrayList<GapRow>());
                    }
                    list.add(r);
                }
            }
            List<Map.Entry<String, List<GapRow>>> entries =
                    new ArrayList<Map.Entry<String, List<GapRow>>>(groups.entrySet());
            Collections.sort(entries, new Comparator<Map.Entry<String, List<GapRow>>>() {
                @Override
                public int compare(Map.Entry<String, List<GapRow>> a, Map.Entry<String, List<GapRow>> b) {
                    int c = b.getValue().size() - a.getValue().size();
                    return c != 0 ? c : a.getKey().compareTo(b.getKey());
                }
            });
            LinkedHashMap<String, List<GapRow>> out = new LinkedHashMap<String, List<GapRow>>();
            for (Map.Entry<String, List<GapRow>> e : entries) {
                out.put(e.getKey(), e.getValue());
            }
            return out;
        }
    }

    public String sourceName;
    public long sourceBytes;
    public boolean isDisc;
    public long partitionBase;
    public int fileCount;
    public long totalBytes;
    public List<TypeStat> types = new ArrayList<TypeStat>();  // by size, descending
    public Map<String, List<String>> engineMarkers = new TreeMap<String, List<String>>();
    public List<Xdvdfs.FileEntry> largest = new ArrayList<Xdvdfs.FileEntry>();
    public List<Executable> executables = new ArrayList<Executable>();
    public String error;

    private static final String[][] ENGINES = {
            {"Frostbite", ".toc .sb .cas .cat .ebx .res .chunk"},
            {"Eclipse (Origins)", ".erf .gda .tlk .mmh .msh .phy .dazip"},
            {"Unreal", ".xxx .upk .u .umap"},
    };

    /** Reads a whole disc image, or a single loose executable. */
    public static Assessment run(Source source, Catalog catalog, Progress progress) {
        Assessment a = new Assessment();
        a.sourceName = source.name();
        try {
            a.sourceBytes = source.size();
            byte[] magic = source.read(0, (int) Math.min(4, a.sourceBytes));
            if (magic.length == 4 && magic[0] == 'X' && magic[1] == 'E' && magic[2] == 'X'
                    && magic[3] == '2') {
                a.isDisc = false;
                a.fileCount = 1;
                a.totalBytes = a.sourceBytes;
                progress.update("Reading the executable", 0.1f);
                byte[] file = source.read(0, (int) a.sourceBytes);
                a.executables.add(analyse(a.sourceName, file, catalog, progress, 0.1f, 1f));
                return a;
            }
            progress.update("Looking for the game partition", 0.02f);
            Xdvdfs disc = Xdvdfs.open(source);
            if (disc == null) {
                a.error = "Not an Xbox 360 disc image or executable: no XDVDFS volume at any known offset.";
                return a;
            }
            a.isDisc = true;
            a.partitionBase = disc.base();
            progress.update("Listing the disc", 0.05f);
            List<Xdvdfs.FileEntry> files = disc.walk();
            survey(a, files);

            List<Xdvdfs.FileEntry> exes = new ArrayList<Xdvdfs.FileEntry>();
            for (Xdvdfs.FileEntry f : files) {
                String lower = f.path.toLowerCase(Locale.ROOT);
                if (lower.endsWith(".xex")) {
                    exes.add(f);
                }
            }
            // default.xex first: it is the title; others are often small helpers.
            Collections.sort(exes, new Comparator<Xdvdfs.FileEntry>() {
                @Override
                public int compare(Xdvdfs.FileEntry x, Xdvdfs.FileEntry y) {
                    boolean dx = x.path.equalsIgnoreCase("default.xex");
                    boolean dy = y.path.equalsIgnoreCase("default.xex");
                    return dx == dy ? x.path.compareToIgnoreCase(y.path) : dx ? -1 : 1;
                }
            });
            for (int i = 0; i < exes.size() && !progress.cancelled(); i++) {
                float from = 0.1f + 0.9f * i / exes.size();
                float to = 0.1f + 0.9f * (i + 1) / exes.size();
                Xdvdfs.FileEntry f = exes.get(i);
                progress.update("Reading " + f.path, from);
                if (f.size > 512L << 20) {
                    Executable e = new Executable();
                    e.path = f.path;
                    e.size = f.size;
                    e.headerError = "larger than 512 MiB: not read";
                    a.executables.add(e);
                    continue;
                }
                byte[] file = disc.readFile(f.path, 0);
                a.executables.add(analyse(f.path, file, catalog, progress, from, to));
            }
        } catch (IOException e) {
            a.error = "Read error: " + e.getMessage();
        } catch (OutOfMemoryError e) {
            a.error = "Out of memory reading this file.";
        }
        progress.update("Done", 1f);
        return a;
    }

    private static void survey(Assessment a, List<Xdvdfs.FileEntry> files) {
        Map<String, TypeStat> byType = new HashMap<String, TypeStat>();
        for (Xdvdfs.FileEntry f : files) {
            a.fileCount++;
            a.totalBytes += f.size;
            String name = f.path.substring(f.path.lastIndexOf('/') + 1);
            int dot = name.lastIndexOf('.');
            String ext = dot > 0 ? name.substring(dot).toLowerCase(Locale.ROOT) : "(none)";
            TypeStat t = byType.get(ext);
            if (t == null) {
                byType.put(ext, t = new TypeStat(ext));
            }
            t.files++;
            t.bytes += f.size;
        }
        a.types.addAll(byType.values());
        Collections.sort(a.types, new Comparator<TypeStat>() {
            @Override
            public int compare(TypeStat x, TypeStat y) {
                return Long.compare(y.bytes, x.bytes);
            }
        });
        for (String[] engine : ENGINES) {
            List<String> found = new ArrayList<String>();
            for (String ext : engine[1].split(" ")) {
                if (byType.containsKey(ext)) {
                    found.add(ext);
                }
            }
            Collections.sort(found);
            if (!found.isEmpty()) {
                a.engineMarkers.put(engine[0], found);
            }
        }
        List<Xdvdfs.FileEntry> sorted = new ArrayList<Xdvdfs.FileEntry>(files);
        Collections.sort(sorted, new Comparator<Xdvdfs.FileEntry>() {
            @Override
            public int compare(Xdvdfs.FileEntry x, Xdvdfs.FileEntry y) {
                return Long.compare(y.size, x.size);
            }
        });
        a.largest = new ArrayList<Xdvdfs.FileEntry>(sorted.subList(0, Math.min(12, sorted.size())));
    }

    static Executable analyse(String path, byte[] file, Catalog catalog, Progress progress,
                              float from, float to) {
        Executable e = new Executable();
        e.path = path;
        e.size = file.length;
        try {
            e.headers = Xex.parseHeaders(file);
        } catch (Xex.XexException ex) {
            e.headerError = ex.getMessage();
            return e;
        }
        progress.update("Decrypting and decompressing " + path, from + (to - from) * 0.2f);
        long start = System.nanoTime();
        try {
            e.image = Xex.load(file, e.headers);
            e.loaded = true;
        } catch (Xex.XexException ex) {
            e.loadError = ex.getMessage();
        } catch (OutOfMemoryError ex) {
            e.loadError = "out of memory assembling the image";
        }
        e.loadMillis = (System.nanoTime() - start) / 1000000;
        if (e.loaded) {
            progress.update("Naming imports", from + (to - from) * 0.9f);
            for (Xex.Import imp : e.image.imports) {
                GapRow r = new GapRow();
                r.library = imp.library;
                r.ordinal = imp.ordinal;
                r.variable = imp.variable;
                r.knownName = catalog.known(imp.library, imp.ordinal);
                r.name = catalog.name(imp.library, imp.ordinal);
                imp.name = r.name;
                r.implemented = catalog.implemented(r.name, r.variable);
                r.family = Catalog.family(r.name);
                e.gap.add(r);
            }
            Collections.sort(e.gap, new Comparator<GapRow>() {
                @Override
                public int compare(GapRow x, GapRow y) {
                    return x.name.compareTo(y.name);
                }
            });
            e.image.data = null;  // the image can be large; keep only what was read from it
        }
        return e;
    }
}
