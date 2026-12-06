package dev.dairecompandroid.assess;

import android.content.ContentResolver;
import android.content.Context;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.Process;
import android.provider.OpenableColumns;
import dev.dairecompandroid.assess.core.Assessment;
import dev.dairecompandroid.assess.core.Catalog;
import dev.dairecompandroid.assess.core.Source;
import java.io.FileInputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.ThreadFactory;

/**
 * The discs the player picked and what was found on them. Lives for the process, not
 * the activity: folding or unfolding the Fold changes the screen under the activity,
 * and nothing about that should restart or lose an analysis.
 *
 * Two analysis threads: a disc's work is a long read plus one LZX decode, which runs
 * on a single core; two discs at once keep two of the Snapdragon 8 Gen 2's large cores
 * busy, and more would only contend for storage bandwidth.
 */
final class Model {
    enum State { WAITING, RUNNING, DONE, FAILED }

    static final class Disc {
        final Uri uri;
        String name;
        long size;
        volatile State state = State.WAITING;
        volatile String stage = "Ready to analyse";
        volatile float fraction;
        volatile boolean cancel;
        Assessment result;

        Disc(Uri uri) {
            this.uri = uri;
        }
    }

    interface Listener {
        void changed(boolean structural);
    }

    private static Model instance;

    final List<Disc> discs = new ArrayList<Disc>();
    int selected = -1;
    int selectedExecutable;
    int importsScope = -1;  // Imports page: -1 the whole game, else an executable
    Catalog catalog;
    String catalogError;
    private final List<Listener> listeners = new ArrayList<Listener>();
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ExecutorService pool = Executors.newFixedThreadPool(2, new ThreadFactory() {
        @Override
        public Thread newThread(final Runnable r) {
            Thread t = new Thread(new Runnable() {
                @Override
                public void run() {
                    Process.setThreadPriority(Process.THREAD_PRIORITY_DEFAULT);
                    r.run();
                }
            }, "assess");
            t.setDaemon(true);
            return t;
        }
    });
    private final Context app;

    private Model(Context app) {
        this.app = app;
        try (InputStream ex = app.getAssets().open("exports.tsv");
             InputStream rt = app.getAssets().open("runtime_imports.txt")) {
            catalog = Catalog.load(ex, rt);
        } catch (Exception e) {
            catalogError = e.toString();
        }
        restore();
    }

    static synchronized Model get(Context c) {
        if (instance == null) {
            instance = new Model(c.getApplicationContext());
        }
        return instance;
    }

    void listen(Listener l) {
        listeners.add(l);
    }

    void unlisten(Listener l) {
        listeners.remove(l);
    }

    private void notifyChanged(final boolean structural) {
        main.post(new Runnable() {
            @Override
            public void run() {
                for (Listener l : new ArrayList<Listener>(listeners)) {
                    l.changed(structural);
                }
            }
        });
    }

    Disc selectedDisc() {
        return selected >= 0 && selected < discs.size() ? discs.get(selected) : null;
    }

    Assessment.Executable selectedExecutable() {
        Disc d = selectedDisc();
        if (d == null || d.result == null || d.result.executables.isEmpty()) {
            return null;
        }
        return d.result.executables.get(Math.min(selectedExecutable, d.result.executables.size() - 1));
    }

    boolean anyRunning() {
        for (Disc d : discs) {
            if (d.state == State.RUNNING) return true;
        }
        return false;
    }

    boolean anyWaiting() {
        for (Disc d : discs) {
            if (d.state == State.WAITING || d.state == State.FAILED) return true;
        }
        return false;
    }

    // ------------------------------------------------------------------ discs

    void add(Uri uri) {
        for (Disc d : discs) {
            if (d.uri.equals(uri)) return;
        }
        Disc d = new Disc(uri);
        describe(d);
        discs.add(d);
        if (selected < 0) selected = 0;
        save();
        notifyChanged(true);
    }

