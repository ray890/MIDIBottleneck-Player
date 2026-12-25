package org.midibottleneck.player;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

import org.midibottleneck.core.route.SynthMidiRoute;
import org.midibottleneck.words.UiWords;

/**
 * What the "Synth statistics" section (Sonivox tab of the main screen) and the "Synth status" card (Synth settings page) show,
 * as plain data (pure Java apart from the constants of {@link SynthMidiRoute}, so the host tests run it).
 *
 * Reading order: the way one note travels through the synth. The groups of tiles are
 * <b>MIDI</b> (what arrives), <b>Voices</b> (what plays it), <b>Load</b> (the work that costs, and whether it keeps up),
 * <b>Level</b> (what comes out), <b>Sound</b> (the audio output it goes to) and <b>Instruments</b> (the sound bank and the
 * instruments it could not provide). Each tile is a caption over a value; a short label, a value with its unit, and no
 * sentences. A fold of detail lines (closed by default) follows for the figures that rarely matter; its labels are short too.
 * Nothing the synth reports is left out: every value of {@link SynthMidiRoute#statistics()} appears in a tile or in a detail
 * line. Every value is a number Sonivox or the player really measured. All counters run from the moment the synth opened.
 *
 * Units: milliseconds (never microseconds), percentages with one decimal at most. A tile whose value means something went
 * wrong (messages dropped, late buffers, late MIDI, errors, clipping, audio that reached Android too late, a note that could not
 * start) has {@link Tile#problem} set; the screen shows it in the warning colour with a frame, and a zero count is shown quietly.
 */
public final class SynthStatsText {
    private SynthStatsText() { }

    /** The groups in reading order. */
    public static final String[] GROUP_TITLES = { "MIDI", "Voices", "Load", "Level", "Sound", "Instruments" };

    /** A caption over a value. {@code problem} marks a value that is not zero and should be (the screen highlights it). */
    public static final class Tile {
        public final String caption, value;
        public final boolean problem;
        Tile(String caption, String value, boolean problem) { this.caption = caption; this.value = value; this.problem = problem; }
    }

    /** A titled group of tiles. */
    public static final class Group {
        public final String title;
        public final List<Tile> tiles = new ArrayList<Tile>();
        Group(String title) { this.title = title; }
        Group add(String caption, String value, boolean problem) { tiles.add(new Tile(caption, value, problem)); return this; }
        Group add(String caption, String value) { return add(caption, value, false); }
    }

    /** One detail line: a caption and its value. */
    public static final class Line {
        public final String caption, value;
        Line(String caption, String value) { this.caption = caption; this.value = value; }
    }

    /** The whole display. When {@code message} is not null the synth is not running and the lists are empty. */
    public static final class Model {
        public String message;
        public final List<Group> groups = new ArrayList<Group>();
        public final List<Line> details = new ArrayList<Line>();
    }

    private static String num(long v) { return FastFormat.num(v); }   // the same text without String.format)

    /** Milliseconds from microseconds, one decimal. */
    /** Milliseconds with three decimals below a millisecond (a small wait must not read as 0.0 ms), else one decimal. */
    static String usText(long us) { return us < 1000 ? FastFormat.fixed(us / 1000.0, 3) + " ms" : ms(us); }
    /** how late the sound is now: "0 ms" or "3.1 ms". */
    static String lateNow(long[] st) { final long us = st[SynthMidiRoute.STAT_LATE_NOW_US]; return us > 0 ? ms(us) : "0 ms"; }
    static String ms(long us) { return FastFormat.fixed(us / 1000.0, 1) + " ms"; }

    /** what the phone granted ({@code granted}: 1 effects can apply, 0 skipped, -1 not known) next to the output's name. */
    static String grantedText(long granted) { return granted == 1 ? "with effects" : (granted == 0 ? "no effects" : "effects: not known"); }

    /** the Mode that was set (0 = not chosen: the default of the output in use). */
    static String modeSetName(long mode, long kind, long chosen) {
        final int output = chosen == SynthTab.OPENSL || (chosen == 0 && kind == 1) ? SynthTab.OPENSL : SynthTab.AAUDIO;
        return SynthTab.effectiveMode((int) mode, output) == 1 ? "with effects" : "no effects";
    }

