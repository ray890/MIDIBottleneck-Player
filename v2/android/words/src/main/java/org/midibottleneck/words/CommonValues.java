package org.midibottleneck.words;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

/**
 * decided 2026-11-17): the list of common values a synth number box offers when it is touched and held.
 * Pure data (no Android classes; host-tested). A box has a list when {@link #has} says so; the base values are the same on the
 * PC (frontends/win32 and frontends/gtk use midibn/app/common_values.h), and each platform adds its own default (marked
 * "(default)") and the value in use now when it is none of the listed ones (marked "(current)"). "Custom..." is added by the
 * dialog, after the last entry, and starts typing.
 * shared by the player and the BASSMIDI Companion (its voice limit box, "companion.voices"); it was in the player.
 */
public final class CommonValues {
    private CommonValues() {}

    public static final class Entry {
        public final long value;
        public final String label;
        Entry(long value, String label) { this.value = value; this.label = label; }
    }

    public static final String CURRENT_MARK = " (current)";

    /** The sentence the box's help gains. */
    public static final String HINT = "Touch and hold the box for a list of common values.";

    // up to 65,535 (a box lists only the values its build allows; 16,384 since an earlier change)
    private static final long[] VOICES = { 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65535 };
    private static final long[] REVERB = { 0, 25, 50, 75, 100 };
    private static final long[] QUEUE = { 1000, 6000, 20000, 100000, 400000 };
    private static final long[] EVENT_BUFFER = { 512, 1024, 4096, 16384, 65536, 262144 };
    private static final long[] STEP_US = { 500, 1000, 2000, 5000, 10000, 20000, 50000 };
    // the BASSMIDI Companion's voice limit (1,000 was its maximum before; the box lists only the values inside its range)
    private static final long[] COMPANION_VOICES = { 16, 32, 64, 128, 256, 512, 1000, 2048, 4096, 8192, 16384, 32768, 65536, 100000 };

    // the Sound buffer boxes, in milliseconds (the companion's and the player's FM settings); the same numbers as the
    // PC's SoundBufferMs list (common_values.h). A box lists only the values inside its own range.
    private static final long[] SOUND_BUFFER_MS = { 5, 10, 20, 30, 40, 60, 80, 120, 200, 300 };

    // the main screen's boxes. Their list follows what the box means now; the core says which (the numbers are
    // midibn::app::CommonBox in core/include/midibn/app/common_values.h; -1 = none).
    public static final int KIND_TEMPO = 5, KIND_QUEUE_LENGTH = 6, KIND_QUEUE_WAIT_US = 7, KIND_QUEUE_POLYPHONY = 8,
            KIND_BITRATE = 9, KIND_EVENTS_PER_SECOND = 10, KIND_PROCESSING_US = 11, KIND_PROCESSING_MS = 12;
    private static final long[] TEMPO = { 50, 75, 90, 100, 110, 125, 150, 200 };
    private static final long[] QUEUE_LENGTH = { 100, 500, 2000, 10000, 100000 };
    private static final long[] QUEUE_WAIT_US = { 10000, 50000, 100000, 500000, 1000000, 5000000 };
    private static final long[] QUEUE_POLYPHONY = { 16, 32, 64, 128 };   // the box goes up to 128
    private static final long[] BITRATE = { 31250, 62500, 125000, 250000, 500000, 1000000, 10000000 };
    private static final long[] EVENTS_PER_SECOND = { 1000, 5000, 10000, 20000, 50000, 100000, 500000 };
    private static final long[] PROCESSING_US = { 10, 50, 100, 500, 1000, 5000, 10000 };

    // the Output-paced timeline allowance in microseconds (0 = None .. 1,000,000), listed as milliseconds;
    // the same values as midibn::app::CommonBox::OutputPacedAllowanceUs (core/include/midibn/app/common_values.h).
    public static final long ALLOWANCE_MAX_US = 1000000;
    private static final long[] OUTPUT_PACED_US = { 0, 5000, 10000, 20000, 50000, 100000, 125000 };
    public static final long OUTPUT_PACED_DEFAULT_US = 125000;   // the same as midibn::app::kDefaultOutputPacedAllowanceUs (settings_store.h)

    /** The allowance as the box and the row show it: 0 is "None", else milliseconds without trailing zeros ("0.5 ms", "20 ms"). */
    public static String allowanceText(long us) {
        if (us <= 0) return "None";
        long whole = us / 1000, frac = us % 1000;
        if (frac == 0) return whole + " ms";
        String f = String.format(Locale.US, "%03d", frac);
        while (f.endsWith("0")) f = f.substring(0, f.length() - 1);
        return whole + "." + f + " ms";
    }

    /** The common allowances (labels as the PC lists them: "0 (None)", "5 ms", ..., "125 ms (default)") plus the value in use when it is none of them ("(current)"). */
    public static List<Entry> outputPacedList(long currentUs) {
        List<Long> values = new ArrayList<Long>();
        for (long v : OUTPUT_PACED_US) values.add(v);
        if (currentUs > 0 && currentUs <= ALLOWANCE_MAX_US && !values.contains(currentUs)) values.add(currentUs);
        Collections.sort(values);
        List<Entry> out = new ArrayList<Entry>();
        for (long v : values) {
            String label = v == 0 ? "0 (None)" : allowanceText(v);
            if (v == OUTPUT_PACED_DEFAULT_US) label += UiWords.DEFAULT_MARK;   // (owner, 12-10: "Add 125ms to the allowance choices, and make it the default"): 125 ms is the start value
            if (v != 0 && !contains(OUTPUT_PACED_US, v)) label += CURRENT_MARK;
            out.add(new Entry(v, label));
        }
        return out;
    }

