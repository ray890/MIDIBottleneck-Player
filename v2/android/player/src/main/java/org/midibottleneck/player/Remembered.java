package org.midibottleneck.player;

import android.content.Context;

import org.midibottleneck.core.PlayerBridge;
import org.midibottleneck.core.route.UsbMidiRoute;
import org.midibottleneck.core.route.UsbSendChoice;
import org.midibottleneck.core.route.UsbSendMode;

/**
 * Puts the remembered choices of the main screen back (the MIDI output and the six toggles of the menu) and writes them
 * when the user changes them. One per process; the main screen calls {@link #step} after every redraw while something is
 * still pending. The list of what is remembered is in {@link Prefs}. A remembered output is chosen only when its entry is in
 * the output list (a USB device can show up a moment after the app starts, so the step keeps trying until the user picks an
 * output); a remembered toggle is applied once it is enabled, while stopped.
 */
final class Remembered {
    private static Remembered instance;

    static synchronized Remembered get(Context context, PlayerHost host) {
        if (instance == null) instance = new Remembered(context.getApplicationContext(), host);
        return instance;
    }

    static final int TOGGLES = PagesModel.TOGGLES;
    private final Prefs prefs;
    private final PlayerHost host;
    private String pendingOutput;                                   // entry text, or null
    private int pendingAllowanceUs;                                 // the remembered Output-paced timeline allowance still to apply (-1 = none waiting: the player keeps its own start value, 125 ms; a stored 0 = None is applied)
    private final RememberedToggles toggles;                        // the six menu toggles (all six stored after every change)
    private final RememberedToggles.Core core = new RememberedToggles.Core() {
        @Override public boolean checked(int which) { return state(host.bridge(), which); }
        @Override public boolean enabled(int which) { return Remembered.enabled(host.bridge(), which); }
        @Override public void flip(int which) { Remembered.flip(host.bridge(), which); }
        @Override public void refresh() { host.refresh(); }
    };

    private Remembered(Context app, PlayerHost host) {
        this.host = host;
        this.prefs = AppPrefs.get(app);
        String saved = prefs.getString(Prefs.OUTPUT_ITEM, "");
        pendingOutput = saved.isEmpty() ? null : saved;
        pendingAllowanceUs = prefs.getInt(Prefs.PACED_ALLOWANCE_US, 0, (int) org.midibottleneck.words.CommonValues.ALLOWANCE_MAX_US, -1);
        toggles = new RememberedToggles(prefs);
        String sendSaved = prefs.getString(Prefs.USB_SEND, "");
        Boolean oldBatch = prefs.getBool(Prefs.USB_BATCH);   // the old on/off switch: "on" becomes the old behaviour as Large batches
        UsbSendMode sendMode = !sendSaved.isEmpty() ? UsbSendMode.parse(sendSaved)
                : (oldBatch != null && oldBatch) ? UsbSendMode.large(8, 0, 1) : UsbSendMode.HONEST_MODE;
        UsbMidiRoute.SEND_MODE.set(sendMode);
        Boolean showAndroid = prefs.getBool(Prefs.MIDIN_SHOW_ANDROID);
        MidiInDuplicates.showAndroidEntries = showAndroid != null && showAndroid;
        String markedSaved = prefs.getString(Prefs.USB_SEND_MARKED, "");
        UsbSendChoice.MARKED.set(markedSaved.isEmpty() ? UsbSendMode.HONEST_MODE : UsbSendMode.parse(markedSaved));
        UsbSendChoice.setMarks(UsbSendChoice.decodeMarks(prefs.getString(Prefs.USB_MARKS, "")));
        UsbSendChoice.restoreLarge(prefs.getString(Prefs.USB_LARGE, ""), sendMode.toStorage(), false);
        UsbSendChoice.restoreLarge(prefs.getString(Prefs.USB_LARGE_MARKED, ""), markedSaved, true);
        // A USB device that was just plugged in and became the output by itself is the newest choice: it replaces a
        // remembered entry that is still waiting (otherwise the remembered "through Android's MIDI service" entry of the
        // same device would take the output over a moment later) and is remembered in its place.
        host.setAutoSelectListener(new Runnable() {
            @Override public void run() {
                pendingOutput = null;
                PlayerBridge b = host.bridge();
                userChoseOutput((int) b.n[PlayerBridge.N_OUTPUT_SELECTED]);
            }
        });
    }

