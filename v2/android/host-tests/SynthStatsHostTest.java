package org.midibottleneck.player;

import org.midibottleneck.core.route.SynthMidiRoute;


/**
 * Plain-Java test of the pure parts of the synth meter and the "Synth statistics" section: the CLIP light's state per screen
 * refresh ({@link ClipLight}: bright only on a refresh where clipping happened, lighter red for the rest of the hold, off after
 * it, a cleared counter is not clipping) and the statistics ({@link SynthStatsText}: tiles in five groups, a problem highlighted only when a counter is above 0, units in ms and percentages with at most one decimal, every number shown somewhere, "not reported" where Sonivox reports nothing, no invented numbers).
 */
public final class SynthStatsHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static String tile(SynthStatsText.Model m, String group, String caption) {
        for (SynthStatsText.Group g : m.groups) if (g.title.equals(group)) for (SynthStatsText.Tile t : g.tiles) if (t.caption.equals(caption)) return t.value;
        return null;
    }

    private static boolean problem(SynthStatsText.Model m, String group, String caption) {
        for (SynthStatsText.Group g : m.groups) if (g.title.equals(group)) for (SynthStatsText.Tile t : g.tiles) if (t.caption.equals(caption)) return t.problem;
        return false;
    }

    private static String detail(SynthStatsText.Model m, String caption) {
        for (SynthStatsText.Line l : m.details) if (l.caption.equals(caption)) return l.value;
        return "(missing detail " + caption + ")";
    }

    /** Everything the display would show, as one string. */
    private static String flat(SynthStatsText.Model m) {
        StringBuilder s = new StringBuilder();
        for (SynthStatsText.Group g : m.groups) { s.append(g.title).append('\n'); for (SynthStatsText.Tile t : g.tiles) s.append(t.caption).append('=').append(t.value).append(t.problem ? "!" : "").append('\n'); }
        for (SynthStatsText.Line l : m.details) s.append(l.caption).append('=').append(l.value).append('\n');
        return s.toString();
    }

    /** No NaN, no microseconds, no percentage with more than one decimal. */
    private static void checkText(String s) {
        check(!s.contains("NaN") && !s.contains("Infinity"), "no NaN in " + s);
        check(!java.util.regex.Pattern.compile("\\d\\s?(us|\u00b5s)\\b").matcher(s).find(), "milliseconds, not microseconds, in " + s);
        check(!java.util.regex.Pattern.compile("\\d+\\.\\d{2,}\\s?%").matcher(s).find(), "at most one decimal in a percentage: " + s);
    }

    /** A synth that has been playing: every number non-zero and distinct, so a test can tell them apart. */
    private static long[] baseline() {
        long[] st = new long[SynthMidiRoute.STAT_COUNT];
        // the output stream and the measured MIDI In latency (values as measured on the Sony XQ-DQ72)
        st[SynthMidiRoute.STAT_DELAY_BUFFERS] = 1;
        st[SynthMidiRoute.STAT_NATIVE_RATE] = 1;
        st[SynthMidiRoute.STAT_STREAM_RATE] = 48000;
        st[SynthMidiRoute.STAT_LOW_LATENCY] = 1;
        st[SynthMidiRoute.STAT_OUT_LATENCY_US] = 52500;
        st[SynthMidiRoute.STAT_MIDI_IN_NOTES] = 20;
        st[SynthMidiRoute.STAT_MIDI_IN_LAST_US] = 56300;
        st[SynthMidiRoute.STAT_MIDI_IN_AVERAGE_US] = 56000;
        st[SynthMidiRoute.STAT_MIDI_IN_BEST_US] = 53500;
        st[SynthMidiRoute.STAT_MIDI_IN_WORST_US] = 61200;
        st[SynthMidiRoute.STAT_MIDI_IN_ENGINE_US] = 300;
        st[SynthMidiRoute.STAT_MIDI_IN_BLOCK_US] = 3500;
        st[SynthMidiRoute.STAT_MIDI_IN_SPEAKER_US] = 52700;
        st[SynthMidiRoute.STAT_VOICES] = 12;
        st[SynthMidiRoute.STAT_VOICE_LIMIT] = 64;
        st[SynthMidiRoute.STAT_MAX_VOICES] = 4096;
        st[SynthMidiRoute.STAT_SAMPLE_RATE] = 22050;
        st[SynthMidiRoute.STAT_BUFFER_FRAMES] = 256;
        st[SynthMidiRoute.STAT_BUFFER_COUNT] = 3;
        st[SynthMidiRoute.STAT_QUEUE_TENTHS_MS] = 348;
        st[SynthMidiRoute.STAT_RING_CAPACITY] = 65536;
        st[SynthMidiRoute.STAT_RING_PENDING] = 655;
        st[SynthMidiRoute.STAT_DROPPED_WRITES] = 2;
        st[SynthMidiRoute.STAT_DROPPED_BYTES] = 36;
        st[SynthMidiRoute.STAT_DROPPED_STOPPED] = 0;
        st[SynthMidiRoute.STAT_DISCARDED_BYTES] = 12;
        st[SynthMidiRoute.STAT_BYTES_IN] = 800;
        st[SynthMidiRoute.STAT_BYTES_RENDERED] = 700;
        st[SynthMidiRoute.STAT_BLOCKS] = 1000;       // 1000 blocks of 128 frames = 5.805 s of audio
        st[SynthMidiRoute.STAT_BUFFERS] = 500;
        st[SynthMidiRoute.STAT_DRAIN_US] = 100000;   // 0.1 ms per block
        st[SynthMidiRoute.STAT_MIX_US] = 400000;     // 0.4 ms per block
        st[SynthMidiRoute.STAT_RENDER_US] = 600000;
        st[SynthMidiRoute.STAT_MAX_RENDER_US] = 3000;
        st[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = 258;       // 3000 us of an 11,610 us call
        st[SynthMidiRoute.STAT_MAX_DRAIN_US] = 800;
        st[SynthMidiRoute.STAT_SLOW_BUFFERS] = 1;
        st[SynthMidiRoute.STAT_ERRORS] = 0;
        st[SynthMidiRoute.STAT_PEAK] = 16384;
        st[SynthMidiRoute.STAT_CLIP_BUFFERS] = 4;
        st[SynthMidiRoute.STAT_CLIP_SAMPLES] = 90;
        st[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI] = 2000;
        st[SynthMidiRoute.STAT_LIBRARY_VERSION] = (3L << 24) | (6L << 16) | (10L << 8) | 14L;
        st[SynthMidiRoute.STAT_SINK_KIND] = 2;
        st[SynthMidiRoute.STAT_SOUND_OUTPUT] = 0;
        st[SynthMidiRoute.STAT_BUFFER_SCALE] = 2;
        st[SynthMidiRoute.STAT_CALLBACK_FRAMES] = 512;
        st[SynthMidiRoute.STAT_QUEUE_FRAMES] = 1536;
        st[SynthMidiRoute.STAT_UNDERRUNS] = 3;
        st[SynthMidiRoute.STAT_SESSION_ID] = 4711;
        st[SynthMidiRoute.STAT_EFFECTS_GRANTED] = 1;   // AAudio with effects granted (a session is shown only then)
        st[SynthMidiRoute.STAT_LIMITER_ON] = 1;
        st[SynthMidiRoute.STAT_LIMITED_BLOCKS] = 25;
        st[SynthMidiRoute.STAT_NOTES_STOLEN] = 1234;
        st[SynthMidiRoute.STAT_NOTES_DROPPED] = 3;
        st[SynthMidiRoute.STAT_DLS_MISSING] = 5;
        st[SynthMidiRoute.STAT_BANK_FALLBACKS] = 6;
        st[SynthMidiRoute.STAT_NO_INSTRUMENT] = 2;
        st[SynthMidiRoute.STAT_PEAK_VOICES] = 48;
        st[SynthMidiRoute.STAT_TIMED_EVENTS] = 1;
        st[SynthMidiRoute.STAT_EVENT_DELAY_US] = 23220;
        st[SynthMidiRoute.STAT_LATE_EVENTS] = 2;
        st[SynthMidiRoute.STAT_LATE_MAX_US] = 9000;
        st[SynthMidiRoute.STAT_GOVERNOR_ON] = 1;
        return st;
    }
    // the synth closes exactly while a restart reads its session id: the close is announced last, whatever thread wins
    private static void sessionOrder() throws Exception {
        final int[] playing = {7};
        final java.util.List<String> heard = java.util.Collections.synchronizedList(new java.util.ArrayList<String>());
        final org.midibottleneck.core.route.SynthMidiRoute.SessionListener listener = new org.midibottleneck.core.route.SynthMidiRoute.SessionListener() {
            @Override public void audioSessionChanged(int o, int n) { heard.add(o + ">" + n); }
        };
        final java.util.concurrent.CountDownLatch read = new java.util.concurrent.CountDownLatch(1);
        final Thread[] restart = new Thread[1];
        final Object[] a = new Object[1];
        final Class<?> type = Class.forName("org.midibottleneck.core.route.SessionAnnouncer"), src = Class.forName("org.midibottleneck.core.route.SessionAnnouncer$IdSource");
        final Object source = java.lang.reflect.Proxy.newProxyInstance(src.getClassLoader(), new Class<?>[] {src}, new java.lang.reflect.InvocationHandler() {
            @Override public Object invoke(Object p, java.lang.reflect.Method m, Object[] args) throws Exception {
                final int id = playing[0];
                if (Thread.currentThread() == restart[0]) { read.countDown(); Thread.sleep(300); }   // the id is read; the close comes now
                return id;
            }
        });
        final java.lang.reflect.Constructor<?> make = type.getDeclaredConstructor(src);
        make.setAccessible(true);
        a[0] = make.newInstance(source);
        final java.lang.reflect.Method announce = type.getDeclaredMethod("announce", org.midibottleneck.core.route.SynthMidiRoute.SessionListener.class);
        announce.setAccessible(true);
        announce.invoke(a[0], listener);
        restart[0] = new Thread() { @Override public void run() { try { announce.invoke(a[0], listener); } catch (Exception e) { heard.add(e.toString()); } } };
        playing[0] = 8;
        restart[0].start();
        read.await();
        playing[0] = 0;
        announce.invoke(a[0], listener);
        restart[0].join();
        check(heard.toString().equals("[0>7, 7>8, 8>0]"), "a close during a restart is announced last " + heard);
    }

    public static void main(String[] args) throws Exception {
        sessionOrder();
        check(SynthTabText.outputProblem(null, true).isEmpty() && SynthTabText.outputProblem("", false).isEmpty(), "no line while the sound works");
        check(SynthTabText.outputProblem("Why.", true).equals("The sound output stopped, so nothing can be heard. Stop and start playback to open it again.\nDetails: Why."), "the synth ended: the next Play opens it");
        check(SynthTabText.outputProblem("Why.", false).contains("the sound comes back by itself.\nDetails: Why."), "tried again by itself");
        // ---- the CLIP light
        // a screen reader hears whether the light is lit, and the explanation stays after the limiter was on and off
        check(ClipLight.spoken(false, false, ClipLight.BRIGHT, true).startsWith("CLIP light: on, the sound is clipping. Tap to lower"), "lit: " + ClipLight.spoken(false, false, ClipLight.BRIGHT, true));
        check(ClipLight.spoken(false, false, ClipLight.OFF, false).startsWith("CLIP light: off. Tap to lower"), "not lit");
        check(ClipLight.spoken(false, false, ClipLight.OFF, true).startsWith("CLIP light: off, the sound has clipped before."), "not lit, red outline");
        check(ClipLight.spoken(true, false, ClipLight.HOLD, true).startsWith("LIMIT light: on, the limiter is working."), "limiter");
        check(ClipLight.spoken(false, true, ClipLight.OFF, false).endsWith("The volume is set in the MIDIBottleneck Synth app."), "BASSMIDI: a tap changes nothing here");
        ClipLight c = new ClipLight();
        check(c.step(-1, 0) == ClipLight.OFF, "synth not running: off");
        check(c.step(5, 100) == ClipLight.OFF, "the first reading is a baseline, not clipping (count 5)");
        check(c.step(5, 120) == ClipLight.OFF, "no growth: off");
        check(c.step(6, 140) == ClipLight.BRIGHT, "count grew since the last refresh: bright");
        check(c.step(6, 160) == ClipLight.HOLD, "next refresh without new clipping: the lighter red");
        check(c.step(6, 1100) == ClipLight.HOLD, "still inside the hold time");
        check(c.step(9, 1120) == ClipLight.BRIGHT, "clipping again: bright again");
        check(c.step(9, 1130) == ClipLight.HOLD, "and back to the lighter red");
        check(c.step(9, 1120 + ClipLight.HOLD_MS) == ClipLight.OFF, "hold time over: off");
        check(c.step(9, 5000) == ClipLight.OFF, "stays off");
        check(c.step(12, 5010) == ClipLight.BRIGHT, "clipping after a quiet time: bright");
        c.cleared();
        check(c.step(0, 5020) == ClipLight.OFF, "after a tap the light is off and the counter restarts at 0");
        check(c.step(0, 5030) == ClipLight.OFF, "no clipping since the tap");
        check(c.step(3, 5040) == ClipLight.BRIGHT, "clipping after the tap lights it");
        ClipLight d = new ClipLight();
        d.step(40, 0);
        check(d.step(2, 10) == ClipLight.OFF, "a count that went down (cleared elsewhere) is not clipping");
        check(d.step(3, 20) == ClipLight.BRIGHT, "growth after the rebase is clipping");
        check(c.step(-1, 6000) == ClipLight.OFF && c.step(7, 6010) == ClipLight.OFF, "synth closed and reopened: baseline again");

        // ---- the statistics: tiles and details, in the order one note travels
        SynthStatsText.Model off = SynthStatsText.model(null, null);
        check(off.message != null && off.message.contains("not running") && off.groups.isEmpty() && off.details.isEmpty(), "not running: one plain message, no tiles");
        long[] st = baseline();
        SynthStatsText.Model m = SynthStatsText.model(st, null);
        check(m.message == null, "running: no message");
        String[] titles = { "MIDI", "Voices", "Load", "Level", "Sound", "Instruments" };
        check(java.util.Arrays.equals(titles, SynthStatsText.GROUP_TITLES), "the group titles constant lists the reading order");
        check(m.groups.size() == titles.length, "six groups");
        for (int i = 0; i < titles.length && i < m.groups.size(); i++) check(titles[i].equals(m.groups.get(i).title), "group " + i + " is " + titles[i] + ": " + m.groups.get(i).title);
        for (SynthStatsText.Group g : m.groups) check(g.tiles.size() % 2 == 0, "every group fills whole rows of two tiles: " + g.title);
        // MIDI
        check("655 bytes".equals(tile(m, "MIDI", "Waiting")) && !problem(m, "MIDI", "Waiting"), "waiting: " + tile(m, "MIDI", "Waiting"));
        check("800 bytes".equals(tile(m, "MIDI", "Received")), "received: " + tile(m, "MIDI", "Received"));
        check("2 (36 bytes)".equals(tile(m, "MIDI", "Not played")) && problem(m, "MIDI", "Not played"), "dropped, queue full: " + tile(m, "MIDI", "Not played"));
        check("0".equals(tile(m, "MIDI", "While stopped")) && !problem(m, "MIDI", "While stopped"), "dropped while stopped is quiet at 0");
        // Voices: the limit is part of the first tile ("12 of 64"), the new Sonivox counters follow
        check("12\nof 64".equals(tile(m, "Voices", "Sounding")), "voices: " + tile(m, "Voices", "Sounding"));
        check("48".equals(tile(m, "Voices", "Most at once")), "most voices at once: " + tile(m, "Voices", "Most at once"));
        check("1,234".equals(tile(m, "Voices", "Notes stolen")) && !problem(m, "Voices", "Notes stolen"), "notes stolen are counted, and are not an error: " + tile(m, "Voices", "Notes stolen"));
        check("3".equals(tile(m, "Voices", "Notes not started")) && problem(m, "Voices", "Notes not started"), "a note that could not start is a problem");
        {   // (seen on the Sony 12-24): after a reset the synth queue's drops kept their old total, the longest wait its old maximum
            SynthStatsReset r = new SynthStatsReset();
            long[] a = baseline();
            a[SynthMidiRoute.STAT_QUEUE_DROP_FULL] = 100; a[SynthMidiRoute.STAT_QUEUE_DROP_OLDEST + 1] = 40; a[SynthMidiRoute.STAT_QUEUE_DROP_LATE] = 7;
            a[SynthMidiRoute.STAT_EVBUF_WAITED] = 50; a[SynthMidiRoute.STAT_EVBUF_WAIT_US] = 9000000; a[SynthMidiRoute.STAT_EVBUF_WAIT_MAX_US] = 800000;
            a[SynthMidiRoute.STAT_QUEUE_PEAK] = 5000; a[SynthMidiRoute.STAT_QUEUE_PENDING] = 3;
            a[SynthMidiRoute.STAT_LATE_EVENTS] = 10; a[SynthMidiRoute.STAT_LATE_MAX_US] = 45000;
            r.apply(a); r.reset(true);
            a = a.clone(); a[SynthMidiRoute.STAT_QUEUE_PEAK] = 0; a[SynthMidiRoute.STAT_LATE_MAX_US] = 0;   // (the synth restarts its own worst values)
            long[] o = r.apply(a);
            check(o[SynthMidiRoute.STAT_QUEUE_DROP_FULL] == 0 && o[SynthMidiRoute.STAT_QUEUE_DROP_OLDEST + 1] == 0 && o[SynthMidiRoute.STAT_QUEUE_DROP_LATE] == 0, "reset: the synth queue's drops start at 0");
            check(o[SynthMidiRoute.STAT_EVBUF_WAIT_MAX_US] == 0 && o[SynthMidiRoute.STAT_QUEUE_PEAK] == 3, "reset: longest wait 0, most waiting as now: " + o[SynthMidiRoute.STAT_QUEUE_PEAK]);
            a = a.clone(); a[SynthMidiRoute.STAT_QUEUE_DROP_LATE] = 9; a[SynthMidiRoute.STAT_EVBUF_WAITED] = 51; a[SynthMidiRoute.STAT_EVBUF_WAIT_US] += 2000;
            o = r.apply(a);
            check(o[SynthMidiRoute.STAT_QUEUE_DROP_LATE] == 2 && o[SynthMidiRoute.STAT_EVBUF_WAIT_MAX_US] == 2000, "after the reset: 2 new drops, a new wait of 2 ms and not the old 800 ms: " + o[SynthMidiRoute.STAT_EVBUF_WAIT_MAX_US]);
            // the worst late message: the synth's own one since the reset; when the synth could not restart it, the latest one seen since
            a = a.clone(); a[SynthMidiRoute.STAT_LATE_EVENTS] = 11; a[SynthMidiRoute.STAT_LATE_MAX_US] = 4000;
            o = r.apply(a);
            check(o[SynthMidiRoute.STAT_LATE_EVENTS] == 1 && o[SynthMidiRoute.STAT_LATE_MAX_US] == 4000, "worst since the reset 4 ms, the synth's own: " + o[SynthMidiRoute.STAT_LATE_MAX_US]);
            a = a.clone(); a[SynthMidiRoute.STAT_LATE_MAX_US] = 45000;
            r.reset(false); r.apply(a);
            a = a.clone(); a[SynthMidiRoute.STAT_LATE_EVENTS] = 12; a[SynthMidiRoute.STAT_LATE_NOW_US] = 6000;
            o = r.apply(a);
            check(o[SynthMidiRoute.STAT_LATE_MAX_US] == 6000, "not restarted: 6 ms seen since the reset, not the old 45 ms: " + o[SynthMidiRoute.STAT_LATE_MAX_US]);
        }
        // Cut short: the count alone
        check("0".equals(tile(m, "Load", "Cut short")) && !problem(m, "Load", "Cut short"), "nothing cut short: " + tile(m, "Load", "Cut short"));
        check(tile(m, "Voices", "Overload relief") == null, "no Overload relief line");
        { long[] g = baseline(); g[SynthMidiRoute.STAT_VOICES_SHED] = 1500; g[SynthMidiRoute.STAT_GOVERNOR_BUFFERS] = 40;
          SynthStatsText.Model gm = SynthStatsText.model(g, null);
          check("1,500".equals(tile(gm, "Load", "Cut short")) && problem(gm, "Load", "Cut short"), "notes cut short are counted and shown as a notice: " + tile(gm, "Load", "Cut short")); }
        // Load: (100,000 + 400,000) us of work in 1000 blocks x 5.805 ms = 8.6 percent of real time; longest 3000 us of 11610 us = 25.8 percent
        check("8.6 %".equals(tile(m, "Load", "Render time, average")), "average load: " + tile(m, "Load", "Render time, average"));
        check("25.8 %".equals(tile(m, "Load", "Slowest block")), "longest buffer: " + tile(m, "Load", "Slowest block"));
        // AAudio at the phone's own rate asks for 128 frames per call whatever the Sound buffer, so the slowest call is judged against
        // the length of ITS OWN call: a call that used all of its time is 100 %, not a quarter or an eighth of one configured buffer
        { long[] aa = baseline();
          aa[SynthMidiRoute.STAT_SAMPLE_RATE] = 48000; aa[SynthMidiRoute.STAT_BUFFER_FRAMES] = 2048;   // Sound buffer Largest: 42.7 ms
          aa[SynthMidiRoute.STAT_BLOCKS] = 1000; aa[SynthMidiRoute.STAT_BUFFERS] = 1000;               // one call = one 128-frame block = 2.667 ms
          aa[SynthMidiRoute.STAT_RENDER_US] = 1000L * 1000; aa[SynthMidiRoute.STAT_MAX_RENDER_US] = 2667; aa[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = 1000;
          SynthStatsText.Model am = SynthStatsText.model(aa, null);
          check("100.0 %".equals(tile(am, "Load", "Slowest block")), "F19-3: a call that used all of its own time shows 100 % (not 6.3 %): " + tile(am, "Load", "Slowest block"));
          aa[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] = 480;
          check("48.0 %".equals(tile(SynthStatsText.model(aa, null), "Load", "Slowest block")), "F19-3: 48 % of its own time shows 48.0 %");
          check("1.0 ms average, 2.7 ms longest, of 2.7 ms".equals(detail(am, "Time per buffer")), "F19-3: the call length is the one of the calls made: " + detail(am, "Time per buffer")); }
        check("1\nof 500".equals(tile(m, "Load", "Slow blocks")) && problem(m, "Load", "Slow blocks"), "late buffers are a problem when above 0");
        check("3".equals(tile(m, "Load", "Sound gaps")) && problem(m, "Load", "Sound gaps"), "under-runs counted by Android are a problem when above 0");
        check("2\nworst 9.0 ms".equals(tile(m, "Load", "Late messages")) && problem(m, "Load", "Late messages"), "late MIDI: count and worst lateness: " + tile(m, "Load", "Late messages"));
        check("0".equals(tile(m, "Load", "Errors")) && !problem(m, "Load", "Errors"), "no errors: quiet zero");
        // Level
        check("50 %".equals(tile(m, "Level", "Peak")) && !problem(m, "Level", "Peak"), "peak: " + tile(m, "Level", "Peak"));
        check("4".equals(tile(m, "Level", "Clipped blocks")) && problem(m, "Level", "Clipped blocks"), "clipped buffers are a problem when above 0");
        check("+6.0 dB".equals(tile(m, "Level", "Highest clip")) && problem(m, "Level", "Highest clip"), "highest clip: " + tile(m, "Level", "Highest clip"));
        check("on".equals(tile(m, "Level", "Limiter")) && "25".equals(tile(m, "Level", "Limited blocks")), "limiter and the blocks it limited: " + tile(m, "Level", "Limiter") + " / " + tile(m, "Level", "Limited blocks"));
        // Sound
        check("AAudio".equals(tile(m, "Sound", "Output")), "output: " + tile(m, "Sound", "Output"));
        check("22,050 Hz".equals(tile(m, "Sound", "Sample rate")), "sample rate: " + tile(m, "Sound", "Sample rate"));
        check("Larger".equals(tile(m, "Sound", "Buffer setting")), "buffer setting: " + tile(m, "Sound", "Buffer setting"));
        check("3 x 11.6 ms".equals(tile(m, "Sound", "Audio buffers")), "buffers: " + tile(m, "Sound", "Audio buffers"));
        check("35 ms".equals(tile(m, "Sound", "Queue delay")), "queue delay in whole ms: " + tile(m, "Sound", "Queue delay"));
        check("23.2 ms".equals(tile(m, "Sound", "Fixed delay")), "fixed delay: " + tile(m, "Sound", "Fixed delay"));
        // Instruments
        check("built-in".equals(tile(m, "Instruments", "Sound bank")), "built-in sounds named: " + tile(m, "Instruments", "Sound bank"));
        check("5".equals(tile(m, "Instruments", "Not in the bank")) && "6".equals(tile(m, "Instruments", "Variation not found")), "instrument fallbacks");
        check("2".equals(tile(m, "Instruments", "No sound at all")) && problem(m, "Instruments", "No sound at all"), "no sound at all is a problem");
        // Details: settings first, then times, then the MIDI queue; short captions
        String[] detailOrder = { "Synth", "Sound output", "Sound buffer", "Equalizer apps", "Note timing",
                "Fixed delay setting", "Output stream", "Delay to the speaker", "MIDI In latency", "MIDI In range", "MIDI In stages (last)",   //
                "Voice limit allowed", "Time per buffer",
                "Parsing MIDI", "Mixing voices", "Queue fill", "Given to Sonivox", "Discarded on Stop or jump",
                "Event buffer", "Event buffer mode", "Event buffer intake", "Event buffer traffic", "Event buffer refused", "Event buffer made room", "Player wait" };   // (intake, made room)
        check(m.details.size() == detailOrder.length, "every detail line, in order: " + m.details.size());
        for (int i = 0; i < detailOrder.length && i < m.details.size(); i++) check(detailOrder[i].equals(m.details.get(i).caption), "detail " + i + " is " + detailOrder[i] + ": " + m.details.get(i).caption);
        check("Sonivox (EAS) 3.6.10.14".equals(detail(m, "Synth")), "library version: " + detail(m, "Synth"));
        check("AAudio, with effects (set: Automatic, with effects)".equals(detail(m, "Sound output")), "sound output: " + detail(m, "Sound output"));
        check("512 frames per callback, 1,536 queued (69.7 ms)".equals(detail(m, "Sound buffer")), "sound buffer: " + detail(m, "Sound buffer"));
        check(detail(m, "Equalizer apps").contains("4711"), "equalizer session: " + detail(m, "Equalizer apps"));
        check("arrival time + fixed 23.2 ms".equals(detail(m, "Note timing")), "note timing: " + detail(m, "Note timing"));
        check("up to 4,096".equals(detail(m, "Voice limit allowed")), "build maximum of voices: " + detail(m, "Voice limit allowed"));
        check("1.2 ms average, 3.0 ms longest, of 11.6 ms".equals(detail(m, "Time per buffer")), "time per buffer: " + detail(m, "Time per buffer"));
        check("0.1 ms per block average, 0.8 ms longest".equals(detail(m, "Parsing MIDI")), "parsing: " + detail(m, "Parsing MIDI"));
        check("0.4 ms per block average".equals(detail(m, "Mixing voices")), "mixing: " + detail(m, "Mixing voices"));
        check("655 of 65,536 bytes (1.0 %)".equals(detail(m, "Queue fill")), "queue fill: " + detail(m, "Queue fill"));
        check("700 bytes".equals(detail(m, "Given to Sonivox")), "given to Sonivox: " + detail(m, "Given to Sonivox"));
        check("12 bytes".equals(detail(m, "Discarded on Stop or jump")), "discarded: " + detail(m, "Discarded on Stop or jump"));
        // short labels: no sentence or explanation in a caption or a tile value, and no parenthesis explaining a counter
        for (SynthStatsText.Group g : m.groups) for (SynthStatsText.Tile t : g.tiles) {
            check(t.caption.length() <= 20, "tile caption is short: " + t.caption);
            check(t.value.length() <= 24 || g.title.equals("Instruments"), "tile value is short: " + t.value);
        }
        for (SynthStatsText.Line l : m.details) check(l.caption.length() <= 26 && l.value.length() <= 52, "detail line is short: " + l.caption + " = " + l.value);

        // the OpenSL ES case, a named bank, and the quiet case (nothing wrong anywhere)
        long[] s2 = baseline();
        s2[SynthMidiRoute.STAT_SINK_KIND] = 1; s2[SynthMidiRoute.STAT_UNDERRUNS] = -1; s2[SynthMidiRoute.STAT_SESSION_ID] = 0; s2[SynthMidiRoute.STAT_SOUND_OUTPUT] = 2;
        s2[SynthMidiRoute.STAT_EFFECTS_GRANTED] = 0;
        SynthStatsText.Model o = SynthStatsText.model(s2, "bank.dls");
        check("OpenSL ES, no effects (set: OpenSL ES, with effects)".equals(detail(o, "Sound output")), "opensl output, no Mode chosen (default with effects): " + detail(o, "Sound output"));
        check(tile(o, "Load", "Sound gaps") == null && tile(o, "Load", "Late messages") != null, "no gap count to be had: no tile, the others stay");
        s2[SynthMidiRoute.STAT_UNDERRUNS] = 0;
        check("0".equals(tile(SynthStatsText.model(s2, "bank.dls"), "Load", "Sound gaps")), "OpenSL ES counts its gaps: 0 at rest");
        s2[SynthMidiRoute.STAT_UNDERRUNS] = -1;
        check(detail(o, "Equalizer apps").contains("off (OpenSL ES"), "opensl equalizer: " + detail(o, "Equalizer apps"));
        check("bank.dls".equals(tile(o, "Instruments", "Sound bank")), "bank name shown");
        long[] q = baseline();
        q[SynthMidiRoute.STAT_SLOW_BUFFERS] = 0; q[SynthMidiRoute.STAT_UNDERRUNS] = 0; q[SynthMidiRoute.STAT_DROPPED_WRITES] = 0; q[SynthMidiRoute.STAT_DROPPED_BYTES] = 0;
        q[SynthMidiRoute.STAT_CLIP_BUFFERS] = 0; q[SynthMidiRoute.STAT_CLIP_SAMPLES] = 0; q[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI] = 0;
        q[SynthMidiRoute.STAT_NOTES_DROPPED] = 0; q[SynthMidiRoute.STAT_NO_INSTRUMENT] = 0; q[SynthMidiRoute.STAT_LATE_EVENTS] = 0;
        SynthStatsText.Model quiet = SynthStatsText.model(q, null);
        for (SynthStatsText.Group g : quiet.groups) for (SynthStatsText.Tile t : g.tiles) check(!t.problem, "no problem highlighted when every counter is 0: " + g.title + " / " + t.caption);
        check("none".equals(tile(quiet, "Level", "Highest clip")), "no clipping: none");
        check("0".equals(tile(quiet, "MIDI", "Not played")), "no drops: plain 0, no bytes text");
        // every problem tile turns on by itself
        long[] bad = baseline();
        bad[SynthMidiRoute.STAT_DROPPED_STOPPED] = 5; bad[SynthMidiRoute.STAT_ERRORS] = 1;
        SynthStatsText.Model b = SynthStatsText.model(bad, null);
        check(problem(b, "MIDI", "While stopped") && "5".equals(tile(b, "MIDI", "While stopped")), "dropped while stopped is highlighted when above 0");
        check(problem(b, "Load", "Errors") && "1".equals(tile(b, "Load", "Errors")), "errors are highlighted when above 0");

        // nothing rendered yet: no made-up load
        long[] fresh = baseline();
        fresh[SynthMidiRoute.STAT_BUFFERS] = 0; fresh[SynthMidiRoute.STAT_BLOCKS] = 0;
        SynthStatsText.Model f = SynthStatsText.model(fresh, null);
        check("none yet".equals(tile(f, "Load", "Render time, average")) && "none yet".equals(tile(f, "Load", "Slowest block")), "nothing rendered yet: no made-up load");
        check(detail(f, "Time per buffer").startsWith("no audio"), "nothing rendered yet: says so in the details");

        // units and rounding: no microseconds anywhere, percentages with at most one decimal, no NaN
        for (SynthStatsText.Model each : new SynthStatsText.Model[] { m, o, quiet, b, f }) {
            for (SynthStatsText.Group g : each.groups) for (SynthStatsText.Tile t : g.tiles) checkText(t.caption + ": " + t.value);
            for (SynthStatsText.Line l : each.details) checkText(l.caption + ": " + l.value);
        }
        long[] odd = baseline();
        odd[SynthMidiRoute.STAT_SAMPLE_RATE] = 0; odd[SynthMidiRoute.STAT_RING_CAPACITY] = 0; odd[SynthMidiRoute.STAT_BUFFER_FRAMES] = 0;
        SynthStatsText.Model z = SynthStatsText.model(odd, null);
        for (SynthStatsText.Group g : z.groups) for (SynthStatsText.Tile t : g.tiles) checkText("zero rate " + t.caption + ": " + t.value);
        for (SynthStatsText.Line l : z.details) checkText("zero rate " + l.caption + ": " + l.value);
        check("0.0 %".equals(SynthStatsText.pct(5, 0)), "a percentage of nothing is 0.0 %, not NaN");
        check("33.3 %".equals(SynthStatsText.pct(1, 3)) && "100.0 %".equals(SynthStatsText.pct(1, 1)), "percentages have one decimal");
        check("1.5 ms".equals(SynthStatsText.ms(1500)) && "0.0 ms".equals(SynthStatsText.ms(0)), "microseconds become milliseconds with one decimal");

        // all values present: changing any one number the synth reports changes what is shown
        String before = flat(m);
        for (int i = 0; i < SynthMidiRoute.STAT_COUNT; i++) {
            if (i == SynthMidiRoute.STAT_EVBUF_WAIT_MODE) continue;   // replaced by STAT_EVBUF_WHEN_FULL (1 = wait), which is shown
            if (i >= SynthMidiRoute.STAT_QUEUE_LIMIT && i <= SynthMidiRoute.STAT_LATE_DROP_MS) continue;   // the queue figures belong to the Synth tab (SynthTabText), not this older statistics page; SynthTabHostTest checks each one is shown there
            if (i == SynthMidiRoute.STAT_RW_HOLDS || i == SynthMidiRoute.STAT_RW_HELD_US) continue;   // the experimental render wait is not shown as a figure; only the status line reads it (SynthStatusLineHostTest)
            if (i >= SynthMidiRoute.STAT_GAPS_SLOW && i <= SynthMidiRoute.STAT_LAST_GAP_REASON) continue;   // "Why the sound gapped" belongs to the Synth tab's Details (SynthTabText); SynthTabHostTest checks it
            if (i >= SynthMidiRoute.STAT_USER_VOICE_LIMIT && i <= SynthMidiRoute.STAT_AUTO_VOICE_LOWERED) continue;   // the automatic voice limit's figures belong to the Synth tab (Sounding); SynthTabHostTest checks them
            if (i == SynthMidiRoute.STAT_GOVERNOR_ON || i == SynthMidiRoute.STAT_GOVERNOR_ACTIVE || i == SynthMidiRoute.STAT_GOVERNOR_BUFFERS) continue;   // only the count Cut short is shown
            if (i == SynthMidiRoute.STAT_DIRECT_LANE) continue;   // the direct lane only helps the granted-effects figure (STAT_EFFECTS_GRANTED, shown); it has no line of its own
            long[] t = baseline();
            t[i] = i == SynthMidiRoute.STAT_OUTPUT_MODE ? 2 : (i == SynthMidiRoute.STAT_LIMITER_ON || i == SynthMidiRoute.STAT_TIMED_EVENTS || i == SynthMidiRoute.STAT_GOVERNOR_ON || i == SynthMidiRoute.STAT_GOVERNOR_ACTIVE
                    || i == SynthMidiRoute.STAT_NATIVE_RATE || i == SynthMidiRoute.STAT_LOW_LATENCY || i == SynthMidiRoute.STAT_OUTPUT_LOST) ? 1 - t[i] : t[i] * 2 + 7;   // (the on/off flags are flipped; the output mode is 0, 1 or 2)
            check(!before.equals(flat(SynthStatsText.model(t, null))), "statistic number " + i + " is shown somewhere");
        }
        check(!before.equals(flat(SynthStatsText.model(baseline(), "other.dls"))), "the sound bank name is shown");

        // the sound output stopped by Android is said in plain words, and the drops it causes have their own tile
        long[] lost = baseline(); lost[SynthMidiRoute.STAT_OUTPUT_LOST] = 1; lost[SynthMidiRoute.STAT_NO_OUTPUT_DROPS] = 4;
        SynthStatsText.Model lm = SynthStatsText.model(lost, null);
        check(problem(lm, "MIDI", "Sound output") && tile(lm, "MIDI", "Sound output").startsWith("stopped"), "a lost sound output is flagged");
        check(problem(lm, "MIDI", "No sound output") && "4".equals(tile(lm, "MIDI", "No sound output")), "drops for a lost output are counted apart from a full queue");
        check("0".equals(tile(m, "MIDI", "No sound output")) && "working".equals(tile(m, "MIDI", "Sound output")), "nothing lost: no flag");
        // ---- Built-in synth (FM) helpers
        check(SynthStatsText.fmLoadText(new int[6]).equals("not playing"), "FM closed: not playing");
        check(SynthStatsText.fmLoadText(new int[] { 1, 42, 3, 5, 64, 64 }).equals("42 %"), "FM load percent");
        check(SynthStatsText.fmLoadText(new int[] { 1, 130, 3, 5, 64, 64 }).startsWith("130 %") && SynthStatsText.fmLoadText(new int[] { 1, 130, 3, 5, 64, 64 }).contains("too slow"), "FM over 100 percent says too slow");
        // (project decision of 12-17): the line is now "Voices playing: N of LIMIT    Most: N" (it was "... limit N"); the test still expected the old words.
        check(SynthStatsText.fmVoicesText(new int[] { 1, 10, 3, 5, 64, 64 }, 64).equals("Voices playing: 3 of 64    Most: 5"), "FM voices live");
        check(SynthStatsText.fmVoicesText(new int[6], 48).contains("48"), "FM voices idle shows the limit set");
        check(SynthStatsText.fmMemoryWarning(new int[] { 1, 10, 3, 5, 64, 64 }).isEmpty() && SynthStatsText.fmMemoryWarning(new int[6]).isEmpty(), "no memory warning when the limit is in force");
        check(!SynthStatsText.fmMemoryWarning(new int[] { 1, 10, 3, 5, 64, 32 }).isEmpty(), "memory warning when the limit in force is lower");
        SynthStatusLine.Reading fr = SynthStatusLine.fmReading(new int[] { 1, 100, 3, 5, 64, 64 }, new int[] { 2, 9, 50, 4 });
        check(fr.known && fr.renderOver && fr.late == 2 && fr.slowBlocks == 4 && !fr.bass, "FM reading");
        check(!SynthStatusLine.fmReading(new int[6], new int[4]).known && !SynthStatusLine.fmReading(null, null).known, "FM closed: no reading");
        System.out.println(failures == 0 ? "SYNTH STATS HOST TEST: all passed" : "SYNTH STATS HOST TEST: " + failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }
}
