package dev.dairecompandroid.assess;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.View;
import java.util.ArrayList;
import java.util.List;

/** The app's drawn widgets. Each one draws a visible ring when it has controller focus. */
final class Widgets {
    private Widgets() {}

    private static void focusRing(View v, Canvas canvas, float radius) {
        if (!v.isFocused()) {
            return;
        }
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setStyle(Paint.Style.STROKE);
        p.setColor(Ui.FOCUS);
        float w = Ui.dp(v.getContext(), 3);
        p.setStrokeWidth(w);
        canvas.drawRoundRect(new RectF(w / 2, w / 2, v.getWidth() - w / 2, v.getHeight() - w / 2),
                radius, radius, p);
    }

    /**
     * A navigation destination: icon over label (rail, deck), or icon beside label
     * (wide deck). Large targets: at least 64 dp on the inner screen.
     */
    static final class NavButton extends View {
        final int icon;
        final String label;
        boolean selected;
        boolean showLabel = true;
        boolean horizontal;
        private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);

        NavButton(Context c, int icon, String label) {
            super(c);
            this.icon = icon;
            this.label = label;
            setFocusable(true);
            setClickable(true);
            setContentDescription(label);
            text.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            setBackground(Ui.pressable(0x00000000, Ui.dp(c, 18)));
        }