    void remove(Disc d) {
        d.cancel = true;
        int i = discs.indexOf(d);
        discs.remove(d);
        if (selected >= discs.size()) selected = discs.size() - 1;
        if (i >= 0 && i < selected) selected--;
        try {
            app.getContentResolver().releasePersistableUriPermission(d.uri,
                    android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (SecurityException ignored) {
            // the grant was already gone
        }
        save();
        notifyChanged(true);
    }

    private void describe(Disc d) {
        d.name = d.uri.getLastPathSegment();
        try (Cursor c = app.getContentResolver().query(d.uri,
                new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                if (!c.isNull(0)) d.name = c.getString(0);
                if (!c.isNull(1)) d.size = c.getLong(1);
            }
        } catch (Exception e) {
            d.stage = "Cannot open: " + e.getMessage();
            d.state = State.FAILED;
        }
    }

    void analyseAll() {
        for (Disc d : discs) {
            if (d.state == State.WAITING || d.state == State.FAILED) {
                analyse(d);
            }
        }
    }

    void cancelAll() {
        for (Disc d : discs) {
            d.cancel = true;
        }
    }

    void analyse(final Disc d) {
        if (catalog == null) {
            d.state = State.FAILED;
            d.stage = "The app's reference lists are missing: " + catalogError;
            notifyChanged(true);
            return;
        }
        d.state = State.RUNNING;
        d.cancel = false;
        d.fraction = 0;
        d.stage = "Queued";
        notifyChanged(true);
        pool.execute(new Runnable() {
            @Override
            public void run() {
                ContentResolver resolver = app.getContentResolver();
                ParcelFileDescriptor pfd = null;
                try {
                    pfd = resolver.openFileDescriptor(d.uri, "r");
                    if (pfd == null) throw new java.io.IOException("the document could not be opened");
                    FileInputStream in = new FileInputStream(pfd.getFileDescriptor());
                    final long[] last = {0};
                    Source source = new Source(in.getChannel(), in, d.name);
                    Assessment a = Assessment.run(source, catalog, new Assessment.Progress() {
                        @Override
                        public void update(String stage, float fraction) {
                            d.stage = stage;
                            d.fraction = fraction;
                            long now = System.nanoTime();
                            if (now - last[0] > 50000000L) {  // at most 20 updates a second
                                last[0] = now;
                                notifyChanged(false);
                            }
                        }

                        @Override
                        public boolean cancelled() {
                            return d.cancel;
                        }
                    });
                    source.close();
                    if (d.cancel) {
                        d.state = State.WAITING;
                        d.stage = "Cancelled";
                    } else {
                        d.result = a;
                        d.state = a.error == null ? State.DONE : State.FAILED;
                        d.stage = a.error == null ? summary(a) : a.error;
                    }
                } catch (Exception e) {
                    d.state = State.FAILED;
                    d.stage = "Cannot read: " + e.getMessage();
                } catch (OutOfMemoryError e) {
                    d.state = State.FAILED;
                    d.stage = "Out of memory";
                } finally {
                    if (pfd != null) {
                        try {
                            pfd.close();
                        } catch (Exception ignored) {
                            // already closed with the source
                        }
                    }
                    d.fraction = 1;
                    notifyChanged(true);
                }
            }
        });
    }

    private static String summary(Assessment a) {
        if (a.executables.isEmpty()) {
            return a.fileCount + " files, no executable";
        }
        Assessment.Executable e = a.title != null ? a.title : a.executables.get(0);
        if (e.headers == null) return "Executable headers unreadable";
        if (!e.loaded) return "Loader failed: " + e.loadError;
        int missing = e.gap.size() - e.implementedCount();
        int modules = 0;
        for (Assessment.Executable x : a.executables) {
            if (x.role.equals(Assessment.MODULE)) modules++;
        }
        return "Title " + e.headers.titleId + (modules > 0 ? " · launcher + " + modules + " modules" : "")
                + " · " + e.gap.size() + " imports, " + missing + " missing";
    }

    // ------------------------------------------------------------------ persistence

    private SharedPreferences prefs() {
        return app.getSharedPreferences("discs", Context.MODE_PRIVATE);
    }

    private void save() {
        StringBuilder s = new StringBuilder();
        for (Disc d : discs) {
            s.append(d.uri.toString()).append('\n');
        }
        prefs().edit().putString("uris", s.toString()).apply();
    }

    /** The discs from last time; their read grants were persisted when picked. */
    private void restore() {
        String saved = prefs().getString("uris", "");
        for (String line : saved.split("\n")) {
            if (line.isEmpty()) continue;
            Disc d = new Disc(Uri.parse(line));
            describe(d);
            discs.add(d);
        }
        if (!discs.isEmpty()) selected = 0;
    }
}
