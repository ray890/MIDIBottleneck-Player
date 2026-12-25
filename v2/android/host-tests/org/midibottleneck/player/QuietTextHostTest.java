package org.midibottleneck.player;

/** when a live value may skip the window's measure and layout pass (QuietText.sameBox). */
public final class QuietTextHostTest {
    private static int checks, failures;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    public static void main(String[] args) throws Exception {
        final int W = QuietText.WRAP_CONTENT, MATCH = -1;
        // a reserved 200 px value at full width, one line, 8 px padding
        check(QuietText.sameBox(W, 200, 200, 150f, 8, 1, 1, 1, true), "a shorter text in the reserved box: no new layout");
        check(QuietText.sameBox(W, 200, 200, 192f, 8, 1, 1, 1, true), "a text exactly as wide as the box: no new layout");
        check(!QuietText.sameBox(W, 200, 200, 192.5f, 8, 1, 1, 1, true), "half a pixel wider: it would grow, so a new layout");
        check(!QuietText.sameBox(W, 200, 200, 150f, 8, 2, 1, 1, true), "another line count: a new layout");
        check(!QuietText.sameBox(W, 200, 200, 150f, 8, 1, 1, 2, true), "the present text wrapped: a new layout");
        check(!QuietText.sameBox(W, 200, 200, 150f, 8, 1, 1, 0, true), "no present text layout: a new layout");
        check(!QuietText.sameBox(W, 200, 200, 150f, 8, 1, 1, 1, false), "the text must be fitted to another size: a new layout");
        check(!QuietText.sameBox(W, 230, 200, 150f, 8, 1, 1, 1, true), "the box grew past its reserve for a longer text: a new layout (it may shrink back)");
        check(QuietText.sameBox(W, 180, 200, 150f, 8, 1, 1, 1, true), "a parent that limits it below its reserve: the box stays at that limit");
        check(!QuietText.sameBox(W, 180, 200, 175f, 8, 1, 1, 1, true), "and a text wider than that limit would wrap: a new layout");
        check(!QuietText.sameBox(MATCH, 200, 200, 150f, 8, 1, 1, 1, true), "a match-parent value is left to TextView's own rule");
        check(!QuietText.sameBox(W, 200, 0, 150f, 8, 1, 1, 1, true), "no reserved width: a new layout");
        check(!QuietText.sameBox(W, 0, 200, 150f, 8, 1, 1, 1, true), "not laid out yet: a new layout");
        check(QuietText.sameBox(W, 200, 200, 150f, 8, 2, 2, 2, true), "a pair on two lines that stays two lines: no new layout");
        // StableValueText asks with a width of 0 first and measures only when that passes; that is the same answer
        // only if a wider text never passes where 0 failed
        boolean monotone = true;
        for (int lpw : new int[] { W, MATCH }) for (int vw : new int[] { 0, 150, 200, 250 }) for (int res : new int[] { 0, 200 })
            for (int nl = 1; nl <= 2; nl++) for (int ll = 0; ll <= 2; ll++) for (boolean keeps : new boolean[] { false, true })
                for (float w = 0f; w <= 260f; w += 12.5f)
                    if (!QuietText.sameBox(lpw, vw, res, 0f, 8, nl, 1, ll, keeps) && QuietText.sameBox(lpw, vw, res, w, 8, nl, 1, ll, keeps))
                        monotone = false;
        check(monotone, "a text that fails the box test at width 0 fails it at every width (the measuring can be skipped)");
        check(QuietText.lines("a") == 1 && QuietText.lines("a\nb") == 2 && QuietText.lines("") == 1 && QuietText.lines(null) == 1, "lines");
        // only digits for digits may be written in place
        check(QuietText.compare("83,678 events/s".toCharArray(), "83,912 events/s") == QuietText.DIGITS_ONLY, "other digits, same pattern: in place");
        check(QuietText.compare("0.000 ms".toCharArray(), "0.000 ms") == QuietText.SAME, "the same text: nothing to do");
        check(QuietText.compare("9.999 ms".toCharArray(), "10.000 ms") == QuietText.DIFFERENT, "one digit more: a new layout");
        check(QuietText.compare("99,999".toCharArray(), "999.99") == QuietText.DIFFERENT, "a point for a digit: a new layout");
        check(QuietText.compare("12\n3".toCharArray(), "1\n23") == QuietText.DIFFERENT, "the line break moved: a new layout");
        check(QuietText.compare("5 ms".toCharArray(), "\u0665 ms") == QuietText.DIFFERENT, "a digit of another script (another font): a new layout");
        check(QuietText.compare("".toCharArray(), "") == QuietText.SAME && QuietText.compare("".toCharArray(), "1") == QuietText.DIFFERENT, "an empty text");
        // the view uses the rule (source check: StableValueText is an Android class)
        if (args.length > 0) {
            String src = new String(java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(args[0])), "UTF-8");
            check(src.contains("QuietText.sameBox(") && src.contains("@Override public void requestLayout()") && src.contains("if (quietSet) return;"),
                "StableValueText skips requestLayout only while setting a text that keeps its box");
            check(src.contains("reservedPx = getMinWidth();"), "reserve() records the reserved width");
            // digits are written in place only while the layout draws from the view's own characters
            String inPlace = new String(java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(args[0]).resolveSibling("DigitsInPlace.java")), "UTF-8");
            check(inPlace.contains("layout.getText() != view.getText()"), "a layout of a copy of the text is never written into");
        } else {
            check(false, "the runner passes StableValueText.java");
        }
        System.out.println("QuietTextHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
