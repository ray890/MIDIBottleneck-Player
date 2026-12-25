package org.midibottleneck.player;

import org.midibottleneck.words.CommonValues;   // shared with the BASSMIDI Companion

import org.midibottleneck.core.route.SynthMidiRoute;
import org.midibottleneck.words.ExtremeValues;

import java.util.List;

/**
 * a setting set to something extreme has its value text drawn in orange (#9C4400 light, #FFA040 dark), with
 * no word added. Plain Java: the rules (value in the extreme range turns the colour on, a value just outside turns it off), the
 * synth tab's boxes (the voice limit above 16,384 since an earlier change; the event buffer size 1 and 2; nothing else), the colours, the "(extreme)" mark in
 * the lists of common values, the help sentences, and the contrast of the orange on every box fill (the palette's own contrast test
 * also lists these pairs).
 */
public final class ExtremeValuesHostTest {
    private static int failures, checks;

    private static void check(boolean ok, String what) { checks++; if (!ok) { failures++; System.out.println("FAIL: " + what); } }

    private static long[] stats() {
        long[] st = new long[SynthMidiRoute.STAT_COUNT];
        st[SynthMidiRoute.STAT_SAMPLE_RATE] = 22050;
        st[SynthMidiRoute.STAT_BUFFER_FRAMES] = 512;
        st[SynthMidiRoute.STAT_MAX_VOICES] = 65535;
        return st;
    }

    /** The synth tab model for a voice limit and an event buffer size (build maximum 65,535 voices since an earlier change). */
    private static SynthTabModel model(int voices, int bufferSize) {
        int[] s = { 100, voices, 1, 1, 85, 65535, 1, 1, 0 };
        int[] eb = { bufferSize, 0, 0, 0, SynthMidiRoute.FULL_DROP_NEWEST, 2000, SynthMidiRoute.INTAKE_IMMEDIATELY, SynthMidiRoute.STEP_DEFAULT_US, SynthMidiRoute.TIMING_EVEN };
        return SynthTabText.sonivox(stats(), s, null, -1, 34, -1, eb, 2);
    }

    private static boolean extremeCell(SynthTabModel m, String id) {
        SynthTabModel.Cell c = m.cell(id);
        check(c != null, "the box " + id + " exists");
        return c != null && c.extreme;
    }

