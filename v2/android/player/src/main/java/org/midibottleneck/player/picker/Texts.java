package org.midibottleneck.player.picker;

import java.text.DateFormat;
import java.text.SimpleDateFormat;
import java.util.Calendar;
import java.util.Date;
import java.util.Locale;
import java.util.TimeZone;

/** Dates and groups of the Recent list (plain Java, host-tested; the clock and time zone are passed in). */
public final class Texts {
    private Texts() { }

    public static final int TODAY = 0, YESTERDAY = 1, EARLIER = 2;
    public static final String[] GROUP_LABELS = { "Today", "Yesterday", "Earlier" };

    private static long startOfDay(long t, TimeZone tz) {
        Calendar c = Calendar.getInstance(tz, Locale.US);
        c.setTimeInMillis(t);
        c.set(Calendar.HOUR_OF_DAY, 0); c.set(Calendar.MINUTE, 0); c.set(Calendar.SECOND, 0); c.set(Calendar.MILLISECOND, 0);
        return c.getTimeInMillis();
    }

    /** TODAY, YESTERDAY or EARLIER (a time in the future counts as today). */
    public static int group(long now, long t, TimeZone tz) {
        long today = startOfDay(now, tz);
        if (t >= today) return TODAY;
        Calendar y = Calendar.getInstance(tz, Locale.US);
        y.setTimeInMillis(today);
        y.add(Calendar.DAY_OF_MONTH, -1);
        return t >= y.getTimeInMillis() ? YESTERDAY : EARLIER;
    }

    /** The time of day for today and yesterday ("9:41 AM"), else the date ("Oct 29", with the year when it is not this year's). */
    public static String when(long now, long t, TimeZone tz, Locale loc) {
        if (group(now, t, tz) != EARLIER) {
            DateFormat f = DateFormat.getTimeInstance(DateFormat.SHORT, loc);
            f.setTimeZone(tz);
            return f.format(new Date(t));
        }
        Calendar a = Calendar.getInstance(tz, Locale.US), b = Calendar.getInstance(tz, Locale.US);
        a.setTimeInMillis(now); b.setTimeInMillis(t);
        SimpleDateFormat f = new SimpleDateFormat(a.get(Calendar.YEAR) == b.get(Calendar.YEAR) ? "MMM d" : "MMM d, yyyy", loc);
        f.setTimeZone(tz);
        return f.format(new Date(t));
    }
}
