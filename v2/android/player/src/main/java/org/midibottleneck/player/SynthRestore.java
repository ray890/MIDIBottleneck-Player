package org.midibottleneck.player;

import android.content.Context;
import android.net.Uri;

import org.midibottleneck.core.route.SynthMidiRoute;

/** Puts the remembered synth settings (and DLS sound bank) back once per run of the app, and saves them when they change. */
final class SynthRestore {
    private SynthRestore() { }

    private static boolean done;
    private static volatile Context appContext;   // set by applyOnce

    // ---- a buffer raised by itself is saved also with the pages closed: looked for every 2 s, only while a box is ticked

    private static final int RAISES_MS = 2000;
    private static android.os.Handler raiseHandler;   // main thread only, as the two below
    private static int raisesSeen;
    private static final Runnable RAISE_LOOK = new Runnable() {
        @Override public void run() {
            final Context c = appContext;
            if (c == null) return;
            final boolean sonivox = SynthHooks.autoBuffer(c), fm = fmAutoBuffer(c);
            if (sonivox) {
                final int now = SynthMidiRoute.autoBufferRaises();
                if (now != raisesSeen) { raisesSeen = now; save(c); }
            }
            if (fm) saveFm(c);
            if (sonivox || fm) raiseHandler.postDelayed(this, RAISES_MS);
        }
    };

    /** Call it when a box changed. */
    static void watchRaises(Context c) {
        if (appContext == null) appContext = c.getApplicationContext();
        if (raiseHandler == null) raiseHandler = new android.os.Handler(android.os.Looper.getMainLooper());
        raiseHandler.removeCallbacks(RAISE_LOOK);
        if (SynthHooks.autoBuffer(c) || fmAutoBuffer(c)) raiseHandler.postDelayed(RAISE_LOOK, RAISES_MS);
    }

    static boolean fmAutoBuffer(Context c) { return AppPrefs.get(c).getInt(Prefs.FM_AUTO_BUFFER, 0, 1, 0) == 1; }

    /** The FM page's box: remembered and handed to the synth. */
    static void setFmAutoBuffer(Context c, boolean on) {
        AppPrefs.get(c).putInt(Prefs.FM_AUTO_BUFFER, on ? 1 : 0);
        org.midibottleneck.core.route.FmMidiRoute.setAutoBuffer(on);
        watchRaises(c);
    }

    /** Once per process; later calls do nothing. Every key falls back to the default on its own when damaged. */
    static synchronized void applyOnce(Context context) {
        if (done) return;
        done = true;
        final Context app = context.getApplicationContext();
        appContext = app;
        Prefs p = AppPrefs.get(app);
        EqualizerSession.install(app);   // announces the synth output to equalizer apps
        try {
            int volume = p.getInt(Prefs.SYNTH_VOLUME, 0, SynthMidiRoute.VOLUME_MAX, -1);
            if (volume >= 0) SynthMidiRoute.setVolume(volume);
            int voices = p.getInt(Prefs.SYNTH_VOICES, 1, Math.max(1, SynthMidiRoute.maxVoices()), -1);
            if (voices >= 1) SynthMidiRoute.setVoiceLimit(voices);
            Boolean reverbOn = p.getBool(Prefs.SYNTH_REVERB_ON);
            if (reverbOn != null) SynthMidiRoute.setReverbOn(reverbOn);
            int preset = p.getInt(Prefs.SYNTH_REVERB_PRESET, 0, SynthMidiRoute.REVERB_PRESETS.length - 1, -1);
            if (preset >= 0) SynthMidiRoute.setReverbPreset(preset);
            int amount = p.getInt(Prefs.SYNTH_REVERB_AMOUNT, 0, 100, -1);
            if (amount >= 0) SynthMidiRoute.setReverbAmount(amount);
            int buffer = p.getInt(Prefs.SYNTH_BUFFER, 1, 4, -1);
            if (buffer == 1 || buffer == 2 || buffer == 4) SynthMidiRoute.setBufferScale(buffer);
            // Sound output: AAudio or OpenSL ES. Nothing stored, or "Automatic" (0, stored by an older version), becomes the
            // recommended one for this Android version (SynthTab.DEFAULT_SOUND_OUTPUT; only OpenSL ES below Android 8.1).
            int output = p.getInt(Prefs.SYNTH_OUTPUT, 0, 2, -1);
            SynthMidiRoute.setSoundOutput(SynthTab.effectiveOutput(output, android.os.Build.VERSION.SDK_INT));
            int outputMode = p.getInt(Prefs.SYNTH_OUTPUT_MODE, 1, 2, -1);   // nothing stored = not chosen (the output's default)
            if (outputMode >= 0) SynthMidiRoute.setOutputMode(outputMode);
            Boolean limiter = p.getBool(Prefs.SYNTH_LIMITER);
            if (limiter != null) SynthMidiRoute.setLimiterOn(limiter);
            SynthHooks.applyRemembered(app);   // queue size and keep up
            SynthHooks.applyEventBuffer(p);    // event buffer size, when full, thread, OmniMIDI timing
            int delay = p.getInt(Prefs.SYNTH_DELAY, 0, SynthMidiRoute.DELAY_BUFFERS_MAX, -1);   //
            if (delay >= 0) SynthMidiRoute.setEventDelayBuffers(delay);
            if (BuildConfig.SHOW_TEST_SWITCHES) {   // the debug builds' Test switches (experimental): the remembered values go to the synth again
                TestSwitches switches = new TestSwitches();
                switches.load(p);
                TestSwitchesDialog.applyToSynth(switches);
            }
        } catch (RuntimeException ignored) {
            // the remembered values are an extra: the app starts with the defaults for whatever could not be applied
        }
        applyFm(app, p);   // the FM synth's remembered settings
        final String uri = p.getString(Prefs.SYNTH_DLS_URI, "");
        if (uri.isEmpty()) return;
        final String name = p.getString(Prefs.SYNTH_DLS_NAME, "sound bank");
        Uri parsed;
        try {
            parsed = Uri.parse(uri);
        } catch (RuntimeException e) {
            parsed = null;
        }
        if (parsed == null || parsed.getScheme() == null) {
            DlsLoader.forgetCurrent(app);
            DlsLoader.setNote("The sound bank used last time (" + name + ") could not be opened; the built-in sounds are used.");
            return;
        }
        DlsLoader.load(app, parsed, new DlsLoader.Done() {
            @Override public void done(String problem) {
                if (problem == null) return;
                // a soundfont that did not fit in memory stays chosen, and the note says why it is not there
                if (LoadFailure.forgetsChoice(problem)) DlsLoader.forgetCurrent(app);
                DlsLoader.setNote(LoadFailure.startNotice(name, problem));
            }
        });
    }

