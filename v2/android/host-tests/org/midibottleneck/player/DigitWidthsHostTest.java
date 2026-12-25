package org.midibottleneck.player;

/** DigitWidths hands back only widths that a real measuring of the same digit pattern gave, and stops when digits differ. */
public final class DigitWidthsHostTest {
    private static int checks, failures;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    /** A font: every character 10 wide, except digits that may differ. */
    private static final class Font implements DigitWidths.Measure {
        final boolean equalDigits;
        int calls;
        Font(boolean equalDigits) { this.equalDigits = equalDigits; }
        @Override public float width(CharSequence t) {
            calls++;
            float w = 0;
            for (int i = 0; i < t.length(); i++) {
                char c = t.charAt(i);
                w += (!equalDigits && c == '1') ? 7.3f : 10.1f;
            }
            return w;
        }
    }

    public static void main(String[] args) {
        check("000 / 0".equals(DigitWidths.pattern("203 / 9")), "pattern writes digits as 0");
        check(DigitWidths.pattern("events/s") == null, "no digits: no pattern");
        check(DigitWidths.pattern("0 / 0") == null, "only zeros: nothing to share");

        Font f = new Font(true);
        DigitWidths d = new DigitWidths();
        float a = d.width("203 / 9", f), b = d.width("203 / 9", f), c = d.width("517 / 4", f);
        check(f.calls == 3, "measured until two different texts agree: " + f.calls);
        float e = d.width("888 / 2", f);
        check(f.calls == 3 && e == f.width("888 / 2"), "trusted pattern: no measuring, same width");
        check(a == b && b == c, "equal widths");
        check(d.width("12 / 3", f) == f.width("12 / 3") && !d.isOff(), "another pattern is measured");

        Font g = new Font(false);
        DigitWidths h = new DigitWidths();
        float x = h.width("23", g), y = h.width("13", g);
        check(x == g.width("23") && y == g.width("13"), "unequal digits: real widths");
        check(h.isOff(), "unequal digits switch the shortcut off");
        int before = g.calls;
        float z = h.width("45", g);
        check(g.calls == before + 1 && z == g.width("45"), "off: every text measured");

        System.out.println("DigitWidthsHostTest: " + checks + " checks, " + failures + " failures");
        if (failures > 0) System.exit(1);
    }
}
