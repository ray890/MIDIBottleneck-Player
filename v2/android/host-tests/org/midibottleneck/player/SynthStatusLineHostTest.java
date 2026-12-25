package org.midibottleneck.player;

import org.midibottleneck.core.route.SynthMidiRoute;

/**
 * (decision 12): the status line at the top of the synth tab. The five decided words, each rule, the priority when
 * several apply, the hold that keeps the line from flickering, the outlined boxes (which exist on the page), and the colours'
 * contrast in both modes. Plain Java, no JUnit.
 */
public final class SynthStatusLineHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static SynthStatusLine.Reading bass() {
        SynthStatusLine.Reading r = new SynthStatusLine.Reading();
        r.known = true; r.bass = true; r.renderBox = "render.bass"; r.slowBlocks = 0; r.gaps = 0; r.busyHeldMs = 0; r.sendHeldMs = 0;
        return r;
    }

    private static SynthStatusLine.Reading sonivox() {
        SynthStatusLine.Reading r = new SynthStatusLine.Reading();
        r.known = true; r.renderBox = "render.now"; r.slowBlocks = 0; r.gaps = 0; r.busyHeldMs = 0; r.mixHeldMs = 0;
        return r;
    }

    private static int state(SynthStatusLine.Shown s) { return s == null ? -1 : s.state; }

    /** Feeds the same reading every 100 ms from {@code from} to {@code to} (the tab refreshes while it is shown); the last result. */
    private static SynthStatusLine.Shown run(SynthStatusLine l, SynthStatusLine.Reading r, long from, long to) {
        SynthStatusLine.Shown s = null;
        for (long t = from; t <= to; t += 100) s = l.update(r, true, t);
        if ((to - from) % 100 != 0) s = l.update(r, true, to);
        return s;
    }

    public static void main(String[] args) {
        // the decided words, never renamed
        check(SynthStatusLine.NAMES.length == 6 && "Playing normally".equals(SynthStatusLine.NAMES[0]) && "Held by the send limit".equals(SynthStatusLine.NAMES[1])
                && "Synth busy".equals(SynthStatusLine.NAMES[2]) && "Synth too slow".equals(SynthStatusLine.NAMES[3]) && "Sound gaps".equals(SynthStatusLine.NAMES[4]) && "Stopped".equals(SynthStatusLine.NAMES[5]), "the five decided state names");

        // no line: not playing, no figures
        SynthStatusLine l = new SynthStatusLine();
        check(l.update(bass(), false, 0) == SynthStatusLine.STOPPED_SHOWN && state(l.update(bass(), false, 50)) == SynthStatusLine.STOPPED && l.update(bass(), false, 60).text.equals("Stopped"), "paused or stopped: the line says Stopped");
        check(l.update(null, false, 0) == null, "no reading while stopped: no line");
        SynthStatusLine.Reading none = new SynthStatusLine.Reading();
        check(l.update(none, true, 0) == null, "no figures from the synth: no line");
        check(l.update(null, true, 0) == null, "no reading: no line");

        // Playing normally
        l = new SynthStatusLine();
        SynthStatusLine.Shown s = l.update(bass(), true, 1000);
        check(state(s) == SynthStatusLine.NORMAL && s.text.equals("Playing normally") && s.warn.isEmpty() && s.danger.isEmpty(), "nothing wrong: Playing normally, no outline");
        check(l.update(bass(), true, 1100) == s, "an unchanged state returns the same object (nothing redrawn)");

        // Held by the send limit: 20 ms held within a second, or one hold of 50 ms in a row; outlines Queue fill (amber)
        l = new SynthStatusLine();
        SynthStatusLine.Reading r = bass();
        l.update(r, true, 0);
        r.sendHeldMs = 10; check(state(l.update(r, true, 100)) == SynthStatusLine.NORMAL, "10 ms held in a second: still normal");
        r.sendHeldMs = 25; s = l.update(r, true, 400);
        check(state(s) == SynthStatusLine.SEND && s.text.equals("Held by the send limit") && s.outline("queue.fill") == SynthStatusLine.OUTLINE_WARN, "25 ms held in a second: Held by the send limit, Queue fill outlined amber");
        check(state(run(l, r, 500, 1000)) == SynthStatusLine.SEND, "the state stays for 750 ms after its cause");
        check(state(l.update(r, true, 1200)) == SynthStatusLine.NORMAL, "then back to normal (F6: the hold after the last rise, not up to 1 s later)");
        l = new SynthStatusLine();
        r = bass(); r.sendHeldNow = true;
        check(state(l.update(r, true, 0)) == SynthStatusLine.NORMAL, "a hold just started is not shown yet");
        check(state(l.update(r, true, 60)) == SynthStatusLine.SEND, "one hold of 50 ms or more: shown while it runs");
        // slow drip below the threshold, spread out: never held
        l = new SynthStatusLine();
        r = bass();
        boolean everHeld = false;
        for (int t = 0; t < 10000; t += 100) { r.sendHeldMs += 1; everHeld |= state(l.update(r, true, t)) == SynthStatusLine.SEND; }
        check(!everHeld, "10 ms a second of tiny holds never shows the send limit");

        // Synth busy (companion): its BUSY flag or the busy-synth hold
        l = new SynthStatusLine();
        r = bass(); r.companionBusy = true;
        s = l.update(r, true, 0);
        check(state(s) == SynthStatusLine.BUSY && s.text.equals("Synth busy (MIDIBottleneck Synth asked to wait)") && s.outline("queue.fill") == SynthStatusLine.OUTLINE_WARN, "companion BUSY: Synth busy, Queue fill outlined");
        r.companionBusy = false; r.sendHeldMs = 100;
        check(state(l.update(r, true, 500)) == SynthStatusLine.BUSY, "busy wins over the send limit");

        // Synth busy (Sonivox): the event buffer full in Wait, or the player waited 20 ms in a second; render wait too
        l = new SynthStatusLine();
        r = sonivox(); r.bufferFull = true;
        s = l.update(r, true, 0);
        check(state(s) == SynthStatusLine.BUSY && s.text.equals("Synth busy (event buffer full)") && s.outline("evbuf.fill") == SynthStatusLine.OUTLINE_WARN, "Sonivox: event buffer full: Synth busy, Waiting outlined");
        l = new SynthStatusLine();
        r = sonivox(); l.update(r, true, 0); r.mixHeldMs = 40;
        s = l.update(r, true, 200);
        check(state(s) == SynthStatusLine.BUSY && s.text.equals("Synth busy (mixing near its limit)") && s.outline("render.now") == SynthStatusLine.OUTLINE_WARN, "render wait holding: Synth busy (no sixth state), Render time outlined");
        l = new SynthStatusLine();
        r = sonivox(); r.sendHeldNow = true; r.sendHeldMs = 500;
        l.update(r, true, 0);
        check(state(l.update(r, true, 100)) == SynthStatusLine.NORMAL, "Sonivox has no send limit: never Held by the send limit");

        // Synth too slow: render at or over 100 % now, the companion's slowest block, or a new slow block
        l = new SynthStatusLine();
        r = bass(); r.renderOver = true;
        s = l.update(r, true, 0);
        check(state(s) == SynthStatusLine.SLOW && s.text.equals("Synth too slow (render over 100 %)") && s.outline("render.bass") == SynthStatusLine.OUTLINE_DANGER
                && s.outline("load.late") == SynthStatusLine.OUTLINE_NONE, "render over 100 %: Synth too slow, Render time red; Late messages not outlined while its count does not rise (F2)");
        r.late = 0; l.update(r, true, 100); r.late = 3;
        s = l.update(r, true, 200);
        check(state(s) == SynthStatusLine.SLOW && s.outline("load.late") == SynthStatusLine.OUTLINE_WARN, "F2: late messages counted while too slow: Late messages amber");
        l = new SynthStatusLine();
        r = sonivox(); l.update(r, true, 0); r.slowBlocks = 3;
        s = l.update(r, true, 100);
        check(state(s) == SynthStatusLine.SLOW && s.outline("load.late") == SynthStatusLine.OUTLINE_DANGER && s.outline("render.max") == SynthStatusLine.OUTLINE_DANGER
                && s.outline("load.midi") == SynthStatusLine.OUTLINE_NONE && s.outline("render.now") == SynthStatusLine.OUTLINE_NONE,
                "Sonivox: a new slow block: Synth too slow, Slow blocks and Slowest block red; Late messages (0) and Render time (under 100 %) not outlined (F2)");
        r.gaps = 4; r.bufferFull = true;
        s = l.update(r, true, 200);
        check(state(s) == SynthStatusLine.SLOW && s.outline("load.android") == SynthStatusLine.OUTLINE_DANGER, "too slow wins over sound gaps and busy (the cause first); F2: the gaps it makes are outlined too");
        check(state(run(l, r, 300, 1000)) == SynthStatusLine.BUSY, "after the hold of too slow (750 ms), the full event buffer (still full) shows");
        check(state(l.update(r, true, 1100)) == SynthStatusLine.BUSY, "and it stays");

        // Sound gaps: the count rose; Android stopped the output
        l = new SynthStatusLine();
        r = bass(); l.update(r, true, 0); r.gaps = 1;
        s = l.update(r, true, 100);
        check(state(s) == SynthStatusLine.GAPS && s.text.equals("Sound gaps (sound ran dry)") && s.outline("load.gaps") == SynthStatusLine.OUTLINE_DANGER, "a new gap: Sound gaps, its box red");
        l = new SynthStatusLine();
        r = sonivox(); r.gaps = 5;
        check(state(l.update(r, true, 0)) == SynthStatusLine.NORMAL, "gaps from before (the first reading) are not new");
        r.gaps = 6;
        s = l.update(r, true, 100);
        check(state(s) == SynthStatusLine.GAPS && s.outline("load.android") == SynthStatusLine.OUTLINE_DANGER, "Sonivox: a new gap, the Sound gaps box red");
        l = new SynthStatusLine();
        r = sonivox(); r.gaps = -1; r.outputLost = true;
        s = l.update(r, true, 0);
        check(state(s) == SynthStatusLine.GAPS && s.text.equals("Sound gaps (sound output stopped)"), "Android stopped the output: Sound gaps");
        // F3: the Output setting is a choice box (no outline); the figure is "Dropped, no sound output", outlined while it counts
        check(s.outline("sound.output") == SynthStatusLine.OUTLINE_NONE && s.outline("queue.nooutput") == SynthStatusLine.OUTLINE_NONE, "F3: nothing dropped yet: no box outlined, never the Output choice");
        r.noOutputDrops = 0; l.update(r, true, 100); r.noOutputDrops = 2;
        s = l.update(r, true, 200);
        check(state(s) == SynthStatusLine.GAPS && s.outline("queue.nooutput") == SynthStatusLine.OUTLINE_DANGER && s.outline("sound.output") == SynthStatusLine.OUTLINE_NONE, "F3: messages dropped for the stopped output: that box red");

        // F1: the line watches only while the tab is shown; what happened while away is not "now"
        l = new SynthStatusLine();
        r = sonivox(); r.late = 0;
        check(state(run(l, r, 0, 1000)) == SynthStatusLine.NORMAL, "F1: playing normally on the tab");
        r.gaps = 1; r.slowBlocks = 2; r.busyHeldMs = 500; r.mixHeldMs = 300; r.late = 4;   // all of this happened while another tab was shown
        s = l.update(r, true, 301000);
        check(state(s) == SynthStatusLine.NORMAL && s.warn.isEmpty() && s.danger.isEmpty(), "F1: back on the tab after five minutes: no stale Sound gaps / too slow / busy, no outline: " + (s == null ? "none" : s.text));
        check(state(run(l, r, 301100, 302000)) == SynthStatusLine.NORMAL, "F1: and it stays normal");
        r.gaps = 2;
        check(state(l.update(r, true, 302100)) == SynthStatusLine.GAPS, "F1: a gap after the return shows at once");
        l = new SynthStatusLine();
        r = bass(); l.update(r, true, 0); r.sendHeldMs = 400;   // the send limit held while away
        check(state(l.update(r, true, 60000)) == SynthStatusLine.NORMAL, "F1: BASSMIDI: holds while away are not shown on the return");
        l = new SynthStatusLine();
        r = sonivox(); r.gaps = 9; l.update(r, true, 0); r.gaps = 0;
        check(state(l.update(r, true, 100)) == SynthStatusLine.NORMAL, "a count that fell (reset) is not a gap");

        // the outlined boxes exist on the page of their synth
        long[] st = new long[SynthMidiRoute.STAT_COUNT];
        st[SynthMidiRoute.STAT_SAMPLE_RATE] = 22050; st[SynthMidiRoute.STAT_BUFFER_FRAMES] = 256; st[SynthMidiRoute.STAT_BLOCKS] = 10; st[SynthMidiRoute.STAT_BUFFERS] = 10;
        SynthTabModel sm = SynthTabText.sonivox(st, new int[] { 100, 64, 0, 0, 85, 64, 1, 0, 0, 0 }, null, 0, 30, 1000, null, 1);
        // (F3: each one a figure: a choice box takes no outline)
        for (String id : new String[] { "render.now", "render.max", "load.late", "load.midi", "load.android", "evbuf.fill", "queue.nooutput" })
            check(sm.cell(id) != null && sm.cell(id).kind == SynthTabModel.STAT && !sm.details.contains(sm.cell(id)), "Sonivox page has the figure " + id);
        check(sm.cell("sound.output").kind == SynthTabModel.CHOICE, "the Output setting is a choice box (never outlined)");
        check(sm.status.known && !sm.status.bass && "render.now".equals(sm.status.renderBox), "the Sonivox model carries the status figures");
        SynthTabModel bm = SynthTabText.bass(null);
        for (String id : new String[] { "render.bass", "render.max", "load.late", "load.slow", "load.gaps", "queue.fill" }) check(bm.cell(id) != null, "BASSMIDI page has box " + id);
        check(!bm.status.known, "no companion status: no line");

        // colours: the words 4.5:1 on the line's fill, the outlines 3:1 on a tile, both modes
        for (boolean dark : new boolean[] { false, true }) {
            Palette p = Palette.of(dark);
            for (int k = 0; k < SynthStatusLine.NAMES.length; k++) {
                double c = Palette.contrast(SynthStatusLine.textColor(dark, k), SynthStatusLine.fillColor(dark, k, p.surface));
                check(c >= 4.5, (dark ? "dark" : "light") + " state " + k + " text contrast " + c);
            }
            for (int o = 1; o <= 2; o++) {
                double c = Palette.contrast(SynthStatusLine.outlineColor(dark, o), p.tile);
                check(c >= 3.0, (dark ? "dark" : "light") + " outline " + o + " contrast " + c);
            }
        }

        if (failures > 0) { System.out.println("SynthStatusLineHostTest: " + failures + " failure(s)"); System.exit(1); }
        System.out.println("SynthStatusLineHostTest: all passed");
    }
}
