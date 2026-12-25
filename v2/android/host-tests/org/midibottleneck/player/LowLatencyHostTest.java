package org.midibottleneck.player;

/**
 * Plain-Java test of "Low latency while playing live": the settings go to the lowest-latency values only while
 * the switch, MIDI In and the built-in synth are all there; the user's own values come back afterwards, exactly, and the
 * values that would be written as remembered never are the low-latency ones. Also the plain wording of the hint line.
 */
public final class LowLatencyHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    /** A synth that counts how often its audio output would be restarted (every setter call). */
    private static final class Fake implements LowLatencyLive.Synth {
        int buffer = 2, output = SynthTab.OPENSL, delay = 3, calls;
        @Override public int soundBuffer() { return buffer; }
        @Override public int soundOutput() { return output; }
        @Override public int fixedDelay() { return delay; }
        @Override public void setSoundBuffer(int s) { buffer = s; calls++; }
        @Override public void setSoundOutput(int o) { output = o; calls++; }
        @Override public void setFixedDelay(int d) { delay = d; calls++; }
        int mode = 0;
        @Override public int soundMode() { return mode; }
        @Override public void setSoundMode(int m) { mode = m; calls++; }
        int queue = 0;
        @Override public int liveQueueMs() { return queue; }
        @Override public void setLiveQueueMs(int ms) { queue = ms; calls++; }
        int restarts, depth, pending;
        boolean autoBuffer = true;          //
        int bufferAtSwitch, callsAtSwitch;
        @Override public void allowAutoBuffer(boolean a) { autoBuffer = a; bufferAtSwitch = buffer; callsAtSwitch = calls; }
        @Override public void batch(Runnable r) { depth++; int before = calls; r.run(); depth--; if (calls != before) restarts++; }
    }

    private static boolean same(int[] a, int... b) { return java.util.Arrays.equals(a, b); }

    public static void main(String[] args) {
        // wanted only when all three hold
        check(LowLatencyLive.wanted(true, true, true), "all three: wanted");
        check(!LowLatencyLive.wanted(false, true, true), "switch off: not wanted");
        check(!LowLatencyLive.wanted(true, false, true), "MIDI In off: not wanted");
        check(!LowLatencyLive.wanted(true, true, false), "another output: not wanted");

        // on, then off: lowest values in between, the user's own back, exactly
        Fake f = new Fake();
        LowLatencyLive l = new LowLatencyLive(f, 35);
        l.update(true, false, true);
        check(!l.active() && f.calls == 0, "switch on but MIDI In off: nothing changes");
        l.update(true, true, true);
        check(l.active(), "active with all three");
        check(f.buffer == 1 && f.output == SynthTab.AAUDIO && f.delay == 0, "lowest-latency values in force: Normal buffer, AAudio, delay 0");
        check(same(l.valuesToSave(), 2, SynthTab.OPENSL, 3), "the values to remember are the user's own, not the low-latency ones");
        check(!f.autoBuffer && f.bufferAtSwitch == 2 && f.callsAtSwitch == 0, "the automatic sound buffer is off before the low values are set");
        int callsOn = f.calls;
        l.update(true, true, true);
        check(f.calls == callsOn, "a repeated update does nothing (the output is not restarted again)");
        l.update(true, false, true);   // MIDI In stops
        check(!l.active() && f.buffer == 2 && f.output == SynthTab.OPENSL && f.delay == 3, "MIDI In stops: the user's own values are back");
        check(same(l.valuesToSave(), 2, SynthTab.OPENSL, 3), "after: the live values are the user's");
        check(f.autoBuffer && f.bufferAtSwitch == 2 && f.callsAtSwitch == f.calls, "the automatic sound buffer is allowed again after the user's values are back");

        // the switch turned off while active restores; the output changed to another one restores
        f = new Fake(); l = new LowLatencyLive(f, 35);
        l.update(true, true, true);
        l.update(false, true, true);
        check(!l.active() && f.buffer == 2 && f.output == SynthTab.OPENSL && f.delay == 3, "switch turned off: restored");
        l.update(true, true, true);
        l.update(true, true, false);
        check(!l.active() && f.buffer == 2 && f.delay == 3, "output no longer the built-in synth: restored");

        // values that already are the low ones are not set again (no needless restart of the sound)
        f = new Fake(); f.buffer = 1; f.output = SynthTab.AAUDIO; f.delay = 0; l = new LowLatencyLive(f, 35);
        l.update(true, true, true);
        check(f.calls == 0, "already lowest: no setter is called");
        l.update(false, true, true);
        check(f.calls == 0 && f.buffer == 1 && f.delay == 0, "and nothing on the way back");

        // only the delay differs: only the delay is set
        f = new Fake(); f.buffer = 1; f.output = SynthTab.AAUDIO; f.delay = 1; l = new LowLatencyLive(f, 35);
        l.update(true, true, true);
        check(f.calls == 1 && f.delay == 0, "default settings: only the fixed delay changes");
        l.update(false, true, true);
        check(f.calls == 2 && f.delay == 1, "and it comes back to 1");

        // below Android 8.1 there is no AAudio: the output stays as it is
        f = new Fake(); f.output = SynthTab.OPENSL; l = new LowLatencyLive(f, 24);
        l.update(true, true, true);
        check(f.output == SynthTab.OPENSL && f.buffer == 1 && f.delay == 0, "Android 7: OpenSL ES stays, buffer and delay are lowered");

        // the user changes one of the three while active: that is what comes back
        f = new Fake(); l = new LowLatencyLive(f, 35);
        l.update(true, true, true);
        l.userChanged(LowLatencyLive.BUFFER, 4);
        check(same(l.valuesToSave(), 4, SynthTab.OPENSL, 3), "the user's new buffer is remembered, not overwritten by the low value");
        l.update(false, true, true);
        check(f.buffer == 4 && f.delay == 3, "and comes back");
        l.userChanged(LowLatencyLive.DELAY, 2);   // not active: nothing recorded
        check(same(l.valuesToSave(), 4, SynthTab.OPENSL, 3), "when not active nothing is recorded");

        // reset while active: the starting values become the ones to come back to, the low values stay in force
        f = new Fake(); l = new LowLatencyLive(f, 35);
        l.update(true, true, true);
        f.buffer = 1; f.output = SynthTab.AAUDIO; f.delay = 1;   // what the reset sets (starting values)
        l.afterReset();
        check(f.buffer == 1 && f.output == SynthTab.AAUDIO && f.delay == 0, "after a reset the low values are in force again");
        check(same(l.valuesToSave(), 1, SynthTab.AAUDIO, 1), "the starting values are what is remembered");

        // P16 step 1.9: the smaller sound queue is an extra, off by default, only while the low-latency values are in force
        f = new Fake(); l = new LowLatencyLive(f, 35);
        l.update(true, true, true);
        check(f.queue == 0, "queue option off (default): the normal queue is kept while live");
        l.update(true, true, true, true);
        check(f.queue == LowLatencyLive.SMALL_QUEUE_MS, "option flipped on while active: the smaller queue is set");
        l.update(true, true, true, false);
        check(f.queue == 0, "option flipped off while active: the normal queue is back");
        l.update(true, true, true, true);
        l.update(false, true, true, true);
        check(f.queue == 0, "low latency ends: the normal queue is back, whatever the option");
        f = new Fake(); l = new LowLatencyLive(f, 35);
        l.update(false, true, true, true);
        check(f.queue == 0, "option on but low latency not wanted: nothing changes");
        f = new Fake(); l = new LowLatencyLive(f, 35);
        l.update(true, true, true, true);
        check(f.queue == LowLatencyLive.SMALL_QUEUE_MS, "option on from the start: set together with the other values");
        int calls = f.calls;
        l.update(true, true, true, true);
        check(f.calls == calls, "no restart of the audio output when nothing changed");

        // live playing keeps the effects state that was in effect
        f = new Fake(); l = new LowLatencyLive(f, 35);   // OpenSL ES, no Mode chosen: with effects (the default of both outputs, 2026-11-17)
        l.update(true, true, true);
        check(f.output == SynthTab.AAUDIO && SynthTab.effectiveMode(f.mode, f.output) == 1, "OpenSL ES, no Mode chosen: live playing on AAudio also has effects");
        check(l.modeToSave() == 0, "the Mode is still remembered as not chosen");
        l.update(true, false, true);
        check(f.mode == 0 && l.modeToSave() == 0, "afterwards: Mode back to not chosen");
        f = new Fake(); f.mode = 2; l = new LowLatencyLive(f, 35);   // OpenSL ES with no effects chosen
        l.update(true, true, true);
        check(f.mode == 2 && l.modeToSave() == 2, "a chosen no-effects Mode stays on AAudio and is remembered");
        f = new Fake(); f.mode = 1; l = new LowLatencyLive(f, 35);   // OpenSL ES with Mode chosen: effects
        l.update(true, true, true);
        check(f.mode == 1 && l.modeToSave() == 1, "a chosen Mode applies on AAudio and is remembered");
        l.update(true, false, true);
        check(f.mode == 1, "a chosen Mode stays after");
        f = new Fake(); f.output = SynthTab.AAUDIO; l = new LowLatencyLive(f, 35);   // AAudio, not chosen: effects, no pin
        l.update(true, true, true);
        check(f.mode == 0 && SynthTab.effectiveMode(f.mode, f.output) == 1, "AAudio, no Mode chosen: effects, nothing pinned");
        f = new Fake(); l = new LowLatencyLive(f, 35); l.update(true, true, true);
        l.userChanged(LowLatencyLive.MODE, 1); f.mode = 1;
        check(l.modeToSave() == 1, "a Mode chosen while live is the user's own and is remembered");
        check(MidiInModel.lowLatencyHint(true, true, true).contains("effects stay as they are"), "hint: effects stay as they are");

        // wording
        String off = MidiInModel.lowLatencyHint(false, false, false);
        check(off.contains("smallest sound buffer") && !off.contains("Now:"), "hint with the switch off: just the explanation");
        check(MidiInModel.lowLatencyHint(true, true, true).endsWith("Now: in use."), "hint: in use");
        check(MidiInModel.lowLatencyHint(true, true, true).contains("where the phone has it"), "hint: AAudio only where the phone has it");
        check(MidiInModel.smallQueueNote(true, true, false, true, 2).isEmpty(), "small queue note: none while it is in effect");
        check(MidiInModel.smallQueueNote(true, true, false, true, 1).contains("Does nothing with the Mode \"Low delay w/ effects\""), "small queue note: with effects it does nothing");
        check(MidiInModel.smallQueueNote(true, false, false, true, 1).contains("not in use"), "small queue note: the earlier reason still comes first");
        check(MidiInModel.lowLatencyHint(true, true, true, false, 1).contains("Android keeps its own minimum sound queue") && MidiInModel.lowLatencyHint(true, true, true, false, 1).endsWith("Now: in use."), "hint: with effects the smallest buffer does not apply");
        check(!MidiInModel.lowLatencyHint(true, true, true, false, 2).contains("minimum sound queue"), "hint: no effects: no such sentence");
        check(MidiInModel.smallQueueNote(false, false, false, true, 2).contains("\"Low latency while playing live\" is off"), "small queue note: Low latency off");
        check(MidiInModel.smallQueueNote(true, false, false, true, 2).contains("not in use"), "small queue note: not in use");
        check(MidiInModel.smallQueueNote(true, true, false, false, 2).contains("AAudio"), "small queue note: no AAudio");
        check(MidiInModel.smallQueueNote(true, true, true, true, 2).equals(MidiInModel.COMPANION_NOTE), "small queue note: companion app");
        check(MidiInModel.lowLatencyHint(true, false, false).contains("waiting for MIDI In"), "hint: waiting for MIDI In");
        check(MidiInModel.lowLatencyHint(true, true, false).contains("not the built-in synth"), "hint: another output");
        check(MidiInModel.lowLatencyHint(true, true, false, true).equals(MidiInModel.COMPANION_NOTE) && MidiInModel.COMPANION_NOTE.contains("does nothing"), "hint: the BASSMIDI Synth app output says the options do not apply");
        check(MidiInModel.lowLatencyHint(true, true, true, false).endsWith("Now: in use."), "hint: not the app output: unchanged");

        // switching on and off restarts the audio output once each, however many settings change
        Fake g = new Fake(); LowLatencyLive lg = new LowLatencyLive(g, 35);
        lg.update(true, true, true);
        check(g.restarts == 1 && g.calls > 1, "switching on: several settings, one restart");
        lg.update(true, false, true);
        check(g.restarts == 2, "switching off: one more restart");
        lg.update(true, false, true);
        check(g.restarts == 2, "nothing to change: no restart");

        if (failures > 0) { System.out.println(failures + " FAILED"); System.exit(1); }
        System.out.println("LowLatencyHostTest: all passed");
    }
}
