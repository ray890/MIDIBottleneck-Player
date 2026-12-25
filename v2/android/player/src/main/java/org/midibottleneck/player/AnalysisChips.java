package org.midibottleneck.player;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.text.TextPaint;
import android.util.TypedValue;
import android.view.View;
import android.view.ViewGroup;
import android.view.accessibility.AccessibilityNodeInfo;

/**
 * The compact controls of the Analysis page: slim rounded "chips" (a one-line control that shows its current value and
 * opens a short list, switches a setting, or does one thing) and the row that lays them out and wraps them onto a second
 * line when the screen is narrow. Drawn by hand with the {@link Palette} colours, in the page's existing text size; the
 * touch target of every chip is the full 48 dp height although the drawn chip is slimmer. The marks (tick, arrow) are drawn
 * as shapes, so no font has to have them.
 */
final class AnalysisChips {
    private AnalysisChips() { }

    static final int ACTION = 0, DROPDOWN = 1, TOGGLE = 2;
    /** The height of the drawn chip and of its touch target (dp). */
    static final int CHIP_DP = 36, TARGET_DP = 48;

    /** One chip. {@link #ACTION} does one thing, {@link #DROPDOWN} shows a value and opens a list, {@link #TOGGLE} is a tick setting. */
    static final class Chip extends View {
        private final Palette pal;
        private final int kind;
        private final float density;
        private final TextPaint text = new TextPaint(Paint.ANTI_ALIAS_FLAG), bold = new TextPaint(Paint.ANTI_ALIAS_FLAG);
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG), mark = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF box = new RectF();
        private final Path path = new Path();
        private String label;
        private boolean checked;

