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

    /** What an executable on the disc is, as far as porting goes. */
    public static final String LAUNCHER = "launcher";       // default.xex
    public static final String MODULE = "title module";     // same title ID, loaded by the launcher
    public static final String SYSTEM = "system update";    // $SystemUpdate/: the console's dashboard
    public static final String OTHER = "other";

    public static final class Executable {
        public String path;
        public String role = OTHER;
        public long size;
        public Xex.Headers headers;
        public String headerError;
        public boolean loaded;
        public String loadError;
        public long loadMillis;
        public Xex.Image image;  // data dropped after analysis; imports kept
        public List<GapRow> gap = new ArrayList<GapRow>();
        public Functions.Census functions;  // null until the image has loaded
        public Handlers.Census handlers;    // likewise: the exception handlers

        public int implementedCount() {
            int n = 0;
            for (GapRow r : gap) {
                if (r.implemented) n++;
            }
            return n;
        }

        /** Missing imports grouped by subsystem, largest group first. */
        public LinkedHashMap<String, List<GapRow>> missingByFamily() {
            return Assessment.missingByFamily(gap);
        }
    }

    /** Missing imports grouped by subsystem, largest group first. */
    public static LinkedHashMap<String, List<GapRow>> missingByFamily(List<GapRow> gap) {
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

    /** A content package on the disc (Content/...): its header and what it holds. */
    public static final class PackageInfo {
        public String path;
        public long size;
        public Stfs.Package header;
        public String error;      // not readable as a package at all
        public Assessment contents;  // its files surveyed as a disc's are; null if not listed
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
    public List<PackageInfo> packages = new ArrayList<PackageInfo>();
    /**
     * The game's whole import surface: launcher and title modules together, each import
     * once. Null when there is no launcher. Its path names the executables it covers.
     */
    public Executable title;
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
            packages(a, disc, files, progress);

            List<Xdvdfs.FileEntry> exes = new ArrayList<Xdvdfs.FileEntry>();
            for (Xdvdfs.FileEntry f : files) {
                String lower = f.path.toLowerCase(Locale.ROOT);
                if (lower.endsWith(".xex")) {
                    exes.add(f);
                }
            }
            // default.xex first, the console's own update last (and only its headers read).
            Collections.sort(exes, new Comparator<Xdvdfs.FileEntry>() {
                @Override
                public int compare(Xdvdfs.FileEntry x, Xdvdfs.FileEntry y) {
                    int c = rank(x.path) - rank(y.path);
                    return c != 0 ? c : x.path.compareToIgnoreCase(y.path);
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
                boolean system = isSystemUpdate(f.path);
                byte[] file = disc.readFile(f.path, system ? 64 << 10 : 0);
                if (system && file.length >= 12) {
                    // the headers end where the image data starts (offset 8)
                    long headerEnd = ((file[8] & 0xFFL) << 24) | ((file[9] & 0xFF) << 16)
                            | ((file[10] & 0xFF) << 8) | (file[11] & 0xFF);
                    if (headerEnd > file.length && headerEnd <= f.size && headerEnd < 16 << 20) {
                        file = disc.readFile(f.path, headerEnd);
                    }
                }
                Executable e = system ? headersOnly(f.path, f.size, file)
                        : analyse(f.path, file, catalog, progress, from, to);
                a.executables.add(e);
            }
            classify(a);
        } catch (IOException e) {
            a.error = "Read error: " + e.getMessage();
        } catch (OutOfMemoryError e) {
            a.error = "Out of memory reading this file.";
        }
        progress.update("Done", 1f);
        return a;
    }

    /**
     * Content packages under Content/: an install disc keeps the game's data in them
     * (Inquisition's first disc: four packages, 6.8 GiB). Header and file table only.
     */
    private static void packages(Assessment a, Xdvdfs disc, List<Xdvdfs.FileEntry> files,
                                 Progress progress) {
        for (Xdvdfs.FileEntry f : files) {
            if (progress.cancelled()) return;
            if (!f.path.toLowerCase(Locale.ROOT).startsWith("content/") || f.size < Stfs.HEADER_READ) {
                continue;
            }
            progress.update("Reading package " + f.path, 0.07f);
            PackageInfo p = new PackageInfo();
            p.path = f.path;
            p.size = f.size;
            try {
                p.header = Stfs.open(disc.reader(f.path), f.size);
                if (p.header.error == null) {
                    List<Xdvdfs.FileEntry> inside = new ArrayList<Xdvdfs.FileEntry>();
                    for (Stfs.File x : p.header.files) {
                        inside.add(new Xdvdfs.FileEntry(x.path, x.size));
                    }
                    p.contents = new Assessment();
                    p.contents.sourceName = f.path;
                    survey(p.contents, inside);
                }
            } catch (Stfs.StfsException e) {
                p.error = e.getMessage();
            } catch (IOException e) {
                p.error = "read error: " + e.getMessage();
            }
            a.packages.add(p);
        }
    }

    private static boolean isSystemUpdate(String path) {
        return path.toLowerCase(Locale.ROOT).startsWith("$systemupdate/");
    }

    private static int rank(String path) {
        return path.equalsIgnoreCase("default.xex") ? 0 : isSystemUpdate(path) ? 2 : 1;
    }

    private static Executable headersOnly(String path, long size, byte[] head) {
        Executable e = new Executable();
        e.path = path;
        e.size = size;
        try {
            e.headers = Xex.parseHeaders(head);
        } catch (Xex.XexException ex) {
            e.headerError = ex.getMessage();
        }
        return e;
    }

    /**
     * Sorts the executables into roles. The launcher's title ID marks the game's own
     * modules (an Inquisition disc has DA3.Main, DA3.Splash and Engine.BuildInfo beside
     * its small launcher); $SystemUpdate holds the console's dashboard, not the game.
     * Then the title's import surface: every import of launcher and modules, once.
     */
    static void classify(Assessment a) {
        Executable launcher = null;
        for (Executable e : a.executables) {
            if (e.path.equalsIgnoreCase("default.xex")) {
                e.role = LAUNCHER;
                launcher = e;
            } else if (isSystemUpdate(e.path)) {
                e.role = SYSTEM;
            }
        }
        String titleId = launcher != null && launcher.headers != null ? launcher.headers.titleId : null;
        List<Executable> parts = new ArrayList<Executable>();
        for (Executable e : a.executables) {
            if (e.role.equals(OTHER) && titleId != null && e.headers != null
                    && titleId.equals(e.headers.titleId)) {
                e.role = MODULE;
            }
            if (e.role.equals(LAUNCHER) || e.role.equals(MODULE)) {
                parts.add(e);
            }
        }
        // launcher, then modules by image size (the main module first), then the rest
        Collections.sort(a.executables, new Comparator<Executable>() {
            @Override
            public int compare(Executable x, Executable y) {
                int c = order(x) - order(y);
                if (c == 0 && x.role.equals(MODULE)) {
                    c = Long.compare(imageSize(y), imageSize(x));
                }
                return c != 0 ? c : x.path.compareToIgnoreCase(y.path);
            }
        });
        if (launcher == null) {
            return;
        }
        Executable t = new Executable();
        t.role = LAUNCHER;
        Collections.sort(parts, new Comparator<Executable>() {
            @Override
            public int compare(Executable x, Executable y) {
                return order(x) - order(y);
            }
        });
        StringBuilder name = new StringBuilder();
        Map<String, GapRow> union = new TreeMap<String, GapRow>();
        t.loaded = true;
        for (Executable e : parts) {
            name.append(name.length() == 0 ? "" : " + ").append(e.path);
            t.size += e.size;
            if (!e.loaded) {
                t.loaded = false;
                t.loadError = (t.loadError == null ? "" : t.loadError + "; ") + e.path + " not read";
            }
            for (GapRow r : e.gap) {
                String k = r.library + "#" + r.ordinal;
                if (!union.containsKey(k)) {
                    union.put(k, r);
                }
            }
        }
        t.path = name.toString();
        t.headers = launcher.headers;
        t.functions = new Functions.Census();
        t.handlers = new Handlers.Census();
        for (Executable e : parts) {
            if (e.handlers != null && e.handlers.error == null) {
                Handlers.add(t.handlers, e.handlers);
            } else {
                t.handlers.error = e.path + ": " + (e.handlers == null ? "not surveyed" : e.handlers.error);
            }
            Functions.Census f = e.functions;
            if (f == null || f.error != null) {
                t.functions.error = e.path + ": " + (f == null ? "not counted" : f.error);
                continue;
            }
            t.functions.pdataEntries += f.pdataEntries;
            t.functions.functions += f.functions;
            t.functions.withHandler += f.withHandler;
            t.functions.functionBytes += f.functionBytes;
            t.functions.codeBytes += f.codeBytes;
            t.functions.largest = Math.max(t.functions.largest, f.largest);
            t.functions.callTargets += f.callTargets;
        }
        t.gap.addAll(union.values());
        Collections.sort(t.gap, BY_NAME);
        a.title = t;
    }

    private static int order(Executable e) {
        return e.role.equals(LAUNCHER) ? 0 : e.role.equals(MODULE) ? 1 : e.role.equals(OTHER) ? 2 : 3;
    }

    private static long imageSize(Executable e) {
        return e.headers != null ? e.headers.imageSize & 0xFFFFFFFFL : 0;
    }

    private static final Comparator<GapRow> BY_NAME = new Comparator<GapRow>() {
        @Override
        public int compare(GapRow x, GapRow y) {
            return x.name.compareTo(y.name);
        }
    };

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
            // One row per imported export. A function import has two records, its address
            // (type 0) and its thunk (type 1); only Xenia's table says what a type 0 is.
            Map<String, GapRow> rows = new LinkedHashMap<String, GapRow>();
            Map<String, Boolean> thunk = new HashMap<String, Boolean>();
            for (Xex.Import imp : e.image.imports) {
                String k = imp.library + "#" + imp.ordinal;
                if (!imp.variable) thunk.put(k, true);
                if (rows.containsKey(k)) {
                    continue;
                }
                GapRow r = new GapRow();
                r.library = imp.library;
                r.ordinal = imp.ordinal;
                rows.put(k, r);
                r.knownName = catalog.known(imp.library, imp.ordinal);
                r.name = catalog.name(imp.library, imp.ordinal);
                r.family = Catalog.family(r.name);
            }
            for (Xex.Import imp : e.image.imports) {
                imp.name = rows.get(imp.library + "#" + imp.ordinal).name;
            }
            for (Map.Entry<String, GapRow> en : rows.entrySet()) {
                GapRow r = en.getValue();
                Boolean v = catalog.exportIsVariable(r.library, r.ordinal);
                r.variable = v != null ? v : !thunk.containsKey(en.getKey());
                r.implemented = catalog.implemented(r.name, r.variable);
                e.gap.add(r);
            }
            Collections.sort(e.gap, BY_NAME);
            progress.update("Counting functions", from + (to - from) * 0.95f);
            e.functions = Functions.count(e.image.data, e.headers.imageBase);
            e.handlers = Handlers.survey(e.image.data, e.headers.imageBase, e.image.imports, catalog);
            e.image.data = null;  // the image can be large; keep only what was read from it
        }
        return e;
    }
}