        @Override
        protected void onDraw(Canvas canvas) {
            Context c = getContext();
            float w = getWidth(), h = getHeight();
            float r = Ui.dp(c, 18);
            if (selected) {
                Paint bg = new Paint(Paint.ANTI_ALIAS_FLAG);
                bg.setColor(Ui.ACCENT_DIM);
                canvas.drawRoundRect(new RectF(Ui.dp(c, 4), Ui.dp(c, 4), w - Ui.dp(c, 4), h - Ui.dp(c, 4)), r, r, bg);
            }
            int color = selected ? Ui.ACCENT : Ui.TEXT_DIM;
            text.setColor(selected ? Ui.TEXT : Ui.TEXT_DIM);
            text.setTextSize(Ui.dp(c, 13));
            float iconSize = Ui.dp(c, 30);
            if (horizontal && showLabel) {
                float labelWidth = text.measureText(label);
                float gap = Ui.dp(c, 10);
                float total = iconSize + gap + labelWidth;
                float x = (w - total) / 2;
                Icons.draw(canvas, icon, x, (h - iconSize) / 2, iconSize, color);
                text.setTextSize(Ui.dp(c, 16));
                canvas.drawText(label, x + iconSize + gap, h / 2 + text.getTextSize() * 0.35f, text);
            } else if (showLabel) {
                float top = (h - iconSize - Ui.dp(c, 22)) / 2;
                Icons.draw(canvas, icon, (w - iconSize) / 2, top, iconSize, color);
                float tw = text.measureText(label);
                canvas.drawText(label, (w - tw) / 2, top + iconSize + Ui.dp(c, 20), text);
            } else {
                Icons.draw(canvas, icon, (w - iconSize) / 2, (h - iconSize) / 2, iconSize, color);
            }
            focusRing(this, canvas, r);
        }
    }

    /** A primary action: a filled, rounded button with an icon and a label. */
    static final class ActionButton extends View {
        final int icon;
        String label;
        int fill;
        boolean compact;
        private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);

        ActionButton(Context c, int icon, String label, int fill) {
            super(c);
            this.icon = icon;
            this.label = label;
            this.fill = fill;
            setFocusable(true);
            setClickable(true);
            setContentDescription(label);
            text.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            setBackground(Ui.pressable(fill, Ui.dp(c, 20)));
        }

        void set(int fill, String label) {
            this.fill = fill;
            this.label = label;
            setContentDescription(label);
            setBackground(Ui.pressable(fill, Ui.dp(getContext(), 20)));
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            Context c = getContext();
            float w = getWidth(), h = getHeight();
            int fg = isEnabled() ? (fill == Ui.ACCENT ? 0xFF06221B : Ui.TEXT) : 0x66EDEFF2;
            float iconSize = Ui.dp(c, compact ? 26 : 30);
            if (compact) {
                Icons.draw(canvas, icon, (w - iconSize) / 2, (h - iconSize) / 2, iconSize, fg);
            } else {
                text.setColor(fg);
                text.setTextSize(Ui.dp(c, 14));
                float top = (h - iconSize - Ui.dp(c, 22)) / 2;
                Icons.draw(canvas, icon, (w - iconSize) / 2, top, iconSize, fg);
                float tw = text.measureText(label);
                canvas.drawText(label, (w - tw) / 2, top + iconSize + Ui.dp(c, 20), text);
            }
            focusRing(this, canvas, Ui.dp(c, 20));
        }
    }

    /** Implemented vs missing as a ring, with the percentage in the middle. */
    static final class Donut extends View {
        int implemented, missing;
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);

        Donut(Context c, int implemented, int missing) {
            super(c);
            this.implemented = implemented;
            this.missing = missing;
            int total = implemented + missing;
            setContentDescription(implemented + " of " + total + " imports implemented");
        }

        @Override
        protected void onDraw(Canvas canvas) {
            Context c = getContext();
            float size = Math.min(getWidth(), getHeight());
            float stroke = size * 0.12f;
            float cx = getWidth() / 2f, cy = getHeight() / 2f, r = size / 2 - stroke;
            RectF oval = new RectF(cx - r, cy - r, cx + r, cy + r);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(stroke);
            p.setStrokeCap(Paint.Cap.BUTT);
            int total = Math.max(1, implemented + missing);
            float sweep = 360f * implemented / total;
            p.setColor(Ui.BAD);
            canvas.drawArc(oval, -90 + sweep, 360 - sweep, false, p);
            p.setColor(Ui.ACCENT);
            canvas.drawArc(oval, -90, sweep, false, p);
            // Thin gaps between the two arcs, in the background colour.
            p.setColor(Ui.CARD);
            p.setStrokeWidth(Ui.dp(c, 2));
            for (float a : new float[] {-90, -90 + sweep}) {
                double rad = Math.toRadians(a);
                canvas.drawLine(cx + (float) Math.cos(rad) * (r - stroke / 2), cy + (float) Math.sin(rad) * (r - stroke / 2),
                        cx + (float) Math.cos(rad) * (r + stroke / 2), cy + (float) Math.sin(rad) * (r + stroke / 2), p);
            }
            p.setStyle(Paint.Style.FILL);
            p.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            p.setColor(Ui.TEXT);
            p.setTextSize(size * 0.2f);
            String pct = Math.round(100f * implemented / total) + "%";
            canvas.drawText(pct, cx - p.measureText(pct) / 2, cy + p.getTextSize() * 0.2f, p);
            p.setColor(Ui.TEXT_DIM);
            p.setTextSize(size * 0.075f);
            String cap = "implemented";
            canvas.drawText(cap, cx - p.measureText(cap) / 2, cy + size * 0.17f, p);
        }
    }

    /** Horizontal bars, label left, value right; one row per item. */
    static final class Bars extends View {
        static final class Item {
            final String label, value;
            final double amount;
            final int color;

            Item(String label, double amount, String value, int color) {
                this.label = label;
                this.amount = amount;
                this.value = value;
                this.color = color;
            }
        }

        final List<Item> items = new ArrayList<Item>();
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);

        Bars(Context c) {
            super(c);
        }

        float rowHeight() {
            return Ui.dp(getContext(), 34);
        }

        @Override
        protected void onMeasure(int widthSpec, int heightSpec) {
            setMeasuredDimension(MeasureSpec.getSize(widthSpec),
                    (int) (rowHeight() * items.size() + Ui.dp(getContext(), 4)));
        }

        @Override
        protected void onDraw(Canvas canvas) {
            Context c = getContext();
            double max = 0;
            for (Item i : items) max = Math.max(max, i.amount);
            float w = getWidth();
            float labelW = w * 0.30f, valueW = w * 0.20f;
            float barX = labelW + Ui.dp(c, 8), barMax = w - labelW - valueW - Ui.dp(c, 16);
            float rh = rowHeight();
            p.setTextSize(Ui.dp(c, 14));
            for (int n = 0; n < items.size(); n++) {
                Item i = items.get(n);
                float y = n * rh;
                p.setColor(Ui.TEXT);
                String label = i.label;
                while (p.measureText(label) > labelW && label.length() > 3) {
                    label = label.substring(0, label.length() - 2) + "…";
                }
                canvas.drawText(label, 0, y + rh * 0.62f, p);
                float len = max > 0 ? (float) (barMax * i.amount / max) : 0;
                p.setColor(i.color);
                float bh = rh * 0.42f;
                canvas.drawRoundRect(new RectF(barX, y + (rh - bh) / 2, barX + Math.max(len, Ui.dp(c, 3)),
                        y + (rh + bh) / 2), bh / 2, bh / 2, p);
                p.setColor(Ui.TEXT_DIM);
                canvas.drawText(i.value, w - p.measureText(i.value), y + rh * 0.62f, p);
            }
        }
    }

    /** A thin progress meter; indeterminate shows a moving segment. */
    static final class Meter extends View {
        float fraction;
        int color = Ui.ACCENT;
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);

        Meter(Context c) {
            super(c);
        }

        void set(float f) {
            fraction = Math.max(0, Math.min(1, f));
            invalidate();
        }

        @Override
        protected void onMeasure(int widthSpec, int heightSpec) {
            setMeasuredDimension(MeasureSpec.getSize(widthSpec), Ui.dp(getContext(), 8));
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float h = getHeight(), w = getWidth();
            p.setColor(Ui.OUTLINE);
            canvas.drawRoundRect(new RectF(0, 0, w, h), h / 2, h / 2, p);
            p.setColor(color);
            canvas.drawRoundRect(new RectF(0, 0, Math.max(h, w * fraction), h), h / 2, h / 2, p);
        }
    }
}
