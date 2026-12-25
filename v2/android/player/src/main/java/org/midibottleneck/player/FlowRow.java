package org.midibottleneck.player;

import android.content.Context;
import android.view.View;
import android.view.ViewGroup;

/**
 * the tools of the Channels page on a wide screen: one line, and more lines only when the text size or the width asks for it
 * ({@link ChannelGridLayout#flowLines}). What follows the child {@code left} stands at the right edge of the line, as "Show song values" does upright.
 */
final class FlowRow extends ViewGroup {
    private final int gap;
    private View firstRight;
    private int[] lines = new int[0];

    FlowRow(Context c, int gapPx) { super(c); gap = gapPx; }

    /** This view and the ones after it stand at the right edge of the line, or together on a line of their own when one line is too short. */
    void setFirstRight(View v) { firstRight = v; }

    private int[] widthsShown() {
        final int[] w = new int[getChildCount()];
        for (int i = 0; i < w.length; i++) w[i] = getChildAt(i).getVisibility() == GONE ? -1 : getChildAt(i).getMeasuredWidth();
        return w;
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        final int width = MeasureSpec.getSize(widthSpec), room = Math.max(0, width - getPaddingLeft() - getPaddingRight());
        for (int i = 0; i < getChildCount(); i++) {
            final View v = getChildAt(i);
            if (v.getVisibility() != GONE) v.measure(MeasureSpec.makeMeasureSpec(room, MeasureSpec.AT_MOST), MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
        }
        lines = ChannelGridLayout.flowTogether(widthsShown(), firstRight == null ? -1 : indexOfChild(firstRight), room, gap);
        int h = getPaddingTop() + getPaddingBottom(), last = -1;
        for (int i = 0; i < lines.length; i++) if (lines[i] > last) { last = lines[i]; h += lineHeight(last) + (last > 0 ? gap / 2 : 0); }
        setMeasuredDimension(width, h);
    }

    private int lineHeight(int line) {
        int h = 0;
        for (int i = 0; i < lines.length; i++) if (lines[i] == line) h = Math.max(h, getChildAt(i).getMeasuredHeight());
        return h;
    }

    @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
        int y = getPaddingTop(), line = 0;
        for (int i = 0; i < lines.length; ) {
            if (lines[i] < 0) { i++; continue; }
            line = lines[i];
            int to = i, used = 0;
            while (to < lines.length && (lines[to] < 0 || lines[to] == line)) { if (lines[to] >= 0) used += getChildAt(to).getMeasuredWidth() + gap; to++; }
            final int h = lineHeight(line), spare = Math.max(0, r - l - getPaddingLeft() - getPaddingRight() - (used - gap));
            int x = getPaddingLeft();
            for (; i < to; i++) {
                final View v = getChildAt(i);
                if (v == firstRight && x > getPaddingLeft()) x += spare;
                if (lines[i] < 0) continue;
                v.layout(x, y + (h - v.getMeasuredHeight()) / 2, x + v.getMeasuredWidth(), y + (h - v.getMeasuredHeight()) / 2 + v.getMeasuredHeight());
                x += v.getMeasuredWidth() + gap;
            }
            y += h + gap / 2;
        }
    }
}