    /** the "Equalizer apps" line. Whether the phone's effects reach the synth: what Android granted ({@code granted} 1 or 0),
     *  or, where Android does not say (-1), what was asked; with effects on AAudio also the audio session that per-app equalizers use. */
    static String equalizerText(long session, long kind, long granted, long mode, long chosen) {
        final String out = kind == 1 ? "OpenSL ES" : "AAudio";
        final boolean on = granted == 1 || (granted < 0 && "with effects".equals(modeSetName(mode, kind, chosen)));
        if (!on) return "off (" + out + ", no effects)";
        // Mode "no effects" but Android gave a normal track: the effects do apply; say so without echoing a Mode name
        if (granted == 1 && !"with effects".equals(modeSetName(mode, kind, chosen))) return "can apply (Android did not give the shortest path)";
        return session > 0 ? "audio session " + session : "can apply (" + out + ", with effects)";
    }

    /**
     * the length in milliseconds of the average render call, from the 128-frame blocks and the calls counted (a call is one
     * configured buffer with OpenSL ES, but 128 frames with AAudio at the phone's own rate). The time of a call is compared with this.
     */
    static double callMs(long blocks, long calls, long rate) {
        return calls > 0 && blocks > 0 ? 1000.0 * blocks * 128.0 / Math.max(1, rate) / calls : 0.0;
    }

    /** "buffer" when the calls made are the configured buffer, else "block" (a shorter call). */
    static String callWord(double callMs, double bufferMs) { return Math.abs(callMs - bufferMs) < 0.05 ? "buffer" : "block"; }

    /** the slowest call as a share of its own length (the native code keeps the worst ratio, not the worst time), one decimal. */
    static String slowestPercent(long[] st) {
        return FastFormat.fixed(st[SynthMidiRoute.STAT_MAX_RENDER_PERMILLE] / 10.0, 1) + " %";
    }

    /** (review F9): a part of Not played as a tile caption right after the Not played tile: the table's name without its
     *  "Not played, " (tiles hold at most 20 characters), first letter capital: "While stopped", "No sound output". */
    static String notPlayedPart(String name) {
        final String head = UiWords.NOT_PLAYED + ", ";
        final String s = name.startsWith(head) ? name.substring(head.length()) : name;
        return s.isEmpty() ? s : Character.toUpperCase(s.charAt(0)) + s.substring(1);
    }

    /** A percentage with one decimal; 0 when the whole is not known. */
    static String pct(double part, double whole) {
        return FastFormat.fixed(whole > 0 ? 100.0 * part / whole : 0.0, 1) + " %";
    }

    private static String bytes(long v) { return num(v) + (v == 1 ? " byte" : " bytes"); }