    /** Writes the current synth settings (called after every change on the Synth settings page). */
    static void save(Context context) {
        Prefs p = AppPrefs.get(context);
        int[] s = SynthMidiRoute.settings();   // volume %, voice limit, reverb on, preset, amount %, build maximum, sound buffer, sound output
        p.putInt(Prefs.SYNTH_VOLUME, s[0]);
        p.putInt(Prefs.SYNTH_VOICES, s[1]);
        p.putBool(Prefs.SYNTH_REVERB_ON, s[2] != 0);
        p.putInt(Prefs.SYNTH_REVERB_PRESET, s[3]);
        p.putInt(Prefs.SYNTH_REVERB_AMOUNT, s[4]);
        // The sound buffer, sound output and fixed delay: while "Low latency while playing live" is in force the synth runs on
        // other values; the user's own ones are written (their saved settings are never overwritten by it).
        int[] own = lowLatency != null ? lowLatency.valuesToSave() : new int[] { s[6], s[7], SynthMidiRoute.eventDelayBuffers() };
        p.putInt(Prefs.SYNTH_BUFFER, own[0]);
        p.putInt(Prefs.SYNTH_OUTPUT, own[1]);
        int ownMode = lowLatency != null ? lowLatency.modeToSave() : (s.length > 9 ? s[9] : 0);   // the user's own Mode, also while Low latency is active
        if (ownMode != 0) p.putInt(Prefs.SYNTH_OUTPUT_MODE, ownMode);
        else p.remove(Prefs.SYNTH_OUTPUT_MODE);
        p.putBool(Prefs.SYNTH_LIMITER, s[8] != 0);
        p.putInt(Prefs.SYNTH_DELAY, own[2]);   //
        SynthHooks.saveEventBuffer(p);          //
    }

    // ---- the FM synth: every row of its table is kept under "fm.<id>" (the native table is the one list of rows)

    private static int fmSaved = Integer.MIN_VALUE;   // the settings revision last written

