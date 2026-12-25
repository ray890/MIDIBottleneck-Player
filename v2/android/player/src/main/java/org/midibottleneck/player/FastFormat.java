package org.midibottleneck.player;

import java.util.Locale;

/**
 * the number texts of the statistics, made without {@link String#format} (which parses its format and builds a
 * Formatter on every call; the synth statistics build about sixty such texts on every screen update). The results are exactly
 * those of {@code String.format(Locale.US, "%,d", v)} and {@code "%.Nf"}: every case that is not simple (negative numbers,
 * values within rounding distance of a tie, huge values) goes to {@code String.format} itself.
 */
public final class FastFormat {
    private FastFormat() { }

    /** Same as {@code String.format(Locale.US, "%,d", v)}. */
    public static String num(long v) {
        if (v < 0) return String.format(Locale.US, "%,d", v);
        if (v < 1000) return Long.toString(v);
        final String digits = Long.toString(v);
        final int n = digits.length();
        final StringBuilder sb = new StringBuilder(n + n / 3);
        for (int i = 0; i < n; i++) {
            if (i > 0 && (n - i) % 3 == 0) sb.append(',');
            sb.append(digits.charAt(i));
        }
        return sb.toString();
    }

    private static final long[] POW10 = {1, 10, 100, 1000, 10000};

    /** Same as {@code String.format(Locale.US, "%.<decimals>f", v)}, decimals 0 to 4. */
    public static String fixed(double v, int decimals) {
        if (decimals < 0 || decimals >= POW10.length || !(v < 1e9) || !(v >= 0) || Double.doubleToRawLongBits(v) < 0)
            return String.format(Locale.US, "%." + Math.max(0, decimals) + "f", v);
        final long scale = POW10[decimals];
        final double scaled = v * scale;
        long whole = (long) scaled;
        final double frac = scaled - whole;
        if (Math.abs(frac - 0.5) < 1e-6) return String.format(Locale.US, "%." + decimals + "f", v);   // near a tie: the exact rule decides
        if (frac > 0.5) whole++;
        if (decimals == 0) return Long.toString(whole);
        final StringBuilder sb = new StringBuilder(12).append(whole / scale).append('.');
        final String fraction = Long.toString(whole % scale);
        for (int i = fraction.length(); i < decimals; i++) sb.append('0');
        return sb.append(fraction).toString();
    }
}
