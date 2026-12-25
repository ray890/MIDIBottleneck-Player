package org.midibottleneck.player;

import org.midibottleneck.words.UiWords;

import java.util.ArrayList;
import java.util.List;

/**
 * (design.md section 3): the "Compact view" of the Sonivox and BASSMIDI tabs as plain data (no
 * Android classes; host-tested). The same model, laid out the second way:
 * <ul>
 * <li>{@link #settings}: every box the user can change, in the groups' order, the groups with settings only; Voice limit and
 * Voices per key move into SOUND (one row, first);</li>
 * <li>{@link #figures}: every figure, in the groups' order, as the Windows window's table: a heading, one line per figure
 * (name left, number right, unit grey), and the Show details lines of the same group as grey lines inside it. The event buffer's
 * Memory figure is a line of EVENT BUFFER here.</li>
 * </ul>
 * The cells are the model's own objects, so the view's refresh finds them by id as before.
 */
final class SynthCompactPlan {
    /** One group of the table: its figure lines, and the details lines that belong to it (shown only while Show details is on). */
    static final class Figures {
        final String title;
        final List<SynthTabModel.Cell> lines = new ArrayList<SynthTabModel.Cell>();
        final List<SynthTabModel.Cell> details = new ArrayList<SynthTabModel.Cell>();
        Figures(String title) { this.title = title; }
        /** The number of table lines the group takes (heading counted as one). */
        int height(boolean detailsOpen) { return 1 + lines.size() + (detailsOpen ? details.size() : 0); }
    }

    final List<SynthTabModel.Group> settings = new ArrayList<SynthTabModel.Group>();
    final List<Figures> figures = new ArrayList<Figures>();

    static final String VOICE_LIMIT_ID = "voices.limit";

    static SynthCompactPlan of(SynthTabModel m) {
        final SynthCompactPlan p = new SynthCompactPlan();
        final List<SynthTabModel.Cell> toSound = new ArrayList<SynthTabModel.Cell>();
        for (SynthTabModel.Group g : m.groups) {
            final SynthTabModel.Group s = new SynthTabModel.Group(g.title);
            final Figures f = new Figures(g.title);
            for (List<SynthTabModel.Cell> row : g.rows) {
                final List<SynthTabModel.Cell> editable = new ArrayList<SynthTabModel.Cell>();
                for (SynthTabModel.Cell c : row) {
                    if (c.kind == SynthTabModel.STAT) f.lines.add(c); else editable.add(c);
                }
                if (editable.isEmpty()) continue;
                if (g.title.equals(UiWords.GROUP_VOICES)) {
                    // VOICES has no other setting: Voice limit, Voices per key and Automatic voice limit go to SOUND, on one row.
                    // (project decision of 12-14: keep "the original grid layout intention"): the earlier change's own row for the
                    // tick box left half the width empty beside it; tick boxes are no longer taller than their neighbours
                    toSound.addAll(editable);
                }
                else s.row(editable.toArray(new SynthTabModel.Cell[0]));
            }
            if (!s.rows.isEmpty()) p.settings.add(s);
            for (SynthTabModel.Part part : m.parts) if (part.title.equals(g.title)) f.details.addAll(part.cells);
            p.figures.add(f);
        }
        if (!toSound.isEmpty()) {
            SynthTabModel.Group sound = null;
            for (SynthTabModel.Group s : p.settings) if (s.title.equals(UiWords.GROUP_SOUND)) sound = s;
            if (sound == null) {   // (a synth with no SOUND setting: SOUND is made, right after the groups that come before it)
                sound = new SynthTabModel.Group(UiWords.GROUP_SOUND);
                int at = 0;
                for (SynthTabModel.Group s : p.settings) if (order(s.title) < order(UiWords.GROUP_SOUND)) at++;
                p.settings.add(at, sound);
            }
            // the first row of SOUND, Voice limit first, then Voices per key, side by side (two small
            // boxes on one row instead of two rows of one, which left most of the width empty)
            sound.rows.add(0, new ArrayList<SynthTabModel.Cell>(toSound));
        }
        // the parts that are not a page group (MIDI IN, ABOUT THE SYNTH) are groups of the table with details only
        for (SynthTabModel.Part part : m.parts) {
            boolean known = false;
            for (Figures f : p.figures) if (f.title.equals(part.title)) known = true;
            if (known) continue;
            final Figures f = new Figures(part.title);
            f.details.addAll(part.cells);
            p.figures.add(f);
        }
        return p;
    }