    public static void main(String[] args) {
        // The rules: in the range -> on, just outside -> off.
        check(!ExtremeValues.phoneVoices(1) && !ExtremeValues.phoneVoices(64) && !ExtremeValues.phoneVoices(8192) && !ExtremeValues.phoneVoices(16384), "voices up to 16,384 are not extreme");
        check(ExtremeValues.phoneVoices(16385) && ExtremeValues.phoneVoices(32768) && ExtremeValues.phoneVoices(65535), "voices above 16,384 are extreme");
        check(ExtremeValues.eventBuffer(1) && ExtremeValues.eventBuffer(2), "event buffer sizes 1 and 2 are extreme");
        check(!ExtremeValues.eventBuffer(3) && !ExtremeValues.eventBuffer(4096), "event buffer size 3 and the default are not extreme");
        // (look review P3-5): at size 2 the Intake line says "1 event", not "1 events"
        check(SynthTabText.intakeCeilingText(2, SynthMidiRoute.INTAKE_PER_BLOCK, 1000).equals("\u2264 1 / block"), "size 2, once per block: one event: " + SynthTabText.intakeCeilingText(2, SynthMidiRoute.INTAKE_PER_BLOCK, 1000));
        check(SynthTabText.intakeCeilingText(2, SynthMidiRoute.INTAKE_STEADY, 2000).startsWith("\u2264 1 / 2 ms"), "size 2, steadily: one event");
        check(SynthTabText.intakeCeilingText(4096, SynthMidiRoute.INTAKE_PER_BLOCK, 1000).equals("\u2264 4,095 / block"), "size 4,096: events");
        check(ExtremeValues.companionSoundBuffer(10) && ExtremeValues.companionSoundBuffer(19), "a companion sound buffer under 20 ms is extreme");
        check(!ExtremeValues.companionSoundBuffer(20) && !ExtremeValues.companionSoundBuffer(40) && !ExtremeValues.companionSoundBuffer(200), "a companion sound buffer of 20 ms or more is not");
        check(ExtremeValues.phoneBox("voices.limit", 32768) && !ExtremeValues.phoneBox("voices.limit", 16384), "the voice limit box follows the voice rule");
        check(ExtremeValues.phoneBox("evbuf.size", 2) && !ExtremeValues.phoneBox("evbuf.size", 3), "the event buffer size box follows its rule");
        check(!ExtremeValues.phoneBox("reverb.amount", 100) && !ExtremeValues.phoneBox("queue.size", 1) && !ExtremeValues.phoneBox("evbuf.step", 500)
                && !ExtremeValues.phoneBox("evbuf.waitlimit", 1), "no other box is ever extreme (tempo and the rest are left alone)");
        // (post-merge review P3-3): a typed number is orange only when the box would take it (as on Windows and Linux)
        check(!ExtremeValues.phoneTyped("evbuf.size", 0, 1, 1000000), "a typed 0 in the event buffer size box is not orange (not a size)");
        check(!ExtremeValues.phoneTyped("evbuf.size", 0, 0, 1000000), "a typed 0 is not orange even when the box's range starts at 0");
        check(!ExtremeValues.phoneTyped("evbuf.size", -1, 1, 1000000), "not a number (-1) is not orange");
        check(ExtremeValues.phoneTyped("evbuf.size", 1, 1, 1000000) && ExtremeValues.phoneTyped("evbuf.size", 2, 1, 1000000) && !ExtremeValues.phoneTyped("evbuf.size", 3, 1, 1000000), "typed 1 and 2 are orange, 3 is not");
        check(ExtremeValues.phoneTyped("voices.limit", 20000, 1, 65535) && !ExtremeValues.phoneTyped("voices.limit", 70000, 1, 65535), "a typed voice limit above the box's maximum is not orange (not taken)");

        // The colours.
        check(ExtremeValues.colour(false) == 0xFF9C4400 && ExtremeValues.colour(true) == 0xFFFFA040, "orange #9C4400 on light, #FFA040 on dark");
        check(Palette.light().extreme() == 0xFF9C4400 && Palette.dark().extreme() == 0xFFFFA040, "the palettes carry the two oranges");
        check(Palette.light().numberValueText(true) == 0xFF9C4400 && Palette.light().numberValueText(false) == Palette.light().accentText, "light: extreme is orange, otherwise the usual teal");
        check(Palette.dark().numberValueText(true) == 0xFFFFA040 && Palette.dark().numberValueText(false) == Palette.dark().accentText, "dark: extreme is orange, otherwise the usual teal");

        // The synth tab's boxes: voice limit.
        check(!extremeCell(model(64, 4096), "voices.limit"), "voice limit 64 (the default): not extreme");
        check(!extremeCell(model(16384, 4096), "voices.limit"), "voice limit 16,384: not extreme");
        check(extremeCell(model(16385, 4096), "voices.limit"), "voice limit 16,385: extreme");
        check(extremeCell(model(65535, 4096), "voices.limit"), "voice limit 65,535: extreme");
        // The synth tab's boxes: event buffer size.
        check(extremeCell(model(64, 1), "evbuf.size"), "event buffer size 1: extreme");
        check(extremeCell(model(64, 2), "evbuf.size"), "event buffer size 2: extreme");
        check(!extremeCell(model(64, 3), "evbuf.size"), "event buffer size 3: not extreme");
        check(!extremeCell(model(64, 4096), "evbuf.size"), "event buffer size 4,096 (the default): not extreme");
        // Nothing else on the tab is marked, whatever the values.
        SynthTabModel worst = model(65535, 1);
        int marked = 0;
        for (SynthTabModel.Cell c : worst.cells()) if (c.extreme) { marked++; check(c.id.equals("voices.limit") || c.id.equals("evbuf.size"), "only the voice limit and the buffer size are marked, not " + c.id); }
        check(marked == 2, "exactly two boxes are marked when both settings are extreme: " + marked);
        for (SynthTabModel.Cell c : worst.cells()) check(c.note.indexOf("xtreme") < 0 && c.value.indexOf("xtreme") < 0, "no word 'extreme' is added to the box " + c.id);

        // The lists of common values: the entries in the extreme range say "(extreme)", the others do not.
        List<CommonValues.Entry> voices = CommonValues.list("voices.limit", 1, 65535, 64, 64);
        StringBuilder sb = new StringBuilder();
        for (CommonValues.Entry e : voices) sb.append(e.label).append('|');
        check(sb.toString().equals("16|32|64 (default)|128|256|512|1,024|2,048|4,096|8,192|16,384|32,768 (extreme)|65,535 (extreme)|"), "the voice list marks 32,768 and 65,535: " + sb);
        check(CommonValues.list("voices.limit", 1, 16384, 64, 64).toString().indexOf("xtreme") < 0 && !CommonValues.list("voices.limit", 1, 16384, 64, 64).get(0).label.contains("extreme"), "a build with 16,384 voices has none marked");
        List<CommonValues.Entry> buf = CommonValues.list("evbuf.size", 1, 1000000, 4096, 2);
        boolean twoMarked = false, otherMarked = false;
        for (CommonValues.Entry e : buf) { if (e.value == 2) twoMarked = e.label.equals("2 (extreme) (current)"); else if (e.label.contains("extreme")) otherMarked = true; }
        check(twoMarked && !otherMarked, "a current buffer size of 2 says (extreme), the usual sizes do not");

        // The help says what orange means.
        check(SynthTabText.sonivox(stats(), new int[] { 100, 64, 1, 1, 85, 65535, 1, 1, 0 }, null, -1, 34).cell("voices.limit").help.contains("orange")
                && SynthTabText.sonivox(stats(), new int[] { 100, 64, 1, 1, 85, 65535, 1, 1, 0 }, null, -1, 34).cell("evbuf.size").help.contains("Sizes 1 and 2"), "the two boxes' help explains the orange");

        // Contrast: the orange reads on every fill an editable box can have (the palette's own list holds the same pairs, tested by PaletteHostTest).
        for (Palette p : new Palette[] { Palette.light(), Palette.dark() }) {
            String t = p.dark ? "dark" : "light";
            check(Palette.contrast(p.extreme(), p.tonal) >= 4.5, t + ": orange on the box fill");
            check(Palette.contrast(p.extreme(), p.tonalPressed) >= 4.5, t + ": orange on the pressed box fill");
            check(Palette.contrast(p.extreme(), p.surface) >= 4.5, t + ": orange on the surface");
            check(Palette.contrast(p.extreme(), p.background) >= 4.5, t + ": orange on the page");
            boolean listed = false;
            for (Palette.Pair pr : p.pairs()) if (pr.name.startsWith("extreme value")) listed = true;
            check(listed, t + ": the orange is in the palette's contrast list");
        }

        System.out.println(checks + " checks, " + failures + " failures");
        if (failures != 0) System.exit(1);
    }
}