    /** Puts the remembered FM settings back (once per run, from applyOnce). A missing or damaged value, or a list value not in the list, keeps the default; an out-of-range number is held at the nearest end of its range (as Windows and Linux). */
    static void applyFm(Context app, Prefs p) {
        try {
            final String bank = p.getString(FM_BANK_FILE, "");   // the user's bank of FM sounds, before the set that needs it
            if (!bank.isEmpty()) org.midibottleneck.core.route.FmMidiRoute.restoreBankFile(FmBankLoader.store(app).path(bank));
            // the sound set needs its mode first: General MIDI mode, then the bank rows (a list value must be one of the row's options)
            for (int pass = 0; pass < 2; pass++) {
                for (org.midibottleneck.core.route.FmMidiRoute.Row r : org.midibottleneck.core.route.FmMidiRoute.rows()) {
                    if ((r.id == org.midibottleneck.core.route.FmMidiRoute.ID_GM_MODE) != (pass == 0)) continue;
                    // every row is saved at every change, so a "Reverb on" saved before reverb became off by default
                    // (project decision of 12-06) is the old default written automatically: the new default (off) is kept once
                    if (r.id == 0x0550 && p.getString(FM_REVERB_OFF_KEY, "").isEmpty()) continue;
                    // the same for the Automatic voice limit (SET 0x0401), on by default before and off by default now
                    if (r.id == 0x0401 && p.getString(FM_AUTO_VOICE_OFF_KEY, "").isEmpty()) continue;
                    String s = p.getString(Prefs.FM_PREFIX + r.id, "");
                    if (s.isEmpty()) continue;
                    int v;
                    try { v = Integer.parseInt(s); } catch (NumberFormatException e) { continue; }
                    // as on Windows and Linux (project decision of 12-07: FM setting changes handled "the way Windows MIDIBottleneck Player's FM
                    // window handled them"): a list value not in the list keeps the default; a number out of range is held at the
                    // nearest end of the row's range
                    final boolean fromFile = r.id == org.midibottleneck.core.route.FmMidiRoute.ID_GM_BANK && v == org.midibottleneck.core.route.FmMidiRoute.setFromFile() && !bank.isEmpty();
                    if (fromFile) { }   // not among the row's options
                    else if (r.kind == org.midibottleneck.core.route.FmMidiRoute.KIND_LIST) { if (r.optionIndex(v) < 0 && r.id != 0xF004) continue; }   // 0xF004 = the old sounds without General MIDI, carried over by the core
                    else v = Math.max(r.lo, Math.min(r.hi, v));
                    org.midibottleneck.core.route.FmMidiRoute.set(r.id, v);
                }
            }
        } catch (RuntimeException ignored) {
            // the remembered values are an extra: the FM synth starts with its defaults for whatever could not be applied
        }
        fmSaved = org.midibottleneck.core.route.FmMidiRoute.revision();
        org.midibottleneck.core.route.FmMidiRoute.setAutoBuffer(fmAutoBuffer(app));   //
        watchRaises(app);
    }

    /** Writes the FM settings when they changed since the last write (called by the FM page, and cheap enough to call often). */
    static void saveFm(Context context) {
        int rev = org.midibottleneck.core.route.FmMidiRoute.revision();
        if (rev == fmSaved) return;
        fmSaved = rev;
        Prefs p = AppPrefs.get(context);
        for (org.midibottleneck.core.route.FmMidiRoute.Row r : org.midibottleneck.core.route.FmMidiRoute.rows())
            p.putInt(Prefs.FM_PREFIX + r.id, org.midibottleneck.core.route.FmMidiRoute.get(r.id));
        p.putInt(FM_REVERB_OFF_KEY, 1);   // the reverb value above was saved with reverb off as the default
        p.putInt(FM_AUTO_VOICE_OFF_KEY, 1);   // and the Automatic voice limit with off as the default
    }

    /** The app's copy of the user's bank of FM sounds (FmBankStore.remembered). */
    static void saveBankFile(Context context, String remembered) { AppPrefs.get(context).putString(FM_BANK_FILE, remembered); }

    private static final String FM_BANK_FILE = Prefs.FM_PREFIX + "bankfile";   // the name Windows uses
    private static final String FM_REVERB_OFF_KEY = Prefs.FM_PREFIX + "reverbOffDefault";
    private static final String FM_AUTO_VOICE_OFF_KEY = Prefs.FM_PREFIX + "autoVoiceOffDefault";

    // ---- Low latency while playing live

    private static volatile LowLatencyLive lowLatency;

    /** The one object that switches the synth to the low-latency values and back (the host drives it; the save above asks it). */
    static LowLatencyLive lowLatency() {
        synchronized (SynthRestore.class) {
            if (lowLatency == null) {
                lowLatency = new LowLatencyLive(new LowLatencyLive.Synth() {
                    @Override public int soundBuffer() { return SynthMidiRoute.settings()[6]; }
                    @Override public int soundOutput() { return SynthMidiRoute.settings()[7]; }
                    @Override public int fixedDelay() { return SynthMidiRoute.eventDelayBuffers(); }
                    @Override public void setSoundBuffer(int scale) { SynthMidiRoute.setBufferScale(scale); }
                    @Override public void setSoundOutput(int output) { SynthMidiRoute.setSoundOutput(output); }
                    @Override public int soundMode() { int[] st = SynthMidiRoute.settings(); return st.length > 9 ? st[9] : 0; }
                    @Override public void setSoundMode(int mode) { SynthMidiRoute.setOutputMode(mode); }
                    @Override public void setFixedDelay(int buffers) { SynthMidiRoute.setEventDelayBuffers(buffers); }
                    @Override public int liveQueueMs() { return SynthMidiRoute.liveQueueMs(); }
                    @Override public void setLiveQueueMs(int ms) { SynthMidiRoute.setLiveQueueMs(ms); }
                    @Override public void allowAutoBuffer(boolean allowed) { final Context c = appContext; SynthMidiRoute.setAutoBuffer(allowed && c != null && SynthHooks.autoBuffer(c)); }
                    @Override public void batch(Runnable changes) { SynthMidiRoute.restartOnce(changes); }
                }, android.os.Build.VERSION.SDK_INT);
            }
            return lowLatency;
        }
    }
}
