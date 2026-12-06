package dev.dairecompandroid.assess;

import android.app.Activity;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.net.Uri;
import android.os.Bundle;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import dev.dairecompandroid.assess.core.Assessment;
import dev.dairecompandroid.assess.core.Bytes;
import dev.dairecompandroid.assess.core.Functions;
import dev.dairecompandroid.assess.core.Handlers;
import dev.dairecompandroid.assess.core.Report;
import dev.dairecompandroid.assess.core.Stfs;
import dev.dairecompandroid.assess.core.Xdvdfs;
import dev.dairecompandroid.assess.core.Xex;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The assessment app's one screen, laid out for the Galaxy Z Fold 5.
 *
 * Three layouts, chosen from the window's size and the hinge:
 *
 *   WIDE     the inner screen in landscape (about 2176 x 1812, 1.2:1): navigation rail
 *            on the left, content in the middle, the actions in a column on the right
 *            edge, where the right thumb rests when the phone is held open.
 *   FLEX     the inner screen half folded (Flex mode). In landscape the hinge runs
 *            across the middle, so the content takes the top half and a control deck -
 *            large page tabs and actions - takes the bottom half, like a laptop.
 *   COMPACT  the cover screen (narrow, short): icon-only rails, smaller type.
 *
 * Controllers and keyboards work throughout: the D-pad moves focus (every control
 * draws a focus ring), L1/R1 change page, X adds a disc, Y analyses, Start shares the
 * report and Select saves it; keys 1-5 jump to a page.
 */
public final class MainActivity extends Activity implements Model.Listener, SensorEventListener {
    private static final int PICK = 1, SAVE = 2;
    private static final int TYPE_HINGE_ANGLE = 36;  // Sensor.TYPE_HINGE_ANGLE, API 30
    private static final String[] PAGES = {"Discs", "Overview", "Executable", "Imports", "Report"};
    private static final int[] PAGE_ICONS = {Icons.DISCS, Icons.OVERVIEW, Icons.EXECUTABLE,
            Icons.IMPORTS, Icons.REPORT};

    private enum Mode { WIDE, FLEX, COMPACT }

    private Model model;
    private FrameLayout root;
    private LinearLayout frame;
    private ScrollView scroll;
    private LinearLayout page;
    private final Widgets.NavButton[] nav = new Widgets.NavButton[PAGES.length];
    private Widgets.ActionButton addButton, analyseButton, shareButton, saveButton;
    private Mode mode;
    private int current;
    private boolean showImplemented;
    private float hingeAngle = 180f;
    private SensorManager sensors;
    private Sensor hinge;
    private boolean usingController;
    private final Map<Model.Disc, Widgets.Meter> meters = new HashMap<Model.Disc, Widgets.Meter>();
    private final Map<Model.Disc, TextView> stages = new HashMap<Model.Disc, TextView>();

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        model = Model.get(this);
        if (state != null) {
            current = state.getInt("page", 0);
        }
        getWindow().setStatusBarColor(Ui.BACKGROUND);
        getWindow().setNavigationBarColor(Ui.BACKGROUND);
        preferFastestRefresh();

