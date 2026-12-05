package dev.dairecompandroid.assess;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;

/**
 * The app's icons, drawn with Canvas into a square of side {@code s} at (x, y). Drawn
 * rather than bundled so the APK carries no image resources and every icon stays sharp
 * at any of the layout modes' sizes. Simple, original line glyphs.
 */
final class Icons {
    static final int DISCS = 0, OVERVIEW = 1, EXECUTABLE = 2, IMPORTS = 3, REPORT = 4;
    static final int ADD = 10, ANALYSE = 11, SHARE = 12, SAVE = 13, STOP = 14;

    private Icons() {}

    static void draw(Canvas canvas, int icon, float x, float y, float s, int color) {
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setColor(color);
        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(s * 0.085f);
        p.setStrokeCap(Paint.Cap.ROUND);
        p.setStrokeJoin(Paint.Join.ROUND);
        float cx = x + s / 2, cy = y + s / 2;
        Path path = new Path();
        switch (icon) {
            case DISCS:  // a disc with its centre hole
                canvas.drawCircle(cx, cy, s * 0.40f, p);
                canvas.drawCircle(cx, cy, s * 0.11f, p);
                canvas.drawArc(new RectF(cx - s * 0.27f, cy - s * 0.27f, cx + s * 0.27f, cy + s * 0.27f),
                        200, 60, false, p);
                break;
            case OVERVIEW:  // bar chart
                for (int i = 0; i < 3; i++) {
                    float bx = x + s * (0.22f + i * 0.24f);
                    float top = y + s * (i == 1 ? 0.18f : i == 0 ? 0.46f : 0.32f);
                    canvas.drawLine(bx, y + s * 0.84f, bx, top, p);
                }
                canvas.drawLine(x + s * 0.1f, y + s * 0.84f, x + s * 0.9f, y + s * 0.84f, p);
                break;
            case EXECUTABLE:  // a chip
                canvas.drawRoundRect(new RectF(x + s * 0.26f, y + s * 0.26f, x + s * 0.74f, y + s * 0.74f),
                        s * 0.06f, s * 0.06f, p);
                for (int i = 0; i < 3; i++) {
                    float o = s * (0.36f + i * 0.14f);
                    canvas.drawLine(x + o, y + s * 0.1f, x + o, y + s * 0.26f, p);
                    canvas.drawLine(x + o, y + s * 0.74f, x + o, y + s * 0.9f, p);
                    canvas.drawLine(x + s * 0.1f, y + o, x + s * 0.26f, y + o, p);
                    canvas.drawLine(x + s * 0.74f, y + o, x + s * 0.9f, y + o, p);
                }
                break;
            case IMPORTS:  // a ring, partly filled: the gap
                RectF ring = new RectF(cx - s * 0.36f, cy - s * 0.36f, cx + s * 0.36f, cy + s * 0.36f);
                canvas.drawArc(ring, -90, 250, false, p);
                Paint thin = new Paint(p);
                thin.setAlpha(110);
                canvas.drawArc(ring, 170, 100, false, thin);
                canvas.drawCircle(cx, cy, s * 0.04f, p);
                break;
            case REPORT:  // a page with lines
                path.moveTo(x + s * 0.24f, y + s * 0.1f);
                path.lineTo(x + s * 0.6f, y + s * 0.1f);
                path.lineTo(x + s * 0.78f, y + s * 0.28f);
                path.lineTo(x + s * 0.78f, y + s * 0.9f);
                path.lineTo(x + s * 0.24f, y + s * 0.9f);
                path.close();
                canvas.drawPath(path, p);
                for (int i = 0; i < 3; i++) {
                    float ly = y + s * (0.44f + i * 0.14f);
                    canvas.drawLine(x + s * 0.36f, ly, x + s * (i == 2 ? 0.54f : 0.66f), ly, p);
                }
                break;
            case ADD:
                canvas.drawLine(cx, y + s * 0.2f, cx, y + s * 0.8f, p);
                canvas.drawLine(x + s * 0.2f, cy, x + s * 0.8f, cy, p);
                break;
            case ANALYSE:  // play triangle
                p.setStyle(Paint.Style.FILL_AND_STROKE);
                path.moveTo(x + s * 0.3f, y + s * 0.2f);
                path.lineTo(x + s * 0.8f, cy);
                path.lineTo(x + s * 0.3f, y + s * 0.8f);
                path.close();
                canvas.drawPath(path, p);
                break;
            case STOP:
                p.setStyle(Paint.Style.FILL_AND_STROKE);
                canvas.drawRoundRect(new RectF(x + s * 0.28f, y + s * 0.28f, x + s * 0.72f, y + s * 0.72f),
                        s * 0.05f, s * 0.05f, p);
                break;
            case SHARE:  // three linked nodes
                float r = s * 0.09f;
                float ax = x + s * 0.72f, ay = y + s * 0.24f, bx = x + s * 0.28f, by = cy;
                float dx = x + s * 0.72f, dy = y + s * 0.76f;
                canvas.drawLine(ax, ay, bx, by, p);
                canvas.drawLine(bx, by, dx, dy, p);
                canvas.drawCircle(ax, ay, r, p);
                canvas.drawCircle(bx, by, r, p);
                canvas.drawCircle(dx, dy, r, p);
                break;
            case SAVE:  // arrow into a tray
                canvas.drawLine(cx, y + s * 0.14f, cx, y + s * 0.6f, p);
                path.moveTo(x + s * 0.32f, y + s * 0.42f);
                path.lineTo(cx, y + s * 0.62f);
                path.lineTo(x + s * 0.68f, y + s * 0.42f);
                canvas.drawPath(path, p);
                path.reset();
                path.moveTo(x + s * 0.16f, y + s * 0.66f);
                path.lineTo(x + s * 0.16f, y + s * 0.86f);
                path.lineTo(x + s * 0.84f, y + s * 0.86f);
                path.lineTo(x + s * 0.84f, y + s * 0.66f);
                canvas.drawPath(path, p);
                break;
            default:
                break;
        }
    }
}
