package dev.dairecompandroid.assess;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Palette, sizes and the few building blocks every page uses. Dark, near-black
 * surfaces: the Fold 5's inner panel is OLED, and the app is read in long sessions.
 * Sizes are in dp and scaled by a factor the activity sets per layout mode, so the
 * same pages read well on the 7.6" inner screen and the narrow cover screen.
 */
final class Ui {
    static final int BACKGROUND = 0xFF000000;
    static final int SURFACE = 0xFF101317;
    static final int CARD = 0xFF181C22;
    static final int CARD_HIGH = 0xFF222832;
    static final int OUTLINE = 0xFF2C333D;
    static final int TEXT = 0xFFEDEFF2;
    static final int TEXT_DIM = 0xFF9AA3AE;
    static final int ACCENT = 0xFF4FC3A1;     // implemented / ok
    static final int ACCENT_DIM = 0xFF1E4A3F;
    static final int WARN = 0xFFF2B84B;       // attention
    static final int BAD = 0xFFE5675A;        // missing / failed
    static final int FOCUS = 0xFFFFFFFF;
    /** Ordered series colours for charts: distinct on black, readable for most CVD. */
    static final int[] SERIES = {0xFF4FC3A1, 0xFF6FA8F5, 0xFFF2B84B, 0xFFC792EA, 0xFFE5675A,
            0xFF7FD1E8, 0xFFB5D96B, 0xFFF28FAD};

    static float scale = 1f;  // per layout mode: 1 on the inner screen, less on the cover

    private Ui() {}

    static int dp(Context c, float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v * scale,
                c.getResources().getDisplayMetrics()));
    }

    static float sp(float v) {
        return v * scale;
    }

    static GradientDrawable rounded(int color, float radiusPx) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(radiusPx);
        return d;
    }

    static GradientDrawable outlined(int fill, int stroke, int strokePx, float radiusPx) {
        GradientDrawable d = rounded(fill, radiusPx);
        d.setStroke(strokePx, stroke);
        return d;
    }

    /** A ripple over a rounded fill: touch feedback that follows the shape. */
    static Drawable pressable(int fill, float radiusPx) {
        return new RippleDrawable(ColorStateList.valueOf(0x33FFFFFF), rounded(fill, radiusPx),
                rounded(Color.WHITE, radiusPx));
    }

    static TextView text(Context c, String s, float sizeSp, int color, boolean bold) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp(sizeSp));
        t.setTextColor(color);
        t.setTypeface(bold ? Typeface.create("sans-serif-medium", Typeface.NORMAL) : Typeface.SANS_SERIF);
        t.setIncludeFontPadding(false);
        t.setLineSpacing(0, 1.15f);
        return t;
    }

    static TextView mono(Context c, String s, float sizeSp, int color) {
        TextView t = text(c, s, sizeSp, color, false);
        t.setTypeface(Typeface.MONOSPACE);
        return t;
    }

    static LinearLayout column(Context c) {
        LinearLayout l = new LinearLayout(c);
        l.setOrientation(LinearLayout.VERTICAL);
        return l;
    }

    static LinearLayout row(Context c) {
        LinearLayout l = new LinearLayout(c);
        l.setOrientation(LinearLayout.HORIZONTAL);
        l.setGravity(Gravity.CENTER_VERTICAL);
        return l;
    }

    /** A card: rounded surface with padding. */
    static LinearLayout card(Context c) {
        LinearLayout l = column(c);
        int p = dp(c, 20);
        l.setPadding(p, p, p, p);
        l.setBackground(rounded(CARD, dp(c, 18)));
        return l;
    }

    static LinearLayout.LayoutParams fill(Context c, int topMarginDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(c, topMarginDp);
        return lp;
    }

    static LinearLayout.LayoutParams weight(float w, int leftMarginPx) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.WRAP_CONTENT, w);
        lp.leftMargin = leftMarginPx;
        return lp;
    }

    /** A titled card's heading line. */
    static TextView heading(Context c, String s) {
        TextView t = text(c, s, 18, TEXT, true);
        t.setPadding(0, 0, 0, dp(c, 12));
        return t;
    }

    /** "label   value" on one line, value right-aligned. */
    static View field(Context c, String label, String value, boolean monoValue) {
        LinearLayout r = row(c);
        r.setPadding(0, dp(c, 6), 0, dp(c, 6));
        TextView l = text(c, label, 15, TEXT_DIM, false);
        r.addView(l, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        TextView v = monoValue ? mono(c, value, 15, TEXT) : text(c, value, 15, TEXT, false);
        v.setGravity(Gravity.END);
        v.setTextIsSelectable(true);
        r.addView(v, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.4f));
        return r;
    }

    /** A big number with a caption under it. */
    static LinearLayout stat(Context c, String value, String caption, int color) {
        LinearLayout l = column(c);
        int p = dp(c, 16);
        l.setPadding(p, p, p, p);
        l.setBackground(rounded(CARD_HIGH, dp(c, 14)));
        TextView v = text(c, value, 30, color, true);
        l.addView(v);
        TextView cap = text(c, caption, 13, TEXT_DIM, false);
        cap.setPadding(0, dp(c, 6), 0, 0);
        l.addView(cap);
        return l;
    }

    /** A small coloured label. */
    static TextView chip(Context c, String s, int color) {
        TextView t = text(c, s, 13, color, true);
        int h = dp(c, 10), v = dp(c, 5);
        t.setPadding(h, v, h, v);
        t.setBackground(rounded((color & 0x00FFFFFF) | 0x26000000, dp(c, 10)));
        return t;
    }
}
