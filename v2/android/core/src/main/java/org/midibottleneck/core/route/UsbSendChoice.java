package org.midibottleneck.core.route;

import java.util.ArrayList;
import java.util.Collection;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.atomic.AtomicReference;

/**
 * The two remembered "USB sending" choices and the plain mark that decides which one a device uses.
 *
 * NORMAL is the choice for every device (default Honest). MARKED is the choice for a device the user has marked as "loses
 * notes when several messages share a transfer" (default Honest = one message per transfer). The mark is set by hand; there
 * is no built-in list of devices. A device is recognised by {@link #key}: vendor id, product id and product text, plus the
 * serial number when Android shows one to the app.
 * Plain Java; thread safe (the sender reads the choice on its own thread).
 */
public final class UsbSendChoice {
    private UsbSendChoice() { }

    /** The choice of all devices that are not marked. */
    public static final AtomicReference<UsbSendMode> NORMAL = new AtomicReference<UsbSendMode>(UsbSendMode.HONEST_MODE);
    /** The choice of the marked devices. */
    public static final AtomicReference<UsbSendMode> MARKED = new AtomicReference<UsbSendMode>(UsbSendMode.HONEST_MODE);

    /**
     * The user's own Large-batches numbers, kept apart for the normal and the marked choice: they stay when the
     * user switches to Honest or Adaptive and come back when Large is chosen again. Always a LARGE mode.
     */
    public static final AtomicReference<UsbSendMode> LARGE_NORMAL = new AtomicReference<UsbSendMode>(UsbSendMode.defaultLarge());
    public static final AtomicReference<UsbSendMode> LARGE_MARKED = new AtomicReference<UsbSendMode>(UsbSendMode.defaultLarge());

    /** The remembered Large numbers of one group (the defaults when none were ever set). */
    public static UsbSendMode largeFor(boolean marked) {
        UsbSendMode m = (marked ? LARGE_MARKED : LARGE_NORMAL).get();
        return m != null && m.kind == UsbSendMode.LARGE ? m : UsbSendMode.defaultLarge();
    }

    /** The user chose {@code mode} for a group: if it is Large, its numbers are remembered for that group. Returns true when they changed. */
    public static boolean rememberLarge(UsbSendMode mode, boolean marked) {
        if (mode == null || mode.kind != UsbSendMode.LARGE) return false;
        AtomicReference<UsbSendMode> ref = marked ? LARGE_MARKED : LARGE_NORMAL;
        boolean changed = !mode.equals(ref.get());
        ref.set(mode);
        return changed;
    }

    /**
     * Reads the stored Large numbers of a group when the app starts. {@code largeStored} is the separate text (new in
     * may be empty); {@code choiceStored} is the stored choice itself: an older version kept the numbers only
     * there, so a Large choice seeds the numbers when no separate text exists (no loss on upgrade).
     */
    public static void restoreLarge(String largeStored, String choiceStored, boolean marked) {
        UsbSendMode m = largeStored == null || largeStored.trim().isEmpty() ? null : UsbSendMode.parse(largeStored);
        if (m == null || m.kind != UsbSendMode.LARGE) m = UsbSendMode.parse(choiceStored);
        (marked ? LARGE_MARKED : LARGE_NORMAL).set(m.kind == UsbSendMode.LARGE ? m : UsbSendMode.defaultLarge());
    }

    private static final CopyOnWriteArrayList<String> MARKS = new CopyOnWriteArrayList<String>();

    /** "vvvv:pppp|product|serial" (hex ids; product and serial may be empty). */
    public static String key(int vendorId, int productId, String product, String serial) {
        return String.format("%04x:%04x|%s|%s", vendorId & 0xffff, productId & 0xffff, clean(product), clean(serial));
    }

    private static String clean(String s) {
        if (s == null) return "";
        return s.replace('\n', ' ').replace('\r', ' ').replace('|', '/').trim();
    }

    /** The "vvvv:pppp" part of a key. */
    public static String ids(String key) {
        int bar = key == null ? -1 : key.indexOf('|');
        return bar < 0 ? (key == null ? "" : key) : key.substring(0, bar);
    }

    /** The product text of a key (may be empty). */
    public static String product(String key) {
        String[] p = split(key);
        return p[1];
    }

    private static String[] split(String key) {
        String[] out = { "", "", "" };
        if (key == null) return out;
        String[] p = key.split("\\|", -1);
        for (int i = 0; i < 3 && i < p.length; i++) out[i] = p[i];
        return out;
    }

    /** Same device: same ids and product text, and the same serial unless one of the two has no serial (not readable yet). */
    public static boolean same(String a, String b) {
        if (a == null || b == null) return false;
        String[] x = split(a), y = split(b);
        if (!x[0].equals(y[0]) || !x[1].equals(y[1])) return false;
        return x[2].isEmpty() || y[2].isEmpty() || x[2].equals(y[2]);
    }

    public static boolean isMarked(String key) {
        if (key == null || key.isEmpty()) return false;
        for (String m : MARKS) if (same(m, key)) return true;
        return false;
    }

    /** Marks or unmarks a device. Returns true when something changed. */
    public static boolean setMarked(String key, boolean marked) {
        if (key == null || key.isEmpty()) return false;
        boolean changed = false;
        if (marked) {
            if (!isMarked(key)) { MARKS.add(key); changed = true; }
        } else {
            for (String m : new ArrayList<String>(MARKS)) if (same(m, key)) { MARKS.remove(m); changed = true; }
        }
        return changed;
    }

    /** All marks (for storing). */
    public static List<String> marks() { return new ArrayList<String>(MARKS); }

    /** Replaces all marks (when the stored list is read back). */
    public static void setMarks(Collection<String> keys) {
        MARKS.clear();
        if (keys != null) for (String k : keys) if (k != null && !k.isEmpty() && !isMarked(k)) MARKS.add(k);
    }

    /** The mode in force for a device. */
    public static UsbSendMode modeFor(String key) {
        UsbSendMode m = (isMarked(key) ? MARKED : NORMAL).get();
        return m == null ? UsbSendMode.HONEST_MODE : m;
    }

    /** A live source for the sender of that device: re-reads the mark and the choice before every transfer. */
    public static UsbSendMode.Source sourceFor(final String key) {
        return new UsbSendMode.Source() {
            @Override public UsbSendMode get() { return modeFor(key); }
        };
    }

    /** Text of the marks for storing: one key per line. */
    public static String encodeMarks(Collection<String> keys) {
        StringBuilder sb = new StringBuilder();
        for (String k : keys) {
            if (sb.length() > 0) sb.append('\n');
            sb.append(k);
        }
        return sb.toString();
    }

    /** Reads {@link #encodeMarks} text; damaged lines (no ids part) are skipped. */
    public static List<String> decodeMarks(String text) {
        List<String> out = new ArrayList<String>();
        if (text == null) return out;
        for (String line : text.split("\n")) {
            String t = line.trim();
            if (t.matches("[0-9a-f]{4}:[0-9a-f]{4}\\|.*") && !out.contains(t)) out.add(t);
        }
        return out;
    }
}
