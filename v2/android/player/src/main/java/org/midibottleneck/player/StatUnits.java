package org.midibottleneck.player;

/**
 * One form of the rate unit on the Live tab: the core's statistics say "events/sec" in the long form of a
 * cell ("Output rate") and "events/s" in the compact form ("Maximum rate"); the phone shows "events/s" everywhere. Plain Java.
 */
final class StatUnits {
    private StatUnits() {}

    static String unify(String text) {
        if (text == null || text.indexOf("events/sec") < 0) return text;
        return text.replace("events/sec", "events/s");
    }

    /**
     * P16: a value that has to wrap breaks at a natural place, between two values ("12.3 ms / 45.6 ms" breaks after the
     * slash, never inside "12.3 ms"): a space beside a number or before a slash becomes a no-break space, except the one after a
     * slash, a comma or a semicolon, and the one before an opening bracket or "of".
     */
    /**
     * what {@code text.matches("(?s).*\\d.*")} answered (an ASCII digit anywhere; Java's \d is [0-9]), without
     * compiling that pattern on every live update: on the LG G6 profile the pattern build alone was about 10 % of the main thread.
     */
    static boolean hasDigit(String text) {
        for (int i = 0; i < text.length(); i++) {
            final char ch = text.charAt(i);
            if (ch >= '0' && ch <= '9') return true;
        }
        return false;
    }

    static String breakBetweenValues(String text) {
        if (text == null || text.indexOf(' ') < 0) return text;
        if (!hasDigit(text)) return text;   // text without a digit is not a value pair ("not needed" must break at its space)
        if (text.endsWith(".")) return text;   // a sentence (ends with a full stop) breaks at any space; only value pairs keep their values whole
        final int spare = pairWordSpace(text);
        StringBuilder sb = new StringBuilder(text.length());
        for (int i = 0; i < text.length(); i++) {
            char ch = text.charAt(i);
            if (ch == ' ') {
                if (i == spare) { sb.append(' '); continue; }
                char before = i > 0 ? text.charAt(i - 1) : ' ', after = i + 1 < text.length() ? text.charAt(i + 1) : ' ';
                boolean natural = before == '/' || before == ',' || before == ';' || after == '(' || text.startsWith("of ", i + 1);   // "X of Y" breaks before "of", the second value with its prefix on the second line
                // only a space beside a number ("11.6 ms", "worst 2.0") or before a slash is joined; a space between
                // two words stays a place to wrap (the whole "arrival time + fixed 11.6 ms" was one word and was cut as "m" / "s")
                boolean joined = Character.isDigit(before) || Character.isDigit(after) || after == '/';
                sb.append(natural || !joined ? ' ' : '\u00A0');
            } else {
                sb.append(ch);
            }
        }
        return sb.toString();
    }

    /**
     * in a pair ({@link PairText}) the space after the second line's word ("worst 38.9 ms") stays an ordinary one. The line
     * is made smaller to fit its box first (FitText, down to 60 percent), so this is a place to wrap only when even that is too wide (the
     * LG G6 upright cut "worst 38.9 ms" inside "ms"): then the word goes above its number, and the number stays with its unit.
     */
    private static int pairWordSpace(String text) {
        final int line = text.indexOf(PairText.BREAK) + 1;
        if (line == 0) return -1;
        final int space = text.indexOf(' ', line);
        if (space < 0) return -1;
        final String word = text.substring(line, space);
        return word.equals("worst") || word.equals("longest") || word.equals("limit") || word.equals("of") ? space : -1;
    }

    /**
     * the value of a setting's box. Beside a tick box there is little room, so words may go on a second line there ("No" /
     * "limit"; with larger texts it was cut as "No limi" / "t"); a number stays with its unit, and a bracket at the end breaks as below.
     */
    static String boxValue(String text, boolean tick) {
        if (text == null) return "";
        // a sentence with a dash ("Stopped by Android \u2014 retrying") breaks between its words, the dash staying with what follows it
        if (text.contains(" \u2014 ")) return text.replace("\u2014 ", "\u2014\u00A0");
        return tick && !text.endsWith(")") ? breakBetweenValues(text) : breakBeforeLastBracket(text);
    }

    /**
     * a value with a bracketed part at its end ("Lowest delay, no FX (effects on)", "AAudio (OpenSL ES)") that does not fit one line
     * breaks only before the last bracket, so the second part and its brackets go on the second line (the user's rule for paired
     * values: also a value with a single bracket group). Every other space becomes a no-break space; a value with no bracket at its end is not changed in what it shows.
     */
    static String breakBeforeLastBracket(String text) {
        if (text == null) return "";
        int last = text.lastIndexOf(" (");
        boolean two = last >= 0 && text.endsWith(")");   // a bracket group at the end, one or more
        StringBuilder sb = new StringBuilder(text.length());
        for (int i = 0; i < text.length(); i++) {
            char ch = text.charAt(i);
            sb.append(ch == ' ' && !(two && i == last) ? '\u00A0' : ch);
        }
        return sb.toString();
    }
}
