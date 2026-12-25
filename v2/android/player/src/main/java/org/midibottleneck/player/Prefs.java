package org.midibottleneck.player;

import java.util.ArrayList;
import java.util.List;

/**
 * The player's remembered settings, as plain logic without Android classes (so a plain-Java test can run it). The values
 * live in a {@link Store} (SharedPreferences in the app, see {@link AppPrefs}); every value is kept as text and read back
 * tolerantly: a key that is missing, of another type, damaged or out of range gives the caller's default for that key
 * alone and never stops the app.
 *
 * Remembered (key, default when absent):
 *   output.item          text of the chosen MIDI output entry, restored only when that entry is in the list (by its text, never by list position); "" = default
 *   output.id            USB identity of that entry when it has one: an entry with the same text but another identity is not restored
 *   synth.volume         0..200, default 100          synth.voices   1..build maximum, default 512
 *   synth.reverbOn       0/1, default 0               synth.reverbPreset 0..3, default 1     synth.reverbAmount 0..100, default 85
 *   synth.buffer         1, 2 or 4 (sound buffer: Normal, Larger, Largest), default 1     synth.output   1 AAudio, 2 OpenSL ES, default the recommended one (SynthTab); 0 (Automatic, from older versions) counts as the default
 *   synth.outputMode     1 low delay with effects, 2 lowest delay (no effects); nothing stored = the output's default (SynthTab.defaultMode), no migration
 *   synth.limiter 0/1, default 1 (Limiter)
 *   synth.autoBuffer, fm.autoBuffer 0/1, default 0 ("Automatic" beside Sound buffer: a raise is written as the Sound buffer itself)
 *   synth.queueMessages 64..400000 messages of the synth's own queue, default 6000 (the older synth.queueSize in bytes is no longer read or written)   synth.keepUp 0/1, default 1 ("Keep up under heavy load")   synth.stopfade 0/1, default 0 ("Stop and jump": 0 Cut at once, 1 Let notes fade out)
 *   synth.lateDropMs 0..10000, default 0 = off (prototype lateness limit of the Drop modes; the Synth tab's Lateness limit box in the Wait limit's place while When full drops; also the debug build's broadcast receiver)
 *   synth.delay          0..4 audio buffers: file playback's fixed delay in the built-in synth (live MIDI In never waits for it), default 1
 *   synth.dls.uri, synth.dls.name   the loaded DLS sound bank; "" = built-in sounds
 *   menu.t0 .. menu.t5   the six toggles of the menu; absent = the player's own default
 *   usb.sendMode         "honest" (default), "adaptive", "classic" or "large:8:0:1" (messages per transfer : wait ms : transfers in flight); damaged = honest
 *   usb.sendModeMarked   same text as usb.sendMode, for the devices in usb.sendMarks; default honest (one message per transfer)
 *   usb.sendMarks        devices the user marked as losing notes with several messages per transfer, one "vvvv:pppp|product|serial" per line
 *   midiin.showAndroidEntries   0/1, default 0: also list Android's own MIDI In entry of a USB device that has a direct USB entry
 *   output.bassPorts     0/1, default 0: list the BASSMIDI companion's ports as separate output entries (0 = one entry, handled automatically)
 *   sound.pauseHeadphones 0/1, default 1: a song played by a built-in synth pauses when headphones are pulled out
 *   dls.recent           up to {@link #RECENT_MAX} recently loaded DLS sound banks, most recent first
 *   picker.recent, picker.faves, picker.last, picker.remember   the file picker's recent files (at most 50), bookmarked folders,
 *                        last folder and the "Remember recent files" switch (default on); the text format is in picker.PickerStore
 *   Other stores (not in this class): "midi-in" (PlayerHost): names = ticked MIDI In inputs, lowLatency 0/1 default 0 ("Low latency while playing live"),
 *                        smallLiveQueue 0/1 default 1 ("Smaller sound queue while playing live"); "midibn_channel_presets" (ChannelPresetDialogs): channel_presets and
 *                        channel_preset_mode (what applying a preset does to the forced values already set)
 * Not remembered: the loaded MIDI file (the recent list only shows where files were; nothing is reopened by itself), the
 * window/scroll state, which groups are collapsed.
 */
