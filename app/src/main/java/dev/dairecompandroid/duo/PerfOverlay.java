package dev.dairecompandroid.duo;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.util.Locale;

/**
 * The performance overlay on the main screen (the "Performance tab/overlay" option): the
 * same numbers as the second screen's Perf tab (PerfStats) - the game's own frames a
 * second and the screen's total with generated frames, frame time, 1% low, power drawn,
 * the frame generation, the upscaler and the rendered and shown sizes - in a small box
 * at the top centre, where the game's HUD leaves room
 * (its portraits top left, its map top right). Shown while the option is on and the deck
 * is not showing on the second screen; checked twice a second, so the option is taken at
 * once. The numbers come from the game's own process (NativeBridge.deckFrames), never
 * waiting on the game.
 */
final class PerfOverlay {

    private static final long TICK_MS = 500;
    private static final int ACCENT = 0xFFD0382E;
    private static final int VALUE = 0xFFEDDCD8;
    private static final int LABEL = 0xFFB89A94;

    private final Context context;
    private final File filesDir;
    private final FrameLayout root;
    private final LinearLayout box;
    private final TextView numbers;
    private final TextView pipeline;
    private final TextView device;
    private final TextView system;
    private final FrameGraph graph;
    private final PerfStats stats = new PerfStats();
    private final Handler ui = new Handler(Looper.getMainLooper());
    /** The second screen's deck is showing: the numbers are its Perf tab's then. */
    private volatile boolean deckShowing;
    private boolean running;
    /** The layout now laid out (the option's value), or null before the first. */
    private String layout;
    // The bar's text size in sp and the box's widest width so far: both only shrink or
    // grow, so the overlay no longer flickers between sizes as numbers come and go
    // (Gavin, 12-31: it flashed larger and smaller while a game loaded).
    private float barSp = 10;
    private int widest;