        root = new FrameLayout(this);
        root.setBackgroundColor(Ui.BACKGROUND);
        root.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override
            public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
                v.setPadding(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(),
                        insets.getSystemWindowInsetRight(), insets.getSystemWindowInsetBottom());
                return insets.consumeSystemWindowInsets();
            }
        });
        root.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override
            public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                if (r - l != or - ol || b - t != ob - ot) {
                    // Not inside the layout pass that reported the change.
                    root.post(new Runnable() {
                        @Override
                        public void run() {
                            relayout(false);
                        }
                    });
                }
            }
        });
        setContentView(root);

        sensors = (SensorManager) getSystemService(Context.SENSOR_SERVICE);
        hinge = sensors != null ? sensors.getDefaultSensor(TYPE_HINGE_ANGLE) : null;
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putInt("page", current);
    }

    @Override
    protected void onResume() {
        super.onResume();
        model.listen(this);
        if (hinge != null) {
            sensors.registerListener(this, hinge, SensorManager.SENSOR_DELAY_UI);
        }
        relayout(true);
    }

    @Override
    protected void onPause() {
        super.onPause();
        model.unlisten(this);
        if (hinge != null) {
            sensors.unregisterListener(this);
        }
    }

    @Override
    public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c);
        // Folding or unfolding moves the window to the other screen: no restart (the
        // manifest takes these changes), just a new layout and the new screen's modes.
        preferFastestRefresh();
        relayout(true);
    }

    /** Ask for the display's highest refresh rate (120 Hz on both Fold 5 screens). */
    private void preferFastestRefresh() {
        Display display = getWindowManager().getDefaultDisplay();
        Display.Mode now = display.getMode();
        Display.Mode best = now;
        for (Display.Mode m : display.getSupportedModes()) {
            if (m.getPhysicalWidth() == now.getPhysicalWidth()
                    && m.getPhysicalHeight() == now.getPhysicalHeight()
                    && m.getRefreshRate() > best.getRefreshRate()) {
                best = m;
            }
        }
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        if (lp.preferredDisplayModeId != best.getModeId()) {
            lp.preferredDisplayModeId = best.getModeId();
            getWindow().setAttributes(lp);
        }
    }

    // ------------------------------------------------------------------ the hinge

    @Override
    public void onSensorChanged(SensorEvent event) {
        float angle = event.values[0];
        boolean was = isHalfOpen(hingeAngle);
        hingeAngle = angle;
        if (was != isHalfOpen(angle)) {
            relayout(true);
        }
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {}

    private static boolean isHalfOpen(float angle) {
        return angle > 25f && angle < 155f;
    }

    // ------------------------------------------------------------------ layout

    private Mode chooseMode() {
        DisplayMetrics dm = getResources().getDisplayMetrics();
        int w = root.getWidth() - root.getPaddingLeft() - root.getPaddingRight();
        int h = root.getHeight() - root.getPaddingTop() - root.getPaddingBottom();
        if (w <= 0 || h <= 0) {
            w = dm.widthPixels;
            h = dm.heightPixels;
        }
        float wdp = w / dm.density, hdp = h / dm.density;
        boolean large = Math.min(wdp, hdp) >= 560;
        if (large && wdp > hdp && hinge != null && isHalfOpen(hingeAngle)) {
            return Mode.FLEX;
        }
        if (!large || hdp < 520) {
            return Mode.COMPACT;
        }
        return Mode.WIDE;
    }

    private void relayout(boolean force) {
        Mode m = chooseMode();
        if (!force && m == mode && frame != null) {
            return;
        }
        mode = m;
        Ui.scale = m == Mode.COMPACT ? 0.85f : 1f;
        buildFrame();
        render();
    }

    private void buildFrame() {
        root.removeAllViews();
        for (int i = 0; i < PAGES.length; i++) {
            final int index = i;
            nav[i] = new Widgets.NavButton(this, PAGE_ICONS[i], PAGES[i]);
            nav[i].setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    show(index);
                }
            });
        }
        addButton = new Widgets.ActionButton(this, Icons.ADD, "Add disc", Ui.CARD_HIGH);
        addButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pick();
            }
        });
        analyseButton = new Widgets.ActionButton(this, Icons.ANALYSE, "Analyse", Ui.ACCENT);
        analyseButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                analyseOrStop();
            }
        });
        shareButton = new Widgets.ActionButton(this, Icons.SHARE, "Share", Ui.CARD_HIGH);
        shareButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                share();
            }
        });
        saveButton = new Widgets.ActionButton(this, Icons.SAVE, "Save", Ui.CARD_HIGH);
        saveButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                saveReport();
            }
        });
        Widgets.ActionButton[] actions = {addButton, analyseButton, shareButton, saveButton};

        scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setVerticalScrollBarEnabled(true);
        page = Ui.column(this);
        scroll.addView(page, new ScrollView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        int gap = Ui.dp(this, 10);
        if (mode == Mode.FLEX) {
            // Content above the hinge, the control deck below it.
            frame = Ui.column(this);
            // The hinge crosses the middle of the physical screen, wherever the window is.
            int[] location = new int[2];
            root.getLocationOnScreen(location);
            android.graphics.Point real = new android.graphics.Point();
            getWindowManager().getDefaultDisplay().getRealSize(real);
            int hingeY = real.y / 2 - location[1] - root.getPaddingTop();
            int band = Ui.dp(this, 14);
            LinearLayout.LayoutParams top = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, Math.max(Ui.dp(this, 200), hingeY - band));
            frame.addView(scroll, top);
            LinearLayout deck = Ui.column(this);
            deck.setPadding(gap * 2, band * 2, gap * 2, gap);
            LinearLayout tabs = Ui.row(this);
            for (int i = 0; i < nav.length; i++) {
                nav[i].horizontal = true;
                tabs.addView(nav[i], new LinearLayout.LayoutParams(0, Ui.dp(this, 76), 1f));
            }
            tabs.setBackground(Ui.rounded(Ui.SURFACE, Ui.dp(this, 22)));
            deck.addView(tabs, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
            LinearLayout buttons = Ui.row(this);
            buttons.setPadding(0, gap * 2, 0, 0);
            for (int i = 0; i < actions.length; i++) {
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, 0, 1f);
                lp.height = ViewGroup.LayoutParams.MATCH_PARENT;
                lp.leftMargin = i == 0 ? 0 : gap * 2;
                buttons.addView(actions[i], lp);
            }
            deck.addView(buttons, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
            frame.addView(deck, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        } else {
            boolean compact = mode == Mode.COMPACT;
            frame = Ui.row(this);
            frame.setGravity(Gravity.TOP);
            LinearLayout rail = Ui.column(this);
            rail.setGravity(Gravity.CENTER_HORIZONTAL);
            rail.setPadding(gap, gap * 2, gap, gap);
            rail.setBackgroundColor(Ui.SURFACE);
            for (Widgets.NavButton b : nav) {
                b.showLabel = !compact;
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, Ui.dp(this, compact ? 60 : 84));
                lp.bottomMargin = gap;
                rail.addView(b, lp);
            }
            frame.addView(rail, new LinearLayout.LayoutParams(Ui.dp(this, compact ? 76 : 112),
                    ViewGroup.LayoutParams.MATCH_PARENT));
            frame.addView(scroll, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
            LinearLayout column = Ui.column(this);
            column.setPadding(gap, gap * 2, gap * 2, gap * 2);
            column.setGravity(Gravity.BOTTOM);
            // Top to bottom; Analyse sits lowest, nearest the right thumb.
            Widgets.ActionButton[] order = {saveButton, shareButton, addButton, analyseButton};
            for (Widgets.ActionButton b : order) {
                b.compact = compact;
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, Ui.dp(this, compact ? 60 : 96));
                lp.topMargin = gap * 2;
                column.addView(b, lp);
            }
            frame.addView(column, new LinearLayout.LayoutParams(Ui.dp(this, compact ? 84 : 136),
                    ViewGroup.LayoutParams.MATCH_PARENT));
        }
        root.addView(frame, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
    }

    // ------------------------------------------------------------------ pages

    private void show(int index) {
        current = (index + PAGES.length) % PAGES.length;
        render();
        if (usingController) {
            nav[current].requestFocus();
        }
    }

    @Override
    public void changed(boolean structural) {
        if (structural || current != 0) {
            if (structural) render();
            updateActions();
            return;
        }
        // Progress only: update the meters in place rather than rebuild the page.
        for (Map.Entry<Model.Disc, Widgets.Meter> e : meters.entrySet()) {
            e.getValue().set(e.getKey().fraction);
            TextView t = stages.get(e.getKey());
            if (t != null) t.setText(e.getKey().stage);
        }
        updateActions();
    }

    private Boolean shownRunning;

    private void updateActions() {
        if (analyseButton == null) return;
        boolean running = model.anyRunning();
        if (shownRunning == null || shownRunning != running || analyseButton.fill != (running ? Ui.BAD : Ui.ACCENT)) {
            analyseButton.set(running ? Ui.BAD : Ui.ACCENT, running ? "Stop" : "Analyse");
            shownRunning = running;
        }
        analyseButton.setEnabled(running || model.anyWaiting());
        boolean report = hasResults();
        shareButton.setEnabled(report);
        saveButton.setEnabled(report);
        analyseButton.invalidate();
        shareButton.invalidate();
        saveButton.invalidate();
    }

    private boolean hasResults() {
        for (Model.Disc d : model.discs) {
            if (d.result != null) return true;
        }
        return false;
    }

    private void render() {
        if (page == null) return;
        for (int i = 0; i < nav.length; i++) {
            nav[i].selected = i == current;
            nav[i].invalidate();
        }
        meters.clear();
        stages.clear();
        page.removeAllViews();
        int pad = Ui.dp(this, mode == Mode.COMPACT ? 14 : 24);
        page.setPadding(pad, pad, pad, pad * 2);
        switch (current) {
            case 0: discsPage(); break;
            case 1: overviewPage(); break;
            case 2: executablePage(); break;
            case 3: importsPage(); break;
            default: reportPage(); break;
        }
        scroll.scrollTo(0, 0);
        updateActions();
    }

    private void title(String title, String subtitle) {
        TextView t = Ui.text(this, title, 30, Ui.TEXT, true);
        page.addView(t);
        if (subtitle != null) {
            TextView s = Ui.text(this, subtitle, 15, Ui.TEXT_DIM, false);
            s.setPadding(0, Ui.dp(this, 8), 0, 0);
            page.addView(s);
        }
    }

    private LinearLayout addCard(String heading) {
        LinearLayout card = Ui.card(this);
        if (heading != null) card.addView(Ui.heading(this, heading));
        page.addView(card, Ui.fill(this, 18));
        return card;
    }

    /** A card telling the player what to do first, with the action button for it. */
    private void prompt(String message) {
        LinearLayout card = addCard(null);
        TextView t = Ui.text(this, message, 17, Ui.TEXT_DIM, false);
        card.addView(t);
    }

    private void discsPage() {
        title("Discs", "Pick your own Dragon Age: Inquisition disc images (.iso), or a loose "
                + "default.xex. Nothing leaves the phone; the app has no internet permission.");
        if (model.catalogError != null) {
            prompt("This build is missing its reference lists: " + model.catalogError);
        }
        if (model.discs.isEmpty()) {
            LinearLayout card = addCard(null);
            card.setGravity(Gravity.CENTER_HORIZONTAL);
            card.addView(Ui.text(this, "No discs yet", 22, Ui.TEXT, true));
            TextView hint = Ui.text(this, "Add each disc of the set. The analysis reads the disc's "
                    + "directory and executable: a minute or two for a full disc image.", 15, Ui.TEXT_DIM, false);
            hint.setGravity(Gravity.CENTER);
            hint.setPadding(0, Ui.dp(this, 10), 0, Ui.dp(this, 18));
            card.addView(hint);
            Widgets.ActionButton add = new Widgets.ActionButton(this, Icons.ADD, "Add disc image", Ui.ACCENT);
            add.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    pick();
                }
            });
            card.addView(add, new LinearLayout.LayoutParams(Ui.dp(this, 240), Ui.dp(this, 96)));
            return;
        }
        for (int i = 0; i < model.discs.size(); i++) {
            final Model.Disc d = model.discs.get(i);
            final int index = i;
            LinearLayout card = Ui.card(this);
            card.setFocusable(true);
            card.setClickable(true);
            boolean chosen = i == model.selected;
            card.setBackground(Ui.outlined(Ui.CARD, chosen ? Ui.ACCENT : Ui.CARD,
                    Ui.dp(this, 2), Ui.dp(this, 18)));
            card.setOnFocusChangeListener(new View.OnFocusChangeListener() {
                @Override
                public void onFocusChange(View v, boolean focused) {
                    v.setBackground(Ui.outlined(Ui.CARD, focused ? Ui.FOCUS
                                    : index == model.selected ? Ui.ACCENT : Ui.CARD,
                            Ui.dp(MainActivity.this, focused ? 3 : 2), Ui.dp(MainActivity.this, 18)));
                }
            });
            card.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    model.selected = index;
                    model.selectedExecutable = 0;
                    model.importsScope = -1;
                    show(d.result != null ? 1 : 0);
                }
            });
            LinearLayout head = Ui.row(this);
            TextView name = Ui.text(this, d.name, 19, Ui.TEXT, true);
            head.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            if (d.size > 0) head.addView(Ui.chip(this, Bytes.size(d.size), Ui.TEXT_DIM));
            int color = d.state == Model.State.DONE ? Ui.ACCENT : d.state == Model.State.FAILED ? Ui.BAD
                    : d.state == Model.State.RUNNING ? Ui.WARN : Ui.TEXT_DIM;
            String label = d.state == Model.State.DONE ? "Analysed" : d.state == Model.State.FAILED ? "Failed"
                    : d.state == Model.State.RUNNING ? "Working" : "Waiting";
            TextView chip = Ui.chip(this, label, color);
            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            clp.leftMargin = Ui.dp(this, 8);
            head.addView(chip, clp);
            card.addView(head);
            TextView stage = Ui.text(this, d.stage, 15, Ui.TEXT_DIM, false);
            stage.setPadding(0, Ui.dp(this, 10), 0, Ui.dp(this, 10));
            card.addView(stage);
            stages.put(d, stage);
            if (d.state == Model.State.RUNNING) {
                Widgets.Meter meter = new Widgets.Meter(this);
                meter.set(d.fraction);
                card.addView(meter, Ui.fill(this, 2));
                meters.put(d, meter);
            }
            LinearLayout buttons = Ui.row(this);
            buttons.setPadding(0, Ui.dp(this, 12), 0, 0);
            if (d.state != Model.State.RUNNING) {
                buttons.addView(smallButton(d.result == null ? "Analyse" : "Analyse again", Ui.ACCENT_DIM,
                        new View.OnClickListener() {
                            @Override
                            public void onClick(View v) {
                                model.analyse(d);
                            }
                        }));
                buttons.addView(smallButton("Remove", Ui.CARD_HIGH, new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        model.remove(d);
                    }
                }));
            } else {
                buttons.addView(smallButton("Stop", Ui.CARD_HIGH, new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        d.cancel = true;
                    }
                }));
            }
            card.addView(buttons);
            page.addView(card, Ui.fill(this, 18));
        }
    }

    private TextView smallButton(String label, int fill, View.OnClickListener click) {
        TextView b = Ui.text(this, label, 15, Ui.TEXT, true);
        int h = Ui.dp(this, 20);
        b.setPadding(h, 0, h, 0);
        b.setGravity(Gravity.CENTER);
        b.setMinHeight(Ui.dp(this, 52));
        b.setBackground(Ui.pressable(fill, Ui.dp(this, 14)));
        b.setFocusable(true);
        b.setClickable(true);
        b.setOnClickListener(click);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, Ui.dp(this, 52));
        lp.rightMargin = Ui.dp(this, 12);
        b.setLayoutParams(lp);
        return b;
    }

    private Assessment selectedResult(String pageName) {
        Model.Disc d = model.selectedDisc();
        if (d == null) {
            title(pageName, null);
            prompt("Add a disc image on the Discs page first.");
            return null;
        }
        if (d.result == null) {
            title(pageName, d.name);
            prompt(d.state == Model.State.RUNNING ? "Analysing: " + d.stage
                    : "This disc has not been analysed yet. Press Analyse.");
            return null;
        }
        return d.result;
    }

    /** Tiles in a row, wrapping to two rows when the column is narrow. */
    private void tiles(View... views) {
        boolean narrow = mode == Mode.COMPACT;
        int perRow = narrow ? 2 : views.length;
        LinearLayout row = null;
        for (int i = 0; i < views.length; i++) {
            if (i % perRow == 0) {
                row = Ui.row(this);
                row.setGravity(Gravity.TOP);
                page.addView(row, Ui.fill(this, i == 0 ? 18 : 12));
            }
            row.addView(views[i], Ui.weight(1f, i % perRow == 0 ? 0 : Ui.dp(this, 12)));
        }
    }

    private void overviewPage() {
        Assessment a = selectedResult("Overview");
        if (a == null) return;
        title("Overview", a.sourceName);
        if (a.error != null) {
            prompt(a.error);
            return;
        }
        String engine = a.engineMarkers.isEmpty() ? "?" : a.engineMarkers.keySet().iterator().next();
        tiles(Ui.stat(this, String.valueOf(a.fileCount), "files", Ui.TEXT),
                Ui.stat(this, Bytes.size(a.totalBytes), "of data", Ui.TEXT),
                Ui.stat(this, String.valueOf(a.executables.size()), "executables", Ui.TEXT),
                Ui.stat(this, engine.replace(" (Origins)", ""), "layout", Ui.ACCENT));
        if (!a.isDisc) {
            prompt("A loose executable: there is no disc layout to show. See Executable and Imports.");
            return;
        }
        LinearLayout types = addCard("File types by size");
        Widgets.Bars bars = new Widgets.Bars(this);
        for (int i = 0; i < Math.min(10, a.types.size()); i++) {
            Assessment.TypeStat t = a.types.get(i);
            bars.items.add(new Widgets.Bars.Item(t.extension + "  ·  " + t.files, t.bytes,
                    Bytes.size(t.bytes), Ui.SERIES[i % Ui.SERIES.length]));
        }
        types.addView(bars);
        LinearLayout engines = addCard("Engine layout");
        if (a.engineMarkers.isEmpty()) {
            engines.addView(Ui.text(this, "None of the known layouts (Frostbite, Eclipse, Unreal).", 15,
                    Ui.TEXT_DIM, false));
        }
        for (Map.Entry<String, List<String>> e : a.engineMarkers.entrySet()) {
            StringBuilder s = new StringBuilder();
            for (String x : e.getValue()) s.append(x).append("  ");
            engines.addView(Ui.field(this, e.getKey(), s.toString().trim(), true));
        }
        TextView note = Ui.text(this, "Inquisition is a Frostbite title: its data is tables of contents, "
                + "superbundles and content archives. None of the inherited Origins archive code reads "
                + "those; see docs/DAI-PLAN.md, step 0.5.", 14, Ui.TEXT_DIM, false);
        note.setPadding(0, Ui.dp(this, 10), 0, 0);
        engines.addView(note);
        LinearLayout largest = addCard("Largest files");
        for (Xdvdfs.FileEntry f : a.largest) {
            largest.addView(Ui.field(this, f.path, Bytes.size(f.size), false));
        }
        packageCards(a);
        LinearLayout where = addCard("Disc");
        where.addView(Ui.field(this, "Image size", Bytes.size(a.sourceBytes), false));
        where.addView(Ui.field(this, "Game partition", "0x" + Long.toHexString(a.partitionBase).toUpperCase(), true));
    }

    /** Content packages (an install disc's data): header, then what each holds. */
    private void packageCards(Assessment a) {
        if (a.packages.isEmpty()) return;
        int i = 0;
        for (Assessment.PackageInfo p : a.packages) {
            String file = p.path.substring(p.path.lastIndexOf('/') + 1);
            LinearLayout card = addCard("Package " + file + " · " + Bytes.size(p.size));
            if (p.header == null) {
                card.addView(Ui.text(this, p.error, 15, Ui.BAD, false));
                continue;
            }
            Stfs.Package h = p.header;
            card.addView(Ui.field(this, "Format", h.magic.trim() + (h.svod ? " · SVOD" : " · STFS"), true));
            card.addView(Ui.field(this, "Content", h.contentTypeName(), false));
            card.addView(Ui.field(this, "Title ID", h.titleId, true));
            if (!h.displayName.isEmpty()) card.addView(Ui.field(this, "Name", h.displayName, false));
            if (h.error != null) {
                card.addView(Ui.text(this, h.error, 14, Ui.TEXT_DIM, false));
                continue;
            }
            Assessment c = p.contents;
            String engine = c.engineMarkers.isEmpty() ? "" : " · " + c.engineMarkers.keySet().iterator().next();
            card.addView(Ui.field(this, "Holds", c.fileCount + " files, " + Bytes.size(c.totalBytes) + engine, false));
            Widgets.Bars bars = new Widgets.Bars(this);
            for (int t = 0; t < Math.min(6, c.types.size()); t++) {
                Assessment.TypeStat ts = c.types.get(t);
                bars.items.add(new Widgets.Bars.Item(ts.extension + "  ·  " + ts.files, ts.bytes,
                        Bytes.size(ts.bytes), Ui.SERIES[(i + t) % Ui.SERIES.length]));
            }
            card.addView(bars);
            for (int t = 0; t < Math.min(4, c.largest.size()); t++) {
                Xdvdfs.FileEntry f = c.largest.get(t);
                card.addView(Ui.field(this, f.path, Bytes.size(f.size), false));
            }
            i++;
        }
    }

    private void executablePage() {
        Assessment a = selectedResult("Executable");
        if (a == null) return;
        title("Executable", a.sourceName);
        if (a.executables.isEmpty()) {
            prompt("No .xex executable on this disc. Inquisition's is on its first disc.");
            return;
        }
        if (gameExecutables(a) == 0) {
            prompt("Only the console's system update is on this disc: no game executable.");
            return;
        }
        executableChips(a, false);
        Assessment.Executable e = model.selectedExecutable();
        if (e.headers == null) {
            prompt(e.path + ": " + e.headerError);
            return;
        }
        Xex.Headers h = e.headers;
        tiles(Ui.stat(this, h.titleId != null ? h.titleId : "?", "title ID", Ui.TEXT),
                Ui.stat(this, Bytes.size(h.imageSize), "image", Ui.TEXT),
                Ui.stat(this, e.loaded ? "Read" : "Failed", "app loader", e.loaded ? Ui.ACCENT : Ui.BAD));
        if (!e.loaded) {
            LinearLayout fail = addCard("The loader could not read this executable");
            fail.addView(Ui.text(this, e.loadError, 16, Ui.BAD, false));
            fail.addView(Ui.text(this, "Nothing downstream can work until it can: this is the first fix.",
                    14, Ui.TEXT_DIM, false));
        }
        LinearLayout id = addCard("Identity");
        id.addView(Ui.field(this, "Path", e.path, false));
        if (!e.role.equals(Assessment.OTHER)) {
            id.addView(Ui.field(this, "Role", e.role.equals(Assessment.LAUNCHER)
                    ? "launcher (default.xex)" : e.role.equals(Assessment.MODULE)
                    ? "title module (same title ID; the launcher loads it)" : e.role, false));
        }
        id.addView(Ui.field(this, "Title ID", String.valueOf(h.titleId), true));
        id.addView(Ui.field(this, "Media ID", String.valueOf(h.mediaId), true));
        id.addView(Ui.field(this, "Version", h.version + " (base " + h.baseVersion + ")", true));
        id.addView(Ui.field(this, "Disc", h.disc + " of " + h.discCount, false));
        if (h.originalPeName != null) id.addView(Ui.field(this, "Original PE name", h.originalPeName, true));

        LinearLayout img = addCard("Image");
        img.addView(Ui.field(this, "Base", "0x" + Bytes.hex32(h.imageBase), true));
        img.addView(Ui.field(this, "Entry point", "0x" + Bytes.hex32(h.entryPoint), true));
        img.addView(Ui.field(this, "Size", Bytes.size(h.imageSize), false));
        if (h.stackSize >= 0) img.addView(Ui.field(this, "Default stack", Bytes.size(h.stackSize), false));
        if (h.tlsSlots >= 0) {
            img.addView(Ui.field(this, "TLS", h.tlsSlots + " slots, " + h.tlsDataSize + " bytes", false));
        }
        if (h.systemFlags >= 0) img.addView(Ui.field(this, "System flags", "0x" + Bytes.hex32(h.systemFlags), true));

        LinearLayout fmt = addCard("Format");
        fmt.addView(Ui.field(this, "Encryption", Xex.encryptionName(h.encryption), false));
        String comp = Xex.compressionName(h.compression);
        if (h.compression == 2) comp += ", window 0x" + Integer.toHexString(h.lzxWindow).toUpperCase();
        fmt.addView(Ui.field(this, "Compression", comp, false));
        if (e.loaded) {
            fmt.addView(Ui.field(this, "Read in", e.loadMillis + " ms, " + e.image.blocks + " blocks", false));
        }
        TextView note = Ui.text(this, h.compression == 2
                ? "LZX: the inherited native loader needed the LZX path this fork added."
                : "Origins' executable uses the basic format; the inherited loader reads this one.",
                14, Ui.TEXT_DIM, false);
        note.setPadding(0, Ui.dp(this, 10), 0, 0);
        fmt.addView(note);

        functionsCard(a, e);

        LinearLayout xdk = addCard("Built with (static libraries)");
        if (h.staticLibraries.isEmpty()) xdk.addView(Ui.text(this, "None listed.", 15, Ui.TEXT_DIM, false));
        for (Xex.StaticLibrary lib : h.staticLibraries) {
            xdk.addView(Ui.field(this, lib.name, lib.version, true));
        }
        LinearLayout libs = addCard("Imports from");
        for (Xex.Library lib : h.importLibraries) {
            libs.addView(Ui.field(this, lib.name, lib.version + " · " + lib.records + " records", true));
        }
    }

    /** Executables that are the game's (launcher, modules, other): sorted first. */
    private static int gameExecutables(Assessment a) {
        int n = 0;
        for (Assessment.Executable e : a.executables) {
            if (!e.role.equals(Assessment.SYSTEM)) n++;
        }
        return n;
    }

    /**
     * A chip per game executable (index -1: the whole game, on the Imports page). The
     * console's system update is left out and counted below the chips.
     */
    private void executableChips(Assessment a, final boolean withWholeGame) {
        int count = gameExecutables(a);
        int system = a.executables.size() - count;
        if (count > 1 || withWholeGame && a.title != null) {
            LinearLayout chips = Ui.row(this);
            int selected = withWholeGame && a.title != null ? model.importsScope : model.selectedExecutable;
            for (int i = withWholeGame && a.title != null ? -1 : 0; i < count; i++) {
                final int index = i;
                String label;
                if (i < 0) {
                    label = "Whole game";
                } else {
                    Assessment.Executable x = a.executables.get(i);
                    label = x.path + (x.role.equals(Assessment.OTHER) ? "" : " · " + x.role);
                }
                TextView b = smallButton(label, i == selected ? Ui.ACCENT_DIM : Ui.CARD,
                        new View.OnClickListener() {
                            @Override
                            public void onClick(View v) {
                                if (withWholeGame) {
                                    model.importsScope = index;
                                    if (index >= 0) model.selectedExecutable = index;
                                } else {
                                    model.selectedExecutable = index;
                                }
                                render();
                            }
                        });
                chips.addView(b);
            }
            android.widget.HorizontalScrollView hs = new android.widget.HorizontalScrollView(this);
            hs.addView(chips);
            page.addView(hs, Ui.fill(this, 16));
        }
        if (system > 0) {
            TextView note = Ui.text(this, system + " executables in $SystemUpdate/ are the console's dashboard "
                    + "update, not the game: left out here, listed in the report.", 14, Ui.TEXT_DIM, false);
            page.addView(note, Ui.fill(this, 12));
        }
    }

    /** The function count: XenonRecomp's starting list, and what it must add by analysis. */
    private void functionsCard(Assessment a, Assessment.Executable e) {
        Functions.Census f = e.functions;
        if (f == null) return;
        LinearLayout card = addCard("Functions");
        if (f.error != null) {
            card.addView(Ui.text(this, "Not counted: " + f.error, 15, Ui.TEXT_DIM, false));
            return;
        }
        card.addView(Ui.field(this, "In .pdata", String.valueOf(f.functions), true));
        card.addView(Ui.field(this, "With exception handlers", String.valueOf(f.withHandler), true));
        Handlers.Census h = e.handlers;
        if (h != null && h.error == null && h.withHandler > 0) {
            card.addView(Ui.field(this, "__C_specific_handler", h.cSpecific + " functions, "
                    + h.scopes + " scopes (" + h.except + " __except, " + h.fin + " __finally)", true));
            card.addView(Ui.field(this, "C++ handlers", h.cxx + " functions, " + h.tryBlocks
                    + " try blocks; other " + h.other, true));
        }
        card.addView(Ui.field(this, "Code they span", Bytes.size(f.functionBytes) + " of "
                + Bytes.size(f.codeBytes) + " (" + Report.percent(f.functionBytes, f.codeBytes) + ")", false));
        card.addView(Ui.field(this, "Call targets outside them", String.valueOf(f.callTargets), true));
        card.addView(Ui.field(this, "Largest", Bytes.size(f.largest), false));
        Functions.Census t = a.title != null ? a.title.functions : null;
        boolean part = e.role.equals(Assessment.LAUNCHER) || e.role.equals(Assessment.MODULE);
        if (t != null && t.error == null && part) {
            card.addView(Ui.field(this, "Whole game (launcher + modules)", t.functions + " functions, "
                    + t.callTargets + " call targets outside", false));
        }
        TextView note = Ui.text(this, "XenonRecomp starts from the .pdata table and adds the call targets "
                + "outside it by analysis: those, and whatever neither finds, are a function map's hand work.",
                14, Ui.TEXT_DIM, false);
        note.setPadding(0, Ui.dp(this, 10), 0, 0);
        card.addView(note);
    }

    private void importsPage() {
        Assessment a = selectedResult("Imports");
        if (a == null) return;
        title("Imports", a.sourceName);
        if (gameExecutables(a) == 0) {
            prompt("No game executable on this disc.");
            return;
        }
        executableChips(a, true);
        Assessment.Executable e = a.title != null && model.importsScope < 0 ? a.title : model.selectedExecutable();
        if (e == null || !e.loaded) {
            prompt("The executable must load before its imports can be read. See Executable.");
            return;
        }
        int implemented = e.implementedCount();
        int missing = e.gap.size() - implemented;
        int unknown = 0;
        for (Assessment.GapRow r : e.gap) if (!r.knownName) unknown++;

        LinearLayout top = Ui.row(this);
        top.setGravity(Gravity.CENTER_VERTICAL);
        int donutSize = Ui.dp(this, mode == Mode.COMPACT ? 150 : 220);
        top.addView(new Widgets.Donut(this, implemented, missing), new LinearLayout.LayoutParams(donutSize, donutSize));
        LinearLayout stats = Ui.column(this);
        stats.addView(Ui.stat(this, String.valueOf(e.gap.size()),
                e == a.title ? "imports in the whole game" : "imports in " + e.path, Ui.TEXT),
                Ui.fill(this, 0));
        LinearLayout pair = Ui.row(this);
        pair.addView(Ui.stat(this, String.valueOf(implemented), "the runtime has", Ui.ACCENT), Ui.weight(1f, 0));
        pair.addView(Ui.stat(this, String.valueOf(missing), "missing", Ui.BAD), Ui.weight(1f, Ui.dp(this, 12)));
        stats.addView(pair, Ui.fill(this, 12));
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        slp.leftMargin = Ui.dp(this, 24);
        top.addView(stats, slp);
        LinearLayout topCard = addCard(null);
        topCard.addView(top);
        TextView note = Ui.text(this, "Compared with what the runtime inherited from the Origins port implements. "
                + "This is the import surface, not the work: an import may be implemented but used differently, "
                + "and a missing one may never be called." + (unknown > 0 ? " " + unknown
                + " ordinals are not in Xenia's tables." : ""), 14, Ui.TEXT_DIM, false);
        note.setPadding(0, Ui.dp(this, 14), 0, 0);
        topCard.addView(note);

        missingCards(e);

        final TextView toggle = smallButton(showImplemented ? "Hide implemented" : "Show implemented",
                Ui.CARD_HIGH, new View.OnClickListener() {
                    @Override
                    public void onClick(View v) {
                        showImplemented = !showImplemented;
                        render();
                    }
                });
        page.addView(toggle);
        ((LinearLayout.LayoutParams) toggle.getLayoutParams()).topMargin = Ui.dp(this, 18);
        if (showImplemented) {
            LinearLayout done = addCard("Implemented (" + implemented + ")");
            StringBuilder s = new StringBuilder();
            for (Assessment.GapRow r : e.gap) {
                if (r.implemented) s.append(r.name).append('\n');
            }
            done.addView(Ui.mono(this, s.toString().trim(), 14, Ui.ACCENT));
        }
    }

    /** Missing imports: a bar per subsystem, then the names in each. */
    private void missingCards(Assessment.Executable e) {
        Map<String, List<Assessment.GapRow>> groups = e.missingByFamily();
        if (groups.isEmpty()) {
            prompt("Every import is implemented by the inherited runtime.");
            return;
        }
        LinearLayout chart = addCard("Missing, by subsystem");
        Widgets.Bars bars = new Widgets.Bars(this);
        int i = 0;
        for (Map.Entry<String, List<Assessment.GapRow>> g : groups.entrySet()) {
            bars.items.add(new Widgets.Bars.Item(g.getKey(), g.getValue().size(),
                    String.valueOf(g.getValue().size()), Ui.SERIES[i++ % Ui.SERIES.length]));
        }
        chart.addView(bars);
        for (Map.Entry<String, List<Assessment.GapRow>> g : groups.entrySet()) {
            LinearLayout card = addCard(g.getKey() + " (" + g.getValue().size() + ")");
            StringBuilder s = new StringBuilder();
            for (Assessment.GapRow r : g.getValue()) {
                s.append(String.format(java.util.Locale.ROOT, "%-36s %s %04X%s", r.name, r.library.replace(".exe", "").replace(".xex", ""),
                        r.ordinal, r.variable ? " var" : "")).append('\n');
            }
            TextView names = Ui.mono(this, s.toString().trim(), 14, Ui.TEXT);
            names.setTextIsSelectable(true);
            card.addView(names);
        }
    }

    private void reportPage() {
        title("Report", "Markdown, ready to commit under docs/data/ or to share. Structure only: "
                + "IDs, header fields, import names, file counts - no game content.");
        if (!hasResults()) {
            prompt("Analyse a disc first.");
        } else {
            LinearLayout card = addCard(null);
            TextView md = Ui.mono(this, markdown(), 13, Ui.TEXT);
            md.setTextIsSelectable(true);
            card.addView(md);
        }
        LinearLayout about = addCard("About");
        about.addView(Ui.text(this, "DAI assessment " + version() + " · part of the Dragon Age: Inquisition "
                + "recomp assessment fork. Free software under the GNU GPL, version 3 or later. Dragon Age "
                + "belongs to BioWare and Electronic Arts; this app is not made, endorsed or supported by them, "
                + "and contains no part of the game.", 14, Ui.TEXT_DIM, false));
        String xenia = asset("licences/xenia.txt");
        if (xenia != null) {
            TextView h = Ui.text(this, "Import names come from Xenia's export tables:", 14, Ui.TEXT, true);
            h.setPadding(0, Ui.dp(this, 14), 0, Ui.dp(this, 6));
            about.addView(h);
            about.addView(Ui.mono(this, xenia.trim(), 11, Ui.TEXT_DIM));
        }
    }

    private String asset(String name) {
        try (InputStream in = getAssets().open(name)) {
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buffer = new byte[8192];
            int n;
            while ((n = in.read(buffer)) > 0) out.write(buffer, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        } catch (Exception e) {
            return null;
        }
    }

    private String version() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (Exception e) {
            return "?";
        }
    }

    private String markdown() {
        List<Assessment> results = new ArrayList<Assessment>();
        for (Model.Disc d : model.discs) {
            if (d.result != null) results.add(d.result);
        }
        return Report.markdown(results, version());
    }

    // ------------------------------------------------------------------ actions

    private void pick() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");  // disc images have no reliable MIME type
        i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        try {
            startActivityForResult(i, PICK);
        } catch (Exception e) {
            Toast.makeText(this, "No file picker available", Toast.LENGTH_LONG).show();
        }
    }

    private void analyseOrStop() {
        if (model.anyRunning()) {
            model.cancelAll();
        } else if (model.discs.isEmpty()) {
            pick();
        } else {
            model.analyseAll();
            show(0);
        }
    }

    private void share() {
        if (!hasResults()) return;
        Intent i = new Intent(Intent.ACTION_SEND);
        i.setType("text/plain");
        i.putExtra(Intent.EXTRA_SUBJECT, "Inquisition assessment");
        i.putExtra(Intent.EXTRA_TEXT, markdown());
        startActivity(Intent.createChooser(i, "Share the report"));
    }

    private void saveReport() {
        if (!hasResults()) return;
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("text/markdown");
        i.putExtra(Intent.EXTRA_TITLE, "dai-assessment.md");
        try {
            startActivityForResult(i, SAVE);
        } catch (Exception e) {
            Toast.makeText(this, "No file picker available", Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null) return;
        if (request == PICK) {
            List<Uri> uris = new ArrayList<Uri>();
            ClipData clip = data.getClipData();
            if (clip != null) {
                for (int i = 0; i < clip.getItemCount(); i++) uris.add(clip.getItemAt(i).getUri());
            } else if (data.getData() != null) {
                uris.add(data.getData());
            }
            for (Uri uri : uris) {
                try {
                    getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                } catch (SecurityException e) {
                    // Readable for this session only; it will need picking again next time.
                }
                model.add(uri);
            }
            show(0);
        } else if (request == SAVE && data.getData() != null) {
            try (OutputStream out = getContentResolver().openOutputStream(data.getData())) {
                out.write(markdown().getBytes(StandardCharsets.UTF_8));
                Toast.makeText(this, "Report saved", Toast.LENGTH_SHORT).show();
            } catch (Exception e) {
                Toast.makeText(this, "Could not save: " + e.getMessage(), Toast.LENGTH_LONG).show();
            }
        }
    }

    // ------------------------------------------------------------------ controllers

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int source = event.getSource();
        usingController = (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD
                || (source & InputDevice.SOURCE_KEYBOARD) == InputDevice.SOURCE_KEYBOARD;
        if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
            switch (event.getKeyCode()) {
                case KeyEvent.KEYCODE_BUTTON_L1:
                case KeyEvent.KEYCODE_PAGE_UP:
                    show(current - 1);
                    return true;
                case KeyEvent.KEYCODE_BUTTON_R1:
                case KeyEvent.KEYCODE_PAGE_DOWN:
                    show(current + 1);
                    return true;
                case KeyEvent.KEYCODE_BUTTON_X:
                    pick();
                    return true;
                case KeyEvent.KEYCODE_BUTTON_Y:
                    analyseOrStop();
                    return true;
                case KeyEvent.KEYCODE_BUTTON_START:
                    share();
                    return true;
                case KeyEvent.KEYCODE_BUTTON_SELECT:
                    saveReport();
                    return true;
                case KeyEvent.KEYCODE_1: case KeyEvent.KEYCODE_2: case KeyEvent.KEYCODE_3:
                case KeyEvent.KEYCODE_4: case KeyEvent.KEYCODE_5:
                    show(event.getKeyCode() - KeyEvent.KEYCODE_1);
                    return true;
                default:
                    break;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public void onBackPressed() {
        if (current != 0) {
            show(0);
        } else {
            super.onBackPressed();
        }
    }
}