final class Prefs {
    interface Store {
        /** The stored text, or null when there is none (or it cannot be read). Must not throw. */
        String get(String key);
        void put(String key, String value);
        void remove(String key);
    }

    static final String OUTPUT_ITEM = "output.item";
    static final String OUTPUT_ID = "output.id";           // USB identity ("vendor:product:serial") of the chosen entry when it is a USB device, else absent
    static final String FM_PREFIX = "fm.";   // "fm.<setting id>" for every row of the FM synth's table
    static final String SYNTH_VOLUME = "synth.volume", SYNTH_VOICES = "synth.voices", SYNTH_REVERB_ON = "synth.reverbOn",
            SYNTH_REVERB_PRESET = "synth.reverbPreset", SYNTH_REVERB_AMOUNT = "synth.reverbAmount",
            SYNTH_BUFFER = "synth.buffer", SYNTH_OUTPUT = "synth.output", SYNTH_OUTPUT_MODE = "synth.outputMode", SYNTH_LIMITER = "synth.limiter",
            SYNTH_QUEUE = "synth.queueSize",   // old, in bytes: removed on Reset, otherwise unused
            SYNTH_QUEUE_MESSAGES = "synth.queueMessages", SYNTH_LATE_DROP_MS = "synth.lateDropMs",   //
            SYNTH_KEEP_UP = "synth.keepUp",   // stored by the QUEUE box and the Advanced page (SynthHooks)
            SYNTH_FAST_RELEASE = "synth.fastRelease",   // "Faster release fade" (PERFORMANCE): 1 on, 0 off (default; SynthHooks)
            SYNTH_AUTO_VOICES = "synth.autoVoices",   // "Automatic voice limit" (VOICES): 1 on, 0 off (default; SynthHooks)
            SYNTH_AUTO_BUFFER = "synth.autoBuffer",   // "Automatic" beside Sound buffer: 1 on, 0 off (default; SynthHooks)
            FM_AUTO_BUFFER = "fm.autoBuffer",         // the same box on the FM page (SynthRestore)
            SYNTH_MONO = "synth.mono",         // "Mono (faster)" (provisional name): 1 on, 0 off, no value = automatic (SynthHooks)
            SYNTH_RATE16K = "synth.rate16k",   // "16,000 Hz (faster, duller)" (provisional name): 1 on, 0 off, no value = automatic
            SYNTH_EVEN_CATCHUP = "synth.evenCatchUp",   // "Catch up evenly when behind" (provisional name, beside Fixed delay): 1 on (25 % per second), 0 off (default; SynthHooks)
            SYNTH_STEAL_RULE = "synth.stealRule",   // "Voice cutting" (ADVANCED): 0 Least audible (default; no key = 0), 1 Sonivox original, 2 Oldest note, 3 Quietest
            SYNTH_CHEAP_STEAL = "synth.cheapStealWhenBehind",   // "Cheaper voice cutting when behind" (ADVANCED): 1 on (default; no key = on), 0 off
            SYNTH_WAIT_BLOCK_LIMIT = "synth.evbufWaitBlockLimit",   // "Per-block time limit in Wait" (ADVANCED): 1 on, 0 off (default)
            SYNTH_STOP_FADE = "synth.stopfade",   // "Stop and jump": 0 Cut at once (default), 1 Let notes fade out (SynthHooks)
            SYNTH_COMPACT = "synth.compactView",   // the "Compact view" tick box on the Advanced page of the Sonivox and BASSMIDI tabs (default off; a display choice, not reset with the synth settings)
            SYNTH_SAME_KEY = "synth.samekey",   // "Voices per key": 0 = no limit, 1..65535; no key = 0 (SynthHooks)
            SYNTH_DLS_URI = "synth.dls.uri", SYNTH_DLS_NAME = "synth.dls.name",
            SYNTH_DELAY = "synth.delay",   // fixed delay of file playback, in audio buffers (0..4, default 1)
            // the synth event buffer (size 1..65536 default 4096; wait 0/1 default 0 = drop; same thread 0/1 default 0; OmniMIDI timing 0/1 default 0)
            SYNTH_EVBUF_SIZE = "synth.evbufSize", SYNTH_EVBUF_WAIT = "synth.evbufWait", SYNTH_EVBUF_SAME = "synth.evbufSame", SYNTH_EVBUF_OMNI = "synth.evbufOmni",
            // when full 0 drop newest (default) / 1 wait / 2 drop oldest / 3 keep note-offs; wait limit ms (500, 2000 default, 10000, 0 = none);
            // take events 0 immediately (default) / 1 once per audio block / 2 steadily; step in microseconds (500..50000, default 1000); timing 0 Even (default) / 1 Bursts.
            // The three older keys above are read once (wait -> Wait, same thread -> once per block, OmniMIDI timing -> steadily every 1 ms) and no longer written.
            SYNTH_EVBUF_FULL = "synth.evbufFull", SYNTH_EVBUF_LIMIT = "synth.evbufLimit", SYNTH_EVBUF_INTAKE = "synth.evbufIntake",
            SYNTH_EVBUF_STEP = "synth.evbufStep", SYNTH_EVBUF_TIMING = "synth.evbufTiming",
            SYNTH_EVBUF_KEEP_BLOCK = "synth.evbufKeepBlock";   // "Keep each audio block on time" (0/1; no key = SynthHooks.KEEP_BLOCK_DEFAULT; every "When full" choice)
    static final String MENU_TOGGLE = "menu.t";          // + 0..5
    static final String USB_BATCH = "usb.batchLarge";   // old on/off switch (version before USB sending modes); read once as "large", never written
    static final String PACED_ALLOWANCE_US = "paced.allowanceUs";   // the Output-paced timeline allowance in microseconds (0 = None; no key = the player's start value, 125 ms)
    static final String USB_SEND = "usb.sendMode";       // Android-only "USB sending": "honest" (default), "adaptive", "classic" or "large:<per transfer>:<wait ms>:<in flight>"
    static final String USB_SEND_MARKED = "usb.sendModeMarked";   // P16: the choice of devices the user marked "loses notes with several messages per transfer" (default honest)
    static final String USB_LARGE = "usb.largeNumbers";           // the user's Large-batches numbers ("large:<per transfer>:<wait ms>:<in flight>"), kept while another choice is shown
    static final String USB_LARGE_MARKED = "usb.largeNumbersMarked";   // the same for the marked devices
    static final String USB_MARKS= "usb.sendMarks";              // P16: those devices, one UsbSendChoice key per line (vvvv:pppp|product|serial)
    static final String MIDIN_SHOW_ANDROID = "midiin.showAndroidEntries";   // P16: "Show Android's own entries too" in the MIDI In list (0/1, default 0 = off)
    static final String TEST_WAIT_LIMIT = "testsw.waitLimit", TEST_RENDER_WAIT = "testsw.renderWait", TEST_OFFS = "testsw.renderWaitOffs",
            TEST_STUCK = "testsw.renderWaitStuck", TEST_TARGET = "testsw.renderWaitTarget",   // the debug builds' Test switches screen; a key exists only once the user set that switch
            TEST_DROP_MIXLIMIT_RETIRED = "testsw.dropMixLimit",   // switch, retired by an earlier change: removed at the next save, never read
            TEST_WAIT_FLOOR = "testsw.waitFloor";   // messages always let through per block (1, 2, 4, 8)
    static final String PAUSE_HEADPHONES = "sound.pauseHeadphones";   // "Pause when headphones are pulled out" in the Pages sheet (0/1, default 1)
    static final String BASS_PORTS = "output.bassPorts";   // "Show individual MIDIBottleneck Synth ports" in the Pages sheet (0/1, default 0 = one BASSMIDI entry)
    static final String BT_DEVICES = "bluetooth.devices";   // the Bluetooth MIDI devices the player connected, "ADDRESS|name" per line, newest first
    static final String CHANNELS_FIT = "channels.fit";            // "Fit to screen" on the Channels page (0/1, default 0)
    static final String DLS_RECENT = "dls.recent";
    static final int RECENT_MAX = 8;