    private static int order(String title) {
        for (int i = 0; i < SynthTabText.TITLES.length; i++) if (SynthTabText.TITLES[i].equals(title)) return i;
        return SynthTabText.TITLES.length;
    }

    /** A settings group that needs only half of the width: one box, and not a long one. */
    static boolean half(SynthTabModel.Group g) {
        if (g.rows.size() != 1 || g.rows.get(0).size() != 1) return false;
        final SynthTabModel.Cell c = g.rows.get(0).get(0);
        return c.kind == SynthTabModel.NUMBER || (c.longest != null && c.longest.length() <= 18);
    }

    /** For each settings group: true when it sits beside the next one (both need only half of the width; pairs never overlap). */
    static boolean[] pairedWithNext(List<SynthTabModel.Group> groups) {
        final boolean[] out = new boolean[groups.size()];
        for (int i = 0; i + 1 < groups.size(); i++) {
            if (half(groups.get(i)) && half(groups.get(i + 1))) { out[i] = true; i++; }
        }
        return out;
    }

    /** The table in two columns (landscape): how many groups stay in the left column (whole groups; the columns about equally tall). */
    static int tableSplit(List<Figures> groups, boolean detailsOpen) {
        int total = 0;
        for (Figures f : groups) total += f.height(detailsOpen);
        int sum = 0;
        for (int i = 0; i < groups.size(); i++) {
            final int h = groups.get(i).height(detailsOpen);
            if (sum + h / 2.0 > total / 2.0) return Math.max(1, i);
            sum += h;
        }
        return groups.size();
    }

    // ------------------------------------------------------------------------------------------------ the table's text

    /** The number part of a table value ("12.3" of "12.3 %", "1,234" of "1,234 (0.0 %)"); a value that is not a number ("none yet", "off") is all number part, unit empty. */
    static String number(String value) {
        final int sp = split(value);
        if (sp <= 0 || !startsNumeric(value)) return value;
        return value.substring(0, sp);
    }

    /** The grey part: what follows the number ("%", "ms", "(0.0 %)", "of 9,812"); empty when there is none. */
    static String unit(String value) {
        final int sp = split(value);
        if (sp <= 0 || !startsNumeric(value)) return "";
        return value.substring(sp + 1);
    }

    /** Where the number ends: at the first space, or at a pair's own line break ("3", then "worst 0.8 ms"; PairText), whichever comes first. */
    private static int split(String value) {
        final int sp = value.indexOf(' '), br = value.indexOf(PairText.BREAK);
        return sp < 0 ? br : (br < 0 ? sp : Math.min(sp, br));
    }

    /**
     * The width of a line's value, of the {@code room} it shares with the line's name: its own width, unless that leaves the name
     * less than it needs and less than three tenths of the room; then the value wraps and the name keeps that much. A long value
     * ("7.1 ms until played ...") took the whole line before, and its name was gone.
     */
    static int valueWidth(int room, int name, int value) {
        final int keep = Math.min(name, room * 3 / 10);
        return room - value >= keep ? value : Math.max(0, room - keep);
    }

    private static boolean startsNumeric(String v) {
        final char c = v.charAt(0);
        return c >= '0' && c <= '9' || ((c == '-' || c == '+') && v.length() > 1 && Character.isDigit(v.charAt(1)));
    }
}