    /**
     * @param st the numbers of {@link SynthMidiRoute#statistics()}, or null when the synth is not open
     * @param bank name of the loaded sound bank, or null for Sonivox's built-in sounds
     */
    public static Model model(long[] st, String bank) {
        Model m = new Model();
        if (st == null || st.length < SynthMidiRoute.STAT_COUNT) {
            m.message = "The built-in synth is not running. Choose \"" + OutputChoice.SONIVOX_SHOWN + "\" as the output and press Play.";
            return m;
        }
        final long bufferFrames = st[SynthMidiRoute.STAT_BUFFER_FRAMES], rate = Math.max(1, st[SynthMidiRoute.STAT_SAMPLE_RATE]);
        final double bufferMs = 1000.0 * bufferFrames / rate;
        final long blocks = st[SynthMidiRoute.STAT_BLOCKS], buffers = st[SynthMidiRoute.STAT_BUFFERS];
        final long kind = st[SynthMidiRoute.STAT_SINK_KIND], chosen = st[SynthMidiRoute.STAT_SOUND_OUTPUT], scale = st[SynthMidiRoute.STAT_BUFFER_SCALE];
        final String sinkName = kind == 2 ? "AAudio" : (kind == 1 ? "OpenSL ES" : "unknown");
        final String chosenName = chosen >= 0 && chosen < SynthMidiRoute.OUTPUT_NAMES.length ? SynthMidiRoute.OUTPUT_NAMES[(int) chosen] : "?";
        final long underruns = st[SynthMidiRoute.STAT_UNDERRUNS], slow = st[SynthMidiRoute.STAT_SLOW_BUFFERS], errors = st[SynthMidiRoute.STAT_ERRORS];
        final long cap = st[SynthMidiRoute.STAT_RING_CAPACITY], pend = st[SynthMidiRoute.STAT_RING_PENDING];

        // ---- MIDI: what arrives
        final long full = st[SynthMidiRoute.STAT_DROPPED_WRITES], stopped = st[SynthMidiRoute.STAT_DROPPED_STOPPED];
        m.groups.add(new Group(GROUP_TITLES[0])
                .add("Received", bytes(st[SynthMidiRoute.STAT_BYTES_IN]))
                .add("Waiting", bytes(pend))
                .add(UiWords.NOT_PLAYED, full > 0 ? num(full) + " (" + bytes(st[SynthMidiRoute.STAT_DROPPED_BYTES]) + ")" : "0", full > 0)
                .add(notPlayedPart(UiWords.NOT_PLAYED_WHILE_STOPPED), num(stopped), stopped > 0)
                .add(notPlayedPart(UiWords.NOT_PLAYED_NO_OUTPUT), num(st[SynthMidiRoute.STAT_NO_OUTPUT_DROPS]), st[SynthMidiRoute.STAT_NO_OUTPUT_DROPS] > 0)
                .add("Sound output", st[SynthMidiRoute.STAT_OUTPUT_LOST] == 1 ? "stopped, retrying" : "working", st[SynthMidiRoute.STAT_OUTPUT_LOST] == 1));

        // ---- Voices: what plays it
        final long limit = st[SynthMidiRoute.STAT_VOICE_LIMIT];
        m.groups.add(new Group(GROUP_TITLES[1])
                .add(UiWords.SOUNDING, limit > 0 ? PairText.of(num(st[SynthMidiRoute.STAT_VOICES]), num(limit)) : num(st[SynthMidiRoute.STAT_VOICES]))
                .add(UiWords.MOST_AT_ONCE, num(st[SynthMidiRoute.STAT_PEAK_VOICES]))
                .add(UiWords.NOTES_STOLEN, num(st[SynthMidiRoute.STAT_NOTES_STOLEN]))
                .add("Notes not started", num(st[SynthMidiRoute.STAT_NOTES_DROPPED]), st[SynthMidiRoute.STAT_NOTES_DROPPED] > 0));

        // ---- Load: how much of real time the synth needs, and whether it keeps up
        final boolean made = buffers > 0 && blocks > 0;
        final double audioUs = 1e6 * blocks * 128.0 / rate;
        final long work = st[SynthMidiRoute.STAT_DRAIN_US] + st[SynthMidiRoute.STAT_MIX_US];
        final boolean timed = st[SynthMidiRoute.STAT_TIMED_EVENTS] != 0;
        final long late = st[SynthMidiRoute.STAT_LATE_EVENTS];
        // (project decision of 12-23): what the output never gives has no tile and no line
        final Group load = new Group(GROUP_TITLES[2])
                .add(UiWords.RENDER_TIME_AVERAGE, made ? pct(work, audioUs) : "none yet")
                .add(UiWords.SLOWEST_BLOCK, made ? slowestPercent(st) : "none yet")
                .add(UiWords.SLOW_BLOCKS, PairText.of(num(slow), num(buffers)), slow > 0);
        if (underruns >= 0) load.add(UiWords.SOUND_GAPS, num(underruns), underruns > 0);
        m.groups.add(load.add(UiWords.LATE_MESSAGES, !timed ? "not timed" : (late > 0 ? PairText.worst(num(late), ms(st[SynthMidiRoute.STAT_LATE_MAX_US])) : "0"), timed && late > 0)
                .add(UiWords.LATENESS, !timed ? "not timed" : lateNow(st), timed && st[SynthMidiRoute.STAT_LATE_NOW_US] > 0)   
                // fading notes ended early by "Keep up under heavy load" (never a held note)
                .add(UiWords.CUT_SHORT, num(st[SynthMidiRoute.STAT_VOICES_SHED]), st[SynthMidiRoute.STAT_VOICES_SHED] > 0)
                .add("Errors", num(errors), errors > 0));

        // ---- Level: what comes out
        final long clipped = st[SynthMidiRoute.STAT_CLIP_BUFFERS], lv = st[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI];
        m.groups.add(new Group(GROUP_TITLES[3])
                .add("Peak", ((st[SynthMidiRoute.STAT_PEAK] * 100 + 16383) / 32768) + " %")
                .add(UiWords.CLIPPED_BLOCKS, num(clipped), clipped > 0)
                .add("Clipped samples", num(st[SynthMidiRoute.STAT_CLIP_SAMPLES]), st[SynthMidiRoute.STAT_CLIP_SAMPLES] > 0)
                .add("Highest clip", lv > 1000 ? "+" + FastFormat.fixed(20.0 * Math.log10(lv / 1000.0), 1) + " dB" : "none", lv > 1000)
                .add("Limiter", st[SynthMidiRoute.STAT_LIMITER_ON] != 0 ? "on" : "off")
                .add(UiWords.LIMITED_BLOCKS, num(st[SynthMidiRoute.STAT_LIMITED_BLOCKS])));

        // ---- Sound: the audio output it goes to
        final String bufferName = scale == 2 ? "Larger" : (scale == 4 ? "Largest" : "Normal");
        m.groups.add(new Group(GROUP_TITLES[4])
                .add("Output", sinkName)
                .add("Sample rate", num(rate) + " Hz")
                .add("Buffer setting", bufferName)
                .add("Audio buffers", st[SynthMidiRoute.STAT_BUFFER_COUNT] + " x " + FastFormat.fixed(bufferMs, 1) + " ms")
                .add("Queue delay", FastFormat.fixed(st[SynthMidiRoute.STAT_QUEUE_TENTHS_MS] / 10.0, 0) + " ms")
                .add("Fixed delay", timed ? ms(st[SynthMidiRoute.STAT_EVENT_DELAY_US]) : "none"));

        // ---- Instruments: the sound bank, and the program changes it could not answer (counted since the synth opened)
        m.groups.add(new Group(GROUP_TITLES[5])
                .add("Sound bank", bank != null ? bank : "built-in")
                .add("Not in the bank", num(st[SynthMidiRoute.STAT_DLS_MISSING]))
                .add("Variation not found", num(st[SynthMidiRoute.STAT_BANK_FALLBACKS]))
                .add("No sound at all", num(st[SynthMidiRoute.STAT_NO_INSTRUMENT]), st[SynthMidiRoute.STAT_NO_INSTRUMENT] > 0));

        // ---- Details (a fold, closed by default): settings first, then times, then the MIDI queue
        final long ver = st[SynthMidiRoute.STAT_LIBRARY_VERSION];
        final List<Line> d = m.details;
        d.add(new Line("Synth", "Sonivox (EAS) " + ((ver >> 24) & 255) + "." + ((ver >> 16) & 255) + "." + ((ver >> 8) & 255) + "." + (ver & 255)));
        final long granted = st[SynthMidiRoute.STAT_EFFECTS_GRANTED];
        d.add(new Line("Sound output", sinkName + ", " + grantedText(granted) + " (set: " + chosenName + ", " + modeSetName(st[SynthMidiRoute.STAT_OUTPUT_MODE], kind, chosen) + ")"));
        final long callbackFrames = st[SynthMidiRoute.STAT_CALLBACK_FRAMES], queueFrames = st[SynthMidiRoute.STAT_QUEUE_FRAMES];
        if (callbackFrames > 0 || queueFrames > 0) d.add(new Line("Sound buffer", (callbackFrames > 0 ? num(callbackFrames) + " frames per callback" : "")
                        + (callbackFrames > 0 && queueFrames > 0 ? ", " : "")
                        + (queueFrames > 0 ? num(queueFrames) + " queued (" + FastFormat.fixed(1000.0 * queueFrames / rate, 1) + " ms)" : "")));
        final long session = st[SynthMidiRoute.STAT_SESSION_ID];
        d.add(new Line("Equalizer apps", equalizerText(session, kind, granted, st[SynthMidiRoute.STAT_OUTPUT_MODE], chosen)));
        d.add(new Line("Note timing", timed
                ? "arrival time + fixed " + ms(st[SynthMidiRoute.STAT_EVENT_DELAY_US])
                : "start of the next audio buffer"));
        // what the phone's audio system granted, and the measured delays (AAudio's own timestamps; never estimated)
        final long delayBuffers = st[SynthMidiRoute.STAT_DELAY_BUFFERS];
        d.add(new Line("Fixed delay setting", delayBuffers == 0 ? "none" : num(delayBuffers) + (delayBuffers == 1 ? " block" : " blocks")));
        d.add(new Line("Output stream", (st[SynthMidiRoute.STAT_STREAM_RATE] > 0 ? num(st[SynthMidiRoute.STAT_STREAM_RATE]) + " Hz" + (st[SynthMidiRoute.STAT_NATIVE_RATE] != 0 ? " (converted)" : "") + ", " : "")
                + (st[SynthMidiRoute.STAT_LOW_LATENCY] != 0 ? "low-latency path" : "normal path")));
        final long outUs = st[SynthMidiRoute.STAT_OUT_LATENCY_US];
        final boolean measures = outUs >= 0 || kind != 1;   // only AAudio measures the delay to the speaker
        if (measures) d.add(new Line("Delay to the speaker", outUs >= 0 ? ms(outUs) + " (measured)" : "not measured yet"));
        final long inNotes = st[SynthMidiRoute.STAT_MIDI_IN_NOTES];
        if (inNotes > 0) {
            d.add(new Line("MIDI In latency", ms(st[SynthMidiRoute.STAT_MIDI_IN_AVERAGE_US]) + " average of " + num(inNotes) + " notes"));
            d.add(new Line("MIDI In range", ms(st[SynthMidiRoute.STAT_MIDI_IN_BEST_US]) + " to " + ms(st[SynthMidiRoute.STAT_MIDI_IN_WORST_US])
                    + ", last " + ms(st[SynthMidiRoute.STAT_MIDI_IN_LAST_US])));
            d.add(new Line("MIDI In stages (last)", ms(st[SynthMidiRoute.STAT_MIDI_IN_ENGINE_US]) + " + " + ms(st[SynthMidiRoute.STAT_MIDI_IN_BLOCK_US])
                    + " + " + ms(st[SynthMidiRoute.STAT_MIDI_IN_SPEAKER_US])));
        } else if (measures) {
            d.add(new Line("MIDI In latency", "no MIDI In note yet"));
        }
        d.add(new Line("Voice limit allowed", "up to " + num(st[SynthMidiRoute.STAT_MAX_VOICES])));
        if (made) {
            d.add(new Line("Time per buffer", String.format(Locale.US, "%.1f ms average, %s longest, of %.1f ms",
                    st[SynthMidiRoute.STAT_RENDER_US] / 1000.0 / buffers, ms(st[SynthMidiRoute.STAT_MAX_RENDER_US]), callMs(blocks, buffers, rate))));
            d.add(new Line("Parsing MIDI", String.format(Locale.US, "%s per block average, %s longest",
                    ms(st[SynthMidiRoute.STAT_DRAIN_US] / blocks), ms(st[SynthMidiRoute.STAT_MAX_DRAIN_US]))));
            d.add(new Line("Mixing voices", ms(st[SynthMidiRoute.STAT_MIX_US] / blocks) + " per block average"));
        } else {
            d.add(new Line("Time per buffer", "no audio yet"));
        }
        d.add(new Line("Queue fill", num(pend) + " of " + num(cap) + " bytes (" + pct(pend, cap) + ")"));
        d.add(new Line("Given to Sonivox", bytes(st[SynthMidiRoute.STAT_BYTES_RENDERED])));
        d.add(new Line("Discarded on Stop or jump", bytes(st[SynthMidiRoute.STAT_DISCARDED_BYTES])));
        // the event buffer in front of the synth. Everything it refuses is counted here.
        final int ev = SynthMidiRoute.STAT_EVBUF_SIZE;
        d.add(new Line("Event buffer", num(st[ev]) + (st[ev] == 1 ? " message, " : " messages, ") + num(st[ev + 1]) + " waiting (most " + num(st[ev + 2]) + ")"));
        // the five "when full" choices, the wait limit, the intake, the steady step and the timing (all shown, so
        // a changed setting is visible here too; an unknown number is shown as such rather than hidden).
        final long whenFull = st[SynthMidiRoute.STAT_EVBUF_WHEN_FULL];
        final String fullName = whenFull == 0 ? "drop newest events" : whenFull == 1 ? "wait so nothing is missed" : whenFull == 2 ? "drop oldest events"
                : whenFull == 3 ? "drop newest notes" : whenFull == 4 ? "drop oldest notes" : "choice " + whenFull;
        final long limitMs = st[SynthMidiRoute.STAT_EVBUF_WAIT_LIMIT_MS];
        d.add(new Line("Event buffer mode", fullName + ", " + (limitMs <= 0 ? "no limit" : "limit " + usText(limitMs * 1000))
                + ", " + (st[ev + 12] != 0 ? "audio thread" : "own thread") + (st[ev + 13] != 0 ? ", Bursts timing" : "")));
        final long intake = st[SynthMidiRoute.STAT_EVBUF_INTAKE];
        final String intakeName = intake == SynthMidiRoute.INTAKE_IMMEDIATELY ? "immediately" : intake == SynthMidiRoute.INTAKE_PER_BLOCK
                ? "once per audio block" : intake == SynthMidiRoute.INTAKE_STEADY ? "steadily" : "choice " + intake;
        final long timing = st[SynthMidiRoute.STAT_EVBUF_TIMING];
        d.add(new Line("Event buffer intake", intakeName + "; step " + usText(st[SynthMidiRoute.STAT_EVBUF_STEP_US]) + ", "
                + (timing == SynthMidiRoute.TIMING_EVEN ? "even" : timing == 1 ? "bursts" : "timing " + timing)));
        d.add(new Line("Event buffer traffic", num(st[ev + 3]) + " accepted, " + num(st[ev + 10]) + " handed on"));
        d.add(new Line("Event buffer refused", num(st[ev + 7]) + " full, " + num(st[ev + 8]) + " waited past the limit, " + num(st[ev + 9]) + " other"));
        d.add(new Line("Event buffer made room", num(st[SynthMidiRoute.STAT_EVBUF_DROPPED_OLDEST]) + " oldest dropped, "
                + num(st[SynthMidiRoute.STAT_EVBUF_KEPT_RELEASES]) + " note-offs in, "
                + num(st[SynthMidiRoute.STAT_EVBUF_SYNTH_HOLDS]) + " held (none lost)"));
        d.add(new Line("Player wait", num(st[ev + 4]) + (st[ev + 4] == 1 ? " time, " : " times, ") + usText(st[ev + 5]) + " in all, longest " + usText(st[ev + 6])));
        return m;
    }

    /** the FM engine's load line from FmMidiRoute.load(). */
    public static String fmLoadText(int[] load) {
        boolean running = load != null && load.length >= 2 && load[0] != 0;
        if (!running) return org.midibottleneck.words.UiWords.FM_NOT_PLAYING;
        return load[1] > 100 ? String.format(org.midibottleneck.words.UiWords.FM_TOO_SLOW, load[1]) : load[1] + " %";
    }

    /** The voices line: the live figures while the engine runs, else the limit set. */
    public static String fmVoicesText(int[] load, int voiceLimitSet) {
        boolean running = load != null && load.length >= 5 && load[0] != 0;
        return running ? String.format(org.midibottleneck.words.UiWords.FM_VOICES_NOW, load[2], load[3], load[4])
            : String.format(org.midibottleneck.words.UiWords.FM_VOICES_IDLE, voiceLimitSet);
    }

    /** The memory warning (empty when none): the limit in force differs from the one asked for. */
    public static String fmMemoryWarning(int[] load) {
        boolean running = load != null && load.length >= 6 && load[0] != 0;
        return running && load[5] != 0 && load[5] != load[4] ? String.format(org.midibottleneck.words.UiWords.FM_MEMORY_WARNING, load[4], load[5]) : "";
    }
}
