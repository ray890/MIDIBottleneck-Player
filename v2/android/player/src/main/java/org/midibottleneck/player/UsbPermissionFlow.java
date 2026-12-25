package org.midibottleneck.player;

/**
 * When the player asks Android for a USB device, and when it lets an idle output go. Plain Java (no Android
 * classes), host-tested; {@link PlayerHost} asks it every time and does what it says.
 *
 * The rules (project decision of 2026-10-25): the player asks for the USB permission only when a "(direct USB)" entry is
 * really about to be used: the user picks it in the output list, or presses Play with it selected. Never at start-up,
 * never when a device is plugged in, never when the output list is read again or when an output is opened ahead of Play
 * (a remembered output, an auto-selected one). A refusal gives one plain sentence, opens nothing and leaves the output
 * usable. An idle output (stopped, not playing, not paused) is released when the app goes to the background and is
 * opened again by the next Play or pick.
 */
final class UsbPermissionFlow {
    /** What the flow needs from the player. Both calls return at once. */
    interface Env {
        /** True when the target is a listed device the user has not yet allowed the app to use. */
        boolean needsPermission(RouteCatalog.Target target);

        /** Shows Android's permission dialog for the target. */
        void ask(RouteCatalog.Target target);
    }

    /** What Play does with the selected output. */
    enum PlayStep {
        /** Output ready (or None): start playing now. */
        START,
        /** Open the output first (the permission is held or not needed), start when it is open. */
        OPEN_FIRST,
        /** The permission dialog is open (or was just asked for): wait for the answer, open nothing yet. */
        WAIT_FOR_PERMISSION
    }

    /** Shown below the progress while Android's dialog is open. */
    static final String WAITING_TEXT = "Waiting for you to allow the USB device on the screen...";

    /** The plain sentence when the user refuses; names the device as it appears in the output list. */
    static String deniedMessage(String deviceName) {
        return "Android did not allow the player to use " + deviceName + ". Press Play (or pick it again) to be asked again, "
            + "or choose another output.";
    }

    private final Env env;
    private String asked;          // the device whose dialog is open, or null
    private boolean released;      // the idle output was released in the background: nothing opens ahead until Play or a pick

    UsbPermissionFlow(Env env) { this.env = env; }

    /**
     * after a pick, must the player warm the selection (open it ahead of Play, or for None close what is open)?
     * {@code openAhead} is what {@link #onPick} returned. A pick of None used to skip this (onPick returns false for None), so
     * the built-in synthesizer chosen before stayed open with its threads running (about 7 % of a phone core while idle,
     * 12-06).
     */
    static boolean warmAfterPick(RouteCatalog.Target target, boolean openAhead) {
        return openAhead || target == null;
    }

    /**
     * The user picked {@code target} (null = None) in the output list. Asks for the permission when it is needed, even
     * if a dialog was asked for before (a pick is a new request). Returns true when the output may be opened ahead of Play.
     */
    boolean onPick(RouteCatalog.Target target) {
        released = false;
        asked = null;
        if (target == null) return false;
        if (env.needsPermission(target)) {
            ask(target);
            return false;
        }
        return true;
    }

    /** Play with {@code target} selected (null = None); {@code ready} says the output is open and usable. */
    PlayStep onPlay(RouteCatalog.Target target, boolean ready) {
        released = false;
        if (target == null || ready) return PlayStep.START;
        if (env.needsPermission(target)) {
            if (asked == null || !asked.equals(target.name)) ask(target);   // pressing Play twice does not stack dialogs
            return PlayStep.WAIT_FOR_PERMISSION;
        }
        return PlayStep.OPEN_FIRST;
    }

    /**
     * The core tried to open {@code target} while Android has not allowed it (a Play that did not go through
     * {@link #onPlay}, a live switch of the output): ask now, unless that dialog is already open.
     */
    void onBlockedOpen(RouteCatalog.Target target) {
        released = false;
        if (target == null || !env.needsPermission(target)) return;
        if (asked == null || !asked.equals(target.name)) ask(target);
    }

    /**
     * May the player open {@code target} ahead of Play (a remembered output, an auto-selected one, a changed device list)?
     * Never asks for the permission, and not while the idle output is released in the background.
     */
    boolean mayOpenAhead(RouteCatalog.Target target) {
        if (released) return false;
        return target == null || !env.needsPermission(target);
    }

    /** Android answered the dialog for {@code deviceName}. Returns the plain sentence for a refusal, else null. */
    String onAnswer(String deviceName, boolean granted) {
        if (asked != null && asked.equals(deviceName)) asked = null;
        return granted ? null : deniedMessage(deviceName);
    }

    /** Stop (or any end of a wait): a dialog that is still open no longer blocks a new request. */
    void forgetAsked() { asked = null; }

    /**
     * The app has no visible screen. True when the idle output should be released now: stopped (not playing, not paused),
     * the foreground service not running, no Play waiting for an output, and not released already.
     */
    boolean onBackground(int state, boolean serviceRunning, boolean playWaiting) {
        if (released) return false;
        if (state != org.midibottleneck.core.PlayerBridge.STATE_STOPPED || serviceRunning || playWaiting) return false;
        released = true;
        return true;
    }

    /**
     * Auto-select of a plugged-in device: the position in the output list of the "(direct USB)" entry named
     * {@code addedName}, never an entry of Android's MIDI service (even if that one is listed first or has a similar
     * name). -1 when that entry is not listed (the output then stays as it is). Positions count as
     * {@link RouteCatalog#resolve}: 0 is "None".
     */
    static int directEntryPosition(RouteCatalog catalog, String addedName) {
        if (addedName == null) return -1;
        for (int p = 1; ; p++) {
            RouteCatalog.Target t = catalog.resolve(p);
            if (t == null) return -1;
            if (catalog.isDirectUsb(t.route) && addedName.equals(t.name)) return p;
        }
    }

    /** True while the idle output is released. */
    boolean isReleased() { return released; }

    private void ask(RouteCatalog.Target target) {
        asked = target.name;
        env.ask(target);
    }
}