    PerfOverlay(Context context, File filesDir, FrameLayout root) {
        this.context = context;
        this.filesDir = filesDir;
        this.root = root;
        box = new LinearLayout(context);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER_HORIZONTAL);
        numbers = line(10, ACCENT, true);
        pipeline = line(8.5f, VALUE, false);
        device = line(8, 0xFFDCC8C4, false);
        system = line(8, 0xFFDCC8C4, false);
        graph = new FrameGraph(context);
        box.setVisibility(View.GONE);
        // Never takes touches or focus: the game's surface keeps them.
        box.setFocusable(false);
        box.setClickable(false);
        root.addView(box, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT));
    }

    private TextView line(float sp, int colour, boolean bold) {
        TextView text = new TextView(context);
        text.setTypeface(bold ? Typeface.create(Typeface.SERIF, Typeface.BOLD) : Typeface.SERIF);
        text.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        text.setTextColor(colour);
        text.setGravity(Gravity.CENTER_HORIZONTAL);
        text.setFontFeatureSettings("tnum");
        return text;
    }

    /**
     * Lays the box out for a layout: "on" the box at the top centre (every number, the
     * frame-time graph), "compact" one line there, "bar" a strip across the top like
     * Steam's, "vertical" a column on the left.
     */
    private void arrange(String wanted) {
        layout = wanted;
        barSp = 10;
        widest = 0;
        box.setMinimumWidth(0);
        box.removeAllViews();
        GradientDrawable back = new GradientDrawable();
        back.setColor(0xB80E0B09);
        int pad = dp(5);
        FrameLayout.LayoutParams params;
        boolean bar = wanted.equals("bar");
        boolean vertical = wanted.equals("vertical");
        if (bar) {
            back.setColor(0xC8000000);
            box.setOrientation(LinearLayout.HORIZONTAL);
            box.setGravity(Gravity.CENTER_VERTICAL | Gravity.CENTER_HORIZONTAL);
            box.setPadding(dp(8), dp(2), dp(8), dp(2));
            params = new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                    FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP);
        } else {
            back.setStroke(dp(1), 0xFF8A1E1A);
            back.setCornerRadius(dp(4));
            box.setOrientation(LinearLayout.VERTICAL);
            box.setGravity(vertical ? Gravity.START : Gravity.CENTER_HORIZONTAL);
            box.setPadding(pad + dp(4), pad / 2, pad + dp(4), pad / 2);
            params = new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT,
                    FrameLayout.LayoutParams.WRAP_CONTENT, vertical
                            ? Gravity.START | Gravity.CENTER_VERTICAL
                            : Gravity.TOP | Gravity.CENTER_HORIZONTAL);
            if (vertical) {
                params.leftMargin = dp(6);
            } else {
                params.topMargin = dp(6);
            }
        }
        box.setBackground(back);
        numbers.setGravity(vertical ? Gravity.START : Gravity.CENTER_HORIZONTAL);
        numbers.setTextColor(bar || vertical || wanted.equals("compact") ? VALUE : ACCENT);
        if (bar) {
            // The strip never runs off the screen's edges: the text shrinks to fit.
            numbers.setMaxLines(1);
            numbers.setAutoSizeTextTypeWithDefaults(TextView.AUTO_SIZE_TEXT_TYPE_NONE);
            numbers.setTextSize(TypedValue.COMPLEX_UNIT_SP, barSp);
            box.addView(numbers, new LinearLayout.LayoutParams(0,
                    LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        } else {
            numbers.setMaxLines(Integer.MAX_VALUE);
            numbers.setAutoSizeTextTypeWithDefaults(TextView.AUTO_SIZE_TEXT_TYPE_NONE);
            numbers.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
            // Its own size again: added bare, it kept the bar's zero width and weight, and
            // after the bar the line stood one letter wide down the middle (Gavin, 12-29).
            box.addView(numbers, new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT));
        }
        if (wanted.equals("on")) {
            box.addView(pipeline, new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT));
            box.addView(device, new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT));
            box.addView(system, new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT));
        }
        if (wanted.equals("on") || vertical || bar) {
            LinearLayout.LayoutParams size = bar
                    ? new LinearLayout.LayoutParams(dp(110), dp(14))
                    : new LinearLayout.LayoutParams(dp(vertical ? 150 : 260), dp(30));
            if (bar) {
                size.leftMargin = dp(10);
            } else {
                size.topMargin = dp(3);
            }
            box.addView(graph, size);
        }
        box.setLayoutParams(params);
    }

    /** Whether the deck shows on the second screen (it then carries the numbers). */
    void setDeckShowing(boolean showing) {
        deckShowing = showing;
    }

    /** Starts checking the option and, while wanted, updating the numbers. */
    void start() {
        if (running) {
            return;
        }
        running = true;
        ui.post(tick);
    }

    void stop() {
        running = false;
        ui.removeCallbacks(tick);
        box.setVisibility(View.GONE);
    }

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (!running) {
                return;
            }
            String chosen = Options.read(filesDir, Options.byFile("perf"));
            boolean wanted = !"off".equals(chosen) && !deckShowing;
            if (wanted) {
                if (!chosen.equals(layout)) {
                    arrange(chosen);
                }
                stats.update(context, NativeBridge.deckFrames());
                stats.render(DeckSource.parse(NativeBridge.deckRender()));
                show(chosen);
                steady(chosen);
                graph.set(stats.intervals);
                logNumbers();
            }
            box.setVisibility(wanted ? View.VISIBLE : View.GONE);
            ui.postDelayed(this, TICK_MS);
        }
    };

    /**
     * Keeps the size steady: the bar's text shrinks to fit the strip but never grows back,
     * and the other layouts' box never gets narrower than it has been.
     */
    private void steady(String chosen) {
        if (chosen.equals("bar")) {
            int room = numbers.getWidth() - numbers.getPaddingLeft() - numbers.getPaddingRight();
            if (room > 0) {
                Paint paint = new Paint(numbers.getPaint());
                float px = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 10,
                        context.getResources().getDisplayMetrics());
                paint.setTextSize(px);
                float needed = paint.measureText(numbers.getText().toString());
                float fit = needed > 0 ? 10f * room / needed : 10f;
                fit = Math.max(5f, Math.min(10f, (float) Math.floor(fit * 2) / 2));
                if (fit < barSp) {
                    barSp = fit;
                    numbers.setTextSize(TypedValue.COMPLEX_UNIT_SP, barSp);
                }
            }
            return;
        }
        int now = box.getWidth();
        if (now > widest) {
            widest = now;
            box.setMinimumWidth(widest);
        }
    }

    private void show(String chosen) {
        switch (chosen) {
            case "compact":
                numbers.setText(pairs("   ", false,
                        "", PerfStats.rate(stats.gameFps)
                                + (stats.generating() ? " / " + PerfStats.rate(stats.screenFps)
                                        : "") + " fps",
                        "", stats.frameTime(),
                        "1%", stats.low(),
                        "GPU", stats.gpuShort(),
                        "CPU", stats.cpuShort(),
                        "RAM", stats.ramShort(),
                        "BAT", stats.batteryShort()));
                break;
            case "bar":
                numbers.setText(pairs("  |  ", false,
                        "FPS", PerfStats.rate(stats.gameFps)
                                + (stats.generating() ? " / " + PerfStats.rate(stats.screenFps)
                                        : ""),
                        "FT", stats.frameTime(),
                        "1%", stats.low(),
                        "0.1%", stats.pointOneLow(),
                        "GPU", stats.gpuShort(),
                        "CPU", stats.cpuShort(),
                        "RAM", stats.ramShort(),
                        "BAT", stats.batteryShort(),
                        Tr.t("Heat"), Tr.t(stats.heatShort())));
                break;
            case "vertical":
                numbers.setText(pairs("\n", true,
                        Tr.t("Native"), PerfStats.rate(stats.gameFps) + " fps",
                        Tr.t("Total"), PerfStats.rate(stats.screenFps) + " fps",
                        Tr.t("Frame time"), stats.frameTime(),
                        Tr.t("1% low"), stats.low(),
                        Tr.t("0.1% low"), stats.pointOneLow(),
                        "GPU", stats.gpuShort(),
                        "CPU", stats.cpuShort(),
                        "RAM", stats.ramShort(),
                        Tr.t("Battery"), stats.batteryShort(),
                        Tr.t("Heat"), Tr.t(stats.heatShort())));
                break;
            default:
                numbers.setText(String.format(Locale.ROOT,
                        "Native %s fps   ·   Total %s fps   ·   %s   ·   1%% low %s"
                                + "   ·   0.1%% low %s   ·   %s",
                        PerfStats.rate(stats.gameFps), PerfStats.rate(stats.screenFps),
                        stats.frameTime(), stats.low(), stats.pointOneLow(), stats.power()));
                pipeline.setText(stats.pipeline() + "\n" + stats.sizes());
                device.setText(stats.device());
                String more = stats.system();
                system.setText(more);
                system.setVisibility(more.isEmpty() ? View.GONE : View.VISIBLE);
                break;
        }
    }

    private long lastLogged;

    /**
     * Every 10 s while the overlay shows, its numbers into the run's log, so that a report
     * made after a spike shows the run-up to it.
     */
    private void logNumbers() {
        long now = android.os.SystemClock.elapsedRealtime();
        if (now - lastLogged < 10_000) {
            return;
        }
        lastLogged = now;
        try {
            NativeBridge.logNote(String.format(Locale.ROOT,
                    "perf overlay: game %s fps, screen %s, %s, 1%% low %s, 0.1%% low %s"
                            + " | GPU %s | CPU %s | RAM %s | battery %s | heat %s",
                    PerfStats.rate(stats.gameFps), PerfStats.rate(stats.screenFps),
                    stats.frameTime(), stats.low(), stats.pointOneLow(), stats.gpuShort(),
                    stats.cpuShort(), stats.ramShort(), stats.batteryShort(),
                    stats.heatShort()));
        } catch (UnsatisfiedLinkError e) {
            lastLogged = Long.MAX_VALUE / 2;
        }
    }

    /** Label and value pairs, the labels in the accent colour. */
    private static CharSequence pairs(String between, boolean padLabels, String... items) {
        SpannableStringBuilder out = new SpannableStringBuilder();
        for (int i = 0; i + 1 < items.length; i += 2) {
            if (out.length() > 0) {
                out.append(between);
            }
            String label = items[i];
            if (!label.isEmpty()) {
                int from = out.length();
                out.append(label);
                out.setSpan(new ForegroundColorSpan(ACCENT), from, out.length(),
                        Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                out.append(padLabels ? "  " : " ");
            }
            out.append(items[i + 1]);
        }
        return out;
    }

    /** The game's last frame times as a line of bars, the 30 fps mark across. */
    private final class FrameGraph extends View {
        private final Paint bar = new Paint();
        private final Paint slow = new Paint();
        private final Paint mark = new Paint();
        private long[] intervals = new long[0];

        FrameGraph(Context context) {
            super(context);
            bar.setColor(0xFFB89A94);
            slow.setColor(ACCENT);
            mark.setColor(0x80EDDCD8);
            mark.setStrokeWidth(1);
            setFocusable(false);
            setClickable(false);
        }

        void set(long[] intervals) {
            this.intervals = intervals;
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float width = getWidth();
            float height = getHeight();
            int shown = Math.min(intervals.length, 120);
            if (shown == 0) {
                return;
            }
            long[] sorted = java.util.Arrays.copyOfRange(intervals,
                    intervals.length - shown, intervals.length);
            java.util.Arrays.sort(sorted);
            long median = sorted[shown / 2];
            // Up to 50 ms, or half again the slowest shown, 100 ms at most.
            float top = Math.max(50e6f, Math.min(100e6f, sorted[shown - 1] * 1.5f));
            float scale = height / top;
            float step = width / 120f;
            float x = width - shown * step;
            for (int i = intervals.length - shown; i < intervals.length; i++) {
                float h = Math.max(1, Math.min(height, intervals[i] * scale));
                canvas.drawRect(x, height - h, x + Math.max(1, step - 1), height,
                        intervals[i] > median * 3 / 2 ? slow : bar);
                x += step;
            }
            float y = height - 33.33e6f * scale;
            canvas.drawLine(0, y, width, y, mark);
        }
    }

    private int dp(float value) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, value,
                context.getResources().getDisplayMetrics()));
    }
}