    /** True while a remembered value is waiting to be applied. */
    boolean pending() {
        if (pendingOutput != null) return true;
        if (pendingAllowanceUs >= 0) return true;
        return toggles.pending();
    }

    /** Applies what can be applied now; returns true when it changed the player (the caller redraws). */
    boolean step() {
        PlayerBridge b = host.bridge();
        if (b != null && pendingAllowanceUs >= 0) { b.setOutputPacedAllowanceUs(pendingAllowanceUs); pendingAllowanceUs = -1; }   // allowed at any time, also while playing (the row shows it at the next redraw)
        if (b == null || b.n[PlayerBridge.N_STATE] != PlayerBridge.STATE_STOPPED || b.n[PlayerBridge.N_LOADING] != 0) return false;
        boolean changed = false;
        if (pendingOutput != null && b.n[PlayerBridge.N_OUTPUT_ENABLED] != 0) {
            String[] items = items(b);
            final String want = RouteCatalog.follow(pendingOutput, items);   // a remembered BASSMIDI port finds the single entry (and back)
            for (int i = 0; i < items.length; i++) {
                // Found by what the entry IS (its text and, for a USB device, its identity), never by where it was in the list.
                if (!items[i].equals(want)) continue;
                if (i > 0 && !OutputReturn.hardwareMatches(prefs.getString(Prefs.OUTPUT_ID, ""), host.identityOfItem(items[i]))) break;   // same name, another device
                pendingOutput = null;
                if (i != b.n[PlayerBridge.N_OUTPUT_SELECTED]) { host.selectRemembered(i); changed = true; b = host.bridge(); }
                break;
            }
        }
        if (changed) host.refresh();
        if (toggles.step(core)) changed = true;
        return changed;
    }

    /** The user chose entry {@code position} of the output list (call before the choice is passed on). */
    void userChoseOutput(int position) {
        String[] items = items(host.bridge());
        if (position >= 0 && position < items.length) userChoseOutput(items[position]);
        else pendingOutput = null;
    }

    /** The user chose the output entry with this text (what was on screen); the text and its USB identity are remembered. */
    void userChoseOutput(String text) {
        pendingOutput = null;                 // the user's own choice wins over a remembered one
        if (text == null || text.isEmpty()) return;
        prefs.putString(Prefs.OUTPUT_ITEM, text);
        String id = host.identityOfItem(text);
        if (id.isEmpty()) prefs.remove(Prefs.OUTPUT_ID); else prefs.putString(Prefs.OUTPUT_ID, id);
    }

    /** The user chose a way of USB sending: applies at once (also to an open device) and is remembered. */
    void userChoseUsbSend(UsbSendMode mode) { userChoseUsbSend(mode, false); }

    /** The same for one of the two groups: the normal devices, or the devices the user marked as losing notes (own choice). */
    void userChoseUsbSend(UsbSendMode mode, boolean forMarked) {
        if (UsbSendChoice.rememberLarge(mode, forMarked)) {
            prefs.putString(forMarked ? Prefs.USB_LARGE_MARKED : Prefs.USB_LARGE, mode.toStorage());
        }
        if (forMarked) {
            UsbSendChoice.MARKED.set(mode);
            prefs.putString(Prefs.USB_SEND_MARKED, mode.toStorage());
        } else {
            UsbMidiRoute.SEND_MODE.set(mode);
            prefs.putString(Prefs.USB_SEND, mode.toStorage());
        }
    }

