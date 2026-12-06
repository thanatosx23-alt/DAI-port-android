package dev.dairecompandroid.assess.core;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/**
 * The two reference lists the import gap needs, both generated at build time by
 * tools/dai/build_assess_apk.py and shipped as assets:
 *
 *   exports.tsv          library, ordinal, name, kind - from Xenia's export tables
 *                        (BSD), as XenonRecomp vendors them
 *   runtime_imports.txt  "func Name" / "var Name" for every import the inherited
 *                        runtime implements (app/src/main/cpp)
 */
public final class Catalog {
    private final Map<String, String> names = new HashMap<String, String>();
    private final Set<String> functions = new HashSet<String>();
    private final Set<String> variables = new HashSet<String>();
    private final Map<String, Boolean> exportIsVariable = new HashMap<String, Boolean>();

    public static Catalog load(InputStream exports, InputStream runtime) throws IOException {
        Catalog c = new Catalog();
        BufferedReader r = new BufferedReader(new InputStreamReader(exports, StandardCharsets.UTF_8));
        String line;
        while ((line = r.readLine()) != null) {
            String[] f = line.split("\t");
            if (f.length >= 3 && !line.startsWith("#")) {
                String k = key(f[0], Integer.parseInt(f[1], 16));
                c.names.put(k, f[2]);
                if (f.length >= 4) {
                    c.exportIsVariable.put(k, f[3].equals("kVariable"));
                }
            }
        }
        r = new BufferedReader(new InputStreamReader(runtime, StandardCharsets.UTF_8));
        while ((line = r.readLine()) != null) {
            String[] f = line.trim().split("\\s+");
            if (f.length == 2) {
                (f[0].equals("var") ? c.variables : c.functions).add(f[1]);
            }
        }
        return c;
    }

    private static String key(String library, int ordinal) {
        return library.toLowerCase(java.util.Locale.ROOT) + "#" + ordinal;
    }

    public String name(String library, int ordinal) {
        String n = names.get(key(library, ordinal));
        return n != null ? n : String.format("%s#%04X", library, ordinal);
    }

    public boolean known(String library, int ordinal) {
        return names.containsKey(key(library, ordinal));
    }

    /**
     * Whether Xenia's tables call this export a variable (true), a function (false), or do
     * not say (null). The import records cannot tell: a function import has an address
     * record (type 0) as well as its thunk (type 1), so type 0 alone is no proof of a
     * variable.
     */
    public Boolean exportIsVariable(String library, int ordinal) {
        return exportIsVariable.get(key(library, ordinal));
    }

    public boolean implemented(String name, boolean variable) {
        return (variable ? variables : functions).contains(name);
    }

    public int exportCount() {
        return names.size();
    }

    public int implementedCount() {
        return functions.size() + variables.size();
    }

    /** Where an unimplemented import would have to be written, by name prefix. */
    public static String family(String name) {
        String[][] families = {
                {"NetDll_", "Network (answers as unplugged)"},
                {"XMA", "Audio decoder"},
                {"XAudio", "Audio"},
                {"Vd", "Video driver / GPU"},
                {"Xam", "XAM: profiles, UI, content"},
                {"XNotify", "XAM notifications"},
                {"Xex", "Executable / modules"},
                {"Ke", "Kernel: threads, sync, time"},
                {"Ex", "Kernel: executive"},
                {"Nt", "Kernel: files, memory, objects"},
                {"Io", "Kernel: I/O"},
                {"Ob", "Kernel: objects"},
                {"Mm", "Kernel: memory manager"},
                {"Rtl", "Kernel: runtime library"},
                {"Hal", "Kernel: HAL"},
                {"Xe", "Kernel: crypto / keys"},
                {"Xbox", "Kernel variables"},
                {"Xui", "XUI"},
        };
        for (String[] f : families) {
            if (name.startsWith(f[0])) {
                return f[1];
            }
        }
        return "Other";
    }
}
