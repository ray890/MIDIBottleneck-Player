package org.midibottleneck.player;

/** the "?" / reset icons are centred on the box's top border and never touch the value text. Run without arguments. */
public final class IconOverlayHostTest {
    private static int checks, failures;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    public static void main(String[] args) {
        // Layout of EditableValueBox: padding 6 dp, caption (sp x font scale), 2 dp gap, then the value. Icon 36 dp, touch 40 dp.
        int[] densities = { 160, 240, 320, 420, 480, 560, 640 };   // dpi
        float[] scales = { 0.85f, 1.0f, 1.15f, 1.3f, 1.5f, 2.0f };
        int[] captionSp = { 9, 10, 11, 12 };
        for (int dpi : densities) {
            float d = dpi / 160f;
            for (float fs : scales) {
                for (int sp : captionSp) {
                    int touch = Math.round(40 * d), icon = Math.round(36 * d);
                    int boxTop = 1234;
                    int captionH = Math.round(sp * 1.25f * d * fs);
                    int valueTop = boxTop + Math.round(6 * d) + captionH + Math.round(2 * d);
                    int bar = IconOverlayGeometry.barTop(boxTop, valueTop, touch, icon);
                    int top = IconOverlayGeometry.circleTop(bar, touch, icon);
                    int lastRow = top + icon - 1;
                    String at = dpi + " dpi, font scale " + fs + ", caption " + sp + " sp";
                    check(lastRow <= valueTop - 1, "the circle ends above the value text (" + at + ")");
                    check(top < boxTop && top + icon > boxTop, "half outside, half inside the box (" + at + ")");
                    // centred on the border line; only when the value text is too close for that (a small caption) the circle sits
                    // higher, with its last pixel row exactly 1 px above the value's first row (the user's "0 or 1 pixel higher")
                    check(Math.abs(top + icon / 2 - boxTop) <= 1 || lastRow == valueTop - 1, "centred on the top border line, or flush above the value (" + at + ")");
                }
            }
        }
        int bar = IconOverlayGeometry.barTop(100, 100 + 6 * 3 + 40 + 2 * 3, 120, 108);
        check(IconOverlayGeometry.circleTop(bar, 120, 108) + 54 == 100, "3x density: the circle's middle is on the border line");
        int tight = IconOverlayGeometry.barTop(100, 110, 120, 108);
        check(IconOverlayGeometry.circleTop(tight, 120, 108) + 108 <= 110, "a value close under the border: the circle stays above it");
        check(IconOverlayGeometry.barTop(100, IconOverlayGeometry.UNKNOWN, 120, 108) == 100 - 54 - 6, "no value known: centred only");
        System.out.println("IconOverlayHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
