package org.midibottleneck.player;

import org.midibottleneck.core.route.SynthMidiRoute;

/**
 * Plain-Java test of the pure parts of the one synth tab (P15, Step 3): the tab's title and greyed state, the sound output
 * choices (no "Automatic", only OpenSL ES below Android 8.1, the default constant), the level meter's words and numbers
 * (LEVEL, PEAK, red above 0 dB, the volume that holding CLIP sets), and the model of the tab for Sonivox and for the BASSMIDI
 * companion (every old statistic still shown somewhere, nothing invented, a problem never hidden in the closed details,
 * boxes you can set have ranges, no synth gives "--").
 */
public final class SynthTabHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    /** the page's boxes that are shown (not hidden), row by row, as "id,id;id;..." (all groups, or one group by title). */
    private static String pageShown(SynthTabModel m) { return pageShown(m, null); }
    private static String pageShown(SynthTabModel m, String group) {
        StringBuilder sb = new StringBuilder();
        for (SynthTabModel.Group g : m.groups) {
            if (group != null && !g.title.equals(group)) continue;
            sb.append(g.title).append(':');
            for (java.util.List<SynthTabModel.Cell> r : g.rows) {
                for (SynthTabModel.Cell c : r) if (!c.hidden) sb.append(c.id).append(',');
                sb.append(';');
            }
        }
        return sb.toString();
    }

    /** Which boxes stand where, without their values: group titles and rows of ids, then the details' ids. */
    private static String layout(SynthTabModel m) {
        final StringBuilder b = new StringBuilder();
        for (SynthTabModel.Group g : m.groups) { b.append(g.title).append(':'); for (java.util.List<SynthTabModel.Cell> r : g.rows) { b.append('|'); for (SynthTabModel.Cell c : r) b.append(c.id).append(' '); } }
        for (SynthTabModel.Cell c : m.details) b.append('/').append(c.id);
        return b.toString();
    }

    private static long[] stats() {
        long[] st = new long[SynthMidiRoute.STAT_COUNT];
        st[SynthMidiRoute.STAT_SAMPLE_RATE] = 22050;
        st[SynthMidiRoute.STAT_BUFFER_FRAMES] = 512;               // 23.2 ms
        st[SynthMidiRoute.STAT_BLOCKS] = 1000;
        st[SynthMidiRoute.STAT_BUFFERS] = 250;
        st[SynthMidiRoute.STAT_RENDER_US] = 250L * 2320;           // 10 % of the buffer on average
        st[SynthMidiRoute.STAT_MAX_RENDER_US] = 11610;             // 50 %
        st[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = 500;
        st[SynthMidiRoute.STAT_RING_CAPACITY] = 65536;
        st[SynthMidiRoute.STAT_RING_PENDING] = 6554;               // 10 %
        st[SynthMidiRoute.STAT_QUEUE_LIMIT] = 6000; st[SynthMidiRoute.STAT_QUEUE_WANTED] = 6000; st[SynthMidiRoute.STAT_QUEUE_PENDING] = 600; st[SynthMidiRoute.STAT_QUEUE_PEAK] = 900;   // 10 %
        st[SynthMidiRoute.STAT_VOICES] = 12;
        st[SynthMidiRoute.STAT_VOICE_LIMIT] = 64;
        st[SynthMidiRoute.STAT_MAX_VOICES] = 4096;
        st[SynthMidiRoute.STAT_NOTES_STOLEN] = 3;
        st[SynthMidiRoute.STAT_SINK_KIND] = 2;
        st[SynthMidiRoute.STAT_UNDERRUNS] = 0;
        st[SynthMidiRoute.STAT_GOVERNOR_ON] = 1;
        return st;
    }

    private static int[] settings() { return new int[] { 100, 64, 1, 1, 85, 4096, 1, 1, 0 }; }

    private static String value(SynthTabModel m, String id) {
        SynthTabModel.Cell c = m.cell(id);
        return c == null ? "(missing " + id + ")" : c.value;
    }

    /** A value's width at size 1: values are drawn with letters of one width, 0.6 of the text size (measured on the LG G6). */
    private static float mono(CharSequence t) { return 0.605f * t.length(); }

    /** The page's widths for the row of Output and Mode on a screen of so many pixels, as the page works them out; null = a line each. */
    private static int[] outputModeWidths(SynthTabModel m, int px, float density, float text) {
        final SynthTabModel.Cell[] two = { m.cell("sound.output"), m.cell("sound.mode") };
        final int[] need = new int[2];
        final float em = 14 * density * text;
        for (int i = 0; i < 2; i++) need[i] = (int) Math.ceil(FairShare.widestPiece(two[i].mayShow, false, new FairShare.Width() {
            @Override public float of(CharSequence t) { return mono(t) * em; }
        })) + 2 + 2 * Math.round(10 * density);
        return FairShare.steady(need, px - 2 * Math.round(16 * density), Math.round(8 * density));
    }

    /** Output, then Mode, on one line; the line stays as it is whatever they show; no two lone settings under each other. */
    private static void outputAndModeRow() {
        final int[] s = java.util.Arrays.copyOf(settings(), 10);
        final java.util.Set<String> seen = new java.util.HashSet<String>();
        for (int sdk : new int[] { 24, 34 }) for (int out = 0; out <= 2; out++) for (int mode = 0; mode <= 2; mode++) for (int state = 0; state < 10; state++) {
            s[7] = out; s[9] = mode;
            long[] st = null;
            if (state > 0) {
                st = java.util.Arrays.copyOf(stats(), Math.max(stats().length, SynthMidiRoute.STAT_EFFECTS_GRANTED + 1));
                st[SynthMidiRoute.STAT_SINK_KIND] = (state - 1) % 3;
                st[SynthMidiRoute.STAT_EFFECTS_GRANTED] = (state - 1) / 3 - 1;
                st[SynthMidiRoute.STAT_OUTPUT_LOST] = state == 9 ? 1 : 0;
            }
            final SynthTabModel m = SynthTabText.sonivox(st, s, null, -1, sdk);
            boolean one = false;
            for (SynthTabModel.Group g : m.groups) for (java.util.List<SynthTabModel.Cell> r : g.rows)
                one |= r.size() == 2 && r.get(0).id.equals("sound.output") && r.get(1).id.equals("sound.mode");
            if (!one) check(false, "Output, then Mode, are one row (Android " + sdk + ", output " + out + ", mode " + mode + ", state " + state + ")");
            for (String id : new String[] { "sound.output", "sound.mode" }) {
                seen.add(m.cell(id).value);
                if (!java.util.Arrays.asList(m.cell(id).mayShow).contains(m.cell(id).value)) check(false, id + " says it can show \"" + m.cell(id).value + "\"");
            }
        }
        check(seen.contains("OpenSL ES") && seen.contains(SynthTabText.OUTPUT_STOPPED) && seen.contains("Low delay w/ effects (effects off)")
                && seen.contains("Lowest delay, no FX (effects on)") && seen.contains("AAudio (OpenSL ES)"), "Output and Mode are one row in every state, the usual and the long values among them: " + seen);

        final SynthTabModel m = SynthTabText.sonivox(null, settings(), null, -1, 34);
        // the Sony's 1096 pixels and the LG G6's 1440, each at the densities such a screen is set to
        for (float[] c : new float[][] { { 1096, 2.625f, 1f }, { 1096, 2.75f, 1f }, { 1096, 2.625f, 1.15f }, { 1096, 2.75f, 1.15f }, { 1440, 3.5f, 1f }, { 1440, 4f, 1f }, { 1440, 3.5f, 1.15f } }) {
            final int[] w = outputModeWidths(m, (int) c[0], c[1], c[2]);
            check(w != null && w[0] > 0 && w[1] >= w[0], (int) c[0] + " pixels, density " + c[1] + ", text " + c[2] + ": one line " + java.util.Arrays.toString(w));
        }
        { final int[] w = outputModeWidths(m, 1440, 4f, 1f); check(Math.abs(w[0] - 471) <= 3 && Math.abs(w[1] - 809) <= 3, "the LG G6, upright: " + java.util.Arrays.toString(w)); }
        { final int[] w = outputModeWidths(m, 2 * 1096, 2.75f, 1f); check(w[0] == w[1], "room enough: two equal boxes, in line with the rows above"); }
        { final int[] w = outputModeWidths(m, 1240 + 2 * 64, 4f, 1f); check(w != null, "the LG G6 sideways, a column 1240 pixels wide: one line " + java.util.Arrays.toString(w)); }
        check(outputModeWidths(m, 1440, 4f, 1.3f) == null, "the LG G6 with large text: a line each");
        check(outputModeWidths(m, 1096, 2.75f, 2f) == null && outputModeWidths(m, 1440, 4f, 2f) == null, "text twice as large: a line each, nothing cut");
        check(outputModeWidths(m, 640, 2.75f, 1f) == null, "a narrow window: a line each");

        check(java.util.Arrays.equals(FairShare.steady(new int[] { 40, 60 }, 130, 10), new int[] { 60, 60 }), "both fit half: equal");
        check(java.util.Arrays.equals(FairShare.steady(new int[] { 30, 80 }, 131, 10), new int[] { 36, 85 }), "one needs more than half: its need, the rest shared");
        check(java.util.Arrays.equals(FairShare.steady(new int[] { 30, 80 }, 120, 10), new int[] { 30, 80 }) && FairShare.steady(new int[] { 30, 80 }, 119, 10) == null
                && FairShare.steady(new int[] { 0, 0 }, 5, 10) == null, "exactly enough fits, one pixel less does not");
        final String nb = String.valueOf((char) 160), dash = String.valueOf((char) 0x2014);
        check(StatUnits.boxValue(SynthTabText.OUTPUT_STOPPED, false).equals("Stopped by Android " + dash + nb + "retrying"), "the long sentence wraps between its words, the dash with the last one");

        final SynthTabModel bass = SynthTabText.bass(CompanionSynthModel.from(null, false, 0));
        for (SynthTabModel page : new SynthTabModel[] { m, bass }) {
            check(loneUnderLone(page.groups) == null, "no two lone settings under each other: " + loneUnderLone(page.groups));
            check(loneUnderLone(SynthCompactPlan.of(page).settings) == null, "Compact view: no two lone settings under each other: " + loneUnderLone(SynthCompactPlan.of(page).settings));
        }
        final SynthTabModel.Group before = new SynthTabModel.Group("SOUND").row(m.cell("sound.output")).row(m.cell("sound.mode"));   // (as it was: must be found)
        check(loneUnderLone(java.util.Collections.singletonList(before)) != null, "the old layout, a line each, is found by this check");
    }

    /** Two rows of a group, one under the other, that each hold a single setting; null = none. */
    private static String loneUnderLone(java.util.List<SynthTabModel.Group> groups) {
        for (SynthTabModel.Group g : groups) for (int i = 0; i + 1 < g.rows.size(); i++) {
            final java.util.List<SynthTabModel.Cell> a = g.rows.get(i), b = g.rows.get(i + 1);
            if (a.size() == 1 && b.size() == 1 && a.get(0).kind != SynthTabModel.STAT && b.get(0).kind != SynthTabModel.STAT) return a.get(0).id + " over " + b.get(0).id;
        }
        return null;
    }

    public static void main(String[] args) {
        // ---- the tab's title
        check(SynthTab.kindFor(null) == SynthTab.NONE && SynthTab.kindFor("None") == SynthTab.NONE && SynthTab.kindFor("USB: Akai MPK") == SynthTab.NONE, "no synth: NONE");
        check(SynthTab.kindFor("Built-in synth (Sonivox)") == SynthTab.SONIVOX, "Sonivox");
        check(SynthTab.kindFor("BASSMIDI Synth") == SynthTab.BASSMIDI, "BASSMIDI");
        check("BASSMIDI".equals(TabModel.synthTitle(false, true)) && "Synth".equals(TabModel.synthTitle(false, false)) && TabModel.synthGreyed(false, false), "the tab title (TabModel)");

        // ---- sound output
        check(SynthTab.outputChoices(34).length == 2 && SynthTab.outputNames(34)[0].equals("AAudio") && SynthTab.outputNames(34)[1].equals("OpenSL ES"), "AAudio and OpenSL ES");
        for (String n : SynthTab.outputNames(34)) check(!n.contains("Automatic"), "no Automatic entry");
        check(SynthTab.outputChoices(23).length == 1 && SynthTab.outputNames(23)[0].equals("OpenSL ES") && SynthTab.outputChoices(26).length == 1, "below 8.1 only OpenSL ES");
        check(SynthTab.outputChoices(27).length == 2, "8.1 has AAudio");
        check(SynthTab.defaultOutput(34) == SynthTab.DEFAULT_SOUND_OUTPUT && SynthTab.defaultOutput(23) == SynthTab.OPENSL, "the recommended output, OpenSL ES on Android 6");
        check(SynthTab.effectiveOutput(0, 34) == SynthTab.DEFAULT_SOUND_OUTPUT && SynthTab.effectiveOutput(-1, 34) == SynthTab.DEFAULT_SOUND_OUTPUT, "old Automatic or nothing stored: the default");
        check(SynthTab.effectiveOutput(2, 34) == 2 && SynthTab.effectiveOutput(1, 34) == 1, "a stored choice stays");
        check(SynthTab.effectiveOutput(1, 23) == SynthTab.OPENSL, "AAudio stored but unavailable: OpenSL ES");
        check(SynthTab.DEFAULT_SOUND_OUTPUT == SynthTab.OPENSL && SynthTab.defaultOutput(34) == SynthTab.OPENSL && SynthTab.defaultOutput(27) == SynthTab.OPENSL, "the default sound output is OpenSL ES (user, 2026-11-17)");
        check(SynthTab.effectiveOutput(SynthTab.AAUDIO, 34) == SynthTab.AAUDIO && SynthTab.effectiveOutput(SynthTab.OPENSL, 34) == SynthTab.OPENSL && SynthTab.effectiveOutput(-1, 34) == SynthTab.OPENSL && SynthTab.effectiveOutput(0, 34) == SynthTab.OPENSL, "a saved AAudio choice stays; nothing saved or old Automatic gets OpenSL ES");
        check(SynthTab.defaultMode(SynthTab.OPENSL) == 1 && SynthTab.defaultMode(SynthTab.AAUDIO) == 1, "both outputs default to Low delay w/ effects");
        check(SynthTabText.Help.OUTPUT.contains("and the default") && SynthTabText.Help.OUTPUT.contains("Only AAudio also tells equalizer apps"), "the Output help names the default and the per-app equalizers");

        // ---- reverb: Off is one type
        String[] types = SynthTab.reverbTypes(SynthMidiRoute.REVERB_PRESETS);
        check(types[0].equals("Off") && types.length == SynthMidiRoute.REVERB_PRESETS.length + 1, "reverb types start with Off");
        check(SynthTab.reverbIndex(false, 2, 4) == 0 && SynthTab.reverbIndex(true, 0, 4) == 1 && SynthTab.reverbIndex(true, 3, 4) == 4, "reverb index");

        // ---- level meter text
        check(LevelText.level(0.158).equals("-16 dB"), "LEVEL -16 dB: " + LevelText.level(0.158));
        check(LevelText.peak(Math.pow(10, -4.7 / 20)).equals("-4.7 dB"), "PEAK -4.7 dB: " + LevelText.peak(Math.pow(10, -4.7 / 20)));
        check(LevelText.peak(Math.pow(10, 2.4 / 20)).equals("+2.4 dB"), "PEAK +2.4 dB: " + LevelText.peak(Math.pow(10, 2.4 / 20)));
        check(LevelText.level(1.0).equals("0 dB") && !LevelText.over(1.0), "full scale is 0 dB, not red");
        check(LevelText.over(1.3) && LevelText.level(1.3).equals("+2.3 dB"), "above 0 dB is red and has a plus sign: " + LevelText.level(1.3));
        // (R6): real values above 0 dB and above +12 dB are shown, never cut off
        check(LevelText.level(Math.pow(10, 15.0 / 20)).equals("+15.0 dB"), "LEVEL +15.0 dB: " + LevelText.level(Math.pow(10, 15.0 / 20)));
        check(LevelText.peak(Math.pow(10, 13.1 / 20)).equals("+13.1 dB"), "PEAK above +12 dB: " + LevelText.peak(Math.pow(10, 13.1 / 20)));
        check(LevelText.level(Math.pow(10, -0.2 / 20)).equals("0 dB"), "just under 0 dB stays whole: " + LevelText.level(Math.pow(10, -0.2 / 20)));
        check(LevelText.level(0).equals("-- dB") && LevelText.peak(0).equals("-- dB"), "silence");
        LevelText.PeakHold hold = new LevelText.PeakHold();
        hold.add(0.2); hold.add(0.5); hold.add(0.3);
        check(hold.max() == 0.5, "the peak is the highest level reached");
        hold.clear();
        check(hold.max() == 0, "the peak clears");
        check(LevelText.normalizedVolume(100, 0.5, 200) == 189, "holding CLIP raises 100 % with a -6 dB peak to 189 %: " + LevelText.normalizedVolume(100, 0.5, 200));
        check(LevelText.normalizedVolume(100, 0.1, 200) == 200, "never above the maximum");
        check(LevelText.normalizedVolume(100, 0.95, 200) == 100 && LevelText.normalizedVolume(100, 1.2, 200) == 100, "never lowers, near 0 dB keeps the volume");
        check(LevelText.normalizedVolume(100, 0.0, 200) == -1, "nothing heard: no change possible");

        // ---- Sonivox model, synth running (P16 layout: VOICES, SOUND, QUEUE, LOAD, EVENT BUFFER, PERFORMANCE, NOT PLAYED, details)
        SynthTabModel m = SynthTabText.sonivox(stats(), settings(), null, -1, 34);
        // "order boxes by their level of importance", LOAD moved up near the meter and VOICES)
        String[] order = { "VOICES", "LOAD", "SOUND", "QUEUE", "NOT PLAYED", "EVENT BUFFER", "PERFORMANCE" };
        check(m.groups.size() == order.length, "seven groups (PERFORMANCE after EVENT BUFFER)");
        for (int i = 0; i < order.length && i < m.groups.size(); i++) check(m.groups.get(i).title.equals(order[i]), "group " + i + " is " + order[i]);
        check(m.message.isEmpty(), "running: no message");
        long[] st0 = stats();
        long perBuffer = st0[SynthMidiRoute.STAT_RENDER_US] / st0[SynthMidiRoute.STAT_BUFFERS];
        SynthTabModel live = SynthTabText.sonivox(st0, settings(), null, -1, 34, perBuffer * 2, null, 2);
        check(value(live, "render.now").equals("20.0 %") && value(live, "render.max").equals("50.0 %"), "LOAD: the live render time and the longest buffer: " + value(live, "render.now") + " / " + value(live, "render.max"));
        check(value(m, "render.now").equals("none yet"), "no live value yet: none yet");
        check(m.cell("render.now").big && m.cell("render.max").big, "the rendering time boxes are the prominent ones");
        check(value(m, "d.time").startsWith("10.0 %"), "the average render time is in the details: " + value(m, "d.time"));
        check(m.groups.get(0).rows.get(0).size() == 4 && m.groups.get(0).rows.get(0).get(0).id.equals("voices.limit"), "VOICES: limit, sounding, most at once and stolen in one row");
        // "Voices per key" is its own row right after Voice limit; the summary has no "(default)" (only the open list has it)
        check(m.groups.get(0).rows.get(1).size() == 2 && m.groups.get(0).rows.get(1).get(0).id.equals("voices.samekey") && m.cell("voices.samekey").kind == SynthTabModel.CHOICE, "VOICES: Voices per key first in the row after the limit");
        check(m.cell("voices.samekey").value.equals("No limit") && m.cell("voices.samekey").choices[5].equals("No limit" + org.midibottleneck.words.UiWords.DEFAULT_MARK), "Voices per key: No limit (DD-648) shown plainly, '(default)' in the list: " + m.cell("voices.samekey").value);
        // "Automatic" beside Sound buffer, off by default, with its own spoken name
        {
            boolean beside = false;
            for (SynthTabModel.Group g : m.groups) for (java.util.List<SynthTabModel.Cell> row : g.rows)
                if (row.size() == 2 && row.get(0).id.equals("sound.buffer") && row.get(1).id.equals(SynthTabText.AUTO_BUFFER_ID)) beside = true;
            final SynthTabModel.Cell box = m.cell(SynthTabText.AUTO_BUFFER_ID);
            check(beside && box.tick && box.checkOnly && !box.ticked && box.caption.equals("Automatic") && box.spoken.equals("Automatic sound buffer"), "SOUND: Automatic, unticked, beside Sound buffer");
            check(box.help.contains("up to Largest") && box.help.contains("skipped"), "its explanation names the skipped step");
            SynthTabText.autoBuffer = true;
            check(SynthTabText.sonivox(stats(), settings(), null, -1, 34).cell(SynthTabText.AUTO_BUFFER_ID).ticked, "ticked when it is on");
            SynthTabText.autoBuffer = false;
        }
        // "Automatic voice limit": a tick box in the row after Voices per key, off by default (settings[16] missing or 0)
        // the bubble said "the oldest note stops", true only of the choice "Oldest note" of Voice cutting; Help says the one heard least
        check(!SynthTabText.Help.VOICE_LIMIT.contains("oldest note") && SynthTabText.Help.VOICE_LIMIT.contains("the one heard least") && SynthTabText.Help.VOICE_LIMIT.contains(org.midibottleneck.words.UiWords.STEAL_RULE), "Voice limit's bubble names the note that is cut as Voice cutting does");
        check(m.groups.get(0).rows.size() == 2 && m.groups.get(0).rows.get(1).get(1).id.equals(SynthTabText.AUTO_VOICES_ID) && m.cell(SynthTabText.AUTO_VOICES_ID).tick
                && !m.cell(SynthTabText.AUTO_VOICES_ID).ticked && m.cell(SynthTabText.AUTO_VOICES_ID).caption.equals("Automatic voice limit"), "VOICES: Automatic voice limit, unticked, beside Voices per key");
        {
            int[] av = java.util.Arrays.copyOf(settings(), 17); av[16] = 1;
            check(SynthTabText.sonivox(stats(), av, null, -1, 34).cell(SynthTabText.AUTO_VOICES_ID).ticked, "settings[16] = 1: the box is ticked");
            long[] lowered = stats(); lowered[SynthMidiRoute.STAT_VOICES] = 12; lowered[SynthMidiRoute.STAT_VOICE_LIMIT] = 20;
            lowered[SynthMidiRoute.STAT_USER_VOICE_LIMIT] = 64; lowered[SynthMidiRoute.STAT_AUTO_VOICES_ON] = 1;
            check(SynthTabText.soundingText(lowered).equals("12 (limit now 20)"), "lowered: Sounding shows the limit in force: " + SynthTabText.soundingText(lowered));
            lowered[SynthMidiRoute.STAT_VOICE_LIMIT] = 64;
            check(SynthTabText.soundingText(lowered).equals("12"), "back at the user's limit: the number alone");
            lowered[SynthMidiRoute.STAT_VOICE_LIMIT] = 20; lowered[SynthMidiRoute.STAT_AUTO_VOICES_ON] = 0;
            check(SynthTabText.soundingText(lowered).equals("12"), "box off: the number alone");
            check(SynthTabText.soundingText(new long[3]).equals("0"), "an older, shorter statistics array: the number alone");
        }
        int[] sk = settings().clone(); int[] skLong = java.util.Arrays.copyOf(sk, 12);
        for (int[] pair : new int[][] { { 0, 5 }, { 1, 0 }, { 4, 2 }, { 16, 4 }, { 7, 6 }, { 65535, 6 } }) {
            skLong[11] = pair[0];
            SynthTabModel km = SynthTabText.sonivox(null, skLong, null, -1, 34);
            String expect = pair[0] == 0 ? "No limit" : (pair[1] == 6 ? pair[0] + " (custom)" : String.valueOf(pair[0]));
            check(km.cell("voices.samekey").value.equals(expect) && km.cell("voices.samekey").choice == pair[1] && SynthTabText.sameKeyIndex(pair[0]) == pair[1], "Voices per key " + pair[0] + ": " + km.cell("voices.samekey").value);
        }
        check(m.cell("queue.size").kind == SynthTabModel.NUMBER && m.cell("queue.size").value.equals("6000"), "queue size is editable and shows the real size in messages: " + m.cell("queue.size").value);
        check(value(m, "queue.fill").equals("10.0 %"), "queue fill " + value(m, "queue.fill"));
        check(m.cell("queue.size").caption.equals("Size (messages)") && m.cell("queue.notapplied") == null,
                "the size is counted in messages; no 'not applied yet' box (the size is applied at once)");
        // a size is applied at once, so the box shows the size in force and nothing else
        long[] pend = stats(); pend[SynthMidiRoute.STAT_QUEUE_WANTED] = 20000;
        SynthTabModel mp = SynthTabText.sonivox(pend, settings(), null, 20000, 34);
        check(mp.cell("queue.size").value.equals("6000") && mp.cell("queue.notapplied") == null, "the box shows the size in force (6000), no 'not applied yet' box: " + mp.cell("queue.size").value);
        long[] dr = stats(); dr[SynthMidiRoute.STAT_QUEUE_DROP_FULL] = 5; dr[SynthMidiRoute.STAT_QUEUE_DROP_FULL + 1] = 3; dr[SynthMidiRoute.STAT_QUEUE_DROP_FULL + 2] = 2;
        SynthTabModel md = SynthTabText.sonivox(dr, settings(), null, -1, 34);
        check(value(md, "queue.full").equals("5") && value(md, "d.q.full").equals("5 (note-ons 3, note-offs 2)") && value(md, "d.q.oldest").equals("0") && value(md, "d.q.late").equals("0"), "drops by type, note-offs apart: " + value(md, "d.q.full"));
        check(value(md, "d.q.pending").equals("600\nof 6,000 messages") && value(md, "d.q.lateLimit").equals("off"), "queue details: " + value(md, "d.q.pending") + " / " + value(md, "d.q.lateLimit"));
        // the Windows page's names, each with a sentence that says what it is
        check(md.cell("d.q.pending").caption.equals("Waiting past their time") && md.cell("d.q.peak").caption.equals("Most waiting"), "the queue's two figures by their plain names");
        for (String id : new String[] { "d.q.pending", "d.q.peak", "d.received", "d.given", "d.discarded" }) check(md.cell(id).help != null, id + " has a sentence of help");
        // the sound output stopped by Android, and the drops it causes
        long[] ol = stats(); ol[SynthMidiRoute.STAT_OUTPUT_LOST] = 1; ol[SynthMidiRoute.STAT_NO_OUTPUT_DROPS] = 6;
        SynthTabModel mlost = SynthTabText.sonivox(ol, settings(), null, -1, 34);
        check(value(mlost, "sound.output").startsWith("Stopped by Android") && mlost.cell("sound.output").problem, "lost output: the Output cell says so in plain words: " + value(mlost, "sound.output"));
        check(value(mlost, "queue.nooutput").equals("6") && mlost.cell("queue.nooutput").problem, "drops for a lost output have their own row");
        check(mlost.cell("queue.full") != null && value(mlost, "queue.full").equals("0"), "the queue's Dropped figure does not include them");
        SynthTabModel mok = SynthTabText.sonivox(stats(), settings(), null, -1, 34);
        check(value(mok, "queue.nooutput").equals("0") && !mok.cell("queue.nooutput").problem && !value(mok, "sound.output").startsWith("Sound output stopped"), "nothing lost: the row stays with 0, no message");
        // (review LOADGRP P3-1): the two QUEUE boxes that used to come and go stay; the page keeps its shape
        check(pageShown(mok).equals(pageShown(mlost)) && pageShown(mok).equals(pageShown(mp)), "TABFIX: QUEUE boxes do not come and go: " + pageShown(mok, "QUEUE") + " | " + pageShown(mlost, "QUEUE") + " | " + pageShown(mp, "QUEUE"));
        // every queue figure the synth reports (numbers 87 to 100) is shown on the Synth tab: changing any one changes what is shown
        // (the split figures only show when the matching total is above 0, so the totals start at 1000)
        long[] qBase = stats(); qBase[SynthMidiRoute.STAT_QUEUE_DROP_FULL] = 1000; qBase[SynthMidiRoute.STAT_QUEUE_DROP_OLDEST] = 1000; qBase[SynthMidiRoute.STAT_QUEUE_DROP_LATE] = 1000;
        StringBuilder qBefore = new StringBuilder();
        for (SynthTabModel.Cell c : SynthTabText.sonivox(qBase, settings(), null, -1, 34).cells()) qBefore.append(c.caption).append('=').append(c.value).append('|');
        for (int i = SynthMidiRoute.STAT_QUEUE_LIMIT; i <= SynthMidiRoute.STAT_LATE_DROP_MS; i++) {
            if (i == SynthMidiRoute.STAT_QUEUE_WANTED) continue;   // the size set is applied at once (equals the size in force), not shown apart
            long[] t = qBase.clone(); t[i] = t[i] * 2 + 7;
            SynthTabModel mt = SynthTabText.sonivox(t, settings(), null, -1, 34);
            StringBuilder after = new StringBuilder();
            for (SynthTabModel.Cell c : mt.cells()) after.append(c.caption).append('=').append(c.value).append('|');
            check(!qBefore.toString().equals(after.toString()), "queue statistic number " + i + " is shown on the Synth tab");
        }
        check(SynthTabText.sonivox(null, settings(), null, 32768, 34).cell("queue.size").value.equals("32768"), "not running: the size that will be used is shown");
        check(m.cell("voices.limit").kind == SynthTabModel.NUMBER && m.cell("voices.limit").max == 4096 && m.cell("voices.limit").min == 1, "voice limit range 1 to the build maximum");
        check(value(m, "voices.sounding").equals("12") && value(m, "voices.stolen").equals("3"), "voices and stolen notes");
        // the event buffer: settings are editable boxes now (out of Advanced); refusals are counted and shown as problems
        long[] evs = stats();
        evs[SynthMidiRoute.STAT_EVBUF_SIZE] = 4096; evs[SynthMidiRoute.STAT_EVBUF_FILL] = 1024; evs[SynthMidiRoute.STAT_EVBUF_PEAK] = 4096;
        evs[SynthMidiRoute.STAT_EVBUF_WAITED] = 12; evs[SynthMidiRoute.STAT_EVBUF_WAIT_US] = 3500; evs[SynthMidiRoute.STAT_EVBUF_WAIT_MAX_US] = 900;
        evs[SynthMidiRoute.STAT_EVBUF_DROPPED] = 7; evs[SynthMidiRoute.STAT_EVBUF_TIMED_OUT] = 2; evs[SynthMidiRoute.STAT_EVBUF_WAIT_MODE] = 1;
        SynthTabModel em = SynthTabText.sonivox(evs, settings(), null, -1, 34, -1, new int[] { 4096, 0, 0, 0, SynthMidiRoute.FULL_WAIT, 0, SynthMidiRoute.INTAKE_STEADY, 2000, SynthMidiRoute.TIMING_BURSTS }, 2);
        check(value(em, "evbuf.waitlimit").equals("No limit") && value(em, "evbuf.intake").equals("Steadily") && value(em, "evbuf.timing").equals("Bursts") && value(em, "evbuf.step").equals("2000"), "wait limit, intake, step, timing shown");
        check(value(em, "evbuf.memory").equals("192 KB") && value(em, "evbuf.ceiling").startsWith("\u2264 4,095 / 2 ms (~"), "memory and ceiling: " + value(em, "evbuf.memory") + " / " + value(em, "evbuf.ceiling"));
        check(SynthTabText.memoryText(40000000, 4L << 30).contains("a lot") && SynthTabText.memoryText(40000000, 1L << 30).contains("too much"), "memory warning from 1/8 of the RAM, refusal above 1/4");
        SynthTabModel dm = SynthTabText.sonivox(evs, settings(), null, -1, 34, -1, new int[] { 4096, 0, 0, 0, 0, 2000, 0, 1000, 0 }, 0);
        check(value(dm, "fixed.delay").equals("None") && value(em, "fixed.delay").contains(" block") && em.cell("fixed.delay").choices[2].equals("2 blocks, ~23ms"), "fixed delay in milliseconds: " + value(dm, "fixed.delay") + " / " + value(em, "fixed.delay"));
        // W4: the Wait limit is the same list as the companion's (0.5 s ... 10 s, Custom...) with the tick box for no limit; the default is marked
        {
            SynthTabModel w2 = SynthTabText.sonivox(evs, settings(), null, -1, 34, -1, new int[] { 4096, 0, 0, 0, SynthMidiRoute.FULL_WAIT, 2000, 0, 1000, 0 }, 1);
            SynthTabModel w35 = SynthTabText.sonivox(evs, settings(), null, -1, 34, -1, new int[] { 4096, 0, 0, 0, SynthMidiRoute.FULL_WAIT, 3500, 0, 1000, 0 }, 1);
            SynthTabModel w0 = SynthTabText.sonivox(evs, settings(), null, -1, 34, -1, new int[] { 4096, 0, 0, 0, SynthMidiRoute.FULL_WAIT, 0, 0, 1000, 0 }, 1);
            // greyed with words (Wait limit in a Drop choice) and "restarts sound" under Sound buffer, Mode, Output and Fixed delay; no words on an active box
            // with a Drop choice the Lateness limit stands in the Wait limit's place (one box, not greyed); off by default
            check(w2.cell("evbuf.waitlimit").note.isEmpty() && w2.cell(SynthTabText.LATE_LIMIT_ID) == null && dm.cell("evbuf.waitlimit") == null
                    && dm.cell(SynthTabText.LATE_LIMIT_ID) != null && !dm.cell(SynthTabText.LATE_LIMIT_ID).dim && dm.cell(SynthTabText.LATE_LIMIT_ID).tick
                    && !dm.cell(SynthTabText.LATE_LIMIT_ID).ticked && value(dm, SynthTabText.LATE_LIMIT_ID).equals("No limit"), "Wait shows the Wait limit, a Drop choice the Lateness limit (off)");
            SynthTabText.lateDropMs = 100;
            SynthTabModel d100 = SynthTabText.sonivox(evs, settings(), null, -1, 34, -1, new int[] { 4096, 0, 0, 0, SynthMidiRoute.FULL_DROP_OLDEST, 2000, 0, 1000, 0 }, 1);
            SynthTabText.lateDropMs = 75;
            SynthTabModel d75 = SynthTabText.sonivox(evs, settings(), null, -1, 34, -1, new int[] { 4096, 0, 0, 0, SynthMidiRoute.FULL_DROP_OLDEST, 2000, 0, 1000, 0 }, 1);
            SynthTabText.lateDropMs = 0;
            check(d100.cell(SynthTabText.LATE_LIMIT_ID).ticked && value(d100, SynthTabText.LATE_LIMIT_ID).equals("100 ms") && d100.cell(SynthTabText.LATE_LIMIT_ID).choice == 1
                    && java.util.Arrays.equals(d100.cell(SynthTabText.LATE_LIMIT_ID).choices, new String[] { "50 ms", "100 ms", "200 ms", "500 ms", "1 s", "Custom..." })
                    && value(d75, SynthTabText.LATE_LIMIT_ID).equals("75 ms (custom)") && d75.cell(SynthTabText.LATE_LIMIT_ID).choice == 5, "lateness list, ticked value and custom: " + value(d100, SynthTabText.LATE_LIMIT_ID) + ", " + value(d75, SynthTabText.LATE_LIMIT_ID));
            check(w2.cell("sound.buffer").note.equals("restarts sound") && w2.cell("sound.mode").note.equals("restarts sound") && w2.cell("sound.output").note.equals("restarts sound")
                    && w2.cell("fixed.delay").note.equals("restarts sound") && w2.cell("evbuf.full").note.isEmpty(), "W7: restarts sound under the four settings that restart the output");
            check(java.util.Arrays.equals(w2.cell("evbuf.waitlimit").choices, new String[] { "0.5 s", "1 s", "2 s (default)", "5 s", "10 s", "Custom..." }) && value(w2, "evbuf.waitlimit").equals("2 s")
                    && w2.cell("evbuf.waitlimit").tick && w2.cell("evbuf.waitlimit").ticked && !w2.cell("evbuf.waitlimit").dim, "wait limit: the list, the default marked, the tick box on: " + value(w2, "evbuf.waitlimit"));
            check(value(w35, "evbuf.waitlimit").equals("3.5 s (custom)") && w35.cell("evbuf.waitlimit").choice == 5 && w35.cell("evbuf.waitlimit").ticked, "wait limit: a typed value shows as custom: " + value(w35, "evbuf.waitlimit"));
            check(value(w0, "evbuf.waitlimit").equals("No limit") && !w0.cell("evbuf.waitlimit").ticked, "wait limit: unticked = no limit");
        // "Keep each audio block on time", a tick box only (the tenth event buffer number); used with every
        // "When full" choice (never greyed); its help says what it does in Wait and in the Drop choices
        {
            SynthTabModel.Cell k2 = w2.cell(SynthTabText.KEEP_BLOCK_ID);
            check(k2 != null && k2.caption.equals("Keep each audio block on time") && k2.tick && k2.checkOnly && !k2.ticked && value(w2, SynthTabText.KEEP_BLOCK_ID).equals("Off")
                    && !k2.dim && k2.note.isEmpty(), "keep each block on time: a tick box, off when the synth does not report it, usable in Wait");
            SynthTabModel kon = SynthTabText.sonivox(evs, settings(), null, -1, 34, -1, new int[] { 4096, 0, 0, 0, SynthMidiRoute.FULL_WAIT, 2000, 0, 1000, 0, 1 }, 1);
            check(kon.cell(SynthTabText.KEEP_BLOCK_ID).ticked && value(kon, SynthTabText.KEEP_BLOCK_ID).equals("On"), "keep each block on time: on when the synth reports 1");
            // "Faster release fade" under PERFORMANCE, a tick box, off by default, on when the synth reports settings[12] = 1
            SynthTabModel.Cell fr = m.cell(SynthTabText.FAST_RELEASE_ID);
            check(fr != null && fr.caption.equals("Faster release fade") && fr.tick && fr.checkOnly && !fr.ticked && value(m, SynthTabText.FAST_RELEASE_ID).equals("Off"), "faster release fade: a tick box, off by default");
            int[] fs13 = new int[] { 100, 64, 1, 1, 85, 4096, 1, 1, 0, 0, 1, 2, 1 };
            SynthTabModel fon = SynthTabText.sonivox(stats(), fs13, null, -1, 34);
            check(fon.cell(SynthTabText.FAST_RELEASE_ID).ticked && value(fon, SynthTabText.FAST_RELEASE_ID).equals("On"), "faster release fade: on when the synth reports 1");
            check(m.groups.get(6).rows.size() == 1 && m.groups.get(6).rows.get(0).get(0).id.equals(SynthTabText.FAST_RELEASE_ID), "PERFORMANCE (last group) holds the one box");
            // "Catch up evenly when behind" beside Fixed delay, a tick box, off by default and with the 13 older values, on when settings[13] > 0
            SynthTabModel.Cell ec = m.cell(SynthTabText.EVEN_CATCHUP_ID);
            check(ec != null && ec.caption.equals("Catch up evenly when behind") && ec.tick && ec.checkOnly && !ec.ticked && value(m, SynthTabText.EVEN_CATCHUP_ID).equals("Off"), "catch up evenly: a tick box, off by default");
            check(!fon.cell(SynthTabText.EVEN_CATCHUP_ID).ticked, "catch up evenly: off when the synth reports only 13 values");
            SynthTabModel con = SynthTabText.sonivox(stats(), new int[] { 100, 64, 1, 1, 85, 4096, 1, 1, 0, 0, 1, 2, 0, 25 }, null, -1, 34);
            check(con.cell(SynthTabText.EVEN_CATCHUP_ID).ticked && value(con, SynthTabText.EVEN_CATCHUP_ID).equals("On"), "catch up evenly: on when the synth reports 25");
            boolean besideDelay = false;
            for (SynthTabModel.Group g : con.groups)
                for (int r = 0; r < g.rows.size(); ++r)
                    if (g.rows.get(r).size() == 2 && g.rows.get(r).get(0).id.equals("fixed.delay") && g.rows.get(r).get(1).id.equals(SynthTabText.EVEN_CATCHUP_ID)) besideDelay = true;
            check(besideDelay, "catch up evenly: beside Fixed delay on its row");
            // MONO beside 16,000 HZ right under Reverb; Stop and jump with Keep each audio block on time right after When full
            boolean speedPair = false, stopPair = false;
            for (SynthTabModel.Group g : m.groups)
                for (int r = 1; r < g.rows.size(); ++r) {
                    if (g.rows.get(r).size() == 2 && g.rows.get(r).get(0).id.equals(SynthTabText.MONO_ID) && g.rows.get(r).get(1).id.equals(SynthTabText.RATE16K_ID)
                            && g.rows.get(r - 1).get(0).id.equals("reverb.type")) speedPair = true;
                    if (g.rows.get(r).size() == 2 && g.rows.get(r).get(0).id.equals(SynthTabText.STOP_FADE_ID) && g.rows.get(r).get(1).id.equals(SynthTabText.KEEP_BLOCK_ID)
                            && g.rows.get(r - 1).get(0).id.equals("evbuf.full")) stopPair = true;
                }
            check(speedPair, "MONO (FASTER) beside 16,000 HZ, right under Reverb");
            check(stopPair, "Stop and jump beside Keep each audio block on time, right after When full");
            SynthTabModel.Cell kd = dm.cell(SynthTabText.KEEP_BLOCK_ID);
            check(!kd.dim && kd.note.isEmpty(), "keep each block on time: usable while When full drops too");
            check(!kd.help.contains("Only used with Wait") && kd.help.contains("With Wait") && kd.help.contains("Drop choices") && kd.help.startsWith("Keeps the sound on time"), "keep each block on time: its help (Wait and the Drop choices; first line a summary)");
        }
            check(value(w2, "fixed.delay").equals("1 block, ~12ms") && SynthTabText.waitText(500).equals("500 ms") && SynthTabText.waitText(10000).equals("10 s") && SynthTabText.waitText(1250).equals("1.250 s"), "fixed delay and wait texts: " + value(w2, "fixed.delay"));
        }
        SynthTabText.outputIsSonivox = true;
        check(SynthTabText.sonivox(null, settings(), null, -1, 34).message.startsWith("The synth is not running. Press Play to start it"), "Sonivox already the output: just press Play");
        SynthTabText.outputIsSonivox = false;
        check(SynthTabText.sonivox(null, settings(), null, -1, 34).message.contains("Choose \"Sonivox (Built-in)\""), "another output: the sentence tells how to choose Sonivox");
        SynthTabText.outputIsSonivox = true;
        check(!SynthTabText.sonivox(null, settings(), null, -1, 34).message.contains("Choose"), "Sonivox chosen: no 'Choose' in the sentence");
        SynthTabText.outputIsSonivox = false;
        // captions wrap only at spaces: a word wider than the box makes the text smaller, never cut
        check(CaptionFit.scale(50, 100) == 1f && CaptionFit.scale(100, 80) == 0.8f && CaptionFit.scale(100, 10) == CaptionFit.FLOOR, "caption fit scale");
        // letter widths are rounded, so a word can be wider at the smaller size than the sum says; it is measured there again
        final CaptionFit.Measure rounded = new CaptionFit.Measure() { @Override public float at(float size) { return 8 * (float) Math.ceil(size * 0.7f); } };
        final float fitted = CaptionFit.size(50, 4, 230, rounded);
        check(rounded.at(50 * CaptionFit.scale(rounded.at(50) + 4, 230)) > 230 && rounded.at(fitted) + 4 <= 230 && fitted > 35, "a word made smaller really fits: " + fitted);
        check(CaptionFit.size(20, 4, 230, rounded) == 20 && CaptionFit.size(50, 4, 10, rounded) == 50 * CaptionFit.FLOOR, "a word that fits keeps its size, and never below the floor");
        check(CaptionFit.words("Late buffers").length == 2 && CaptionFit.words("  ").length == 0, "caption words split at spaces");
        // the soft-hyphen checks went with displayCaption; captions break only between words
        check(CaptionFit.words("No variation").length == 2 && CaptionFit.words("Sounding").length == 1, "caption words are whole words (no soft-hyphen pieces)");
        // a value keeps its lines at the same width (no flicker) but not after the box width changed (no empty height below the text)
        check(CaptionFit.heldLines(300, 300, 1, 2) == 2 && CaptionFit.heldLines(300, 300, 3, 2) == 3, "held lines keep the high-water mark at one width");
        check(CaptionFit.heldLines(300, 500, 1, 2) == 1 && CaptionFit.heldLines(-1, 500, 0, 0) == 1, "held lines restart when the box width changed");
        check(em.cell("evbuf.size").kind == SynthTabModel.NUMBER && value(em, "evbuf.size").equals("4096") && value(em, "evbuf.fill").startsWith("1,024 (25.0 %"), "event buffer size (editable) and fill: " + value(em, "evbuf.size") + " / " + value(em, "evbuf.fill"));
        check(em.cell("evbuf.full").kind == SynthTabModel.CHOICE && value(em, "evbuf.full").equals("Wait so nothing is missed") && em.cell("evbuf.full").choices.length == 5, "when full: five choices, Wait shown");
        // the reset button restores Drop oldest events (stored 2), and Drop oldest notes (stored 4) is listed
        check(em.cell("evbuf.full").choices[em.cell("evbuf.full").resetChoice].equals("Drop oldest events (default)")
                && SynthTabText.FULL_ORDER[em.cell("evbuf.full").resetChoice] == SynthMidiRoute.FULL_DROP_OLDEST
                && SynthTabText.EVBUF_FULL_NAMES[3].equals("Drop oldest notes") && SynthTabText.FULL_ORDER[3] == SynthMidiRoute.FULL_DROP_OLDEST_NOTES,
                "when full: the default is Drop oldest events; Drop oldest notes is stored as 4");
        check(value(em, "evbuf.dropped").equals("7") && em.cell("evbuf.dropped").problem, "dropped because full is counted and shown as a problem");
        check(value(em, "evbuf.limit").equals("2") && em.cell("evbuf.limit").problem && em.details.contains(em.cell("evbuf.limit")), "waits at the 2 s limit: counted, a problem, in the details");
        check(value(em, "evbuf.wait").contains("12 x") && value(em, "evbuf.wait").contains("3.5 ms"), "player wait: " + value(em, "evbuf.wait"));
        check(em.alerts.contains("Not played, refused after waiting: 2"), "a problem in the details is counted for the Show details button: " + em.alerts);
        check(value(SynthTabText.sonivox(stats(), settings(), null, -1, 34), "evbuf.dropped").equals("0"), "nothing refused: 0");
        check(m.cell("reverb.type").kind == SynthTabModel.CHOICE && m.cell("reverb.type").value.equals("Hall"), "reverb type shows the chosen preset: " + value(m, "reverb.type"));
        check(m.cell("reverb.amount").kind == SynthTabModel.NUMBER && m.cell("reverb.amount").value.equals("85") && !m.cell("reverb.amount").dim, "reverb amount is editable");
        int[] off = settings(); off[2] = 0;
        SynthTabModel mo = SynthTabText.sonivox(stats(), off, null, -1, 34);
        check(mo.cell("reverb.type").value.equals("Off") && mo.cell("reverb.amount").dim, "reverb off: type Off, amount dimmed");
        check(m.cell("sound.buffer").kind == SynthTabModel.CHOICE && m.cell("sound.buffer").value.equals("Normal (35ms)"), "sound buffer is a choice with its delay: " + value(m, "sound.buffer"));
        check(m.cell("sound.output").kind == SynthTabModel.CHOICE && value(m, "sound.output").startsWith("AAudio"), "the sound output is editable: " + value(m, "sound.output"));
        // ---- the Mode row directly under Output
        check(m.cell("sound.mode").kind == SynthTabModel.CHOICE && "Low delay w/ effects (effects off)".equals(value(m, "sound.mode")), "Mode row: AAudio default is with effects; this test statistic says none granted: " + value(m, "sound.mode"));
        check(java.util.Arrays.equals(m.cell("sound.mode").choices, new String[] { "Low delay w/ effects (default)", "Lowest delay, no FX" }), "Mode has the two choices");
        int[] mo2 = settings(); mo2[7] = 2;
        check(value(SynthTabText.sonivox(stats(), mo2, null, -1, 34), "sound.mode").startsWith("Low delay w/ effects"), "Mode row: OpenSL ES default is with effects (2026-11-17): "
                + value(SynthTabText.sonivox(stats(), mo2, null, -1, 34), "sound.mode"));
        int[] ten = java.util.Arrays.copyOf(settings(), 10); ten[9] = 2;
        check("Lowest delay, no FX".equals(value(SynthTabText.sonivox(stats(), ten, null, -1, 34), "sound.mode")), "Mode row follows the setting (index 9)");
        outputAndModeRow();
        // a small event buffer slows the music only with Wait; by default messages are skipped
        check(SynthTabText.Help.EVBUF_SIZE.contains("messages are skipped or the music slows down, as chosen in When full"), "the event buffer's Size help tells what a full buffer does with every choice");
        check(SynthTabText.Help.QUEUE_DROPPED.startsWith("MIDI messages that were dropped, for one of these reasons:\n\n"), "Not played: the reasons stand one under the other");
        check(SynthTabText.Help.EVBUF_INTAKE.contains("\n\nSteadily: at even steps of time"), "Take events: one choice under the other");
        check(SynthTabText.Help.MODE.startsWith("Whether sound effects") && !SynthTabText.Help.MODE.contains("phone effects") && !SynthTabText.Help.MODE.contains("phone sound") && SynthTabText.Help.OUTPUT.contains("see Mode") && !SynthTabText.Help.OUTPUT.contains("AAudio lets"), "Mode help and the new Output sentence");
        long[] gr = stats(); gr[SynthMidiRoute.STAT_SINK_KIND] = 2; gr[SynthMidiRoute.STAT_EFFECTS_GRANTED] = 1;
        check("Low delay w/ effects".equals(value(SynthTabText.sonivox(gr, settings(), null, -1, 34), "sound.mode")), "granted as set: no brackets");
        check("Lowest delay, no FX (effects on)".equals(value(SynthTabText.sonivox(gr, ten, null, -1, 34), "sound.mode")), "granted differs: bracket text: " + value(SynthTabText.sonivox(gr, ten, null, -1, 34), "sound.mode"));
        gr[SynthMidiRoute.STAT_EFFECTS_GRANTED] = -1;
        check("Lowest delay, no FX".equals(value(SynthTabText.sonivox(gr, ten, null, -1, 34), "sound.mode")), "not known: no guess in brackets");
        check(SynthTab.modeIndex(0, SynthTab.OPENSL) == 0 && SynthTab.modeIndex(0, SynthTab.AAUDIO) == 0 && SynthTab.modeIndex(2, SynthTab.OPENSL) == 1 && SynthTab.modeIndex(1, SynthTab.OPENSL) == 0 && SynthTab.modeIndex(9, SynthTab.AAUDIO) == 0, "mode defaults (with effects on both outputs, 2026-11-17) and clamping");
        check("AAudio, with effects".equals("AAudio, " + SynthStatsText.grantedText(1)) && "effects: not known".equals(SynthStatsText.grantedText(-1)) && "no effects".equals(SynthStatsText.grantedText(0)), "granted text");
        check("no effects".equals(SynthStatsText.modeSetName(2, 2, 1)) && "with effects".equals(SynthStatsText.modeSetName(0, 1, 2)) && "no effects".equals(SynthStatsText.modeSetName(2, 1, 2)) && "with effects".equals(SynthStatsText.modeSetName(0, 2, 1)), "mode set name");
        // the Equalizer apps line follows what Android granted, else what was asked; a session is named only when effects apply
        check("audio session 77".equals(SynthStatsText.equalizerText(77, 2, 1, 0, 1)), "AAudio with effects: the session");
        check("off (AAudio, no effects)".equals(SynthStatsText.equalizerText(77, 2, 0, 1, 1)), "AAudio fast track: effects skipped, no session promise");
        check("off (AAudio, no effects)".equals(SynthStatsText.equalizerText(0, 2, 0, 2, 1)), "AAudio no effects");
        check("can apply (AAudio, with effects)".equals(SynthStatsText.equalizerText(0, 2, 1, 1, 1)), "AAudio with effects but no session (Android 8.1)");
        // P3-1: Mode no effects but Android gave a normal track: not worded like a Mode name
        check("can apply (Android did not give the shortest path)".equals(SynthStatsText.equalizerText(0, 2, 1, 2, 1)), "no-effects request, normal track: " + SynthStatsText.equalizerText(0, 2, 1, 2, 1));
        // P2-3: the Sound buffer choice shows the delay really in use when it differs (with effects Android keeps a longer queue)
        long[] kept = stats(); kept[SynthMidiRoute.STAT_QUEUE_FRAMES] = 1780;
        check(value(SynthTabText.sonivox(kept, settings(), null, -1, 34), "sound.buffer").equals("Normal (35ms; 81ms in use)"), "sound buffer shows the delay in use: " + value(SynthTabText.sonivox(kept, settings(), null, -1, 34), "sound.buffer"));
        // the list of a choice box marks the setting, also when the box says more than the entry's name
        int[] larger = settings(); larger[6] = SynthMidiRoute.BUFFER_SCALES[2];
        SynthTabModel.Cell inUse = SynthTabText.sonivox(kept, larger, null, -1, 34).cell("sound.buffer");
        check(inUse.value.contains("in use") && SynthTabText.chosen(inUse) == 2, "sound buffer with the delay in use: the list marks the third entry, not " + SynthTabText.chosen(inUse) + " (" + inUse.value + ")");
        long[] lost = stats(); lost[SynthMidiRoute.STAT_OUTPUT_LOST] = 1;
        int[] opensl = settings(); opensl[7] = SynthTab.OPENSL;
        check(SynthTabText.chosen(SynthTabText.sonivox(lost, opensl, null, -1, 34).cell("sound.output")) == 1, "output stopped by Android: the list still marks OpenSL ES");
        check(!SynthTabText.shownAtOnce("Custom...") && SynthTabText.shownAtOnce("5 s"), "Custom... is not shown as the value before a number is given");
        check(SynthTabText.spoken("Reverb", "Room", false, true).equals("Reverb: Room, tap to choose"), "a choice box tells a screen reader its value: " + SynthTabText.spoken("Reverb", "Room", false, true));
        check(SynthTabText.spoken("Mono", "Off", true, true).equals("Mono: tap to turn on or off, touch and hold for help"), "an on/off box: its check box tells the state");
        long[] same = stats(); same[SynthMidiRoute.STAT_QUEUE_FRAMES] = 768;
        check(value(SynthTabText.sonivox(same, settings(), null, -1, 34), "sound.buffer").equals("Normal (35ms)"), "sound buffer: no addition when the queue is as chosen: " + value(SynthTabText.sonivox(same, settings(), null, -1, 34), "sound.buffer"));
        check("can apply (OpenSL ES, with effects)".equals(SynthStatsText.equalizerText(0, 1, -1, 0, 2)), "OpenSL ES not read back: what was asked (default with effects)");
        check("off (OpenSL ES, no effects)".equals(SynthStatsText.equalizerText(0, 1, -1, 2, 2)), "OpenSL ES not read back, no effects asked");
        check(m.cell("fixed.delay").kind == SynthTabModel.CHOICE && m.cell("fixed.delay").resetChoice == SynthMidiRoute.DELAY_BUFFERS_DEFAULT, "the fixed delay is editable, with a reset value");
        check(m.cell("load.relief") == null && m.cell("load.shed").caption.equals("Cut short"), "one plain count, Cut short");
        check(m.groups.get(4).rows.get(0).get(0).id.equals("np.notstarted"), "NOT PLAYED: notes not started first");
        check(m.alerts.isEmpty(), "no problem counted when nothing is wrong");
        for (SynthTabModel.Group g : m.groups) for (java.util.List<SynthTabModel.Cell> r : g.rows) for (SynthTabModel.Cell c : r)
            check(!c.help.isEmpty() || c.id.equals("queue.received"), "every main box has a description: " + c.id);
        // a statistic beside three or more editable boxes gets no width on a phone (its text wraps letter by letter and the
        // whole row grows tall); every row keeps at most two editable boxes when it also has a statistic
        for (SynthTabModel.Group g : m.groups) for (java.util.List<SynthTabModel.Cell> r : g.rows) {
            int editable = 0, stats = 0;
            for (SynthTabModel.Cell c : r) { if (c.kind == SynthTabModel.STAT) stats++; else editable++; }
            check(stats == 0 || editable <= 2, "no statistic squeezed beside " + editable + " editable boxes: " + r.get(0).id);
        }
        check(SynthTabText.Help.RENDER_NOW.indexOf("\n\n") > 0 && SynthTabText.Help.RENDER_NOW.indexOf('\n') == SynthTabText.Help.RENDER_NOW.indexOf("\n\n"), "a description starts with a one-line summary block");

        // a problem in the main groups shows in its box
        long[] bad = stats();
        bad[SynthMidiRoute.STAT_NOTES_DROPPED] = 2;
        bad[SynthMidiRoute.STAT_NO_INSTRUMENT] = 1;
        SynthTabModel mb = SynthTabText.sonivox(bad, settings(), null, -1, 34);
        check(mb.cell("np.notstarted").problem && mb.cell("np.nosound").problem, "not started and no sound are problems in NOT PLAYED");

        // every id appears once
        java.util.Set<String> ids = new java.util.HashSet<String>();
        for (SynthTabModel.Cell c : m.cells()) check(ids.add(c.id), "unique id " + c.id);

        // every figure of the old page is still somewhere (some captions are shorter now)
        String flat = "";
        for (SynthTabModel.Cell c : m.cells()) flat += c.caption + "|";
        for (String old : new String[] { "Received", "Not played", "Not played, while stopped", "Not played, no sound output", "Sounding", "Most at once", "Notes stolen", "Not started", "Cut short",
                "Slow blocks", "Sound gaps", "Late messages", "Lateness", "Errors", "Clipped samples", "Highest clip", "Limited blocks", "Sample rate", "Audio buffers", "Queue delay", "Fixed delay",
                "Not in bank", "No variation", "No sound", "Synth", "Output", "Equalizer apps", "Note timing", "Voice limit allowed", "Render time, average", "Parsing MIDI", "Mixing voices", "Given to Sonivox", "Discarded on Stop or jump",
                "Fixed delay in use", "Output stream", "Delay to the speaker", "MIDI In latency", "MIDI In range", "MIDI In stages (last)", "Sound buffer", "Size", "When full", "Take events" }) {
            check(flat.contains(old + "|"), "still shown: " + old);
        }

        // no synth: "--" everywhere, no invented figure, the settings stay
        SynthTabModel mn = SynthTabText.sonivox(null, settings(), "Test bank", -1, 34);
        check(!mn.message.isEmpty() && mn.message.contains("Sonivox (Built-in)") && mn.soundLine.equals("Sound bank: Test bank"), "not running: a message with the new name, the bank line");
        check(value(mn, "render.now").equals("--") && value(mn, "voices.sounding").equals("--") && value(mn, "load.late").equals("--"), "not running: --");
        check(mn.cell("voices.limit").value.equals("64") && mn.cell("reverb.type").value.equals("Hall"), "not running: the settings are still shown");
        check(SynthTabText.sonivox(null, settings(), null, -1, 34).soundLine.equals("Sounds: built-in"), "built-in sounds line");

        // a long buffer is a problem
        long[] slow = stats();
        slow[SynthMidiRoute.STAT_MAX_RENDER_US] = 24000; slow[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = 1033;
        check(SynthTabText.sonivox(slow, settings(), null, -1, 34).cell("render.max").problem, "a buffer that took longer than itself is a problem");
        check(!m.cell("render.max").problem, "50 % is not a problem");

        // (decision 11): the details in parts in the page's w9order; figures that only matter when wrong are on the page only then
        SynthTabModel w9slow = SynthTabText.sonivox(slow, settings(), null, -1, 34);
        // those boxes stay on the page for the whole song (they flashed in and out as the figures changed)
        check(!m.cell("render.max").hidden && !w9slow.cell("render.max").hidden, "LOADGRP: Slowest block always on the page, under and over 100 %");
        check(w9slow.cell("d.slowest").problem && w9slow.cell("d.slowest").onPage && w9slow.alerts.isEmpty(), "W9: the details copy is red but not counted twice: " + w9slow.alerts);
        check(value(m, "d.slowest").equals(value(m, "render.max")), "W9: the details always have Slowest block");
        // (decision 14): "Why the sound gapped" in the LOAD part of the details, only a line of counts, no event list
        check(SynthTabText.gapReasonText(0, 0, 0, 0).equals("none") && SynthTabText.gapReasonText(2, 0, 1, 3).equals("2 slow blocks, output ran out once (latest: output ran out)")
            && SynthTabText.gapReasonText(0, 4, 0, 2).equals("too little prepared 4 times"), "LEFT5: the gap reason line: " + SynthTabText.gapReasonText(2, 0, 1, 3));
        {
            long[] g = slow.clone();
            g[SynthMidiRoute.STAT_UNDERRUNS] = 3; g[SynthMidiRoute.STAT_GAPS_SLOW] = 2; g[SynthMidiRoute.STAT_GAPS_DRY] = 1; g[SynthMidiRoute.STAT_LAST_GAP_REASON] = 3;
            SynthTabModel gm = SynthTabText.sonivox(g, settings(), null, -1, 34);
            check(gm.cell("d.gapwhy") != null && value(gm, "d.gapwhy").equals("2 slow blocks, output ran out once (latest: output ran out)") && gm.details.contains(gm.cell("d.gapwhy")) && !gm.cell("d.gapwhy").onPage,
                "LEFT5: Sonivox Details row Why the sound gapped: " + value(gm, "d.gapwhy"));
            g[SynthMidiRoute.STAT_UNDERRUNS] = -1;
            // -1 means no output is open just now (both outputs count when open): the box stays, with a dash
            final SynthTabModel gn = SynthTabText.sonivox(g, settings(), null, -1, 34);
            check(value(gn, "load.android").equals("--") && !gn.cell("load.android").problem && gn.cell("d.gapwhy") != null, "ANDPHONE: no output open: the Sound gaps box stays with a dash, and the Why line");
            g[SynthMidiRoute.STAT_UNDERRUNS] = 0;
            check(value(SynthTabText.sonivox(g, settings(), null, -1, 34), "load.android").equals("0"), "ANDLOOK: an output that counts shows 0");
            check(value(SynthTabText.sonivox(null, settings(), null, -1, 34), "load.android").equals("--"), "ANDLOOK: only not running: a dash, the box keeps its place");
            final long[] sl1 = g.clone();   // OpenSL ES never measures the delay to the speaker, AAudio only not yet
            sl1[SynthMidiRoute.STAT_SINK_KIND] = 1; sl1[SynthMidiRoute.STAT_OUT_LATENCY_US] = -1; sl1[SynthMidiRoute.STAT_MIDI_IN_NOTES] = 0;
            sl1[SynthMidiRoute.STAT_CALLBACK_FRAMES] = 0; sl1[SynthMidiRoute.STAT_QUEUE_FRAMES] = 0; sl1[SynthMidiRoute.STAT_STREAM_RATE] = 0;
            final SynthTabModel sm = SynthTabText.sonivox(sl1, settings(), null, -1, 34);
            check(sm.cell("d.tospeaker") == null && sm.cell("d.midiin") == null && sm.cell("d.midiinrange") == null && sm.cell("d.midiinstages") == null && sm.part(SynthTabModel.PART_MIDI_IN) == null, "ANDLOOK: OpenSL ES: no delay to the speaker, no MIDI IN part");
            check(sm.cell("d.buffer") == null && value(sm, "d.stream").endsWith(" path") && !value(sm, "d.stream").contains("not reported"), "ANDLOOK: no buffer line, the stream line without the rate: " + value(sm, "d.stream"));
            sl1[SynthMidiRoute.STAT_SINK_KIND] = 2; sl1[SynthMidiRoute.STAT_CALLBACK_FRAMES] = 192;
            final SynthTabModel am = SynthTabText.sonivox(sl1, settings(), null, -1, 34);
            check(value(am, "d.tospeaker").equals("not measured yet") && value(am, "d.midiin").equals("no MIDI In note yet") && am.cell("d.buffer") != null, "ANDLOOK: AAudio before its first measurement keeps the lines: " + value(am, "d.tospeaker"));
            // the same boxes and lines at Play, Stop and while the output is lost and retried (then: no gap count, or no output kind yet), with either output
            for (int k = 1; k <= 2; k++) {
                final long[] run = g.clone(); run[SynthMidiRoute.STAT_SINK_KIND] = k; run[SynthMidiRoute.STAT_OUT_LATENCY_US] = -1; run[SynthMidiRoute.STAT_MIDI_IN_NOTES] = 0;
                final String playing = layout(SynthTabText.sonivox(run, settings(), null, -1, 34));
                final long[] gone = run.clone(); gone[SynthMidiRoute.STAT_UNDERRUNS] = -1; gone[SynthMidiRoute.STAT_OUTPUT_LOST] = 1;
                final SynthTabModel lm = SynthTabText.sonivox(gone, settings(), null, -1, 34);
                check(layout(lm).equals(playing) && value(lm, "load.android").equals("--"), "ANDPHONE: output " + k + " lost and retried: a dash, no box moves: " + value(lm, "load.android"));
                check(layout(SynthTabText.sonivox(null, settings(), null, -1, 34)).equals(playing), "ANDPHONE: output " + k + ": Stop after that moves nothing");
                final long[] none = gone.clone(); none[SynthMidiRoute.STAT_SINK_KIND] = 0; none[SynthMidiRoute.STAT_CALLBACK_FRAMES] = 0; none[SynthMidiRoute.STAT_QUEUE_FRAMES] = 0;
                check(layout(SynthTabText.sonivox(none, settings(), null, -1, 34)).equals(playing), "ANDPHONE: output " + k + ": no output kind given moves nothing");
            }
        }
        check(!m.cell("load.errors").hidden && value(m, "load.errors").equals("0") && !m.cell("load.shed").hidden && value(m, "load.shed").equals("0") && m.cell("d.errors") != null && m.cell("d.shed") != null, "LOADGRP: Errors and Cut short at 0 are on the page, showing 0");
        {
            // the same set of page boxes for every figure the synth reports during a song: quiet, a burst that makes the
            // overload relief work and shed voices, an error, a slow buffer, the relief resting again; and while the synth is off
            final String base = pageShown(m);
            long[] burst = stats();
            burst[SynthMidiRoute.STAT_GOVERNOR_ACTIVE] = 1; burst[SynthMidiRoute.STAT_VOICES_SHED] = 12; burst[SynthMidiRoute.STAT_ERRORS] = 1;
            burst[SynthMidiRoute.STAT_MAX_RENDER_US] = 24000; burst[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = 1033;
            long[] rest = burst.clone();
            rest[SynthMidiRoute.STAT_GOVERNOR_ACTIVE] = 0;
            SynthTabModel lgb = SynthTabText.sonivox(burst, settings(), null, -1, 34), mr = SynthTabText.sonivox(rest, settings(), null, -1, 34);
            check(pageShown(lgb).equals(base) && pageShown(mr).equals(base) && pageShown(w9slow).equals(base), "LOADGRP: Sonivox page boxes do not come and go: " + base + " | " + pageShown(lgb) + " | " + pageShown(mr));
            check(pageShown(mn).equals(base), "LOADGRP: Sonivox page boxes are the same while the synth is not running: " + pageShown(mn));
            check(value(mn, "load.shed").equals("--") && value(mn, "load.errors").equals("--") && value(mn, "render.max").equals("--"), "LOADGRP: not running: the LOAD boxes show --");
            check(value(lgb, "load.shed").equals("12") && lgb.cell("load.errors").problem, "LOADGRP: a burst shows in the boxes that were already there");
        }
        check(m.details.contains(m.cell("evbuf.oldest")) && m.details.contains(m.cell("evbuf.kept")), "W9: Oldest dropped and Note-offs kept are in the details");
        {
            String w9order = "";
            for (SynthTabModel.Part p : m.parts) w9order += p.title + ";";
            check(w9order.equals("LOAD;SOUND;QUEUE;EVENT BUFFER;MIDI IN;ABOUT THE SYNTH;"), "W9 (Voice limit allowed moved to ABOUT THE SYNTH, so no VOICES details part): Sonivox parts in the page's w9order: " + w9order);
            int n = 0;
            for (SynthTabModel.Part p : m.parts) n += p.cells.size();
            check(n == m.details.size() && m.part("LOAD").cells.contains(m.cell("d.time")) && m.part("ABOUT THE SYNTH").cells.contains(m.cell("d.version")), "W9: every detail is in one part");
            check(m.part("ABOUT THE SYNTH").cells.contains(m.cell("d.voicesmax")), "Voice limit allowed is in ABOUT THE SYNTH");
            java.util.Set<String> w9ids = new java.util.HashSet<String>();
            for (SynthTabModel.Cell c : m.cells()) check(w9ids.add(c.id), "W9: w9ids are unique (the view keys its boxes by id): " + c.id);
        }

        // ---- BASSMIDI model
        SynthTabModel none = SynthTabText.bass(null);
        check(none.bass && !none.message.isEmpty() && value(none, "render.bass").equals("--") && !none.levelAvailable, "BASSMIDI without status: a sentence and --");
        CompanionStatus s = new CompanionStatus();
        s.queueDepth = 5; s.queueLimit = 100; s.voices = 7; s.voiceLimit = 500; s.renderTenthPct = 123; s.cpuTenthPct = 456; s.accepted = 10; s.dropped = 2; s.flags = CompanionStatus.FLAG_RUNNING;
        CompanionStatusState.Snapshot snap1 = new CompanionStatusState.Snapshot(s, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0);
        SynthTabModel old = SynthTabText.bass(CompanionSynthModel.from(snap1, false, 0));
        check(old.message.isEmpty() && value(old, "render.bass").equals("45.6 %") && !old.levelAvailable, "an older MIDIBottleneck Synth app: its CPU figure is the render time");
        check(value(old, "load.cpu").equals("45.6 %") && value(old, "queue.fill").equals("5.0 %") && value(old, "d.busy").equals("12.3 %"), "an older MIDIBottleneck Synth app: its version 1 figures are shown");
        {   // version 9: the automatic voice limit has lowered the app's limit; shown as Sonivox shows its own
            check(value(old, "voices.sounding").equals("7\n/ 500"), "the Synth app's limit not lowered: " + value(old, "voices.sounding"));
            s.voiceLimitNow = 200;
            SynthTabModel low = SynthTabText.bass(CompanionSynthModel.from(snap1, false, 0));
            check(value(low, "voices.sounding").equals("7 (limit now 200)\n/ 500"), "the Synth app's limit lowered: " + value(low, "voices.sounding"));
            check(SynthBrief.values(low, null)[1].equals("7 (limit now 200)\n/ 500"), "the short statistics show it too");
            s.voiceLimitNow = 0;
        }
        for (SynthTabModel.Cell c : old.cells()) check(!c.value.equals(SynthTabModel.NOT_REPORTED), "no box only to say not reported: " + c.id);
        s.hasV2 = true; s.flags |= CompanionStatus.FLAG_FONTS_READY; s.fontsEnabled = 2; s.fontsLoaded = 2; s.fontLoadMs = 3200;
        s.sampleRate = 48000; s.bufferMs = 40; s.blockFrames = 480; s.deviceLatencyMs = 31; s.fixedDelayTenthMs = 100;
        s.renderAvgTenthPct = 123; s.renderPeakTenthPct = 1050; s.slowBlocks = 3; s.renderAheadTenthMs = 200; s.renderTargetTenthMs = 400;
        s.levelRmsTenthPct = 100; s.peakTenthPct = 1200; s.peakOutTenthPct = 800; s.clippedBlocks = 4; s.flags2 = CompanionStatus.F2_LIMITER_ON; s.volumePct = 90;
        s.errorCode = CompanionStatus.ERR_NO_FONT; s.errorText = "The synth has no sound font. Details: BASS 41";
        CompanionStatusState.Snapshot snap = new CompanionStatusState.Snapshot(s, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0);
        SynthTabModel b = SynthTabText.bass(CompanionSynthModel.from(snap, false, 0), 11);
        check(b.message.isEmpty(), "BASSMIDI with status: no message");
        check(value(b, "render.bass").equals("12.3 %") && value(b, "render.max").equals("105.0 %") && b.cell("render.max").problem && b.cell("render.bass").big, "BASSMIDI render time (average from a version 2 app), worst block over 100 % is a problem: " + value(b, "render.bass") + " " + value(b, "render.max"));
        check(value(b, "load.slow").equals("3") && b.cell("load.slow").problem, "BASSMIDI load");
        check(value(b, "queue.fill").equals("5.0 %") && value(b, "queue.size").equals("100") && value(b, "queue.buffer").equals("50.0 %") && value(b, "voices.sounding").equals("7\n/ 500"), "BASSMIDI queue, buffer fill and voices (limit and sounding in one box)");
        check(value(b, "voices.peak").equals("11"), "BASSMIDI most at once: the largest sounding value seen");
        // the queue box says what it measures; in Wait mode it says it is a share of the hard limit; a busy mark never doubles the unit
        {
            check(b.cell("queue.fill").caption.equals("Queue fill") && b.cell("queue.size").caption.equals("Size"), "BASSMIDI queue box (not in Wait mode): " + b.cell("queue.fill").caption);
            CompanionStatus w = new CompanionStatus();
            w.hasV2 = true; w.hasV3 = true; w.evFlags = CompanionStatus.EV_WAIT; w.evSize = 4096; w.evFill = 4000;
            w.queueDepth = 4100; w.queueLimit = 65536; w.flags = CompanionStatus.FLAG_RUNNING | CompanionStatus.FLAG_BUSY;
            SynthTabModel wm = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(w, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0));
            check(wm.cell("queue.fill").caption.contains("hard limit") && wm.cell("queue.size").caption.contains("hard limit"), "Wait mode: the captions say hard limit: " + wm.cell("queue.fill").caption);
            check(wm.cell("queue.size").hidden && wm.details.contains(wm.cell("d.q.size")) && !b.cell("queue.size").hidden, "W9: Size (hard limit) in Wait: details only");
            check(value(wm, "queue.fill").equals("6.3 % (busy)") && !value(wm, "queue.fill").contains("% %"), "Wait mode: 4100 of 65536 waiting is 6.3 %, one unit: " + value(wm, "queue.fill"));
            w.queueDepth = 40000; w.queueLimit = 65536; w.evFill = 4000;
            SynthTabModel busyM = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(w, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0));
            check(value(busyM, "queue.fill").equals("61.0 % (busy)") && !value(busyM, "queue.fill").contains("% %"), "busy mark with one unit: " + value(busyM, "queue.fill"));
            w.queueDepth = 0; w.evFill = 0;
            SynthTabModel idle = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(w, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0));
            check(value(idle, "queue.fill").equals("0.0 %"), "a stale BUSY flag with nothing waiting is not shown as busy: " + value(idle, "queue.fill"));
            check(SynthBrief.CAPTIONS[2].equals("Queue fill"), "the brief's caption");
        }
        // "Send limit used" is a second line inside the Queue fill box (Wait mode only), the box is tinted while the player is held,
        // and the time held by the send limit and by a busy synth is counted apart (names from the shared table)
        {
            CompanionStatus w = new CompanionStatus();
            w.hasV2 = true; w.hasV3 = true; w.evFlags = CompanionStatus.EV_WAIT; w.evSize = 4096; w.flags = CompanionStatus.FLAG_RUNNING;
            CompanionStatusState.Snapshot ws = new CompanionStatusState.Snapshot(w, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0);
            // gate: {sent, limit, peak, waits, ms, timeouts, backlog, maxWait, heldNow, longest}; busy: {waits, ms, deadlines}
            HeldFigures quiet = HeldFigures.from(new long[] { 9000, 200, 150, 0, 0, 0, 146, 500, 0, 0 }, new long[] { 0, 0, 0 }, null, null, false);
            SynthTabModel q = SynthTabText.bass(CompanionSynthModel.from(ws, false, 0, quiet));
            check(q.cell("queue.fill").line2.equals("Send limit used 73 %"), "W8: 146 of 200 in flight shows Send limit used 73 %: " + q.cell("queue.fill").line2);
            check(!q.cell("queue.fill").held, "W8: not tinted while the player is not held");
            check(value(q, "held.send").equals("never") && value(q, "held.busy").equals("never"), "W8: nothing held yet: never, never");
            check(q.cell("held.send").caption.equals("Held by send limit") && q.cell("held.busy").caption.equals("Held by busy synth"), "W8: the two names come from the shared table");
            check(q.details.contains(q.cell("held.send")) && q.details.contains(q.cell("held.busy")), "W8: the held times are in the details, not new boxes on the page");
            HeldFigures sl = HeldFigures.from(new long[] { 9000, 200, 150, 12, 340, 0, 200, 500, 1, 52 }, new long[] { 3, 120, 0 }, new long[] { 2, 40 }, new long[] { 1, 20 }, false);
            check(sl.sendWaits == 10 && sl.sendMs == 300 && sl.busyWaits == 2 && sl.busyMs == 100, "W8: the figures are counted from when the synth became the output");
            SynthTabModel h = SynthTabText.bass(CompanionSynthModel.from(ws, false, 0, sl));
            check(h.cell("queue.fill").held && h.cell("queue.fill").line2.equals("Send limit used 100 %"), "W8: tinted while held by the send limit, 100 % used");
            check(value(h, "held.send").contains("10 x, 300 ms") && value(h, "held.send").contains("longest 52 ms") && value(h, "held.send").startsWith("holding now"), "W8: held by send limit: " + value(h, "held.send"));
            check(value(h, "held.busy").equals("2 x, 100 ms") && !h.cell("held.busy").problem && !h.cell("held.send").problem, "W8: held by busy synth counted apart, holds are not problems: " + value(h, "held.busy"));
            SynthTabModel busyHeld = SynthTabText.bass(CompanionSynthModel.from(ws, true, 0, sl));
            check(busyHeld.cell("queue.fill").held && value(busyHeld, "held.busy").startsWith("holding now"), "W8: a busy-synth hold also tints the box");
            check(HeldFigures.from(new long[] { 0, 0, 0, 0, 0, 0, 500, 0 }, new long[] { 0, 0, 0 }, null, null, false).usedPercent() == -1, "W8: no send limit in force: no percentage");
            check(HeldFigures.from(new long[] { 0, 100, 0, 0, 0, 0, 108, 0 }, new long[] { 0, 0, 0 }, null, null, false).usedPercent() == 100, "W8: never above 100 %");
            final SynthTabModel nc = SynthTabText.bass(CompanionSynthModel.from(ws, true, 0, HeldFigures.NONE));
            check(HeldFigures.from(null, null, null, null, false) == HeldFigures.NONE && nc.cell("held.send") == null && nc.cell("held.busy") == null && nc.cell("load.held") != null, "counters unreadable: the two held lines are left out, the synth's own count stays");
            check(!nc.cell("queue.fill").line2.contains("--"), "no Send limit used with a dash: " + nc.cell("queue.fill").line2);
            // Drop mode: no second line
            CompanionStatus w8d = new CompanionStatus();
            w8d.hasV2 = true; w8d.hasV3 = true; w8d.evFlags = 0; w8d.evSize = 4096; w8d.flags = CompanionStatus.FLAG_RUNNING;
            SynthTabModel w8dm = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(w8d, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0, quiet));
            check(w8dm.cell("queue.fill").line2.isEmpty(), "W8: no Send limit used line outside Wait mode");
            // read-only line in the companion QUEUE details: On / Off; no line when the companion does not report it
            w8d.hasV6 = true; w8d.hasV5 = true; w8d.flags6 = CompanionStatus.F6_KEEP_BLOCK | CompanionStatus.F6_KEEP_BLOCK_REPORTED;
            SynthTabModel kbOn = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(w8d, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0, quiet));
            check(kbOn.details.contains(kbOn.cell("queue.keep")) && value(kbOn, "queue.keep").equals("On") && kbOn.cell("queue.keep").caption.equals("Keep each audio block on time"), "BASSKEEP: companion says On");
            w8d.flags6 = CompanionStatus.F6_KEEP_BLOCK_REPORTED;
            check(value(SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(w8d, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0, quiet)), "queue.keep").equals("Off"), "BASSKEEP: companion says Off");
            w8d.flags6 = CompanionStatus.F6_KEEP_BLOCK;
            check(SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(w8d, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0, quiet)).cell("queue.keep") == null, "BASSKEEP: not reported: no line at all");
            check(SynthTabText.Help.BASS_KEEP_BLOCK.contains("set in the MIDIBottleneck Synth app"), "BASSKEEP: the help says it is set in the MIDIBottleneck Synth app");
            check(dm.cell("load.holdback") == null && value(h, "load.held") != null, "W8: the old 'We held back' box is gone");
        }
        for (SynthTabModel.Part part : b.parts) if (part.cells.contains(b.cell("np.dropped")))
            check(part.title.equals(org.midibottleneck.words.UiWords.GROUP_NOT_PLAYED), "BASSMIDI: Not played stands under its own heading, not under " + part.title);   //
        check(b.cell("np.dropped").problem && value(b, "np.dropped").equals("2") && b.details.contains(b.cell("np.dropped")), "BASSMIDI dropped is a problem, in the details");
        // the BASSMIDI tab uses the same parts; Most and Oldest waiting, Blocked by the synth are in the details
        check(b.details.contains(b.cell("queue.most")) && b.details.contains(b.cell("queue.age")) && b.details.contains(b.cell("load.held")), "W9: BASSMIDI developer figures in the details");
        // the companion's gap reasons (version 8); an older companion: "not reported"
        {
            CompanionStatus g8 = new CompanionStatus();
            g8.hasV2 = true; g8.hasV3 = true; g8.flags = CompanionStatus.FLAG_RUNNING; g8.hasV8 = true; g8.gapsSlow = 2; g8.gapsLittle = 1; g8.lastGapReason = 2; g8.outputGaps = 3;
            SynthTabModel gm = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(g8, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0));
            check(value(gm, "d.gapwhy").equals("2 slow blocks, too little prepared once (latest: too little prepared)") && gm.details.contains(gm.cell("d.gapwhy")), "LEFT5: BASSMIDI Why the sound gapped: " + value(gm, "d.gapwhy"));
            g8.hasV8 = false;
            SynthTabModel go = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(g8, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0));
            check(go.cell("d.gapwhy") == null, "LEFT5: an older companion: no row that only says not reported");
        }
        final SynthTabModel bh = SynthTabText.bass(CompanionSynthModel.from(snap, false, 0, HeldFigures.from(new long[] { 0, 0, 0, 0, 0, 0, 0, 0 }, new long[] { 0, 0, 0 }, null, null, false)), 11);
        check(!b.cell("render.max").hidden && b.cell("d.slowest") != null && bh.cell("held.send") != null && bh.part("EVENT BUFFER").cells.contains(bh.cell("held.send")), "W9: BASSMIDI Slowest block over 100 % stays on the page; held times in EVENT BUFFER");
        {
            // the companion's Slowest block is the slowest block of its last report, so it goes over and under 100 % from
            // one report to the next; its box stays beside Render time all the time (it flashed in for a moment and the page jumped)
            final String base = pageShown(b);
            final long peak = s.renderPeakTenthPct;
            s.renderPeakTenthPct = 400;
            SynthTabModel calm = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(s, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0), 11);
            // (review P2-3): with the largest since the reset (140 %) the box keeps it, red; the status line follows the latest report
            SynthTabModel keptWorst = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(s, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0), 11, 140.0);
            check(value(keptWorst, "render.max").equals("140.0 %") && keptWorst.cell("render.max").problem && value(keptWorst, "d.slowest").equals("140.0 %") && !keptWorst.status.peakOver,
                    "TABFIX P2-3: BASSMIDI Slowest block is the largest since the reset; the latest report (40 %) is not too slow: " + value(keptWorst, "render.max"));
            s.renderPeakTenthPct = peak;
            check(!calm.cell("render.max").hidden && value(calm, "render.max").equals("40.0 %") && !calm.cell("render.max").problem, "LOADGRP: BASSMIDI Slowest block under 100 % stays on the page: " + value(calm, "render.max"));
            check(pageShown(calm).equals(base), "LOADGRP: BASSMIDI page boxes do not come and go with the slowest block: " + base + " | " + pageShown(calm));
            check(pageShown(none, "LOAD").equals(pageShown(b, "LOAD")), "LOADGRP: BASSMIDI LOAD boxes are the same before the companion reports: " + pageShown(none, "LOAD"));
            check(b.groups.get(3).title.equals("LOAD") && b.groups.get(3).rows.get(0).size() == 2, "LOADGRP: BASSMIDI LOAD starts with Render time and Slowest block side by side");
        }
        check(b.cell("queue.buffer").caption.equals(SynthTabText.BUFFER_FILL_CAPTION), "BASSMIDI buffer fill caption says what it is a share of");
        s.renderAheadTenthMs = 402;   // 40.2 ms ahead of a 40.0 ms target: shown as it is (never clamped)
        SynthTabModel over = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(s, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0));
        check(value(over, "queue.buffer").equals("100.5 %") && !over.cell("queue.buffer").problem, "BASSMIDI buffer fill above 100 % is shown as it is: " + value(over, "queue.buffer"));
        s.renderAheadTenthMs = 200;
        // version 4: BASS's own live reading and the render-time limit
        s.hasV3 = true; s.hasV4 = true; s.version = 4; s.streamCpuTenthPct = 456; s.cpuLimitPct = 80; s.latQueueTenthMs = 52; s.latOutTenthMs = 310; s.latTotalTenthMs = 362;
        SynthTabModel v4 = SynthTabText.bass(CompanionSynthModel.from(new CompanionStatusState.Snapshot(s, 100, true, CompanionStatusState.LINK_OPEN, 5, 0, 0, 0, 0, 0, 0, 0, 0), false, 0));
        check(value(v4, "render.bass").equals("45.6 %\nlimit 80 %") && v4.cell("render.bass").caption.equals("Render time"), "version 4: BASS's live reading with the limit: " + value(v4, "render.bass"));
        check(value(v4, "load.delay").equals("36.2 ms") && value(v4, "d.stages").startsWith("5.2 ms until played + 31.0 ms"), "version 4: the delay and its stages");
        s.hasV3 = false; s.hasV4 = false;

        // the line under the DLS buttons
        check(SynthTabText.bankLine(SynthTab.NONE, true, null).isEmpty(), "no synth as the output: no 'Loading the sound bank' line");
        check(SynthTabText.bankLine(SynthTab.SONIVOX, true, null).equals("Loading the sound bank..."), "Sonivox while a bank loads: Loading");
        check(SynthTabText.bankLine(SynthTab.SONIVOX, false, "gm").equals("Sound bank: gm") && SynthTabText.bankLine(SynthTab.NONE, false, null).equals("Sounds: built-in"), "the bank or the built-in sounds otherwise");
        check(value(b, "d.rate").equals("48,000 Hz") && value(b, "sound.buffer").equals("40 ms") && value(b, "d.block").equals("480 frames") && value(b, "sound.latency").equals("31 ms"), "BASSMIDI output figures");
        check(b.cell("sound.volume") == null && b.cell("sound.limiter") == null && b.volumeLine.startsWith("Volume 90 %") && b.volumeLine.contains("Limiter on") && value(b, "sound.clipped").equals("4") && b.cell("sound.clipped").problem, "BASSMIDI limiter and clipped blocks");
        check(b.levelAvailable && b.clippedBlocks == 4 && Math.abs(b.outLevel - 0.8) < 0.001 && Math.abs(b.preLimiter - 1.2) < 0.001 && b.limiterOn, "BASSMIDI meter numbers");
        check(b.alerts.contains("Error: The synth has no sound font.") && value(b, "d.errordetail").equals("BASS 41"), "BASSMIDI error: plain sentence counted, detail in the details: " + b.alerts);
        check(b.cell("reverb.type") == null && b.cell("voices.stolen") == null, "BASSMIDI: no boxes for figures it does not report");
        check(b.soundLine.startsWith("Soundfonts: 2 loaded in 3,200 ms"), "BASSMIDI sound font line: " + b.soundLine);
        check(b.groups.get(0).title.equals("VOICES") && b.groups.get(3).title.equals("LOAD"), "BASSMIDI: the same group order");
        java.util.Set<String> bids = new java.util.HashSet<String>();
        for (SynthTabModel.Cell c : b.cells()) check(bids.add(c.id), "BASSMIDI unique id " + c.id);

        // the Sonivox model keeps its shape when numbers change (the view is built once)
        StringBuilder a1 = new StringBuilder(), a2 = new StringBuilder();
        for (SynthTabModel.Cell c : m.cells()) a1.append(c.id);
        for (SynthTabModel.Cell c : SynthTabText.sonivox(bad, off, "x", 1234, 23).cells()) a2.append(c.id);
        check(a1.toString().equals(a2.toString()), "the shape of the model does not change with the numbers");

        // P16: resetting the synth figures (baseline), the new-run rule, wrapping between values, the shown output names
        SynthStatsReset rs = new SynthStatsReset();
        long[] r1 = stats();
        check(rs.apply(r1) == r1, "no reset yet: the synth's own totals");
        rs.reset();
        long[] r0 = rs.apply(r1);
        check(r0[SynthMidiRoute.STAT_NOTES_STOLEN] == 0 && r0[SynthMidiRoute.STAT_BUFFERS] == 0, "right after a reset: the counts are 0");
        long[] r2 = stats(); r2[SynthMidiRoute.STAT_NOTES_STOLEN] += 5; r2[SynthMidiRoute.STAT_BUFFERS] += 10; r2[SynthMidiRoute.STAT_RENDER_US] += 10 * 4000; r2[SynthMidiRoute.STAT_BLOCKS] += 40;
        long[] r3 = rs.apply(r2);
        check(r3[SynthMidiRoute.STAT_NOTES_STOLEN] == 5 && r3[SynthMidiRoute.STAT_BUFFERS] == 10 && rs.liveRenderUs() == 4000, "since the reset: 5 stolen, 10 buffers, 4 ms per buffer live");
        check(r3[SynthMidiRoute.STAT_MAX_RENDER_US] == 4000, "longest buffer since the reset: the largest live value seen: " + r3[SynthMidiRoute.STAT_MAX_RENDER_US]);
        check(r3[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] == 172, "F19-3: the longest as a share of the calls' own length since the reset (40 blocks of 128 frames at 22,050 Hz took 40 ms): " + r3[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE]);
        check(rs.livePermille() == 172, "TABFIX: the live share of the latest buffers: " + rs.livePermille());
        {
            // (review P2-1): Sound buffer Normal for 60 s, then Largest for 10 s, without a seek (the output restarts, the
            // counters run on). Each Largest call takes 14 ms of its 46.4 ms (30 %): Render time says 30 %, not 108 % in red.
            SynthStatsReset rc = new SynthStatsReset();
            long[] c0 = stats(); c0[SynthMidiRoute.STAT_BUFFER_FRAMES] = 256;
            rc.reset(); rc.apply(c0);
            long[] c1 = c0.clone(); c1[SynthMidiRoute.STAT_BUFFERS] += 5168; c1[SynthMidiRoute.STAT_BLOCKS] += 10336; c1[SynthMidiRoute.STAT_RENDER_US] += 5168L * 2000;
            rc.apply(c1);
            long[] c2 = c1.clone(); c2[SynthMidiRoute.STAT_BUFFER_FRAMES] = 1024; c2[SynthMidiRoute.STAT_BUFFERS] += 215; c2[SynthMidiRoute.STAT_BLOCKS] += 1720; c2[SynthMidiRoute.STAT_RENDER_US] += 215L * 14000;
            long[] o2 = rc.apply(c2);
            SynthTabModel mc = SynthTabText.sonivox(o2, settings(), null, -1, 34, rc.liveRenderUs(), rc.livePermille(), null, 1);
            check(value(mc, "render.now").equals("30.1 %") && !mc.cell("render.now").problem && !mc.status.renderOver,
                    "TABFIX P2-1: after a Sound buffer change mid-song Render time is the latest calls' share of their own sound: " + value(mc, "render.now"));
            check(value(mc, "d.time").startsWith("19.1 %"), "TABFIX P2-1: the average is render time / sound made: " + value(mc, "d.time"));
            // the other way: Largest to Normal, each Normal call takes 13 ms of 11.6 ms (112 %): red and too slow
            SynthStatsReset rd = new SynthStatsReset();
            long[] d0 = stats(); d0[SynthMidiRoute.STAT_BUFFER_FRAMES] = 1024;
            rd.reset(); rd.apply(d0);
            long[] d1 = d0.clone(); d1[SynthMidiRoute.STAT_BUFFERS] += 1300; d1[SynthMidiRoute.STAT_BLOCKS] += 10400; d1[SynthMidiRoute.STAT_RENDER_US] += 1300L * 8000;
            rd.apply(d1);
            long[] d2 = d1.clone(); d2[SynthMidiRoute.STAT_BUFFER_FRAMES] = 256; d2[SynthMidiRoute.STAT_BUFFERS] += 100; d2[SynthMidiRoute.STAT_BLOCKS] += 200; d2[SynthMidiRoute.STAT_RENDER_US] += 100L * 13000;
            SynthTabModel md2 = SynthTabText.sonivox(rd.apply(d2), settings(), null, -1, 34, rd.liveRenderUs(), rd.livePermille(), null, 1);
            check(md2.cell("render.now").problem && md2.status.renderOver && value(md2, "render.now").startsWith("11"),
                    "TABFIX P2-1: a real overload after a change to a shorter buffer is red: " + value(md2, "render.now"));
        }
        {
            // (review P2-2): a call at 250 % before a seek, then one at 150 % after it. The player restarts the synth's own
            // worst figures with the reset, so Slowest block shows 150 % in red (before: an average over one screen refresh)
            SynthStatsReset rw = new SynthStatsReset();
            long[] w0 = stats(); w0[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = 2500; w0[SynthMidiRoute.STAT_MAX_RENDER_US] = 58000;
            rw.apply(w0);
            rw.reset(true);   // the native figures are 0 from now on
            long[] w1 = w0.clone(); w1[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = 0; w1[SynthMidiRoute.STAT_MAX_RENDER_US] = 0;
            rw.apply(w1);
            long[] w2 = w1.clone(); w2[SynthMidiRoute.STAT_BUFFERS] += 40; w2[SynthMidiRoute.STAT_BLOCKS] += 160; w2[SynthMidiRoute.STAT_RENDER_US] += 40L * 3000; w2[SynthMidiRoute.STAT_SLOW_BUFFERS] += 1;
            w2[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = 1500; w2[SynthMidiRoute.STAT_MAX_RENDER_US] = 34800;
            long[] wo = rw.apply(w2);
            SynthTabModel mw = SynthTabText.sonivox(wo, settings(), null, -1, 34, rw.liveRenderUs(), rw.livePermille(), null, 1);
            check(value(mw, "render.max").equals("150.0 %") && mw.cell("render.max").problem && value(mw, "load.late").startsWith("1"),
                    "TABFIX P2-2: after a seek, a slow call slower than 100 % but not than one before the seek is shown: " + value(mw, "render.max") + " / " + value(mw, "load.late"));
            // without the synth's restart (synth closed at the reset): the old fallback (the synth's own figure is not the worst since then)
            SynthStatsReset rn = new SynthStatsReset();
            rn.apply(w0); rn.reset(false); rn.apply(w0);
            long[] n2 = w0.clone(); n2[SynthMidiRoute.STAT_BUFFERS] += 40; n2[SynthMidiRoute.STAT_BLOCKS] += 160; n2[SynthMidiRoute.STAT_RENDER_US] += 40L * 3000;
            check(rn.apply(n2)[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] < 2500, "TABFIX P2-2: no restart: a worst from before the reset is never shown as after it");
        }
        {
            // (review P2-3, decided for the user): BASSMIDI Slowest block keeps the largest since the reset, like Most at once
            SynthStatsReset rb = new SynthStatsReset();
            check(rb.bassWorstPercent(140.0) == 140.0 && rb.bassWorstPercent(40.0) == 140.0, "TABFIX P2-3: the largest report since the reset is kept");
            rb.resetBass();
            check(rb.bassWorstPercent(40.0) == 40.0, "TABFIX P2-3: a reset starts it afresh");
        }
        // the synth restarts its meter counts on a volume change: the counts below the baseline count from zero again, never hidden
        SynthStatsReset rv = new SynthStatsReset();
        long[] v1 = stats(); v1[SynthMidiRoute.STAT_CLIP_BUFFERS] = 9;
        rv.reset(); rv.apply(v1);   // the baseline holds 9 clipped buffers
        long[] v2 = stats(); v2[SynthMidiRoute.STAT_CLIP_BUFFERS] = 0;
        check(rv.apply(v2)[SynthMidiRoute.STAT_CLIP_BUFFERS] == 0, "after the synth restarted its clip count it shows 0");
        long[] v3 = stats(); v3[SynthMidiRoute.STAT_CLIP_BUFFERS] = 2;
        check(rv.apply(v3)[SynthMidiRoute.STAT_CLIP_BUFFERS] == 2, "and then shows the next clips: " + rv.apply(v3)[SynthMidiRoute.STAT_CLIP_BUFFERS]);
        // (review P2-3): Sound gaps and "Why the sound gapped" start afresh with Slow blocks; -1 (not counted) stays -1
        SynthStatsReset rg = new SynthStatsReset();
        long[] g1 = stats(); g1[SynthMidiRoute.STAT_UNDERRUNS] = 4; g1[SynthMidiRoute.STAT_GAPS_SLOW] = 3; g1[SynthMidiRoute.STAT_GAPS_DRY] = 1; g1[SynthMidiRoute.STAT_SLOW_BUFFERS] = 7;
        rg.reset(); rg.apply(g1);   // a seek: the baseline holds 4 gaps (3 slow block, 1 output ran out)
        long[] g2 = g1.clone(); g2[SynthMidiRoute.STAT_UNDERRUNS] = 5; g2[SynthMidiRoute.STAT_GAPS_DRY] = 2;
        long[] g3 = rg.apply(g2);
        check(g3[SynthMidiRoute.STAT_UNDERRUNS] == 1 && g3[SynthMidiRoute.STAT_GAPS_SLOW] == 0 && g3[SynthMidiRoute.STAT_GAPS_DRY] == 1 && g3[SynthMidiRoute.STAT_SLOW_BUFFERS] == 0,
              "after a seek: 1 sound gap, 0 slow blocks, why: 0 slow block, 1 output ran out (was: gaps since the synth opened): "
              + g3[SynthMidiRoute.STAT_UNDERRUNS] + " " + g3[SynthMidiRoute.STAT_GAPS_SLOW] + " " + g3[SynthMidiRoute.STAT_GAPS_DRY]);
        long[] g4 = g2.clone(); g4[SynthMidiRoute.STAT_UNDERRUNS] = -1;
        check(rg.apply(g4)[SynthMidiRoute.STAT_UNDERRUNS] == -1, "an output that cannot count gaps still says not counted after a reset");
        SynthStatsReset rn = new SynthStatsReset();
        long[] n1 = stats(); n1[SynthMidiRoute.STAT_UNDERRUNS] = -1;
        rn.reset(); rn.apply(n1);
        long[] n2 = n1.clone(); n2[SynthMidiRoute.STAT_UNDERRUNS] = 2;
        check(rn.apply(n2)[SynthMidiRoute.STAT_UNDERRUNS] == 2, "counted only after the reset: from zero (not 3)");
        // with the limiter on the highest level above full scale (the limit level) is kept while limited blocks count, so the LIMIT tap and the limiter dB figures work
        SynthStatsReset rl = new SynthStatsReset();
        long[] l1 = stats(); l1[SynthMidiRoute.STAT_CLIP_SAMPLES] = 0; l1[SynthMidiRoute.STAT_LIMITED_BLOCKS] = 6; l1[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI] = 1800;
        check(rl.apply(l1)[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI] == 1800, "limiter on, no clipped samples, limited blocks: the limit level is shown");
        rl.reset();
        long[] l2 = stats(); l2[SynthMidiRoute.STAT_CLIP_SAMPLES] = 0; l2[SynthMidiRoute.STAT_LIMITED_BLOCKS] = 6; l2[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI] = 1800;
        check(rl.apply(l2)[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI] == 0, "after Reset statistics nothing was limited since: no level");
        // a restart is what the player counted, not what two screen refreshes showed: a short jump and a quick Stop and Play too
        SynthStatsReset rp = new SynthStatsReset();
        check(!rp.restarted(0) && rp.restarted(1) && !rp.restarted(1) && rp.restarted(3) && !rp.restarted(3), "every restart the player counted is followed once");
        check(StatUnits.boxValue("No limit", true).equals("No limit") && StatUnits.boxValue("75 ms", true).equals("75~ms".replace('~', (char) 160))
                && StatUnits.boxValue("75 ms (custom)", true).equals("75~ms (custom)".replace('~', (char) 160)) && StatUnits.boxValue("Low delay", false).equals("Low~delay".replace('~', (char) 160)),
                "a value beside a tick box may break between its words, never between a number and its unit");
        check(StatUnits.breakBetweenValues("12.3 ms / 45.6 ms").equals("12.3\u00A0ms\u00A0/ 45.6\u00A0ms"), "a wrap only between two values");
        check(StatUnits.breakBetweenValues("3,000 of 6,000 messages").equals("3,000 of~6,000~messages".replace('~', (char) 160)) && StatUnits.breakBetweenValues("5, worst 2.0 ms").equals("5, worst~2.0~ms".replace('~', (char) 160)), "X of Y breaks before of; x, worst y after the comma, the second value with its prefix on the second line");
        check(StatUnits.breakBetweenValues("Events are taken as soon as they arrive.").equals("Events are taken as soon as they arrive."), "a sentence keeps its ordinary spaces");
        check(StatUnits.breakBetweenValues("arrival time + fixed 11.6 ms").equals("arrival time + fixed~11.6~ms".replace('~', (char) 160))
                && StatUnits.breakBetweenValues("22,050 Hz, normal path").equals("22,050~Hz, normal path".replace('~', (char) 160))
                && StatUnits.breakBetweenValues("83,678 events/s").equals("83,678~events/s".replace('~', (char) 160)),
                "a space between two words stays a place to wrap; a number keeps its unit");
        check(StatUnits.breakBeforeLastBracket("Lowest delay, no FX (effects on)").equals("Lowest\u00A0delay,\u00A0no\u00A0FX (effects\u00A0on)") && StatUnits.breakBeforeLastBracket("AAudio (OpenSL ES) (effects on)").equals("AAudio\u00A0(OpenSL\u00A0ES) (effects\u00A0on)") && StatUnits.breakBeforeLastBracket("Low delay w/ effects").equals("Low\u00A0delay\u00A0w/\u00A0effects") && StatUnits.breakBeforeLastBracket("A (b)").equals("A (b)"), "a value with two bracketed parts breaks only before the last bracket");
        { SynthTabModel em2 = SynthTabText.sonivox(null, new int[] {0,0,0,0,0,0,0,0,0,0}, null, 0, 29, -1, new int[] {1000,0,0,0,SynthMidiRoute.FULL_DROP_NEWEST,2000,0,1000,0}, 0); boolean dimmed = false; for (SynthTabModel.Group g : em2.groups) for (java.util.List<SynthTabModel.Cell> r : g.rows) for (SynthTabModel.Cell c : r) if (c.id.equals("evbuf.waitlimit")) dimmed = true; check(!dimmed, "(replaces P18-LOOKFIX2's greying): no Wait limit while When full drops"); }
        check(StatUnits.breakBeforeLastBracket("Low delay w/ effects (effects off)").equals("Low~delay~w/~effects (effects~off)".replace('~', (char) 160)) && StatUnits.breakBeforeLastBracket("AAudio (OpenSL ES)").equals("AAudio (OpenSL~ES)".replace('~', (char) 160)) && StatUnits.breakBeforeLastBracket("Low delay").equals("Low~delay".replace('~', (char) 160)), "(B1): a value with a single bracket group may break only before the bracket");
        { SynthTabModel em3 = SynthTabText.sonivox(null, new int[] {0,0,0,0,0,0,0,0,0,0}, null, 0, 29, -1, new int[] {1,0,0,0,SynthMidiRoute.FULL_WAIT,2000,0,1000,0}, 0); boolean dim3 = true; for (SynthTabModel.Group g : em3.groups) for (java.util.List<SynthTabModel.Cell> r : g.rows) for (SynthTabModel.Cell c : r) if (c.id.equals("evbuf.waitlimit")) dim3 = c.dim; check(!dim3, "(B2): Wait limit stays usable at size 1 in Wait (the sound-output-lost hold in Wait uses it whatever the size)"); }
        check(SynthTabModel.ignoresTouch(true, false) && !SynthTabModel.ignoresTouch(false, false) && !SynthTabModel.ignoresTouch(true, true), "(B3): a greyed box ignores touches until enabled; a number being typed in keeps working");
        check(SynthStatsText.model(null, null).message.contains("\"" + OutputChoice.SONIVOX_SHOWN + "\""), "the not-running sentence names the output as the list does");
        check(OutputChoice.shown("Built-in synth (Sonivox)").equals("Sonivox (Built-in)") && OutputChoice.device("MIDIBottleneck Synth").equals("BASSMIDI Synth")
                && OutputChoice.shown("USB MIDI").equals("USB MIDI"), "the player's names of its synths, and back");
        boolean[] probs = new boolean[4];
        String[] brief = SynthBrief.values(live, probs);
        check(brief[0].equals("20.0 %") && brief[1].equals("12\n/ 64"), "SYNTH STATISTICS: the synth tab's figures: " + String.join(" | ", brief));
        check(brief[2].startsWith("Events ") && brief[2].contains("\nSynth "), "SYNTH STATISTICS: Queue fill shows Events and Synth, the second with its prefix on a second line: " + brief[2]);
        {   // Sonivox's last line is the lateness now, red only while late, with the worst so far; the others keep Late messages
            check(SynthBrief.caption(3, true).equals("Lateness") && SynthBrief.caption(3, false).equals("Late messages") && SynthBrief.caption(0, false).equals("Render time"), "the last line's caption by synth");
            final long[] l = stats(); l[SynthMidiRoute.STAT_TIMED_EVENTS] = 1; l[SynthMidiRoute.STAT_UNDERRUNS] = 0; l[SynthMidiRoute.STAT_LATE_EVENTS] = 0; l[SynthMidiRoute.STAT_LATE_NOW_US] = 0;
            final String onTime = SynthBrief.values(SynthTabText.sonivox(l, settings(), null, -1, 34), probs)[3]; final boolean red0 = probs[3];
            l[SynthMidiRoute.STAT_LATE_EVENTS] = 7; l[SynthMidiRoute.STAT_LATE_MAX_US] = 45000; l[SynthMidiRoute.STAT_LATE_NOW_US] = 3100;
            final String late = SynthBrief.values(SynthTabText.sonivox(l, settings(), null, -1, 34), probs)[3]; final boolean red1 = probs[3];
            l[SynthMidiRoute.STAT_LATE_NOW_US] = 0;
            final String again = SynthBrief.values(SynthTabText.sonivox(l, settings(), null, -1, 34), probs)[3]; final boolean red2 = probs[3];
            check(onTime.equals("0 ms") && !red0 && late.equals("3.1 ms\nworst 45.0 ms") && red1 && again.equals("0 ms\nworst 45.0 ms") && !red2, "SYNTH STATISTICS: Sonivox's lateness: " + onTime + " | " + late + " | " + again);
            l[SynthMidiRoute.STAT_LATE_NOW_US] = 3100; l[SynthMidiRoute.STAT_UNDERRUNS] = -1;
            check(SynthBrief.values(SynthTabText.sonivox(l, settings(), null, -1, 34), probs)[3].equals("--") && !probs[3], "no sound output open: no lateness");
        }

        // 8:12 PM): a pair always takes two lines, the second value with its word on line 2
        check(PairText.worst("417,622", "12.8 ms").equals("417,622\nworst 12.8 ms") && PairText.of("5", "64").equals("5\nof 64") && PairText.slash("5", "64").equals("5\n/ 64"), "pair helper: two lines");
        check(Math.abs(PairFit.fittedSize(20f, 400f, 100f) - 12f) < 0.01f && Math.abs(PairFit.fittedSize(20f, 200f, 100f) - 12f) < 0.01f && PairFit.fittedSize(20f, 50f, 100f) == 20f && PairFit.lines("a\nb").length == 2 && PairFit.lines("one").length == 1, "a pair wider than its box shrinks to fit (never under 60 percent), a short one is untouched");
        check(StatUnits.breakBetweenValues("417,622\nworst 12.8 ms").equals("417,622\nworst 12.8\u00A0ms"), "a pair's second line wraps only after its word, never inside the number and unit: " + StatUnits.breakBetweenValues("417,622\nworst 12.8 ms"));
        // "worst 3.0 m" / "s" on the Sony: a line measured as exactly (or almost exactly) as wide as its box is made a
        // little smaller, so it is never cut when drawn; a line with room to spare keeps its size
        check(PairFit.fittedSize(20f, 100f, 100f, 0f) < 20f && PairFit.fittedSize(20f, 99f, 100f, 0f) < 20f && PairFit.fittedSize(20f, 97f, 100f, 0f) == 20f, "LOADGRP: a line exactly as wide as its box shrinks a little, one with 3 px to spare does not");
        check(Math.abs(PairFit.margin(20f, 0.05f) - 3f) < 0.01f && PairFit.margin(20f, 0f) == 2f && PairFit.margin(20f, -1f) == 2f, "LOADGRP: the margin is the letter spacing plus 2 pixels");
        check(PairFit.fittedSize(20f, 98f, 100f, 0f) == 20f && PairFit.fittedSize(20f, 400f, 100f, 0f) == 12f, "LOADGRP: 2 px to spare is enough; never under 60 percent");
        {   // the LG G6's "worst 38.9 ms", cut inside "ms": the word may wrap away from its number, the unit never
            check(StatUnits.breakBetweenValues(PairText.worst("99", "38.9 ms")).equals("99\nworst 38.9\u00A0ms"), "LOOKS: worst: a wrap before the number only");
            check(StatUnits.breakBetweenValues(PairText.longest("3 x, 1.2 ms", "0.5 ms")).endsWith("\nlongest 0.5\u00A0ms") && StatUnits.breakBetweenValues(PairText.limit("42.0 %", "80 %")).equals("42.0\u00A0%\nlimit 80\u00A0%")
                    && StatUnits.breakBetweenValues(PairText.of("5", "64")).equals("5\nof 64"), "LOOKS: the other pairs' words likewise");
            check(PairFit.wholePiece(12f, 20f, 100f, 100f) == 12f && Math.abs(PairFit.wholePiece(12f, 20f, 200f, 100f) - 10f) < 0.01f, "LOOKS: a number with its unit wider than the box is made smaller, not cut");
        }
        {
            // no break between a number and its unit in any value of either synth tab
            final String[] samples = { "1,469\nworst 3.0 ms", "146.9 ms", "5.1 %", "12\n/ 64", "3\nof 1,024", "12 x, 340 ms", "limiting 3.2 dB", "up to 64", "0 (0.0 %)", "4,096 (100.0 %)" };
            for (String t : samples) {
                final String w = StatUnits.breakBetweenValues(t);
                check(!java.util.regex.Pattern.compile("\\d [a-zA-Z%]").matcher(w).find() && !java.util.regex.Pattern.compile("[a-zA-Z] \\d").matcher(w.replaceAll("\n(worst|of) ", "\n$1_")).find(),
                        "LOADGRP: no break between a number and its unit or word: " + w.replace('\u00A0', '_'));
            }
            SynthTabModel lm = SynthTabText.sonivox(stats(), settings(), null, -1, 34);
            for (SynthTabModel.Cell c : lm.cells()) {
                final String w = StatUnits.breakBetweenValues(c.value);
                check(!java.util.regex.Pattern.compile("\\d [a-zA-Z%]").matcher(w).find(), "LOADGRP: Sonivox value keeps number and unit together: " + c.id + " = " + w.replace('\u00A0', '_'));
            }
        }
        // gradient: starts sooner
        float[] stops = MeterColors.levelStops();
        check(stops.length == MeterColors.levelColors(false).length && stops[1] <= 0.3f && stops[2] <= 0.65f && stops[3] < 1f, "the colour gradient starts sooner");

        if (failures > 0) { System.out.println(failures + " FAILED"); System.exit(1); }
        System.out.println("SynthTabHostTest: all passed");
    }
}