    /** One recently loaded sound bank. */
    static final class Recent {
        final String uri, name;
        Recent(String uri, String name) { this.uri = uri; this.name = name; }
        @Override public boolean equals(Object o) { return o instanceof Recent && ((Recent) o).uri.equals(uri); }
        @Override public int hashCode() { return uri.hashCode(); }
    }

    private final Store store;

    Prefs(Store store) { this.store = store; }

    // ---- tolerant reading

    String getString(String key, String def) {
        String s = read(key);
        return s == null ? def : s;
    }

    /** An integer in min..max; missing, damaged or out-of-range text gives {@code def}. */
    int getInt(String key, int min, int max, int def) {
        String s = read(key);
        if (s == null) return def;
        try {
            long v = Long.parseLong(s.trim());
            if (v < min || v > max) return def;      // out of range counts as damaged: the default, not the nearest end
            return (int) v;
        } catch (NumberFormatException e) {
            return def;
        }
    }

    /** True, false, or null when there is no usable value. */
    Boolean getBool(String key) {
        String s = read(key);
        if (s == null) return null;
        s = s.trim();
        if (s.equals("1")) return Boolean.TRUE;
        if (s.equals("0")) return Boolean.FALSE;
        return null;
    }

    private String read(String key) {
        try { return store.get(key); } catch (RuntimeException e) { return null; }
    }

