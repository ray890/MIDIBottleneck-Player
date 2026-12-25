package org.midibottleneck.player;

import android.content.Context;
import android.net.Uri;

import org.midibottleneck.core.route.SynthMidiRoute;

/**
 * The synth settings of the QUEUE box and the Advanced page that are stored here and handed to the synth: "Keep up under
 * heavy load" (the earlier change's {@link SynthMidiRoute#setOverloadReliefOn}, on by default) and the queue size. the queue
 * size is the synth's own (internal) queue in MESSAGES (default 6,000), remembered as "synth.queueMessages" and handed to the synth
 * at the start of every run and whenever the user changes it ({@link SynthMidiRoute#setQueueMessages}). The synth applies it as soon
 * as that queue is empty; until then the statistics show both the size in force and the size set, so a value stored here that is not
 * in effect yet is never presented as in effect. The lateness limit of the Drop modes (a prototype, no visible setting) is stored as
 * "synth.lateDropMs" (0 = off). (The fixed delay is the earlier change's
 * {@link SynthMidiRoute#setEventDelayBuffers}, remembered by {@link SynthRestore} as "synth.delay"; the Advanced page calls it directly.)
 */
final class SynthHooks {
    private SynthHooks() { }

    // ---- queue size (messages)

    /** The queue size the user set, in messages (default 6,000 when nothing is stored). */
    static long queueSize(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_QUEUE_MESSAGES, SynthMidiRoute.QUEUE_MIN, SynthMidiRoute.QUEUE_MAX, SynthMidiRoute.QUEUE_DEFAULT);
    }

    static void setQueueSize(Context c, long messages) {
        int m = (int) Math.max(SynthMidiRoute.QUEUE_MIN, Math.min(SynthMidiRoute.QUEUE_MAX, messages));
        AppPrefs.get(c).putInt(Prefs.SYNTH_QUEUE_MESSAGES, m);
        SynthMidiRoute.setQueueMessages(m);
    }

    // ---- lateness limit of the Drop modes (prototype, 0 = off, milliseconds)

    static int lateDropMs(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_LATE_DROP_MS, 0, 10000, 0);
    }

    static void setLateDropMs(Context c, int ms) {
        int v = Math.max(0, Math.min(10000, ms));
        AppPrefs.get(c).putInt(Prefs.SYNTH_LATE_DROP_MS, v);
        SynthMidiRoute.setLateDropMs(v);
    }

    // ---- the compact view of the tabs (default off)

    static boolean compactView(Context c) { return AppPrefs.get(c).getInt(Prefs.SYNTH_COMPACT, 0, 1, 0) == 1; }

    static void setCompactView(Context c, boolean on) { AppPrefs.get(c).putInt(Prefs.SYNTH_COMPACT, on ? 1 : 0); }

    // ---- keep up under heavy load (on by default)

    static boolean keepUp(Context c) {
        Boolean b = AppPrefs.get(c).getBool(Prefs.SYNTH_KEEP_UP);
        return b == null || b;
    }

    static void setKeepUp(Context c, boolean on) {
        AppPrefs.get(c).putBool(Prefs.SYNTH_KEEP_UP, on);
        SynthMidiRoute.setOverloadReliefOn(on);
    }

    // ---- "Catch up evenly when behind" (provisional name; off by default; on = the synth's evenly-later catch-up at
    // 25 % per second. Read by the synth at every audio block.

    static boolean evenCatchUp(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_EVEN_CATCHUP, 0, 1, 0) == 1;
    }

    static void setEvenCatchUp(Context c, boolean on) {
        AppPrefs.get(c).putInt(Prefs.SYNTH_EVEN_CATCHUP, on ? 1 : 0);
        SynthMidiRoute.setSmoothCatchup(on ? EVEN_CATCHUP_PCT : 0);
    }

    // ---- "Mono (faster)" and "16,000 Hz (faster, duller)" (provisional names; project decision): no stored value = automatic (the processor class decides; every Android device
    // counts as Pentium-class or later, so both play off), 0 off, 1 on. Another Sonivox build: the synth restarts and the bank is loaded again.

    static int mono(Context c) { return AppPrefs.get(c).getInt(Prefs.SYNTH_MONO, 0, 1, -1); }

    static int rate16k(Context c) { return AppPrefs.get(c).getInt(Prefs.SYNTH_RATE16K, 0, 1, -1); }

    /** Stores one of the two boxes (mono true = "Mono", false = "16,000 Hz") and hands both to the synth. Null, or one sentence for the page. */
    static String setSpeed(Context c, boolean mono, boolean on) {
        AppPrefs.get(c).putInt(mono ? Prefs.SYNTH_MONO : Prefs.SYNTH_RATE16K, on ? 1 : 0);
        return applySpeed(c);
    }

    static String applySpeed(Context c) {
        final String problem = SynthMidiRoute.setSpeed(mono(c), rate16k(c));
        reloadBankIfNeeded(c);
        return problem;
    }

    /** After a restart with another build, the remembered DLS bank is parsed again by that build (the built-in sounds play meanwhile). */
    static void reloadBankIfNeeded(Context c) {
        if (!SynthMidiRoute.bankNeedsReload()) return;
        final String uri = AppPrefs.get(c).getString(Prefs.SYNTH_DLS_URI, "");
        if (uri.isEmpty()) return;
        try {
            DlsLoader.load(c.getApplicationContext(), Uri.parse(uri), new DlsLoader.Done() {
                @Override public void done(String problem) { if (problem != null) DlsLoader.setNote(problem); }
            });
        } catch (RuntimeException ignored) {
            // the built-in sounds stay until the bank is chosen again
        }
    }

    /** The box's value when ticked (the same as the synth's SynthSettings::kSmoothCatchupOn). */
    static final int EVEN_CATCHUP_PCT = 25;

    // ---- "Faster release fade" (PERFORMANCE): off by default. Read by the synth at every audio block.

    static boolean fastRelease(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_FAST_RELEASE, 0, 1, 0) == 1;
    }

    static void setFastRelease(Context c, boolean on) {
        AppPrefs.get(c).putInt(Prefs.SYNTH_FAST_RELEASE, on ? 1 : 0);
        SynthMidiRoute.setFastRelease(on);
    }

    // ---- "Automatic voice limit" (VOICES; project decision of 12-10).
    //      Read by the synth at every audio block.

    static boolean autoVoices(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_AUTO_VOICES, 0, 1, 0) == 1;
    }

    static void setAutoVoices(Context c, boolean on) {
        AppPrefs.get(c).putInt(Prefs.SYNTH_AUTO_VOICES, on ? 1 : 0);
        SynthMidiRoute.setAutoVoices(on);
    }

    // ---- "Automatic" beside Sound buffer (project decision part 2; off by default).

    static boolean autoBuffer(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_AUTO_BUFFER, 0, 1, 0) == 1;
    }

    static void setAutoBuffer(Context c, boolean on) {
        AppPrefs.get(c).putInt(Prefs.SYNTH_AUTO_BUFFER, on ? 1 : 0);
        applyAutoBuffer(c);
    }

    /** Not while "Low latency while playing live" holds the buffer at Normal: a raise would work against it (it calls this again when it ends). */
    static void applyAutoBuffer(Context c) {
        SynthMidiRoute.setAutoBuffer(autoBuffer(c) && !SynthRestore.lowLatency().active());
        SynthRestore.watchRaises(c);
    }

    // ---- "Stop and jump": Cut at once (default) / Let notes fade out. Read by the synth at every audio block.

    /** True = Cut at once (the default when nothing is stored), false = Let notes fade out. */
    static boolean stopCut(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_STOP_FADE, 0, 1, 0) == 0;
    }

    static void setStopCut(Context c, boolean cut) {
        AppPrefs.get(c).putInt(Prefs.SYNTH_STOP_FADE, cut ? 0 : 1);
        SynthMidiRoute.setStopCut(cut);
    }

    // ---- "Voices per key": how many voices one key may use at once. Nothing stored = 0, no limit (DD-648); 2 is Sonivox's own limit.

    static final int SAME_KEY_DEFAULT = 0, SAME_KEY_MAX = 65535;

    /** The remembered limit (0, no limit, when nothing is stored). */
    static int sameKeyLimit(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_SAME_KEY, 0, SAME_KEY_MAX, SAME_KEY_DEFAULT);
    }

    /** Stores the limit (0 = no limit, else 1..65535; anything else is clamped) and hands it to the synth. */
    static void setSameKeyLimit(Context c, int limit) {
        limit = Math.max(0, Math.min(SAME_KEY_MAX, limit));
        AppPrefs.get(c).putInt(Prefs.SYNTH_SAME_KEY, limit);
        SynthMidiRoute.setSameKeyLimit(limit);
    }

    // ---- "Keep each audio block on time" (with every "When full" choice). Read by the synth at every audio
    //      block. Saved as 1 or 0 (an "off" is kept even when the default is on); no key = the default.

    /** the default, the same as the synth's output::kKeepBlockOnTimeDefault (a host test compares them). */
    static final boolean KEEP_BLOCK_DEFAULT = true;

    static boolean keepBlockOnTime(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_EVBUF_KEEP_BLOCK, 0, 1, KEEP_BLOCK_DEFAULT ? 1 : 0) == 1;
    }

    static void setKeepBlockOnTime(Context c, boolean on) {
        AppPrefs.get(c).putInt(Prefs.SYNTH_EVBUF_KEEP_BLOCK, on ? 1 : 0);
        SynthMidiRoute.setKeepBlockOnTime(on);
    }

    // ---- project decision) "Per-block time limit in Wait" and project decision:
    //      "Add Flag 2 tick box in advanced.") "Cheaper voice cutting when behind" (on by default): ADVANCED tick boxes, read by
    //      the synth at every audio block. Saved as 1 or 0; no key = the default.

    /** off by default (the desktop's sonivox.event_buffer_wait_block_limit; a host test compares them). */
    static final boolean WAIT_BLOCK_LIMIT_DEFAULT = false;
    /** on by default (the synth's SynthSettings::cheap_steal_when_behind; a host test compares them). */
    static final boolean CHEAP_STEAL_DEFAULT = true;

    static boolean waitBlockLimit(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_WAIT_BLOCK_LIMIT, 0, 1, WAIT_BLOCK_LIMIT_DEFAULT ? 1 : 0) == 1;
    }

    static void setWaitBlockLimit(Context c, boolean on) {
        AppPrefs.get(c).putInt(Prefs.SYNTH_WAIT_BLOCK_LIMIT, on ? 1 : 0);
        SynthMidiRoute.setWaitBlockLimit(on);
    }

    static boolean cheapSteal(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_CHEAP_STEAL, 0, 1, CHEAP_STEAL_DEFAULT ? 1 : 0) == 1;
    }

    static void setCheapSteal(Context c, boolean on) {
        AppPrefs.get(c).putInt(Prefs.SYNTH_CHEAP_STEAL, on ? 1 : 0);
        SynthMidiRoute.setCheapStealWhenBehind(on);
    }

    /** "Voice cutting": 0 Least audible, the default (SynthSettings::steal_rule; a host test compares them). */
    static final int STEAL_RULE_DEFAULT = 0;
    static final int STEAL_RULE_COUNT = 4;

    /** The remembered choice; a missing or damaged value is the default. */
    static int stealRule(Context c) {
        return AppPrefs.get(c).getInt(Prefs.SYNTH_STEAL_RULE, 0, STEAL_RULE_COUNT - 1, STEAL_RULE_DEFAULT);
    }

    static void setStealRule(Context c, int rule) {
        if (rule < 0 || rule >= STEAL_RULE_COUNT) rule = STEAL_RULE_DEFAULT;
        AppPrefs.get(c).putInt(Prefs.SYNTH_STEAL_RULE, rule);
        SynthMidiRoute.setStealRule(rule);
    }

    // ---- the synth event buffer: size, when full, who empties it, OmniMIDI timing. Kept in the synth and remembered.

    /** Puts the remembered event buffer settings into the synth (once per run); a missing or damaged value stays at its default. */
    static void applyEventBuffer(Prefs p) {
        int size = p.getInt(Prefs.SYNTH_EVBUF_SIZE, SynthMidiRoute.EVBUF_MIN, SynthMidiRoute.EVBUF_MAX, -1);
        if (size >= 1) SynthMidiRoute.setEventBufferSize(size);
        int[] e = SynthMidiRoute.eventBuffer();   // the defaults the synth starts with
        int full = p.getInt(Prefs.SYNTH_EVBUF_FULL, 0, 4, -1), intake = p.getInt(Prefs.SYNTH_EVBUF_INTAKE, 0, 2, -1);
        int limit = p.getInt(Prefs.SYNTH_EVBUF_LIMIT, 0, 10000, -1), step = p.getInt(Prefs.SYNTH_EVBUF_STEP, SynthMidiRoute.STEP_MIN_US, SynthMidiRoute.STEP_MAX_US, -1);
        int timing = p.getInt(Prefs.SYNTH_EVBUF_TIMING, 0, 1, -1);
        // The old keys, read once: "Imitate OmniMIDI's timing" becomes "steadily, every 1 ms" (it looked again about every millisecond).
        Boolean wait = p.getBool(Prefs.SYNTH_EVBUF_WAIT), same = p.getBool(Prefs.SYNTH_EVBUF_SAME), omni = p.getBool(Prefs.SYNTH_EVBUF_OMNI);
        if (full < 0 && wait != null && wait) full = SynthMidiRoute.FULL_WAIT;
        if (intake < 0) {
            if (omni != null && omni) { intake = SynthMidiRoute.INTAKE_STEADY; if (step < 0) step = 1000; }
            else if (same != null && same) intake = SynthMidiRoute.INTAKE_PER_BLOCK;
        }
        SynthMidiRoute.setEventBufferChoices(full >= 0 ? full : e[4], limit >= 0 ? limit : e[5], intake >= 0 ? intake : e[6], step >= 0 ? step : e[7], timing >= 0 ? timing : e[8]);
        if (wait != null || same != null || omni != null) {   // migrate: write the new keys, drop the old ones
            saveEventBuffer(p);
        }
    }

    /** Remembers the event buffer settings the synth has now. */
    static void saveEventBuffer(Prefs p) {
        int[] e = SynthMidiRoute.eventBuffer();
        p.putInt(Prefs.SYNTH_EVBUF_SIZE, e[0]);
        p.putInt(Prefs.SYNTH_EVBUF_FULL, e[4]);
        p.putInt(Prefs.SYNTH_EVBUF_LIMIT, e[5]);
        p.putInt(Prefs.SYNTH_EVBUF_INTAKE, e[6]);
        p.putInt(Prefs.SYNTH_EVBUF_STEP, e[7]);
        p.putInt(Prefs.SYNTH_EVBUF_TIMING, e[8]);
        p.remove(Prefs.SYNTH_EVBUF_WAIT);    // the older keys are not written again
        p.remove(Prefs.SYNTH_EVBUF_SAME);
        p.remove(Prefs.SYNTH_EVBUF_OMNI);
    }

    /** Back to the defaults (Reset): the stored values are removed. */
    static void reset(Context c) {
        Prefs p = AppPrefs.get(c);
        p.remove(Prefs.SYNTH_QUEUE);   // the older size in bytes
        p.remove(Prefs.SYNTH_QUEUE_MESSAGES);
        p.remove(Prefs.SYNTH_LATE_DROP_MS);
        p.remove(Prefs.SYNTH_KEEP_UP);
        p.remove(Prefs.SYNTH_STOP_FADE);   //
        p.remove(Prefs.SYNTH_FAST_RELEASE);   //
        p.remove(Prefs.SYNTH_AUTO_VOICES);    //
        p.remove(Prefs.SYNTH_AUTO_BUFFER);    //
        p.remove(Prefs.SYNTH_EVEN_CATCHUP);   //
        p.remove(Prefs.SYNTH_MONO);           // automatic again
        p.remove(Prefs.SYNTH_RATE16K);
        p.remove(Prefs.SYNTH_SAME_KEY);    //
        p.remove(Prefs.SYNTH_EVBUF_SIZE);
        p.remove(Prefs.SYNTH_EVBUF_WAIT);
        p.remove(Prefs.SYNTH_EVBUF_SAME);
        p.remove(Prefs.SYNTH_EVBUF_OMNI);
        p.remove(Prefs.SYNTH_EVBUF_FULL);
        p.remove(Prefs.SYNTH_EVBUF_LIMIT);
        p.remove(Prefs.SYNTH_EVBUF_INTAKE);
        p.remove(Prefs.SYNTH_EVBUF_STEP);
        p.remove(Prefs.SYNTH_EVBUF_KEEP_BLOCK);   //
        p.remove(Prefs.SYNTH_WAIT_BLOCK_LIMIT);   //
        p.remove(Prefs.SYNTH_CHEAP_STEAL);   //
        p.remove(Prefs.SYNTH_STEAL_RULE);   //
        p.remove(Prefs.SYNTH_EVBUF_TIMING);   // (the synth's own reset puts the live values back to their defaults)
        SynthMidiRoute.setOverloadReliefOn(true);   // the default
        SynthMidiRoute.setStopCut(true);            // Cut at once, the default
        SynthMidiRoute.setFastRelease(false);       // off, the default
        SynthMidiRoute.setAutoVoices(false);        // off, the default
        SynthMidiRoute.setAutoBuffer(false);        // off, the default
        SynthMidiRoute.setSmoothCatchup(0);         // off, the default
        SynthMidiRoute.setSameKeyLimit(SAME_KEY_DEFAULT);   // no limit, the default
        SynthMidiRoute.setKeepBlockOnTime(KEEP_BLOCK_DEFAULT);   // the default
        SynthMidiRoute.setWaitBlockLimit(WAIT_BLOCK_LIMIT_DEFAULT);   // off, the default
        SynthMidiRoute.setCheapStealWhenBehind(CHEAP_STEAL_DEFAULT);   // on, the default
        SynthMidiRoute.setStealRule(STEAL_RULE_DEFAULT);   // Least audible, the default
        SynthMidiRoute.setQueueMessages(SynthMidiRoute.QUEUE_DEFAULT);   // applied when the synth's queue is empty
        SynthMidiRoute.setLateDropMs(0);
        applySpeed(c);   // automatic (restarts the synth only when that is another build)
    }

    /** Called once per run after the other remembered synth settings are applied. */
    static void applyRemembered(Context c) {
        SynthMidiRoute.setOverloadReliefOn(keepUp(c));
        SynthMidiRoute.setStopCut(stopCut(c));   //
        SynthMidiRoute.setFastRelease(fastRelease(c));   //
        SynthMidiRoute.setAutoVoices(autoVoices(c));     //
        applyAutoBuffer(c);                              //
        SynthMidiRoute.setSmoothCatchup(evenCatchUp(c) ? EVEN_CATCHUP_PCT : 0);   //
        applySpeed(c);   // before the remembered bank is loaded, so it is parsed by the build that plays
        SynthMidiRoute.setSameKeyLimit(sameKeyLimit(c));   //
        SynthMidiRoute.setKeepBlockOnTime(keepBlockOnTime(c));   //
        SynthMidiRoute.setWaitBlockLimit(waitBlockLimit(c));   //
        SynthMidiRoute.setCheapStealWhenBehind(cheapSteal(c));   //
        SynthMidiRoute.setStealRule(stealRule(c));   //
        SynthMidiRoute.setQueueMessages((int) queueSize(c));   // the default 6,000 messages until the user sets another
        SynthMidiRoute.setLateDropMs(lateDropMs(c));
    }
}
