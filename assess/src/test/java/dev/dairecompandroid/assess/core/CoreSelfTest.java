package dev.dairecompandroid.assess.core;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Runs the app's analysis core on the desktop JVM against fixtures that
 * tools/dai/test_dai_tools.py writes, each with the answer libmspack, the native loader
 * or the Python tools gave. Driven by that test (test_java_core); it can also be run
 * by hand:
 *
 *   java -cp build/assess-test dev.dairecompandroid.assess.core.CoreSelfTest FIXTURES ASSETS
 *
 * manifest.tsv, one case per line, tab-separated:
 *   xex        file.xex   expected-image.bin   expected-imports.txt
 *   xex-error  file.xex   -                    substring of the expected error
 *   lzx        file.lzx   expected.bin         window size (decimal)
 *   disc       file.iso   -                    files;title;engine;implemented;missing
 */
public final class CoreSelfTest {
    private static int failures;

    public static void main(String[] args) throws Exception {
        File dir = new File(args[0]);
        File assets = new File(args[1]);
        Catalog catalog;
        try (FileInputStream ex = new FileInputStream(new File(assets, "exports.tsv"));
             FileInputStream rt = new FileInputStream(new File(assets, "runtime_imports.txt"))) {
            catalog = Catalog.load(ex, rt);
        }
        List<String> lines = Files.readAllLines(new File(dir, "manifest.tsv").toPath(),
                StandardCharsets.UTF_8);
        for (String line : lines) {
            if (line.trim().isEmpty()) continue;
            String[] f = line.split("\t");
            String label = f[0] + " " + f[1];
            try {
                switch (f[0]) {
                    case "xex": checkXex(dir, f, catalog); break;
                    case "xex-error": checkXexError(dir, f); break;
                    case "lzx": checkLzx(dir, f); break;
                    case "disc": checkDisc(dir, f, catalog); break;
                    default: throw new AssertionError("unknown case " + f[0]);
                }
                System.out.println("PASS " + label);
            } catch (Throwable t) {
                failures++;
                System.out.println("FAIL " + label + ": " + t);
            }
        }
        System.out.println(failures == 0 ? "ALL PASS" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }

    private static byte[] read(File dir, String name) throws IOException {
        return Files.readAllBytes(new File(dir, name).toPath());
    }

    private static void checkXex(File dir, String[] f, Catalog catalog) throws Exception {
        byte[] file = read(dir, f[1]);
        Xex.Headers h = Xex.parseHeaders(file);
        Xex.Image image = Xex.load(file, h);
        byte[] want = read(dir, f[2]);
        if (!Arrays.equals(image.data, want)) {
            throw new AssertionError("image differs (" + image.data.length + " vs " + want.length + " bytes)");
        }
        List<String> got = new ArrayList<String>();
        for (Xex.Import i : image.imports) {
            got.add(i.library + " " + String.format("%04X", i.ordinal) + " " + (i.variable ? "var" : "func"));
        }
        List<String> expected = new ArrayList<String>();
        for (String l : Files.readAllLines(new File(dir, f[3]).toPath(), StandardCharsets.UTF_8)) {
            if (!l.trim().isEmpty()) expected.add(l.trim());
        }
        if (!got.equals(expected)) {
            throw new AssertionError("imports " + got + " != " + expected);
        }
    }

    private static void checkXexError(File dir, String[] f) throws Exception {
        byte[] file = read(dir, f[1]);
        try {
            Xex.load(file, Xex.parseHeaders(file));
        } catch (Xex.XexException e) {
            if (!e.getMessage().contains(f[3])) {
                throw new AssertionError("error '" + e.getMessage() + "' lacks '" + f[3] + "'");
            }
            return;
        }
        throw new AssertionError("loaded, but should have been refused");
    }

    private static void checkLzx(File dir, String[] f) throws Exception {
        byte[] stream = read(dir, f[1]);
        byte[] want = read(dir, f[2]);
        byte[] got = Lzx.decompress(stream, stream.length, want.length, Integer.parseInt(f[3]));
        if (!Arrays.equals(got, want)) {
            int i = 0;
            while (i < got.length && got[i] == want[i]) i++;
            throw new AssertionError("decoded output differs from byte " + i);
        }
    }

    private static void checkDisc(File dir, String[] f, Catalog catalog) throws Exception {
        String[] want = f[3].split(";");
        try (Source source = Source.open(new File(dir, f[1]))) {
            Assessment a = Assessment.run(source, catalog, new Assessment.Progress() {
                @Override public void update(String stage, float fraction) {}
                @Override public boolean cancelled() { return false; }
            });
            if (a.error != null) throw new AssertionError(a.error);
            check("files", a.fileCount, Integer.parseInt(want[0]));
            Assessment.Executable e = a.executables.get(0);
            check("title", e.headers.titleId, want[1]);
            check("engine", a.engineMarkers.keySet().toString(), want[2]);
            if (!e.loaded) throw new AssertionError("load failed: " + e.loadError);
            check("implemented", e.implementedCount(), Integer.parseInt(want[3]));
            check("missing", e.gap.size() - e.implementedCount(), Integer.parseInt(want[4]));
            // one row per import, however many records it has
            java.util.Set<String> seen = new java.util.HashSet<String>();
            for (Assessment.GapRow r : e.gap) {
                if (!seen.add(r.library + "#" + r.ordinal)) throw new AssertionError("duplicate " + r.name);
            }
            StringBuilder roles = new StringBuilder();
            for (Assessment.Executable x : a.executables) {
                roles.append(roles.length() == 0 ? "" : ",").append(x.role);
            }
            check("roles", roles.toString(), want[5]);
            Assessment.Executable dash = a.executables.get(a.executables.size() - 1);
            if (dash.loaded || dash.headers == null || !"dash.exe".equals(dash.headers.originalPeName)) {
                throw new AssertionError("system update: headers only, and those read");
            }
            if (a.title == null) throw new AssertionError("no title import surface");
            check("title implemented", a.title.implementedCount(), Integer.parseInt(want[6]));
            check("title missing", a.title.gap.size() - a.title.implementedCount(), Integer.parseInt(want[7]));
            boolean moduleImport = false;
            for (Assessment.GapRow r : a.title.gap) moduleImport |= r.name.equals("XamContentCreateEx");
            if (!moduleImport) throw new AssertionError("the module's own import is not in the title's");
            Assessment again;
            try (Source second = Source.open(new File(dir, f[1]))) {
                again = Assessment.run(second, catalog, new Assessment.Progress() {
                    @Override public void update(String stage, float fraction) {}
                    @Override public boolean cancelled() { return false; }
                });
            }
            String md = Report.markdown(java.util.Arrays.asList(a, again), "test");
            for (String need : new String[] {"Import gap:", want[1], "The game's imports",
                    "Console system update (1 executables)", "title module",
                    "same as on"}) {
                if (!md.contains(need)) throw new AssertionError("report lacks \"" + need + "\"");
            }
        }
    }

    private static void check(String what, Object got, Object want) {
        if (!got.equals(want)) {
            throw new AssertionError(what + ": " + got + " != " + want);
        }
    }
}
