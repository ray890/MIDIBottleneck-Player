package org.midibottleneck.player;

import org.midibottleneck.words.UiWords;

import java.util.ArrayList;
import java.util.List;

/** Plain-Java test of the Compact view's plan: the order, Voices per key and Voice limit in SOUND, Memory among the EVENT BUFFER figures, the number/unit split, the table split, no "(default)" on a closed box. */
public final class SynthCompactPlanHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static boolean has(List<SynthTabModel.Cell> cells, String id) {
        for (SynthTabModel.Cell c : cells) if (c.id.equals(id)) return true;
        return false;
    }

    private static List<SynthTabModel.Cell> cellsOf(SynthTabModel.Group g) {
        List<SynthTabModel.Cell> out = new ArrayList<SynthTabModel.Cell>();
        for (List<SynthTabModel.Cell> r : g.rows) out.addAll(r);
        return out;
    }

    public static void main(String[] args) {
        SynthTabModel m = SynthTabText.sonivox(null, new int[] { 100, 64, 1, 1, 85, 4096, 1, 1, 0, 0, 0, 2 }, null, -1, 34);
        SynthCompactPlan p = SynthCompactPlan.of(m);

        check(!p.settings.isEmpty() && p.settings.get(p.settings.size() - 1) != null, "settings groups exist");
        SynthTabModel.Group sound = null;
        for (SynthTabModel.Group g : p.settings) {
            check(!g.title.equals(UiWords.GROUP_VOICES), "no VOICES settings group in the compact view");
            if (g.title.equals(UiWords.GROUP_SOUND)) sound = g;
        }
        check(sound != null, "SOUND is a settings group");
        if (sound != null) {
            List<SynthTabModel.Cell> cs = cellsOf(sound);
            check(has(cs, "voices.limit") && has(cs, "voices.samekey"), "Voice limit and Voices per key are in SOUND");
            check(cs.get(0).id.equals("voices.limit") && cs.get(1).id.equals("voices.samekey"), "they are the first two rows of SOUND, Voice limit first");
        }
        // settings groups hold no figures
        for (SynthTabModel.Group g : p.settings) for (SynthTabModel.Cell c : cellsOf(g)) check(c.kind != SynthTabModel.STAT, "no figure in settings: " + c.id);
        // the figures: Memory is in EVENT BUFFER
        SynthCompactPlan.Figures eb = null, voices = null;
        for (SynthCompactPlan.Figures f : p.figures) { if (f.title.equals(UiWords.GROUP_EVENT_BUFFER)) eb = f; if (f.title.equals(UiWords.GROUP_VOICES)) voices = f; }
        check(eb != null && has(eb.lines, "evbuf.memory"), "Memory is a line of the EVENT BUFFER figures");
        check(voices != null && has(voices.lines, "voices.sounding"), "VOICES figures keep Sounding");
        // "Keep up under heavy load" stays out of the compact SOUND-less pages: it is on the Advanced page, so not in this plan's settings of the normal groups
        boolean keepInPlan = false;
        for (SynthTabModel.Group g : p.settings) for (SynthTabModel.Cell c : cellsOf(g)) if (c.caption.startsWith("Keep up")) keepInPlan = true;
        check(!keepInPlan, "Keep up under heavy load is not in the compact settings groups");
        // every cell of every group is in the plan (nothing lost)
        for (SynthTabModel.Group g : m.groups) for (List<SynthTabModel.Cell> r : g.rows) for (SynthTabModel.Cell c : r) {
            boolean found = false;
            for (SynthTabModel.Group s : p.settings) if (has(cellsOf(s), c.id)) found = true;
            for (SynthCompactPlan.Figures f : p.figures) if (has(f.lines, c.id)) found = true;
            check(found, "cell kept in the plan: " + c.id);
            if (c.kind == SynthTabModel.CHOICE) check(!c.value.endsWith(" (default)"), "closed box shows no (default): " + c.id + " = " + c.value);
        }

        // number / unit
        check(SynthCompactPlan.number("12.3 %").equals("12.3") && SynthCompactPlan.unit("12.3 %").equals("%"), "number and unit of 12.3 %");
        check(SynthCompactPlan.number("1,234 (0.0 %)").equals("1,234") && SynthCompactPlan.unit("1,234 (0.0 %)").equals("(0.0 %)"), "number and unit with a bracket");
        check(SynthCompactPlan.number("none yet").equals("none yet") && SynthCompactPlan.unit("none yet").isEmpty(), "a non-number is all number part");
        check(SynthCompactPlan.number("-3 dB").equals("-3") && SynthCompactPlan.unit("-3 dB").equals("dB"), "negative number");
        check(SynthCompactPlan.number(PairText.worst("3", "0.8 ms")).equals("3") && SynthCompactPlan.unit(PairText.worst("3", "0.8 ms")).equals("worst 0.8 ms"), "late messages: the number, then its worst case whole");
        check(SynthCompactPlan.number(PairText.slash("0", "30,000")).equals("0") && SynthCompactPlan.unit(PairText.slash("0", "30,000")).equals("/ 30,000"), "a number of its limit");
        check(SynthCompactPlan.valueWidth(1000, 300, 600) == 600 && SynthCompactPlan.valueWidth(1000, 500, 650) == 650, "a value that leaves its name room keeps its width");
        check(SynthCompactPlan.valueWidth(1000, 200, 990) == 800 && SynthCompactPlan.valueWidth(1000, 500, 2000) == 700, "a long value wraps, its name stays");
        check(SynthCompactPlan.number("off").equals("off") && SynthCompactPlan.unit("42").isEmpty(), "single word values");

        // table split: whole groups, both columns used
        int split = SynthCompactPlan.tableSplit(p.figures, false);
        check(split >= 1 && split <= p.figures.size(), "table split in range: " + split);
        int left = 0, right = 0;
        for (int i = 0; i < p.figures.size(); i++) { if (i < split) left += p.figures.get(i).height(false); else right += p.figures.get(i).height(false); }
        check(Math.abs(left - right) <= Math.max(left, right) / 2 + 3, "columns roughly equal: " + left + " / " + right);

        // pairing: only half-width groups pair, pairs never overlap
        boolean[] pw = SynthCompactPlan.pairedWithNext(p.settings);
        for (int i = 0; i + 1 < pw.length; i++) check(!(pw[i] && pw[i + 1]), "pairs do not overlap at " + i);
        check(pw.length == p.settings.size() && !pw[pw.length - 1], "last group is never paired with a next");

        // the BASSMIDI plan also builds
        SynthTabModel.Group none = new SynthTabModel.Group("X");
        check(SynthCompactPlan.pairedWithNext(new ArrayList<SynthTabModel.Group>()).length == 0 && !SynthCompactPlan.half(none), "empty cases");

        if (failures == 0) System.out.println("SynthCompactPlanHostTest: all passed");
        else { System.out.println("SynthCompactPlanHostTest: " + failures + " failed"); System.exit(1); }
    }
}