        Chip(Context c, Palette pal, int kind, String label) {
            super(c);
            this.pal = pal;
            this.kind = kind;
            this.label = label;
            density = c.getResources().getDisplayMetrics().density;
            text.setTextSize(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, Ui.LABEL, c.getResources().getDisplayMetrics()));
            text.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            bold.setTextSize(text.getTextSize());
            bold.setTypeface(Typeface.create("sans-serif-medium", Typeface.BOLD));
            line.setStyle(Paint.Style.STROKE);
            mark.setStyle(Paint.Style.STROKE);
            mark.setStrokeCap(Paint.Cap.ROUND);
            mark.setStrokeJoin(Paint.Join.ROUND);
            mark.setStrokeWidth(2f * density);
            setClickable(true);
            setFocusable(true);
        }

        String label() { return label; }

        /** Changes the shown text; the chip is measured again only when it changed. */
        void setLabel(String value) {
            if (value == null) value = "";
            if (value.equals(label)) return;
            label = value;
            requestLayout();
            invalidate();
        }

        boolean isChecked() { return checked; }

        void setChecked(boolean value) {
            if (checked == value) return;
            checked = value;
            invalidate();
            sendAccessibilityEvent(android.view.accessibility.AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
        }

        @Override public void setEnabled(boolean enabled) {
            super.setEnabled(enabled);
            invalidate();
        }

        private float dp(float v) { return v * density; }

        /** A drop-down shows its first word quietly and the rest (the current choice) in bold, as design C does; the other kinds are one plain text. */
        private boolean split() { return kind == DROPDOWN && AnalysisText.captionAndValue(label)[1].length() > 0; }

        private float labelWidth() {
            if (!split()) return text.measureText(label);
            final String[] parts = AnalysisText.captionAndValue(label);
            return text.measureText(parts[0] + " ") + bold.measureText(parts[1]);
        }

        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            float w = dp(12) * 2 + labelWidth();
            if (kind == TOGGLE) w += dp(18 + 6);
            if (kind == DROPDOWN) w += dp(6 + 10);
            int width = Math.max(Math.round(w), Math.round(dp(Ui.TOUCH)));
            setMeasuredDimension(resolveSize(width, widthSpec), resolveSize(Math.round(dp(TARGET_DP)), heightSpec));
        }

        @Override protected void onDraw(Canvas canvas) {
            final boolean on = isEnabled();
            final boolean lit = kind == TOGGLE && checked && on;
            final float gap = (getHeight() - dp(CHIP_DP)) / 2f;
            box.set(dp(0.5f), gap + dp(0.5f), getWidth() - dp(0.5f), getHeight() - gap - dp(0.5f));
            final float radius = dp(CHIP_DP) / 2f;
            final boolean pressed = isPressed() && on;
            final int fillColor = !on ? pal.disabledFill : lit ? (pressed ? pal.tonalPressed : pal.tonal) : pressed ? pal.tonal : pal.surface;
            fill.setStyle(Paint.Style.FILL);
            fill.setColor(fillColor);
            canvas.drawRoundRect(box, radius, radius, fill);
            line.setStrokeWidth(isFocused() ? dp(2) : Math.max(1f, dp(1)));
            line.setColor(isFocused() ? pal.accent : !on ? pal.outline : lit ? pal.tonal : pal.inputBorder);
            canvas.drawRoundRect(box, radius, radius, line);

            final int textColor = !on ? pal.disabledText : kind == ACTION ? pal.accentText : pal.text;
            text.setColor(textColor);
            final float cy = getHeight() / 2f;
            float x = dp(12);
            if (kind == TOGGLE) {
                // a tick when on, an empty small box outline when off: the state is readable without colour
                final float s = dp(18), top = cy - s / 2f;
                if (checked) {
                    mark.setColor(on ? pal.accentText : pal.disabledText);
                    path.reset();
                    path.moveTo(x + s * 0.18f, top + s * 0.54f);
                    path.lineTo(x + s * 0.42f, top + s * 0.78f);
                    path.lineTo(x + s * 0.84f, top + s * 0.26f);
                    canvas.drawPath(path, mark);
                } else {
                    mark.setColor(on ? pal.textSecondary : pal.disabledText);
                    mark.setStrokeWidth(dp(1.5f));
                    canvas.drawRoundRect(x + s * 0.16f, top + s * 0.16f, x + s * 0.84f, top + s * 0.84f, dp(3), dp(3), mark);
                    mark.setStrokeWidth(2f * density);
                }
                x += dp(18 + 6);
            }
            final Paint.FontMetrics fm = text.getFontMetrics();
            final float baseline = cy - (fm.ascent + fm.descent) / 2f;
            if (split()) {
                final String[] parts = AnalysisText.captionAndValue(label);
                text.setColor(on ? pal.textSecondary : pal.disabledText);
                canvas.drawText(parts[0] + " ", x, baseline, text);
                bold.setColor(textColor);
                canvas.drawText(parts[1], x + text.measureText(parts[0] + " "), baseline, bold);
            } else {
                canvas.drawText(label, x, baseline, text);
            }
            if (kind == DROPDOWN) {
                mark.setColor(on ? pal.textSecondary : pal.disabledText);
                final float cx = getWidth() - dp(12) - dp(5), w = dp(5), h = dp(2.5f);
                path.reset();
                path.moveTo(cx - w, cy - h);
                path.lineTo(cx, cy + h);
                path.lineTo(cx + w, cy - h);
                canvas.drawPath(path, mark);
            }
        }

        @Override public void onInitializeAccessibilityNodeInfo(AccessibilityNodeInfo info) {
            super.onInitializeAccessibilityNodeInfo(info);
            info.setClassName(kind == TOGGLE ? "android.widget.CheckBox" : "android.widget.Button");
            if (kind == TOGGLE) {
                info.setCheckable(true);
                info.setChecked(checked);
            }
        }
    }

    /** Lays chips out left to right and starts a new line when the next one does not fit; every line is as high as its tallest chip. */
    static final class Flow extends ViewGroup {
        private final int gap;

        Flow(Context c, int gapDp) {
            super(c);
            gap = Math.round(gapDp * c.getResources().getDisplayMetrics().density);
        }

        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            final int maxWidth = Math.max(0, MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight());
            int x = 0, y = 0, rowHeight = 0, widest = 0;
            for (int i = 0; i < getChildCount(); i++) {
                final View v = getChildAt(i);
                if (v.getVisibility() == GONE) continue;
                v.measure(MeasureSpec.makeMeasureSpec(maxWidth, MeasureSpec.AT_MOST), MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
                final int w = v.getMeasuredWidth(), h = v.getMeasuredHeight();
                if (x > 0 && x + w > maxWidth) {
                    y += rowHeight;
                    x = 0;
                    rowHeight = 0;
                }
                x += w + gap;
                rowHeight = Math.max(rowHeight, h);
                widest = Math.max(widest, x - gap);
            }
            y += rowHeight;
            setMeasuredDimension(resolveSize(widest + getPaddingLeft() + getPaddingRight(), widthSpec),
                    resolveSize(y + getPaddingTop() + getPaddingBottom(), heightSpec));
        }

        @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
            final int maxRight = r - l - getPaddingRight();
            int x = getPaddingLeft(), y = getPaddingTop(), rowHeight = 0;
            for (int i = 0; i < getChildCount(); i++) {
                final View v = getChildAt(i);
                if (v.getVisibility() == GONE) continue;
                final int w = v.getMeasuredWidth(), h = v.getMeasuredHeight();
                if (x > getPaddingLeft() && x + w > maxRight) {
                    y += rowHeight;
                    x = getPaddingLeft();
                    rowHeight = 0;
                }
                v.layout(x, y, x + w, y + h);
                x += w + gap;
                rowHeight = Math.max(rowHeight, h);
            }
        }
    }
}