    /** the user set the Output-paced timeline allowance (microseconds, 0 = None): applies at once and is remembered. */
    void userChoseOutputPacedAllowance(int microseconds) {
        pendingAllowanceUs = -1;
        PlayerBridge b = host.bridge();
        if (b != null) b.setOutputPacedAllowanceUs(microseconds);
        prefs.putInt(Prefs.PACED_ALLOWANCE_US, microseconds);
        host.refresh();
    }

    /** the user changed "Pause when headphones are pulled out" (Pages sheet): applies at once and is remembered. */
    void userChosePauseHeadphones(boolean on) { prefs.putBool(Prefs.PAUSE_HEADPHONES, on); }

    /** the user changed "Show individual MIDIBottleneck Synth ports" (Pages sheet): the output list is read again and the choice is remembered. */
    void userChoseBassPorts(boolean on) {
        RouteCatalog.showCompanionPorts = on;
        prefs.putBool(Prefs.BASS_PORTS, on);
        host.bassPortsOptionChanged();
    }

    /** The user changed "Show Android's own entries too" (MIDI In list): applies to the next list and is remembered. */
    void userChoseShowAndroidEntries(boolean on) {
        MidiInDuplicates.showAndroidEntries = on;
        prefs.putBool(Prefs.MIDIN_SHOW_ANDROID, on);
    }

    /** The user marked (or unmarked) the device with this {@link UsbSendChoice#key}: applies at once and is remembered. */
    void userMarkedUsbDevice(String key, boolean marked) {
        if (UsbSendChoice.setMarked(key, marked)) prefs.putString(Prefs.USB_MARKS, UsbSendChoice.encodeMarks(UsbSendChoice.marks()));
    }

    /** The user flipped menu toggle {@code which}: flips it in the core, redraws and remembers all six states as the core reports them. */
    void userToggled(int which) { toggles.userToggled(core, which); }

    /** Something else changed menu toggles by itself (the rate model "None" switches "Apply queue limit" off): remembers all six states again. */
    void rememberToggles() { toggles.storeAll(core); }

    private static String[] items(PlayerBridge b) {
        String joined = b.t[PlayerBridge.T_OUTPUT_ITEMS];
        return joined == null || joined.isEmpty() ? new String[0] : joined.split("\n", -1);
    }

    static boolean state(PlayerBridge b, int which) {
        switch (which) {
            case 0: return b.n[PlayerBridge.N_APPLY_QUEUE_CHECKED] != 0;
            case 1: return b.n[PlayerBridge.N_QUEUE_AGE_CHECKED] != 0;
            case 2: return b.n[PlayerBridge.N_CHASE_CHECKED] != 0;
            case 3: return b.n[PlayerBridge.N_PRESERVE_CHECKED] != 0;
            case 4: return b.n[PlayerBridge.N_PACED_CHECKED] != 0;
            default: return b.n[PlayerBridge.N_SCALE_CHECKED] != 0;
        }
    }

    static boolean enabled(PlayerBridge b, int which) {
        switch (which) {
            case 0: return b.n[PlayerBridge.N_APPLY_QUEUE_ENABLED] != 0;
            case 1: return b.n[PlayerBridge.N_QUEUE_AGE_ENABLED] != 0;
            case 2: return b.n[PlayerBridge.N_CHASE_ENABLED] != 0;
            case 3: return b.n[PlayerBridge.N_PRESERVE_ENABLED] != 0;
            case 4: return b.n[PlayerBridge.N_PACED_ENABLED] != 0;
            default: return b.n[PlayerBridge.N_SCALE_ENABLED] != 0;
        }
    }

    private static void flip(PlayerBridge b, int which) {
        switch (which) {
            case 0: b.toggleApplyQueueLimitWithoutSlowdown(); break;
            case 1: b.toggleQueueAgeLimit(); break;
            case 2: b.toggleStateChase(); break;
            case 3: b.togglePreservePauseSeek(); break;
            case 4: b.toggleOutputPacedTimeline(); break;
            default: b.toggleScaleNoteIntervalByTraffic(); break;
        }
    }
}
