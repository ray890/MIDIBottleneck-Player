package org.midibottleneck.player;

import org.midibottleneck.words.CommonValues;   // shared with the BASSMIDI Companion

import org.midibottleneck.core.route.SynthMidiRoute;

import java.util.List;

/**
 * the lists of common values of the synth tab's number boxes. Plain Java, no Android classes.
 * Checks the lists themselves (ascending, inside the box's range, the default marked "(default)" once, the value in use marked
 * "(current)" only when it is none of the listed ones, no list for a box that is not a number box) and the wiring: every number
 * box of the real Sonivox model has a list, every entry of it lies inside that box's own range, and the default entry is the box's
 * reset value (so picking it is the same as the box's Reset button).
 */
public final class CommonValuesHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static String labels(List<CommonValues.Entry> l) {
        StringBuilder sb = new StringBuilder();
        for (CommonValues.Entry e : l) sb.append(e.label).append('|');
        return sb.toString();
    }

    private static boolean ascending(List<CommonValues.Entry> l) {
        for (int i = 1; i < l.size(); i++) if (l.get(i).value <= l.get(i - 1).value) return false;
        return true;
    }

    private static int count(String all, String part) {
        int n = 0, at = 0;
        while ((at = all.indexOf(part, at)) >= 0) { n++; at += part.length(); }
        return n;
    }

    /** the main screen's boxes (their list follows what the box means now). */
    private static void mainScreen() {
        // the Output-paced timeline allowance list, labels and typed values (same as the PC's common_values.h)
        check(labels(CommonValues.outputPacedList(0)).equals("0 (None)|5 ms|10 ms|20 ms|50 ms|100 ms|125 ms (default)|"), "allowance list: " + labels(CommonValues.outputPacedList(0)));
        check(labels(CommonValues.outputPacedList(37500)).equals("0 (None)|5 ms|10 ms|20 ms|37.5 ms (current)|50 ms|100 ms|125 ms (default)|"), "allowance list with a custom value");
        check(CommonValues.allowanceText(0).equals("None") && CommonValues.allowanceText(500).equals("0.5 ms") && CommonValues.allowanceText(1000000).equals("1000 ms"), "allowance text");
        check(CommonValues.parseAllowanceUs("20") == 20000 && CommonValues.parseAllowanceUs("37.5 ms") == 37500 && CommonValues.parseAllowanceUs("None") == 0
                && CommonValues.parseAllowanceUs("1000") == 1000000 && CommonValues.parseAllowanceUs("1000.5") == -1 && CommonValues.parseAllowanceUs("1500") == -1
                && CommonValues.parseAllowanceUs("") == -1 && CommonValues.parseAllowanceUs("-1") == -1 && CommonValues.parseAllowanceUs("abc") == -1, "allowance typing: 0..1000 ms, None, decimals; others refused");
        check(labels(CommonValues.listForKind(CommonValues.KIND_TEMPO, 10, 400, 100, 100)).equals("50|75|90|100 (default)|110|125|150|200|"), "tempo list");
        check(labels(CommonValues.listForKind(CommonValues.KIND_QUEUE_LENGTH, 1, 1000000, 2000, 2000)).equals("100|500|2,000 (default)|10,000|100,000|"), "queue length list");
        check(labels(CommonValues.listForKind(CommonValues.KIND_QUEUE_WAIT_US, 1, 1800000000, 1000000, 250000)).equals("10,000|50,000|100,000|250,000 (current)|500,000|1,000,000 (default)|5,000,000|"), "queue waiting-time list");
        check(labels(CommonValues.listForKind(CommonValues.KIND_QUEUE_POLYPHONY, 1, 128, 128, 128)).equals("16|32|64|128 (default)|"), "polyphony list stops at the maximum");
        check(labels(CommonValues.listForKind(CommonValues.KIND_BITRATE, 1, 100000000, 31250, 31250)).equals("31,250 (default)|62,500|125,000|250,000|500,000|1,000,000|10,000,000|"), "bitrate list");
        List<CommonValues.Entry> eps = CommonValues.listForKind(CommonValues.KIND_EVENTS_PER_SECOND, 0, 9999999, -1, 3000);
        check(count(labels(eps), "(default)") == 0 && count(labels(eps), "3,000 (current)") == 1, "events per second has no default: " + labels(eps));
        // Note starts/sec has the default 100 (from the core), listed and marked; the polyphony list has nothing above 128
        check(labels(CommonValues.listForKind(CommonValues.KIND_EVENTS_PER_SECOND, 0, 9999999, 100, 100)).equals("100 (default)|1,000|5,000|10,000|20,000|50,000|100,000|500,000|"), "note starts per second list");
        check(labels(CommonValues.listForKind(CommonValues.KIND_QUEUE_POLYPHONY, 1, 100000, 128, 128)).equals("16|32|64|128 (default)|"), "polyphony base list ends at 128");
        check(labels(CommonValues.listForKind(CommonValues.KIND_PROCESSING_US, 0, 1000000, 100, 100)).equals("10|50|100 (default)|500|1,000|5,000|10,000|"), "processing time list");
        check(!CommonValues.hasKind(-1) && !CommonValues.hasKind(4) && CommonValues.listForKind(-1, 0, 100, -1, -1) == null, "no list for no kind");
        for (int k = CommonValues.KIND_TEMPO; k <= CommonValues.KIND_PROCESSING_US; k++) check(CommonValues.hasKind(k) && ascending(CommonValues.listForKind(k, 0, 2000000000L, -1, -1)), "kind " + k + " ascending");
    }

    public static void main(String[] args) {
        mainScreen();
        // ---- which boxes have a list
        for (String id : new String[] { "voices.limit", "reverb.amount", "queue.size", "evbuf.size", "evbuf.step" }) check(CommonValues.has(id), id + " has a list");
        for (String id : new String[] { "sound.buffer", "fixed.delay", "evbuf.waitlimit", "reverb.type", "voices.sounding", "nonsense" }) {
            check(!CommonValues.has(id) && CommonValues.list(id, 0, 100, -1, -1) == null, id + " has no list (a choice box or a figure already has its own)");
        }

        // ---- the lists
        List<CommonValues.Entry> eb = CommonValues.list("evbuf.size", 1, Integer.MAX_VALUE, 4096, 4096);
        check(labels(eb).equals("512|1,024|4,096 (default)|16,384|65,536|262,144|"), "event buffer sizes: " + labels(eb));
        check(ascending(eb), "ascending");
        check(CommonValues.indexOf(eb, 4096) == 2 && CommonValues.indexOf(eb, 5) == -1, "the entry in use is found");

        List<CommonValues.Entry> cur = CommonValues.list("evbuf.size", 1, Integer.MAX_VALUE, 4096, 5000);
        check(labels(cur).equals("512|1,024|4,096 (default)|5,000 (current)|16,384|65,536|262,144|"), "a value in use that is not listed is added and marked: " + labels(cur));
        List<CommonValues.Entry> curListed = CommonValues.list("evbuf.size", 1, Integer.MAX_VALUE, 4096, 16384);
        check(count(labels(curListed), "(current)") == 0 && curListed.size() == eb.size(), "a listed value in use is not marked and not repeated");
        List<CommonValues.Entry> curDefault = CommonValues.list("evbuf.size", 1, Integer.MAX_VALUE, 4096, 4096);
        check(count(labels(curDefault), "(default)") == 1 && count(labels(curDefault), "(current)") == 0, "the default in use shows only (default)");

        List<CommonValues.Entry> q = CommonValues.list("queue.size", 64, 400000, 6000, 6000);
        check(labels(q).equals("1,000|6,000 (default)|20,000|100,000|400,000|"), "queue sizes with the phone's default: " + labels(q));
        List<CommonValues.Entry> qPc = CommonValues.list("queue.size", 64, 400000, 380000, 380000);
        check(labels(qPc).equals("1,000|6,000|20,000|100,000|380,000 (default)|400,000|"), "queue sizes with the PC's default: " + labels(qPc));

        List<CommonValues.Entry> v = CommonValues.list("voices.limit", 1, 256, 64, 100);
        check(labels(v).equals("16|32|64 (default)|100 (current)|128|256|"), "voices stop at the build's maximum: " + labels(v));
        List<CommonValues.Entry> vSmall = CommonValues.list("voices.limit", 1, 40, 40, 40);
        check(labels(vSmall).equals("16|32|40 (default)|"), "a build with 40 voices: its maximum is the default and the last entry: " + labels(vSmall));

        List<CommonValues.Entry> rv = CommonValues.list("reverb.amount", 0, 100, -1, 85);
        check(labels(rv).equals("0|25|50|75|85 (current)|100|"), "reverb amount has no default to mark: " + labels(rv));

        List<CommonValues.Entry> st = CommonValues.list("evbuf.step", 500, 50000, 1000, 1000);
        check(labels(st).equals("500|1,000 (default)|2,000|5,000|10,000|20,000|50,000|"), "steady step: " + labels(st));

        // ---- the wiring: the real model of the synth tab
        SynthTabModel m = SynthTabText.sonivox(new long[SynthMidiRoute.STAT_COUNT], new int[] { 100, 64, 1, 1, 85, 4096, 1, 1, 0 }, null, -1, 34);
        int numbers = 0;
        for (SynthTabModel.Cell c : m.cells()) {
            if (c.kind != SynthTabModel.NUMBER) continue;
            numbers++;
            check(CommonValues.has(c.id), "number box " + c.id + " has a list");
            List<CommonValues.Entry> l = CommonValues.list(c.id, c.min, c.max, c.resetNumber, c.number);
            check(l != null && l.size() >= 3 && ascending(l), c.id + ": a usable ascending list");
            if (l == null) continue;
            for (CommonValues.Entry e : l) check(e.value >= c.min && e.value <= c.max, c.id + ": " + e.value + " is inside " + c.min + " to " + c.max);
            int defaults = count(labels(l), "(default)");
            check(defaults == (c.resetNumber >= 0 ? 1 : 0), c.id + ": exactly one (default) when the box has a reset value: " + labels(l));
            if (c.resetNumber >= 0) {
                int at = CommonValues.indexOf(l, c.resetNumber);
                check(at >= 0 && l.get(at).label.endsWith(" (default)"), c.id + ": the default entry is the reset value");
            }
        }
        check(numbers == 5, "the model has the five number boxes the lists were made for: " + numbers);

        // the FM settings' Sound buffer box (its range is the row's; 10 to 200 stands for it here), with the PC's values
        List<CommonValues.Entry> fb = CommonValues.list("fm.buffer", 10, 200, 40, 55);
        check(fb != null && ascending(fb) && labels(fb).equals("10|20|30|40 (default)|55 (current)|60|80|120|200|"),
                "the FM sound buffer list: inside the range, the default and the value in use marked: " + (fb == null ? "none" : labels(fb)));

        if (failures > 0) { System.out.println(failures + " failure(s)"); System.exit(1); }
        System.out.println("CommonValuesHostTest: ok");
    }
}