    /**
     * What typed text means as an allowance in microseconds: a number of milliseconds (decimals allowed) or "None";
     * -1 when it is not a number or lies outside 0 to 1,000 ms.
     */
    public static long parseAllowanceUs(String text) {
        if (text == null) return -1;
        String t = text.trim().toLowerCase(Locale.US).replace(',', '.');
        if (t.endsWith("ms")) t = t.substring(0, t.length() - 2).trim();
        if (t.equals("none")) return 0;
        if (!t.matches("[0-9]+(\\.[0-9]*)?|\\.[0-9]+")) return -1;
        try {
            long us = Math.round(Double.parseDouble(t) * 1000.0);
            return us >= 0 && us <= ALLOWANCE_MAX_US ? us : -1;
        } catch (NumberFormatException e) { return -1; }
    }

    private static long[] baseForKind(int kind) {
        switch (kind) {
            case KIND_TEMPO: return TEMPO;
            case KIND_QUEUE_LENGTH: return QUEUE_LENGTH;
            case KIND_QUEUE_WAIT_US: return QUEUE_WAIT_US;
            case KIND_QUEUE_POLYPHONY: return QUEUE_POLYPHONY;
            case KIND_BITRATE: return BITRATE;
            case KIND_EVENTS_PER_SECOND: return EVENTS_PER_SECOND;
            case KIND_PROCESSING_US: return PROCESSING_US;
            case KIND_PROCESSING_MS: return PROCESSING_US;   // the same microsecond values, listed as milliseconds
            default: return null;
        }
    }

    /** True when a main-screen box of this kind has a list. */
    public static boolean hasKind(int kind) { return baseForKind(kind) != null; }

    /** The list for a main-screen box of {@code kind} (null = none); as {@link #list}. */
    public static List<Entry> listForKind(int kind, long min, long max, long def, long current) {
        List<Entry> list = build(baseForKind(kind), min, max, def, current);
        if (kind != KIND_PROCESSING_MS || list == null) return list;
        List<Entry> ms = new ArrayList<Entry>();
        for (Entry e : list) ms.add(new Entry(e.value, usAsMs3(e.value) + e.label.substring(format(e.value).length())));
        return ms;
    }

    /** microseconds as milliseconds with three decimals: 100 -> "0.100", 4163 -> "4.163". */
    public static String usAsMs3(long us) { return String.format(Locale.US, "%d.%03d", us / 1000, us % 1000); }

    private static long[] base(String id) {
        if ("voices.limit".equals(id)) return VOICES;
        if ("reverb.amount".equals(id)) return REVERB;
        if ("queue.size".equals(id)) return QUEUE;
        if ("evbuf.size".equals(id)) return EVENT_BUFFER;
        if ("evbuf.step".equals(id)) return STEP_US;
        if ("companion.voices".equals(id)) return COMPANION_VOICES;
        if ("companion.buffer".equals(id) || "fm.buffer".equals(id)) return SOUND_BUFFER_MS;
        return null;
    }

    /** True when the box {@code id} has a list of common values. */
    public static boolean has(String id) { return base(id) != null; }

    public static String format(long v) { return String.format(Locale.US, "%,d", v); }

    /**
     * The list for box {@code id}: the base values inside {@code min} to {@code max}, plus the default ({@code def}; -1 = the box
     * has none) and the value in use ({@code current}; -1 = unknown), in ascending order. Null when the box has no list.
     */
    public static List<Entry> list(String id, long min, long max, long def, long current) { return build(base(id), id, min, max, def, current); }

    /** {@code id}: the synth tab box the list is for; an entry in its extreme range says "(extreme)"; null = a main-screen box (nothing is extreme there). */
    private static List<Entry> build(long[] b, long min, long max, long def, long current) { return build(b, null, min, max, def, current); }

    private static List<Entry> build(long[] b, String id, long min, long max, long def, long current) {
        if (b == null) return null;
        List<Long> values = new ArrayList<Long>();
        for (long v : b) if (v >= min && v <= max) values.add(v);
        if (def >= min && def <= max && !values.contains(def)) values.add(def);
        if (current >= min && current <= max && !values.contains(current)) values.add(current);
        Collections.sort(values);
        List<Entry> out = new ArrayList<Entry>();
        for (long v : values) {
            String label = format(v);
            if (id != null && ExtremeValues.phoneBox(id, v)) label += ExtremeValues.LIST_MARK;
            if (v == def) label += UiWords.DEFAULT_MARK;
            else if (v == current && !contains(b, v)) label += CURRENT_MARK;
            out.add(new Entry(v, label));
        }
        return out;
    }

    private static boolean contains(long[] a, long v) { for (long x : a) if (x == v) return true; return false; }

    /** The index of {@code value} in {@code list} (the entry to preselect), or -1. */
    public static int indexOf(List<Entry> list, long value) {
        for (int i = 0; i < list.size(); i++) if (list.get(i).value == value) return i;
        return -1;
    }
}
