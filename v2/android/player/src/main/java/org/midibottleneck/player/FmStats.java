package org.midibottleneck.player;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * (project decision of 12-23): the FM page's Statistics tab as named
 * groups of figures, one figure to a line. No Android classes (FmStatsHostTest). The figures come from the lines
 * FmRouteTarget::statistics() gives ("Label: value    Label: value"); names, and the order inside a group, are those of the
 * Windows tab. A figure with nothing to say yet (no sound output opened so far) keeps its place and shows "--"; one that this phone
 * or setting never gives is left out (project decision of 12-23 part 2).
 */
final class FmStats {
    static final String NONE = "--";

    static final class Figure {
        final String key, caption;
        final boolean part;        // belongs to the figure above it: indented
        String value = NONE;
        boolean hidden;
        Figure(String key, String caption, boolean part) { this.key = key; this.caption = caption; this.part = part; }
    }

    static final class Group {
        final String title;
        final List<Figure> figures = new ArrayList<Figure>();
        Group(String title) { this.title = title; }
    }

    final List<Group> groups = new ArrayList<Group>();
    /** Sentences that are no figure (a refused rate, a stopped output), one to a line; "" when there is nothing to say. */
    String notes = "";
    private final Map<String, Figure> byKey = new LinkedHashMap<String, Figure>();
    private String[] seen = new String[0];
    private int seenAuto = -1;
    private String counting = "";   // the sound output that has given a count of its gaps

    FmStats() {
        group("Voices");
        add("Voice limit", false); add("Maximum", true); add("Voices reserved", true); add("Engine resets", true);
        add("Refused voice limit", false); add("Times", true);
        add("Voices playing", false); add("Most", true);
        add("Automatic voice limit", false); add("Cap", true); add("Allowed now", true); add("Faded out", true);
        group("Messages");
        add("Received", false); add("Dropped", false); add("Too late", true); add("Skipped at Stop", false);
        add("Queued", false); add("Blocks carried over", false);
        group("Engine");
        add("Given to engine", false); add("Refused", true); add("Played", true); add("Late", true);
        group("Sound");
        add("Sample rate", false); add("Sound output", false);
        add("Rate", "Output rate", false); add("Callback", "Callback", false);
        add("Sound gaps", false); add("slow block", "After a slow block", true); add("ran dry", "Output ran out", true);
        add("Slow blocks", false);
        figure("Refused voice limit").hidden = figure("Times").hidden = true;   // only after a refusal, which follows a change of the setting
    }

    private void group(String title) { groups.add(new Group(title)); }
    private void add(String name, boolean part) { add(name, name, part); }
    private void add(String key, String caption, boolean part) {
        final Figure f = new Figure(key, caption, part);
        groups.get(groups.size() - 1).figures.add(f);
        byKey.put(key, f);
    }
    Figure figure(String key) { return byKey.get(key); }

    /**
     * Takes one reading; true when a line changed (nothing is taken apart otherwise). autoOn: the Automatic voice limit setting,
     * which is known before the first Play, when the reading has no line for it.
     */
    boolean take(String[] lines, boolean autoOn) {
        final int auto = autoOn ? 1 : 0;
        if (auto == seenAuto && java.util.Arrays.equals(lines, seen)) return false;
        seen = lines.clone();
        seenAuto = auto;
        final Map<String, String> now = new LinkedHashMap<String, String>();
        final StringBuilder text = new StringBuilder();
        boolean output = false, counted = false;
        for (String line : lines) {
            final int colon = line.indexOf(": ");
            if (colon <= 0 || !byKey.containsKey(line.substring(0, colon))) {
                if (text.length() > 0) text.append('\n');
                text.append(line);
                continue;
            }
            final boolean sink = line.startsWith("Sound output: ");
            output |= sink;
            for (String piece : line.split(" {4}")) {
                final int at = piece.indexOf(": ");
                if (at <= 0) continue;
                final String key = piece.substring(0, at), value = piece.substring(at + 2);
                // the stream's own count, only there when this output can count at all; the count since the last reset is the last line's
                if (sink && key.equals("Sound gaps")) { counted = true; continue; }
                split(now, key, value);
            }
        }
        // only written when it is not 0, or as part of its line
        if (now.containsKey("Received")) { zero(now, "Too late"); zero(now, "Skipped at Stop"); }
        now.put("Automatic voice limit", autoOn ? "on" : "off");
        for (Figure f : byKey.values()) { final String v = now.get(f.key); f.value = v == null ? NONE : v; }
        for (String k : new String[] { "Cap", "Allowed now", "Faded out" }) figure(k).hidden = !autoOn;
        for (String k : new String[] { "Refused voice limit", "Times" }) figure(k).hidden = !now.containsKey(k);
        // one reading without the count (the output was busy at that moment, or Android has stopped it) is no output that
        // cannot count: three rows left the page and came back, and what a person was reading jumped. Only another output's name decides anew.
        final String sinkName = now.get("Sound output");
        if (counted) counting = sinkName;
        final boolean counts = counted || (output && (sinkName.equals(counting) || (sinkName.startsWith("Stopped") && !counting.isEmpty())));
        for (String k : new String[] { "Sound gaps", "slow block", "ran dry" }) {
            figure(k).hidden = output && !counts;
            if (!output) figure(k).value = NONE;
        }
        notes = text.toString();
        return true;
    }

    /** "12 (3 too late)" and "4 (slow block 1, ran dry 3)" hold more than one figure; every other value is one. */
    private static void split(Map<String, String> now, String key, String value) {
        final int open = value.indexOf(" (");
        if (open > 0 && value.endsWith(" too late)")) {
            now.put(key, value.substring(0, open));
            now.put("Too late", value.substring(open + 2, value.length() - " too late)".length()));
        } else if (open > 0 && value.startsWith("slow block ", open + 2) && value.endsWith(")")) {
            now.put(key, value.substring(0, open));
            final int dry = value.indexOf(", ran dry ", open);
            if (dry < 0) return;
            now.put("slow block", value.substring(open + 2 + "slow block ".length(), dry));
            now.put("ran dry", value.substring(dry + ", ran dry ".length(), value.length() - 1));
        } else now.put(key, value);
    }

    private static void zero(Map<String, String> now, String key) { if (!now.containsKey(key)) now.put(key, "0"); }
}
