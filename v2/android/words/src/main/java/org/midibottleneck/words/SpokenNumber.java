package org.midibottleneck.words;

/**
 * What a screen reader says for a number box. A description on a view replaces the text inside it (TalkBack reads a node's
 * description, and its text only when there is none), so a box that explained its touches never said its number.
 */
public final class SpokenNumber {
    private SpokenNumber() { }

    /** The box's fixed description with the number now in it: "Voice limit: 500, tap to type a number ...". */
    public static String of(CharSequence description, CharSequence value) {
        final String d = description == null ? "" : description.toString(), v = value == null ? "" : value.toString().trim();
        if (v.isEmpty() || d.isEmpty()) return d.isEmpty() ? v : d;
        final int at = d.indexOf(": ");
        return at < 0 ? d + ": " + v : d.substring(0, at + 2) + v + ", " + d.substring(at + 2);
    }

    /** A figure in words: "Sounding: 12", "Queue fill: 3 %, Send limit used 73 %"; only the caption while there is no value. */
    public static String figure(CharSequence caption, CharSequence... values) {
        final StringBuilder s = new StringBuilder();
        for (CharSequence v : values) {
            String t = v == null ? "" : v.toString().trim().replaceAll("\\s*\n\\s*/", " /").replaceAll("\\s*\n\\s*", ", ");
            if (t.equals("--") || t.equals("\u2014")) t = "no value";   // a screen reader passes over a dash
            if (!t.isEmpty()) s.append(s.length() == 0 ? "" : ", ").append(t);
        }
        return s.length() == 0 ? caption.toString() : caption + ": " + s;
    }

    /** A typed whole number with more digits than a long holds (18 always fit). */
    public static boolean tooLong(CharSequence typed) { return typed != null && typed.toString().trim().matches("[0-9]{19,}"); }

    /** The description of a box that has nothing special: its name, its range and its touches. */
    public static String help(CharSequence name, long min, long max) {
        return name + ": tap to type a number from " + min + " to " + max + ", or drag sideways on the box to change it";
    }
}