    // ---- writing (a failing store never throws into the app)

    void putString(String key, String value) {
        try { store.put(key, value == null ? "" : value); } catch (RuntimeException ignored) { }
    }

    void putInt(String key, int value) { putString(key, Integer.toString(value)); }

    void putBool(String key, boolean value) { putString(key, value ? "1" : "0"); }

    void remove(String key) {
        try { store.remove(key); } catch (RuntimeException ignored) { }
    }

    // ---- recent DLS sound banks

    List<Recent> recent() { return decode(read(DLS_RECENT)); }

    /** Puts a bank first (moving it up when it is already listed) and cuts the list at {@link #RECENT_MAX}. Returns the dropped entries. */
    List<Recent> addRecent(String uri, String name) {
        List<Recent> list = recent();
        Recent r = new Recent(uri, name == null || name.isEmpty() ? "sound bank" : name);
        list.remove(r);
        list.add(0, r);
        List<Recent> dropped = new ArrayList<Recent>();
        while (list.size() > RECENT_MAX) dropped.add(list.remove(list.size() - 1));
        putString(DLS_RECENT, encode(list));
        return dropped;
    }

    void removeRecent(String uri) {
        List<Recent> list = recent();
        list.remove(new Recent(uri, ""));
        putString(DLS_RECENT, encode(list));
    }

    // Entry format: one line per entry, "uri TAB name"; backslash, tab, newline and CR in the parts are escaped.
    static String encode(List<Recent> list) {
        StringBuilder sb = new StringBuilder();
        for (Recent r : list) {
            if (sb.length() > 0) sb.append('\n');
            sb.append(esc(r.uri)).append('\t').append(esc(r.name));
        }
        return sb.toString();
    }

    static List<Recent> decode(String text) {
        List<Recent> out = new ArrayList<Recent>();
        if (text == null || text.isEmpty()) return out;
        for (String line : text.split("\n", -1)) {
            int tab = line.indexOf('\t');
            if (tab <= 0) continue;                         // damaged line: skipped, the others stay
            String uri = unesc(line.substring(0, tab)), name = unesc(line.substring(tab + 1));
            if (uri.isEmpty()) continue;
            Recent r = new Recent(uri, name.isEmpty() ? "sound bank" : name);
            if (!out.contains(r) && out.size() < RECENT_MAX) out.add(r);
        }
        return out;
    }

    private static String esc(String s) {
        return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n").replace("\r", "\\r");
    }

    private static String unesc(String s) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c == '\\' && i + 1 < s.length()) {
                char n = s.charAt(++i);
                sb.append(n == 't' ? '\t' : n == 'n' ? '\n' : n == 'r' ? '\r' : n);
            } else {
                sb.append(c);
            }
        }
        return sb.toString();
    }
}
