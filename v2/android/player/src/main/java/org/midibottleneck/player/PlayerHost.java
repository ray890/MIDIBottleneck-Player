package org.midibottleneck.player;

import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import org.midibottleneck.core.PlayerBridge;
import org.midibottleneck.core.route.BluetoothLinks;
import org.midibottleneck.core.route.BluetoothMidi;
import org.midibottleneck.core.route.BluetoothMidiPlan;
import org.midibottleneck.core.route.BoundedCall;
import org.midibottleneck.core.route.RouteNative;
import org.midibottleneck.core.route.RouteTraceLog;
import org.midibottleneck.core.route.SynthMidiRoute;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.ThreadFactory;

/**
 * The one player of this process: owns the native PlayerController (through {@link PlayerBridge}) so it outlives the
 * screen (rotation, back button, screen off). All methods run on the main thread. The activity registers a
 * {@link Runnable} that redraws the screen; the foreground service is started and stopped from here.
 */
final class PlayerHost {
    private static PlayerHost instance;

    static synchronized PlayerHost get(Context context) {
        if (instance == null) instance = new PlayerHost(context.getApplicationContext());
        return instance;
    }

    private final Context app;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final RouteCatalog catalog;
    private PlayerBridge bridge;
    private Runnable screen;                 // the visible screen's redraw, or null
    private boolean serviceRunning;
    private final ServiceGate serviceGate = new ServiceGate();

    /** The playback service has just called startForeground() (main thread). False: nothing wants it any more; it stops itself. */
    boolean serviceInForeground() {
        boolean keep = serviceGate.onForeground();
        serviceRunning = serviceGate.active();
        return keep;
    }
    private Uri lastUri;                     // the last chosen file, for a rescan of the outputs
    private boolean pendingRescan;           // the device list changed while playing: read it again once stopped
    private final java.util.concurrent.atomic.AtomicBoolean wakePosted = new java.util.concurrent.atomic.AtomicBoolean();
    private final OutputOpener opener;      // opens and closes devices on its worker, never on the main thread
    private RouteCatalog.Target playTarget; // Play was tapped and waits for this output to open
    private String openingText;             // screen text while that wait lasts
    private String notice;                  // a failed open, for one dialog
    private String noticeTitle;             // and the dialog's title
    static final String BUSY_NOTICE = "The output in use could not be replaced just now. Press Play again.";
    static final String OPENING_TEXT = "Opening the output...";
    static final String PERMISSION_TEXT = UsbPermissionFlow.WAITING_TEXT;
    private Runnable autoSelectListener;    // told when a plugged-in USB device became the output by itself
    private int startedActivities;          // screens of the app that are started (visible); 0 = the app is in the background
    private boolean everStarted;            // a screen has been started at least once (the host can be made before it)
    private boolean configChange;           // the last screen stopped only to be recreated (rotation): not the background
    /** When the player asks Android for a USB device, and when an idle output is released (host-tested). */
    private final UsbPermissionFlow flow = new UsbPermissionFlow(new UsbPermissionFlow.Env() {
        @Override public boolean needsPermission(RouteCatalog.Target target) { return catalog.needsPermission(target); }

        @Override public void ask(RouteCatalog.Target target) { catalog.askPermission(target); }
    });

    private PlayerHost(Context app) {
        this.app = app;
        RouteCatalog.showCompanionPorts = Boolean.TRUE.equals(AppPrefs.get(app).getBool(Prefs.BASS_PORTS));   // before the first list is read
        this.catalog = PlayerRoutes.create(app);
        this.catalog.setEvents(new RouteCatalog.Events() {
            // Background threads: hand over to the main thread.
            @Override public void onDevicesChanged() {
                handler.post(new Runnable() {
                    @Override public void run() { devicesChanged(); }
                });
            }

            @Override public void onDeviceLost(String message) {
                // The route already refuses sends with a plain sentence (the engine reports it); here the output list
                // is read again so the output becomes None, exactly as with the Rescan button.
                handler.post(new Runnable() {
                    @Override public void run() { devicesChanged(); }
                });
            }

            @Override public void onPermissionAnswer(final String name, final boolean granted) {
                handler.post(new Runnable() {
                    @Override public void run() { permissionAnswered(name, granted); }
                });
            }
        });
        this.bt = new BluetoothMidi(app);   // connects nothing by itself; only when the user chooses a Bluetooth entry
        // the "connect pending" marker around every ask to Android; a marker left from a restart is reported once.
        final BluetoothPending pending = new BluetoothPending(new BluetoothPendingStore(app));
        this.bt.setGuard(new BluetoothLinks.Guard() {
            @Override public void begin(String address, String name) { pending.begin(address, name, android.os.SystemClock.elapsedRealtime()); }

            @Override public void end(String address) { pending.end(address); }
        });
        String restarted = pending.takeRestartMessage(android.os.SystemClock.elapsedRealtime());
        if (restarted != null) {
            notice = restarted;
            noticeTitle = "Bluetooth connection";
        }
        watchBluetoothState();
        this.bt.setEvents(new BluetoothMidi.Events() {
            @Override public void onLinkLost(final String address, final String name, final BluetoothLinks.Loss loss) {
                handler.post(new Runnable() {
                    @Override public void run() { bluetoothLost(address, name, loss); }
                });
            }
        });
        this.opener = new OutputOpener(catalog);
        this.opener.setUnplugListener(new Runnable() {
            @Override public void run() { onOutputUnplugged(); }
        });
        this.opener.setGate(new OutputOpener.Gate() {
            @Override public boolean needsPermission(RouteCatalog.Target target) { return catalog.needsPermission(target); }

            @Override public void blocked(final RouteCatalog.Target target) {
                handler.post(new Runnable() {
                    @Override public void run() { flow.onBlockedOpen(target); refresh(); }
                });
            }
        });
        if (app instanceof android.app.Application) {
            // The app is "in the background" when none of its screens is started: an idle output is then released.
            ((android.app.Application) app).registerActivityLifecycleCallbacks(new android.app.Application.ActivityLifecycleCallbacks() {
                @Override public void onActivityStarted(android.app.Activity activity) {
                    startedActivities++;
                    everStarted = true;
                    configChange = false;
                }

                @Override public void onActivityStopped(android.app.Activity activity) {
                    if (startedActivities > 0) startedActivities--;
                    // A rotation stops and recreates the screen at once: that is not the background.
                    if (activity.isChangingConfigurations()) configChange = true;
                    else if (startedActivities == 0) refresh();
                }

                @Override public void onActivityCreated(android.app.Activity activity, Bundle state) {}
                @Override public void onActivityResumed(android.app.Activity activity) {}
                @Override public void onActivityPaused(android.app.Activity activity) {}
                @Override public void onActivitySaveInstanceState(android.app.Activity activity, Bundle outState) {}
                @Override public void onActivityDestroyed(android.app.Activity activity) {}
            });
        }
        this.bridge = newBridge();
        applyStartOutput();
        restoreMidiIn();
        // Debug switch for the write trace (off by default, zero cost off): the marker file files/route-trace.on, made with
        // adb shell run-as org.midibottleneck.player touch files/route-trace.on; read with adb logcat -s MIDIBN-route.
        try {
            if (new java.io.File(app.getFilesDir(), "route-trace.on").exists()) {
                RouteTraceLog.setEnabled(true);
                traceOn = true;
            }
        } catch (RuntimeException ignored) {
        }
        knownUsb = usbNames();
        refresh();
        warmSelected();
    }

    private final OutputOpener.ChosenOutput chosen = new OutputOpener.ChosenOutput();   // what may be opened ahead of Play

    /**
     * The device behind entry {@code position} of the list the core shows. Found by the entry's TEXT (the core's list is the
     * reference), never by counting in the catalog's own, possibly newer, list: when a device came or went in between, a
     * count would land on another device.
     */
    private RouteCatalog.Target targetAt(int position) {
        String[] items = OutputChoice.items(bridge.t[PlayerBridge.T_OUTPUT_ITEMS]);
        if (position <= 0 || position >= items.length) return null;
        return catalog.resolveByName(items[position]);
    }

    /** Position in the core's list of the entry with this text, or -1. */
    private int corePosition(String name) {
        return OutputChoice.indexOf(OutputChoice.items(bridge.t[PlayerBridge.T_OUTPUT_ITEMS]), name);
    }

    /** Text of the entry selected in the core, "" for None (reads the last snapshot). */
    private String selectedText() {
        return OutputChoice.textAt(OutputChoice.items(bridge.t[PlayerBridge.T_OUTPUT_ITEMS]), (int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED]);
    }

    /**
     * Reads the device list again (the core keeps the selection on the same entry by name or makes it None) and checks the
     * result by the entry's text: if the selection is anywhere but on the same entry or None it is corrected to None.
     */
    private void refreshDevicesChecked() {
        bridge.snapshot();
        String before = selectedText();
        bridge.refreshDevices();
        bridge.snapshot();
        String[] items = OutputChoice.items(bridge.t[PlayerBridge.T_OUTPUT_ITEMS]);
        before = RouteCatalog.follow(before, items);   // the option "Show individual MIDIBottleneck Synth ports" changed the entries: the BASSMIDI choice follows to its new entry
        int fix = OutputChoice.correction(before, items,(int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED]);
        if (fix >= 0) {
            bridge.selectOutput(fix);
            bridge.snapshot();
        }
    }

    /** What the remembered output asked for at start and was not there ("" = nothing missing); shown beside the output. */
    private String missingAtStart = "";

    /** The remembered output that is not connected now, or "" (the header shows it beside "None"). */
    String missingOutput() { return missingAtStart; }

    /**
     * the text of the red placeholder entry ("FM-1 (direct USB) (unplugged)") while the unplugged output is
     * waited for, else null. The core stays on None (it plays as None); only the screen draws this entry, and it never changes
     * what is saved: the remembered output is written only when the user picks an entry.
     * the coloured entry the Output box shows while the core's output is None, or null: a Bluetooth device being
     * connected from the Output list (amber) or whose connection failed (red), else the output that went away (red).
     */
    OutputMark outputMark() {
        OutputReturn w = unplugWait.awaited();
        OutputMark lost = w == null ? null : OutputMark.lost(w.name, BluetoothMidiPlan.isBluetoothIdentity(w.hardware));
        return OutputMark.shown(btMark, lost);
    }

    /**
     * Debug builds only (src/debug OutputMarkDebugReceiver): shows an Output entry state without a device, for pictures and
     * checks: "lost" (a Bluetooth device with {@code address}, else a USB device), "connecting", "failed", "clear". Main thread.
     * Changes nothing that is saved; "lost" works while the output is None.
     */
    void debugOutputMark(String what, String name, String address) {
        boolean bluetooth = address != null && !address.isEmpty();
        if ("lost".equals(what)) {
            unplugWait.unplugged(new OutputReturn(false, name, bluetooth ? BluetoothMidiPlan.identity(address) : ""));
            outputLost(null);
        } else if ("connecting".equals(what)) {
            setBluetoothMark(OutputMark.connecting(name), address);
            setTip(OutputMark.connectingTip(name), TIP_CONNECTING_MS);
            setStatusNote(BluetoothTexts.connecting(name));
        } else if ("failed".equals(what)) {
            setBluetoothMark(OutputMark.failed(name), address);
            setTip(OutputMark.failedTip(name, BluetoothLinks.Result.NO_ANSWER), TIP_MS);
            setStatusNote(OutputMark.failedLine(name, BluetoothLinks.Result.NO_ANSWER));
        } else {
            unplugWait.userPicked();
            endBluetoothMark();
            setStatusNote(null);
        }
        refresh();
    }

    /** True when the waited-for output is a Bluetooth device. */
    private boolean awaitedIsBluetooth() {
        OutputReturn w = unplugWait.awaited();
        return w != null && BluetoothMidiPlan.isBluetoothIdentity(w.hardware);
    }

    // ---- the brief tooltip under the Output box (taken by the screen once; "" closes the one shown)
    private String tip;
    private long tipAt, tipMs;

    private void setTip(String text, long showMs) {
        tip = text;
        tipMs = showMs;
        tipAt = android.os.SystemClock.uptimeMillis();
    }

    /** The tooltip to show now as {text, milliseconds} ("" = close the one shown), or null; a tip older than 3 s is dropped. */
    String[] takeTip() {
        String t = tip;
        tip = null;
        if (t == null || android.os.SystemClock.uptimeMillis() - tipAt > 3000) return null;
        return new String[] { t, Long.toString(tipMs) };
    }

    /**
     * The output went away (any state, after {@code unplugWait.unplugged}): the red entry is drawn by {@link #outputMark}; this
     * adds the status line ({@code note}, or the plain "unplugged"/"disconnected" line) and the brief tooltip. A Bluetooth device
     * that Android never reached already has its red "(not connected)" entry and tooltip ({@link #bluetoothLost}); any other
     * Bluetooth entry left from before goes.
     */
    private void outputLost(String note) {
        boolean bluetooth = awaitedIsBluetooth();
        setStatusNote(note != null ? note : OutputChoice.lostLine(bluetooth));
        OutputReturn w = unplugWait.awaited();
        if (btMark != null && w != null && btMarkId.equals(w.hardware) && btMark.kind == OutputMark.Kind.FAILED) return;
        btMark = null;
        if (w != null) setTip(OutputMark.lostTip(w.name, bluetooth), TIP_MS);
    }

    static final long TIP_MS = 6000, TIP_CONNECTING_MS = 4000;

    /**
     * The first thing after the core exists (before anything is drawn or opened): the core's own default is the first
     * listed device, which is another app's port on a phone. The output is the remembered entry when an entry with the
     * same text and USB identity is listed; if it is missing the output is None and a plain line says so; with nothing
     * remembered it is the built-in synthesizer when listed, else None. Nothing is opened here and opening never sends
     * (the open of a route only takes the port; resets and all-notes-off go out with Play and Stop).
     */
    private void applyStartOutput() {
        try {
            bridge.snapshot();
            final String[] items = OutputChoice.items(bridge.t[PlayerBridge.T_OUTPUT_ITEMS]);
            Prefs prefs = AppPrefs.get(app);
            String saved = RouteCatalog.follow(prefs.getString(Prefs.OUTPUT_ITEM, ""), items);   // a remembered BASSMIDI port maps to the single entry (and back)
            OutputChoice.Start start = OutputChoice.start(items, saved, prefs.getString(Prefs.OUTPUT_ID, ""),
                new OutputChoice.Kind() {
                    @Override public boolean hardware(int position) {
                        RouteCatalog.Target t = catalog.resolveByName(items[position]);
                        return t == null || t.hardware;
                    }

                    @Override public String identity(int position) {
                        return catalog.identityOf(catalog.resolveByName(items[position]));
                    }
                });
            if (start.index != (int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED]) bridge.selectOutput(start.index);
            if (!saved.isEmpty() && start.missing.isEmpty()) {   // the user's own remembered choice may be opened ahead of Play
                if (start.index > 0) noteChosen(start.index); else chosen.choseNone();
            }
            missingAtStart = start.missing;
            if (!start.missing.isEmpty()) setStatusNote(OutputChoice.missingLine(start.missing));
        } catch (RuntimeException e) {
            try { bridge.selectOutput(0); } catch (RuntimeException ignored) { }   // anything unexpected: None, never a guess
        }
    }

    /** Remembers that the user (or the remembered setting, or a plugged-in USB device) chose entry {@code position}. */
    private void noteChosen(int position) {
        RouteCatalog.Target t = targetAt(position);
        if (t == null) chosen.choseNone(); else chosen.chose(t.name);
    }

    private boolean traceOn;
    private int lastState = -1;
    private java.util.List<String> knownUsb = new java.util.ArrayList<String>();   // USB entries seen at the last device change

    /** Device list changed or the open device went away (main thread). Rescans now when stopped, else once stopped. */
    private void devicesChanged() {
        pendingRescan = true;
        refresh();
        autoSelectNewUsb();
        if (btWantOutput != null) selectNewBluetooth();
        warmSelected();
    }

    // ---- Bluetooth MIDI. Android connects a Bluetooth MIDI device only when an app asks for it; the player asks
    // only when the user chooses a Bluetooth entry. The connected device is then an ordinary entry, "NAME (Bluetooth)".
    private final BluetoothMidi bt;
    private int btVersion;                 // changes whenever the Bluetooth entries of the Output list may change
    private String btWantOutput;           // "bt-<address>" of a device just connected from the Output list, until its entry is selected
    private long btWantUntil;              // uptime (ms) after which that wait ends with a note
    private final Runnable btSelectLater = new Runnable() {
        @Override public void run() { selectNewBluetooth(); }
    };

    /** True when the phone has MIDI and Bluetooth (the Bluetooth entries are offered). */
    boolean bluetoothOffered() { return bt.available(); }

    /** How this phone reaches a device that is not connected: the picker (Android 8+), the paired list (Android 6-7) or none. */
    BluetoothMidiPlan.Way bluetoothWay() { return bt.way(true); }   // the 6+ manifest declares the paired-list permission up to API 25; the plan checks the version

    /** Changes whenever the Bluetooth entries may have changed (the screen rebuilds the Output list then). */
    int bluetoothVersion() { return btVersion; }

    /** The devices the player connected before, newest first. */
    List<BluetoothTexts.Known> bluetoothKnown() {
        return BluetoothTexts.decode(AppPrefs.get(app).getString(Prefs.BT_DEVICES, ""));
    }

    private void rememberBluetooth(String address, String name) {
        String n = name == null ? "" : name.trim();
        if (n.isEmpty()) {   // keep the name known before
            for (BluetoothTexts.Known k : bluetoothKnown()) if (k.address.equalsIgnoreCase(address)) n = k.name;
        }
        List<BluetoothTexts.Known> list = BluetoothTexts.remember(bluetoothKnown(), new BluetoothTexts.Known(address, n));
        AppPrefs.get(app).putString(Prefs.BT_DEVICES, BluetoothTexts.encode(list));
        btVersion++;
    }

    /** The Bluetooth entries at the end of the Output list ("Connect NAME (Bluetooth)" for devices connected before, then the general one). */
    List<String> bluetoothActions() {
        java.util.Set<String> ids = bluetoothListedIds();
        return BluetoothTexts.actions(bluetoothNotConnecting(), ids, bt.available(), bt.bluetoothOn());
    }

    /** The devices connected before, without those Android is connecting now (they have no entry meanwhile). */
    private List<BluetoothTexts.Known> bluetoothNotConnecting() {
        List<BluetoothTexts.Known> known = new java.util.ArrayList<BluetoothTexts.Known>();
        for (BluetoothTexts.Known k : bluetoothKnown()) if (!bt.isConnecting(k.address)) known.add(k);
        return known;
    }

    /** The identities of the Bluetooth devices that are in the Output list now. */
    private java.util.Set<String> bluetoothListedIds() {
        java.util.Set<String> ids = new java.util.HashSet<String>();
        for (String item : OutputChoice.items(bridge.t[PlayerBridge.T_OUTPUT_ITEMS])) {
            String id = catalog.identityOf(catalog.resolveByName(item));
            if (BluetoothMidiPlan.isBluetoothIdentity(id)) ids.add(id);
        }
        return ids;
    }

    /** Bluetooth is fully on (no permission; see {@link BluetoothMidi#bluetoothOn}). */
    boolean bluetoothOn() { return bt.bluetoothOn(); }

    /**
     * the Output list's Bluetooth entries follow Bluetooth being turned on or off (the list is rebuilt and the
     * retries go on). The setting is watched on every version (no permission); the adapter's state broadcast, which needs no
     * permission to receive, tells when the stack is really on (Android 12+ answers STATE_ON only then).
     */
    private void watchBluetoothState() {
        final Runnable changed = new Runnable() {
            @Override public void run() { btVersion++; scheduleBluetoothRetry(); refresh(); }
        };
        try {
            app.getContentResolver().registerContentObserver(android.provider.Settings.Global.getUriFor(android.provider.Settings.Global.BLUETOOTH_ON), false,
                new android.database.ContentObserver(handler) {
                    @Override public void onChange(boolean selfChange) { handler.post(changed); }
                });
            app.registerReceiver(new android.content.BroadcastReceiver() {
                @Override public void onReceive(Context c, android.content.Intent i) { handler.post(changed); }
            }, new android.content.IntentFilter(android.bluetooth.BluetoothAdapter.ACTION_STATE_CHANGED));
        } catch (RuntimeException ignored) {
        }
    }

    // ---- "Pause when headphones are pulled out"
    private android.content.BroadcastReceiver headphonesReceiver;   // registered only while a song plays whose sound comes from this phone

    boolean pauseHeadphones() { return org.midibottleneck.words.HeadphonesPause.on(AppPrefs.get(app).getBool(Prefs.PAUSE_HEADPHONES)); }

    /** True when the sound comes from this phone: a built-in synth or our Synth app is the output. */
    private boolean soundHere() {
        RouteCatalog.Target t = targetAt((int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED]);
        return org.midibottleneck.words.HeadphonesPause.soundHere(t != null && !t.hardware, companionSelected());
    }

    private void watchHeadphones(int state) {
        boolean want = state == PlayerBridge.STATE_PLAYING && soundHere();
        if (want == (headphonesReceiver != null)) return;
        try {
            if (want) {
                android.content.BroadcastReceiver r = new android.content.BroadcastReceiver() {
                    @Override public void onReceive(Context c, Intent i) { headphonesPulledOut(); }
                };
                app.registerReceiver(r, new android.content.IntentFilter(android.media.AudioManager.ACTION_AUDIO_BECOMING_NOISY));
                headphonesReceiver = r;
            } else {
                android.content.BroadcastReceiver r = headphonesReceiver;
                headphonesReceiver = null;
                app.unregisterReceiver(r);
            }
        } catch (RuntimeException ignored) {   // the song plays without the option
        }
    }

    /** Pauses as the Pause button does. */
    private void headphonesPulledOut() {
        bridge.snapshot();
        boolean playing = bridge.n[PlayerBridge.N_STATE] == PlayerBridge.STATE_PLAYING;
        if (org.midibottleneck.words.HeadphonesPause.pausesSong(pauseHeadphones(), soundHere(), playing)) play();
    }

    /** Debug builds (HeadphonesDebugReceiver): does what Android's notice does if the player is listening for it, and says what happened. */
    String debugHeadphonesPulledOut() {
        boolean listening = headphonesReceiver != null;
        long before = bridge.n[PlayerBridge.N_STATE];
        if (listening) headphonesPulledOut();
        return "option=" + pauseHeadphones() + " listening=" + listening + " output=" + selectedText() + " state " + before + " -> " + bridge.n[PlayerBridge.N_STATE];
    }

    /**
     * Android's device search is opening. A device the player is still trying to reach again (it went
     * away while it was the output) is grabbed by that attempt the moment it is switched on, and a connected device no longer
     * shows up in a search; say so in the status line instead of leaving an empty search unexplained. No note otherwise.
     */
    void bluetoothSearchOpening() {
        for (BluetoothTexts.Known k : bluetoothKnown()) {
            if (bt.isRetrying(k.address)) { note(BluetoothTexts.searchWhileRetrying(bt.nameOf(k.address))); return; }
        }
    }

    /** The device behind a "Connect NAME (Bluetooth)" entry, or null. */
    BluetoothTexts.Known bluetoothKnownFor(String entry) {
        java.util.Set<String> ids = bluetoothListedIds();
        BluetoothTexts.Known k = BluetoothTexts.knownFor(entry, bluetoothNotConnecting(), ids);   // of two with one name, not the one connecting now
        return k != null ? k : BluetoothTexts.knownFor(entry, bluetoothKnown(), ids);
    }

    /**
     * Asks Android to connect the device (on a worker; up to 15 seconds). {@code forOutput}: chosen from the Output list, so
     * the device becomes the output once Android lists it (while stopped; during playback the list is read after Stop).
     */
    void connectBluetooth(final String address, final String name, final boolean forOutput) {
        if (bt.isConnecting(address)) {   // a second tap is answered, never silent
            setStatusNote(BluetoothTexts.stillConnecting(name));
            refresh();
            return;
        }
        btVersion++;
        if (forOutput) {
            // the Output box shows the chosen device in amber while it connects. While stopped
            // the output becomes None first (the device is the user's choice; nothing is saved until it is selected), so the
            // box never hides an output that would play; during playback the output in use stays and the box keeps showing it
            // unless it is None (a lost device). A brief tooltip under the box says so.
            bridge.snapshot();
            int state = (int) bridge.n[PlayerBridge.N_STATE];
            boolean stopped = state == PlayerBridge.STATE_STOPPED && playTarget == null;
            if (stopped && bridge.n[PlayerBridge.N_OUTPUT_SELECTED] != 0) selectOutput(0);
            setBluetoothMark(OutputMark.connecting(name), address);
            setTip(OutputMark.connectingTip(name), TIP_CONNECTING_MS);
        }
        setStatusNote(BluetoothTexts.connecting(name));
        refresh();
        BoundedCall.detached("midibn-bt-connect", new Runnable() {
            @Override public void run() {
                final BluetoothLinks.Result r = bt.connect(address, name);
                handler.post(new Runnable() {
                    @Override public void run() { bluetoothConnected(address, name, r, forOutput); }
                });
            }
        });
    }

    private void bluetoothConnected(String address, String name, BluetoothLinks.Result r, boolean forOutput) {
        btVersion++;
        switch (r) {
            case CONNECTED:
            case ALREADY:
                rememberBluetooth(address, name);
                setStatusNote(BluetoothTexts.connected(name));
                if (forOutput) {
                    btWantOutput = BluetoothMidiPlan.identity(address);
                    btWantUntil = android.os.SystemClock.uptimeMillis() + 8000;
                    selectNewBluetooth();
                }
                break;
            case BUSY:   // these two used to show nothing at all
                setStatusNote(BluetoothTexts.stillConnecting(name));
                break;
            case ENDED:
                if (forOutput) endBluetoothMark();
                setStatusNote(BluetoothTexts.connectStopped(name));
                break;
            case BLUETOOTH_OFF:   // Android was not asked; not the device's fault, so no red mark
                if (forOutput) endBluetoothMark();
                setTip(OutputMark.bluetoothOffTip(), TIP_MS);
                setStatusNote(BluetoothTexts.BLUETOOTH_OFF);
                break;
            default:
                if (forOutput) {   // P19-BTUI: the entry turns red, a brief tooltip says what to do (no box: there is no error code)
                    bridge.snapshot();   // red only while the output is None (during playback the output in use stays shown)
                    if (bridge.n[PlayerBridge.N_OUTPUT_SELECTED] == 0) setBluetoothMark(OutputMark.failed(name), address); else btMark = null;
                    setTip(OutputMark.failedTip(name, r), TIP_MS);
                    setStatusNote(OutputMark.failedLine(name, r));
                } else {           // MIDI In (its own dialog): the plain-sentence box as before
                    setStatusNote(null);
                    noticeTitle = BluetoothTexts.CONNECT_FAILED_TITLE;
                    notice = BluetoothTexts.connectFailed(name, r);
                }
                break;
        }
        refresh();
    }

    /** the amber or red entry of a Bluetooth device chosen from the Output list, or null; and its identity ("bt-..."). */
    private OutputMark btMark;
    private String btMarkId = "";

    private void setBluetoothMark(OutputMark mark, String address) {
        btMark = mark;
        btMarkId = BluetoothMidiPlan.identity(address);
    }

    /** The Bluetooth device chosen from the Output list is no longer being connected: the box shows the output in use again. */
    private void endBluetoothMark() {
        if (btMark != null && btMark.kind == OutputMark.Kind.CONNECTING) setTip("", 0);
        btMark = null;
    }

    /** Position in the core's list of the first entry with this Bluetooth identity, or -1. */
    private int positionOfIdentity(String id) {
        String[] items = OutputChoice.items(bridge.t[PlayerBridge.T_OUTPUT_ITEMS]);
        for (int p = 1; p < items.length; p++) if (id.equals(catalog.identityOf(catalog.resolveByName(items[p])))) return p;
        return -1;
    }

    /** The device just connected from the Output list becomes the output as soon as Android lists it (only while stopped). */
    private void selectNewBluetooth() {
        handler.removeCallbacks(btSelectLater);
        String want = btWantOutput;
        if (want == null) return;
        String address = BluetoothMidiPlan.addressOf(want);
        bridge.snapshot();
        if (bridge.n[PlayerBridge.N_STATE] != PlayerBridge.STATE_STOPPED || playTarget != null) {
            btWantOutput = null;   // never switch under a playing song: the list is read again after Stop, like for a USB device
            endBluetoothMark();
            setStatusNote(BluetoothTexts.connectedAfterStop(bt.nameOf(address)));
            refresh();
            return;
        }
        refreshDevicesChecked();
        int p = positionOfIdentity(want);
        if (p <= 0) {
            if (android.os.SystemClock.uptimeMillis() >= btWantUntil) {
                btWantOutput = null;
                endBluetoothMark();
                setStatusNote(BluetoothTexts.connectedNoOutput(bt.nameOf(address)));
                refresh();
            } else {
                handler.postDelayed(btSelectLater, 500);   // Android lists the device a moment after connecting it
            }
            return;
        }
        btWantOutput = null;
        String entry = OutputChoice.items(bridge.t[PlayerBridge.T_OUTPUT_ITEMS])[p];
        rememberBluetooth(address, BluetoothMidiPlan.deviceName(entry));   // the name Android's MIDI service gives it
        selectOutput(p);
        if (autoSelectListener != null) autoSelectListener.run();   // remembered as the user's choice
        setStatusNote(BluetoothTexts.connected(entry));
        refresh();
    }

    /** The address of the selected output when it is a Bluetooth device the player connected (Disconnect is offered), else "". */
    String bluetoothSelectedAddress() {
        int sel = (int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED];
        if (sel <= 0) return "";
        String address = BluetoothMidiPlan.addressOf(catalog.identityOf(targetAt(sel)));
        return !address.isEmpty() && bt.isHeld(address) ? address : "";
    }

    /**
     * Disconnect: the output becomes None (the device gets all-notes-off first, as with any pick) and the connection is
     * closed. Android drops whatever its Bluetooth MIDI service still has queued for the device the moment the
     * last holder lets go, so the connection is kept until the output's close has run (it is queued behind the silence on
     * the opener's worker) plus {@link BluetoothLinks#DRAIN_MS}; at most about 3.5 seconds in all. Never retried from the tap on.
     */
    void disconnectBluetooth() {
        final String address = bluetoothSelectedAddress();
        if (address.isEmpty()) return;
        String name = BluetoothMidiPlan.deviceName(selectedText());
        selectOutput(0);
        if (autoSelectListener != null) autoSelectListener.run();   // remembered as None, like the user's pick of None
        final long token = bt.endSoon(address);
        btVersion++;
        setStatusNote(BluetoothTexts.disconnected(name));
        refresh();
        if (token < 0) return;
        BoundedCall.detached("midibn-bt-end", new Runnable() {
            @Override public void run() {
                opener.drainWorker(OutputOpener.SWITCH_DRAIN_MS);   // the output's close (after its all-notes-off) has run
                try {
                    Thread.sleep(BluetoothLinks.DRAIN_MS);          // Android's Bluetooth MIDI service sends what it still holds
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                }
                handler.post(new Runnable() {
                    @Override public void run() { finishBluetoothEnd(address, token); }
                });
            }
        });
    }

    /** Disconnect's second step (main thread): closes the kept connection unless the device became the output again meanwhile. */
    private void finishBluetoothEnd(String address, long token) {
        bridge.snapshot();
        int sel = (int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED];
        String selected = sel > 0 ? BluetoothMidiPlan.addressOf(catalog.identityOf(targetAt(sel))) : "";
        if (address.equalsIgnoreCase(selected)) {
            bt.cancelEnd(address, token);   // chosen again in the list during the short wait: kept
            return;
        }
        if (bt.finishEnd(address, token)) {
            btVersion++;
            refresh();
        }
    }

    /**
     * A device the player connected went away (switched off, out of range), or Android's attempt to reach it failed. The
     * output's unplug handling shows the red "(unplugged)" entry and takes the device back when it is listed again (by its
     * Bluetooth address); Android does not reconnect a Bluetooth MIDI device by itself, so the player asks again every few
     * seconds for a few minutes (B4). a connect that never got through says so (Android had said "connected").
     */
    private void bluetoothLost(String address, String name, BluetoothLinks.Loss loss) {
        btVersion++;
        if (loss == BluetoothLinks.Loss.NOT_REACHED) {
            btNotReachedNote = BluetoothTexts.notReached(name, bluetoothWanted(address));
            btNotReachedAt = android.os.SystemClock.uptimeMillis();
            setStatusNote(btNotReachedNote);
            // the output (or the device being connected for it) never got through: its entry turns red, "(not
            // connected)", with the brief tooltip of a failed connection (shown once the output is None, as for any lost output)
            String id = BluetoothMidiPlan.identity(address);
            OutputReturn awaited = unplugWait.awaited();
            boolean forOutput = selectedId != null && selectedId.hardware.equals(id) || awaited != null && awaited.hardware.equals(id)
                || btMark != null && btMarkId.equals(id);
            if (forOutput) {
                setBluetoothMark(OutputMark.failed(name), address);
                setTip(OutputMark.notReachedTip(name), TIP_MS);
            }
        }
        refresh();
        scheduleBluetoothRetry();
    }

    private String btNotReachedNote;   // the last "did not answer" note, kept a moment for the output's unplug note (main thread)
    private long btNotReachedAt;

    /** True while the player still wants the device: the output waits for it (or still is it), or MIDI In is on (retries go on). */
    private boolean bluetoothWanted(String address) {
        String id = BluetoothMidiPlan.identity(address);
        OutputReturn awaited = unplugWait.awaited();
        boolean outputWaits = awaited != null && awaited.hardware.equals(id)
            || selectedId != null && selectedId.hardware.equals(id);   // still the output (the core has not seen the loss yet)
        return outputWaits || bridge.liveOn();
    }

    private final Runnable btRetryTick = new Runnable() {
        @Override public void run() { bluetoothRetryTick(); }
    };

    private void scheduleBluetoothRetry() {
        handler.removeCallbacks(btRetryTick);
        if (bt.anyRetrying()) handler.postDelayed(btRetryTick, 1000);
    }

    /**
     * Once a second while a lost device is retried: retries only while the player still wants the device (the output waits
     * for it, or MIDI In is on) and while the app is in front or playing; otherwise the connection is let go quietly.
     */
    private void bluetoothRetryTick() {
        for (String a : bt.givenUp()) {
            btVersion++;
            setStatusNote(BluetoothTexts.gaveUp(bt.nameOf(a)));
        }
        bridge.snapshot();
        int state = (int) bridge.n[PlayerBridge.N_STATE];
        boolean playing = state == PlayerBridge.STATE_PLAYING || state == PlayerBridge.STATE_PAUSED;
        boolean inFront = startedActivities > 0;
        for (final String address : bt.retriesDue()) {
            if (!bluetoothWanted(address)) {   // nobody wants it any more (another output was chosen): no more retries
                bt.disconnect(address);
                btVersion++;
                continue;
            }
            if (!inFront && !playing) continue;   // the app is in the background and idle: wait (the time limit still runs)
            if (!bt.bluetoothOn()) continue;      // Bluetooth is off: no retry now (not a failure; the 3-minute window runs on)
            final String name = bt.nameOf(address);
            BoundedCall.detached("midibn-bt-retry", new Runnable() {
                @Override public void run() {
                    final BluetoothLinks.Result r = bt.connect(address, name);
                    handler.post(new Runnable() {
                        @Override public void run() {
                            if (r == BluetoothLinks.Result.CONNECTED || r == BluetoothLinks.Result.ALREADY) {
                                btVersion++;   // the device is listed again in a moment; the unplug handling takes it back
                                refresh();
                            } else if (r != BluetoothLinks.Result.BUSY && r != BluetoothLinks.Result.BLUETOOTH_OFF) {   // Bluetooth off = skipped, not failed; due again next second
                                bt.retryFailed(address);
                            }
                        }
                    });
                }
            });
        }
        refresh();
        scheduleBluetoothRetry();
    }

    /** A short note in the status line (about 10 seconds). */
    void note(String text) {
        setStatusNote(text);
        refresh();
    }

    /** the option "Show individual MIDIBottleneck Synth ports" was changed: the output list is read again (once stopped, like any change). */
    void bassPortsOptionChanged() { devicesChanged(); }

    /**
     * True when the selected output is a real USB device reached through Android's MIDI service (not the direct USB route):
     * the one case where the hint "choose the direct USB entry" makes sense. A virtual app device (BASSMIDI Synth) or a
     * Bluetooth device has no direct entry.
     */
    boolean serviceRouteSelected() {
        RouteCatalog.Target t = targetAt((int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED]);
        return t != null && t.hardware && !catalog.isDirectUsb(t.route) && catalog.isUsbDevice(t);
    }

    /** The names of the direct USB entries of the output list (empty when this phone has no such route). */
    private java.util.List<String> usbNames() {
        java.util.List<String> names = new java.util.ArrayList<String>();
        for (int r = 0; r < catalog.routeCount(); r++) {
            if (catalog.isDirectUsb(r)) names.addAll(java.util.Arrays.asList(catalog.list(r)));
        }
        return names;
    }

    /** The remembered-output logic hears when a plugged-in device became the output by itself (it replaces a pending remembered entry). */
    void setAutoSelectListener(Runnable listener) { this.autoSelectListener = listener; }

    /**
     * USB synth auto-select: when a USB MIDI device has just been plugged in, the output becomes the "(direct USB)"
     * entry of that device (never its entry of Android's MIDI service). Only while the player is stopped (no file loaded,
     * or stopped), never during playback or pause, and not while a Play waits for an output. The entry is listed as soon
     * as the device is attached (listing needs no permission); the permission is asked only at Play or at a pick.
     */
    private void autoSelectNewUsb() {
        java.util.List<String> now = usbNames();
        String added = null;
        for (String name : now) if (!knownUsb.contains(name)) added = name;
        knownUsb = now;
        if (added == null) return;
        // while an unplugged output is waited for (the red entry), only its return or a pick of the user ends
        // the waiting: a plugged-in device does not take over (nor the direct entry of an awaited device that was used through
        // Android's MIDI service; its own entry is taken back by returnToDevice).
        if (unplugWait.awaited() != null) return;
        bridge.snapshot();
        if (bridge.n[PlayerBridge.N_STATE] != PlayerBridge.STATE_STOPPED) return;   // never during playback or pause
        if (playTarget != null) return;                                              // the user pressed Play: do not switch under them
        refreshDevicesChecked();   // the core reads the list again, so the new entry has a position
        int p = corePosition(added);   // the entry of the device just plugged in, found by its text in the core's list
        if (p <= 0 || !added.endsWith("(direct USB)")) return;   // only the direct USB entry, never a service entry of the same name
        missingAtStart = "";
        noteChosen(p);   // the user just plugged this device in
        bridge.selectOutput(p);
        refresh();
        if (autoSelectListener != null) autoSelectListener.run();
    }

    // ---- MIDI In (post-2.0): the input devices; the ticked names are remembered, "on" never is
    private MidiInputHub inputHub;
    private static final String MIDI_IN_PREFS = "midi-in", MIDI_IN_NAMES = "names";

    private void restoreMidiIn() {
        if (!bridge.liveAvailable()) return;
        try {
            java.util.List<String> remembered = MidiInModel.parseRemembered(app.getSharedPreferences(MIDI_IN_PREFS, Context.MODE_PRIVATE).getString(MIDI_IN_NAMES, ""));
            if (remembered.isEmpty()) return;
            for (int index : MidiInModel.toTick(bridge.liveItems(), remembered)) bridge.liveToggle(index);
        } catch (RuntimeException ignored) { }
    }

    // ---- Low latency while playing live: the switch in the MIDI In panel; remembered, off until the user turns it on
    private static final String MIDI_IN_LOW_LATENCY = "lowLatency";
    private volatile int lowLatencySwitch = -1;   // -1 = not read yet

    /** The switch "Low latency while playing live" (off by default; remembered). */
    boolean lowLatencyOn() {
        if (lowLatencySwitch < 0) {
            boolean on = false;
            try { on = app.getSharedPreferences(MIDI_IN_PREFS, Context.MODE_PRIVATE).getBoolean(MIDI_IN_LOW_LATENCY, false); } catch (RuntimeException ignored) { }
            lowLatencySwitch = on ? 1 : 0;
        }
        return lowLatencySwitch == 1;
    }

    void setLowLatency(boolean on) {
        lowLatencySwitch = on ? 1 : 0;
        try { app.getSharedPreferences(MIDI_IN_PREFS, Context.MODE_PRIVATE).edit().putBoolean(MIDI_IN_LOW_LATENCY, on).apply(); } catch (RuntimeException ignored) { }
        refresh();
    }

    // step 1.9: "Smaller sound queue while playing live" (ON by default since the user's answer 13 of 2026-11-03; remembered; only has an effect while the
    // low-latency values are in force and the output is AAudio)
    private static final String MIDI_IN_SMALL_QUEUE = "smallLiveQueue";
    private volatile int smallQueueSwitch = -1;

    boolean smallLiveQueueOn() {
        if (smallQueueSwitch < 0) {
            boolean on = true;
            try { on = app.getSharedPreferences(MIDI_IN_PREFS, Context.MODE_PRIVATE).getBoolean(MIDI_IN_SMALL_QUEUE, true); } catch (RuntimeException ignored) { }
            smallQueueSwitch = on ? 1 : 0;
        }
        return smallQueueSwitch == 1;
    }

    void setSmallLiveQueue(boolean on) {
        smallQueueSwitch = on ? 1 : 0;
        try { app.getSharedPreferences(MIDI_IN_PREFS, Context.MODE_PRIVATE).edit().putBoolean(MIDI_IN_SMALL_QUEUE, on).apply(); } catch (RuntimeException ignored) { }
        refresh();
    }

    // ---- "Live notes skip the song's queue" (on by default; remembered in the "midi-in" store; applied to the built-in synth at every refresh, so at start and after every change)
    private final LiveSkipsQueue liveSkips = new LiveSkipsQueue(new LiveSkipsQueue.Store() {
        @Override public boolean read(boolean fallback) {
            try { return app.getSharedPreferences(MIDI_IN_PREFS, Context.MODE_PRIVATE).getBoolean(LiveSkipsQueue.KEY, fallback); } catch (RuntimeException e) { return fallback; }
        }
        @Override public void write(boolean value) {
            try { app.getSharedPreferences(MIDI_IN_PREFS, Context.MODE_PRIVATE).edit().putBoolean(LiveSkipsQueue.KEY, value).apply(); } catch (RuntimeException ignored) { }
        }
    }, new LiveSkipsQueue.Synth() {
        @Override public void setLiveSkipsQueue(boolean skip) { SynthMidiRoute.setLiveSkipsQueue(skip); }
    }, new LiveSkipsQueue.Engine() {   // off = MIDI In shares the song's engine (as on the desktop)
        @Override public void setLiveSkipsQueue(boolean skip) { bridge.setLiveSkipsQueue(skip); }
    });

    boolean liveSkipsQueueOn() { return liveSkips.on(); }

    void setLiveSkipsQueue(boolean on) { liveSkips.set(on); refresh(); }

    /** True while the output is the built-in synth (the only output with a separate queue for live notes). */
    boolean builtInSynthOutput() {
        try {
            int sel = (int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED];
            String[] items = OutputChoice.items(bridge.t[PlayerBridge.T_OUTPUT_ITEMS]);
            return sel > 0 && sel < items.length && SynthTab.kindFor(items[sel]) == SynthTab.SONIVOX;
        } catch (RuntimeException e) { return false; }
    }

    /** True while the synth runs on the low-latency values (switch on, MIDI In on, built-in synth is the output). */
    boolean lowLatencyActive() { return SynthRestore.lowLatency().active(); }

    /** the Mode in force for the built-in synth now: 1 = Low delay with effects, 2 = Lowest delay, no FX. */
    int liveMode() {
        int[] st = org.midibottleneck.core.route.SynthMidiRoute.settings();
        int sdk = android.os.Build.VERSION.SDK_INT;
        return SynthTab.effectiveMode(st.length > 9 ? st[9] : 0, SynthTab.effectiveOutput(st[7], sdk));
    }

    /** Puts the synth in step with the switch, MIDI In and the output; cheap, called at every refresh. */
    private String llItemsText;
    private String[] llItems;

    private void updateLowLatency() {
        try {
            int sel = (int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED];
            final String itemsText = bridge.t[PlayerBridge.T_OUTPUT_ITEMS];
            if (llItemsText == null || !llItemsText.equals(itemsText)) { llItemsText = itemsText; llItems = OutputChoice.items(itemsText); }   // split only when the list changed
            String[] items = llItems;
            boolean builtIn = sel > 0 && sel < items.length && SynthTab.kindFor(items[sel]) == SynthTab.SONIVOX;
            SynthRestore.lowLatency().update(lowLatencyOn(), bridge.liveOn(), builtIn, smallLiveQueueOn());
            liveSkips.apply();   //
        } catch (RuntimeException ignored) { }
    }

    // ---- turning MIDI In on without ever waiting for Android
    private boolean midiInOpening;
    private boolean midiInStopWanted;   // the notification's Stop came while the inputs were being opened
    private String midiInProblem = "";

    /** True while the output and the inputs are being opened for a MIDI In switch-on (the switch shows "opening"). */
    boolean midiInOpening() { return midiInOpening; }

    /** The plain sentence of the last failed switch-on ("" = none); the dialog shows it under the switch. */
    String midiInProblem() { return midiInProblem; }

    /** True when a ticked input is the same physical device as the direct USB output entry {@code t} (the one-route-at-a-time rule). */
    private boolean inputIsOutputDevice(RouteCatalog.Target t) {
        if (t == null || inputHub == null || !catalog.isDirectUsb(t.route)) return false;
        String outKey = MidiInModel.usbKeyOf(catalog.identityOf(t));
        for (String in : MidiInModel.tickedNames(bridge.liveItems())) {
            if (inputHub.isDirect(in)) continue;   // a "(direct USB)" input shares the output's connection: nothing to release
            if (MidiInModel.sameDevice(in, inputHub.usbKey(in), t.name, outKey)) return true;
        }
        return false;
    }

    /**
     * Turns MIDI In on. Android is never called on this thread and the core is called only when everything it needs is
     * open: (1) the output is opened on the output worker (the core would otherwise answer "the output is still opening"
     * and fail), (2) the ticked inputs are opened by {@link MidiInPrep} (3 s limit per Android call), (3) the core turns
     * on and finds both ready. A failure shows a plain sentence with Details and leaves the switch off. The rule for a USB
     * cable used both ways: one device is open through one route at a time; the direct USB output of a device that is also
     * a ticked input is released first (output None) because the system's MIDI service cannot reach a device our app has
     * claimed. {@code done} runs on the main thread when the switch-on has finished, failed or not.
     */
    void midiInTurnOn(final Runnable done) {
        if (midiInOpening) return;
        bridge.snapshot();
        final List<String> names = MidiInModel.tickedNames(bridge.liveItems());
        midiInProblem = "";
        if (names.isEmpty() || inputHub == null) {   // the core explains "tick at least one input"
            bridge.liveSetOn(true);
            refresh();
            if (done != null) done.run();
            return;
        }
        midiInOpening = true;
        midiInStopWanted = false;
        final int state = (int) bridge.n[PlayerBridge.N_STATE];
        final RouteCatalog.Target target = targetAt((int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED]);
        final boolean releaseOutput = inputIsOutputDevice(target);
        releasedForMidiIn = null;
        if (releaseOutput) {
            bridge.selectOutput(0);   // the output becomes None (the core closes the device); the remembered choice is not changed
            releasedForMidiIn = target.name;   // given back if the switch-on fails (midiInFailed)
            setStatusNote(target.name + " was released so MIDI In can use the same device; the output is None");
        }
        final RouteCatalog.Target needOpen = (!releaseOutput && target != null && state == PlayerBridge.STATE_STOPPED && !opener.isReady(target)) ? target : null;
        refresh();
        final Runnable inputs = new Runnable() {
            @Override public void run() {
                BoundedCall.detached("midibn-midi-in-start", new Runnable() {
                    @Override public void run() {
                        if (releaseOutput) opener.drainWorker(4000);   // the release (releaseInterface + close) has finished before an input of that device is opened
                        inputHub.prepare(names, new MidiInPrep.Done() {
                            @Override public void done() {
                                handler.post(new Runnable() {
                                    @Override public void run() { midiInInputsReady(names, done); }
                                });
                            }
                        });
                    }
                });
            }
        };
        if (needOpen == null) { inputs.run(); return; }
        opener.request(needOpen, new OutputOpener.Callback() {
            @Override public void onOpened(RouteCatalog.Target t, final String problem) {
                handler.post(new Runnable() {
                    @Override public void run() {
                        if (problem == null) { inputs.run(); return; }
                        if (RouteCatalog.NOT_WANTED.equals(problem)) { midiInFailed("The output was changed while MIDI In was starting. Turn MIDI In on again.", done); return; }
                        midiInFailed(problem.equals(RouteCatalog.PERMISSION_PENDING) ? OutputOpener.notAllowedYet(needOpen.name) : problem, done);
                    }
                });
            }
        });
    }

    private void midiInInputsReady(List<String> names, Runnable done) {
        if (midiInStopWanted) {   // stopped meanwhile: MIDI In stays off, without a message
            midiInOpening = false;
            giveBackReleasedOutput();
            inputHub.prep().releaseIdle();
            refresh();
            if (done != null) done.run();
            return;
        }
        for (String n : names) {
            String problem = inputHub.prep().problemOf(n);
            if (problem != null) { midiInFailed(problem, done); return; }
        }
        midiInOpening = false;
        bridge.liveSetOn(true);   // finds the output and the inputs ready: returns at once
        if (bridge.liveOn()) releasedForMidiIn = null;   // MIDI In uses the device now; the output stays None as the status line says
        else giveBackReleasedOutput();                    // the core refused (its own message explains why)
        refresh();
        if (done != null) done.run();
    }

    /** the output released for a MIDI In switch-on that did not happen becomes the output again. */
    private void giveBackReleasedOutput() {
        String released = releasedForMidiIn;
        releasedForMidiIn = null;
        if (released == null) return;
        bridge.snapshot();
        int p = corePosition(released);   // by its text in the core's list, never by position
        if (p > 0 && (int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED] == 0) {
            bridge.selectOutput(p);
            setStatusNote("MIDI In could not be turned on, so " + released + " is the output again");
        }
    }

    /** The output entry released to None for a MIDI In switch-on (the same USB device both ways), until it ends; else null. */
    private String releasedForMidiIn;

    private void midiInFailed(String problem, Runnable done) {
        midiInOpening = false;
        if (problem == null || problem.trim().isEmpty()) problem = MidiInPrep.withReason(null, "MIDI In");   // never an empty box
        midiInProblem = problem;
        notice = problem;
        noticeTitle = "Unable to turn on MIDI In";
        if (inputHub != null) inputHub.prep().releaseIdle();
        // (bug of prompt 015: "a failed MIDI In open sets the output to None"): the output that was released only
        // so MIDI In could use the same USB device is chosen again.
        giveBackReleasedOutput();
        refresh();
        if (done != null) done.run();
    }

    /** MIDI In is turned off or an input ticked/unticked while it runs: the core turns it off and the caller turns it on again through {@link #midiInTurnOn}. */
    void midiInTurnOff() {
        bridge.liveSetOn(false);
        if (inputHub != null) inputHub.prep().releaseIdle();
        refresh();
    }

    /** The user ticked or unticked an input: remember the names (one per line; devices not plugged in now stay remembered). */
    void rememberMidiInDevice(String name, boolean ticked) {
        try {
            android.content.SharedPreferences p = app.getSharedPreferences(MIDI_IN_PREFS, Context.MODE_PRIVATE);
            java.util.Set<String> now = MidiInModel.remember(MidiInModel.parseRemembered(p.getString(MIDI_IN_NAMES, "")), name, ticked);
            p.edit().putString(MIDI_IN_NAMES, MidiInModel.joinRemembered(now)).apply();
        } catch (RuntimeException ignored) { }
    }

    private PlayerBridge newBridge() {
        if (inputHub == null) { MidiInputHub h = new MidiInputHub(app); if (h.available()) inputHub = h; }
        final Runnable wakeWork = new Runnable() {
            @Override public void run() {
                wakePosted.set(false);   // a wake that arrives from here on posts again; those before it are served by this run
                bridge.pump();
                refresh();
            }
        };
        return new PlayerBridge(opener.forBridge(), inputHub, new PlayerBridge.WakeListener() {
            @Override public void onWake() {
                // Any thread. One posted wake at a time: wakes that arrive while one waits are served by it, so a busy main
                // thread never collects a pile of pump-and-refresh runs.
                if (wakePosted.compareAndSet(false, true)) handler.post(wakeWork);
            }
        });
    }

    PlayerBridge bridge() { return bridge; }

    /**
     * the ONE pacer of the process (the adaptive refresh rule, PlayerBridge.RefreshPacing, over the shared C++
     * adapter). The main screen and every other live screen (LiveFrames) take it from here, so the cost of whichever screen
     * is in front is counted against one budget. Source: project decision of 12-07 Main thread only.
     */
    private PlayerBridge.RefreshPacing pacer;
    PlayerBridge.RefreshPacing pacer() {
        if (pacer == null) {
            pacer = new PlayerBridge.RefreshPacing(Runtime.getRuntime().availableProcessors(), screenHz());
            // the screen may change its rate while the app runs (a battery saver, the phone's own setting)
            final android.hardware.display.DisplayManager displays = (android.hardware.display.DisplayManager) app.getSystemService(Context.DISPLAY_SERVICE);
            if (displays != null) displays.registerDisplayListener(new android.hardware.display.DisplayManager.DisplayListener() {
                @Override public void onDisplayAdded(int id) { }
                @Override public void onDisplayRemoved(int id) { }
                @Override public void onDisplayChanged(int id) { if (id == android.view.Display.DEFAULT_DISPLAY) pacer.displayHz(screenHz()); }
            }, new android.os.Handler(android.os.Looper.getMainLooper()));
            pacer.setThreadTimes(LiveFrames.threadTimes());
        }
        return pacer;
    }

    private float screenHz() {
        try { return ((android.view.WindowManager) app.getSystemService(Context.WINDOW_SERVICE)).getDefaultDisplay().getRefreshRate(); }
        catch (RuntimeException e) { return 60f; }
    }

    void setScreen(Runnable redraw) { this.screen = redraw; }

    private boolean pumpingFirst;
    private long lastStatLogMs;

    /**
     * With the write trace on (the marker file files/route-trace.on), one line a second for the measuring script:
     * {@code adb logcat -s MIDIBN-stats}. The statistics cells as the screen shows them, plus the USB "Messages per
     * transfer" figures. Reading the screen with uiautomator fails while the player plays, this does not.
     */
    private void logStatsLine() {
        long now = android.os.SystemClock.elapsedRealtime();
        if (now - lastStatLogMs < 1000) return;
        lastStatLogMs = now;
        org.midibottleneck.core.route.UsbSendStats u = org.midibottleneck.core.route.UsbMidiRoute.statistics();
        String[] t = bridge.t;
        android.util.Log.i("MIDIBN-stats", "playback=" + t[PlayerBridge.T_STAT_PLAYBACK] + " | timeline=" + t[PlayerBridge.T_STAT_TIMELINE]
            + " | queue=" + t[PlayerBridge.T_STAT_QUEUE] + " | sent=" + t[PlayerBridge.T_STAT_EVENTS] + " | rate=" + t[PlayerBridge.T_STAT_OUTPUT_RATE]
            + " | speed=" + t[PlayerBridge.T_STAT_SPEED] + " | lag=" + t[PlayerBridge.T_STAT_LAG] + " | maxrate=" + t[PlayerBridge.T_STAT_MAX_RATE]
            + " | pertransfer=" + (u == null ? "" : org.midibottleneck.core.route.UsbSendStats.format(u.recent) + "/" + org.midibottleneck.core.route.UsbSendStats.format(u.overall))
            + " | state=" + bridge.n[PlayerBridge.N_STATE]);
    }

    private long lastEvbufLogMs;

    /**
     * Debug build only: once a second one line with the synth event buffer figures, for the phone measurements
     * ({@code adb logcat -s MIDIBN-evbuf}). Fields: size, waiting now, most waiting, accepted, handed on, dropped because full,
     * waited 2 s, other refusals, player waits (count), total wait in microseconds, longest wait in microseconds, playback speed text.
     */
    private void logEventBufferLine() {
        if ((app.getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) == 0) return;
        long now = android.os.SystemClock.elapsedRealtime();
        if (now - lastEvbufLogMs < 1000) return;
        lastEvbufLogMs = now;
        long[] st = SynthMidiRoute.statistics();
        if (st == null) return;
        final int ev = SynthMidiRoute.STAT_EVBUF_SIZE;
        android.util.Log.i("MIDIBN-evbuf", "size=" + st[ev] + " fill=" + st[ev + 1] + " peak=" + st[ev + 2] + " accepted=" + st[ev + 3]
            + " handedOn=" + st[ev + 10] + " droppedFull=" + st[ev + 7] + " waited2s=" + st[ev + 8] + " other=" + st[ev + 9]
            + " waits=" + st[ev + 4] + " waitUs=" + st[ev + 5] + " waitMaxUs=" + st[ev + 6]
            + " speed=" + bridge.t[PlayerBridge.T_STAT_SPEED] + " timeline=" + bridge.t[PlayerBridge.T_STAT_TIMELINE]);
    }

    /** Takes one snapshot, keeps the foreground service in step with the state, and redraws the screen. */
    void refresh() {
        bridge.snapshot();
        int state = (int) bridge.n[PlayerBridge.N_STATE];
        opener.setOutputBusy(state == PlayerBridge.STATE_PLAYING || state == PlayerBridge.STATE_PAUSED || bridge.liveOn());   // a late open never replaces the output in use
        // the engine stops on the failed send of an unplugged device and queues the failure for the core's pump. A
        // device list read before the pump has looked at that failure would turn the output into None first, and the failure
        // would then be reported as an error instead of carrying on quietly (DD-220). So the pump goes first.
        if (pendingRescan && deviceSelected && state == PlayerBridge.STATE_STOPPED && !pumpingFirst) {
            pumpingFirst = true;
            try {
                bridge.pump();
                bridge.snapshot();
                state = (int) bridge.n[PlayerBridge.N_STATE];
            } finally {
                pumpingFirst = false;
            }
        }
        // the synths' figures and the level meters start again with the player's own, before any page shows them
        if (SynthTabView.RESET.restarted(bridge.n[PlayerBridge.N_STAT_RESTARTS])) { SynthTabView.resetStatistics(); ClipMeterView.resetPeaks(); }
        if (traceOn) logStatsLine();
        logEventBufferLine();
        if (traceOn && lastState > 0 && state == PlayerBridge.STATE_STOPPED) {
            BoundedCall.detached("midibn-trace-dump", new Runnable() {   // off the main thread: up to 4096 log lines
                @Override public void run() { RouteTraceLog.dump("playback ended"); }
            });
        }
        lastState = state;
        noteSelectedIdentity();
        // a Bluetooth entry left over while another output is in use (not being connected, not this device) goes
        if (btMark != null && bridge.n[PlayerBridge.N_OUTPUT_SELECTED] > 0 && btWantOutput == null
                && (selectedId == null || !btMarkId.equals(selectedId.hardware)) && !bt.isConnecting(BluetoothMidiPlan.addressOf(btMarkId))) {
            btMark = null;
        }
        // Stop and the end of the song no longer end the waiting (the red entry stays, so Play without
        // changing anything uses the device once it is back); another selected output does.
        if (unplugWait.awaited() != null && bridge.n[PlayerBridge.N_OUTPUT_SELECTED] > 0) unplugWait.end();
        if (pendingRescan && unplugWait.awaited() != null && bridge.n[PlayerBridge.N_OUTPUT_SELECTED] == 0
                && (state == PlayerBridge.STATE_PLAYING || state == PlayerBridge.STATE_PAUSED)) {
            pendingRescan = false;
            refreshDevicesChecked();   // allowed on None while playing (the Android core): a device that came back is in the list
            handler.post(new Runnable() {
                @Override public void run() { returnToDevice(); }
            });
        }
        if (pendingRescan && bridge.n[PlayerBridge.N_STATE] == PlayerBridge.STATE_STOPPED) {
            pendingRescan = false;
            final boolean hadDevice = deviceSelected;   // read at the previous refresh, before the lists changed
            refreshDevicesChecked();   // a vanished output becomes None (quietly on Android), the file and options stay
            bridge.snapshot();
            if (hadDevice && bridge.n[PlayerBridge.N_OUTPUT_SELECTED] == 0) {
                unplugWait.unplugged(selectedId);   // P18-ANDUNPLUG3: unplugged while stopped: waited for too (identity read before this rescan)
                outputLost(null);   // a short line and a brief tooltip, no dialog
            }
            if (unplugWait.awaited() != null && bridge.n[PlayerBridge.N_OUTPUT_SELECTED] == 0) {
                handler.post(new Runnable() {   // the same return as while playing: the device may be listed again now
                    @Override public void run() { returnToDevice(); }
                });
            }
        }
        deviceSelected = bridge.n[PlayerBridge.N_OUTPUT_SELECTED] > 0;
        updateLowLatency();
        updateCompanion(state);
        updateService();
        watchHeadphones(state);
        keepMidiIn(state);
        // Idle in the background: let go of the MIDI device so other apps can use it. The next Play (or a pick) opens it again.
        // never while MIDI In is on or opening: MIDI In plays through that device. (Releasing it was the start of
        // the "No MIDI output device is open" state when the user switched to the companion app with MIDI In on.)
        if (everStarted && startedActivities == 0 && !configChange && !bridge.liveOn() && !midiInOpening
                && flow.onBackground((int) bridge.n[PlayerBridge.N_STATE], serviceRunning, playTarget != null)) {
            opener.closeHardwareAsync();
        }
        if (screen != null) screen.run();
    }

    // ---- the BASSMIDI Synth companion's status: read while it is the output; BUSY holds the player's sending
    private CompanionStatusReader companion;

    /** True when the selected output is the BASSMIDI Synth companion (by the entry's text, as every output is). */
    boolean companionSelected() { return selectedText().contains(CompanionStatusReader.OUTPUT_NAME); }

    private void updateCompanion(int state) {
        // read only while a screen is shown or playback runs: an idle app in the background lets go of the device
        boolean active = companionSelected() && (startedActivities > 0 || serviceRunning || !everStarted);
        if (!active && companion == null) return;
        if (companion == null) {
            companion = new CompanionStatusReader(app);
            // The synth says READY (a soundfont finished loading, it restarted, or we just connected to a ready one): send the instrument state again.
            companion.setReadyListener(new Runnable() {
                @Override public void run() { if (bridge != null && companionSelected()) bridge.outputReady(); }
            });
        }
        companion.update(active);
        if (state != PlayerBridge.STATE_PLAYING) companion.releaseHold();   // Stop, Pause and the end of the song end a hold at once
    }

    /** The figures of the BASSMIDI Synth for the Live tab, or null when the synth is not the output. */
    /** The same figures laid out for the synth tab; an empty "no status" model when the synth is not the output. */
    SynthTabModel companionTabModel() {
        updateCompanion((int) bridge.n[PlayerBridge.N_STATE]);
        return companion != null && companion.wanted() ? companion.tabModel() : SynthTabText.bass(null);
    }

    /** Every figure the BASSMIDI Synth app reports, or null when the synth is not the output. */
    CompanionSynthModel companionSynthModel() {
        updateCompanion((int) bridge.n[PlayerBridge.N_STATE]);
        return companion != null && companion.wanted() ? companion.synthModel() : null;
    }

    SynthStatsText.Model companionModel() {
        updateCompanion((int) bridge.n[PlayerBridge.N_STATE]);   // (the 2 s hold rule runs with the screen; the reopen and retry rules run on the status worker thread)
        return companion != null && companion.wanted() ? companion.model() : null;
    }

    /**
     * when the output device goes away under a running MIDI In (released, dropped by Android's MIDI service,
     * taken by another app) the player opens it again and starts MIDI In afresh, or turns MIDI In off with the reason after a
     * few tries. The switch then shows what is really going on instead of staying on while nothing plays.
     */
    private final MidiInKeeper keeper = new MidiInKeeper();

    /** The user turned MIDI In on or off, or ticked an input: the reconnect count starts again. */
    void midiInUserAction() { keeper.reset(); }

    private void keepMidiIn(int state) {
        RouteCatalog.Target t = targetAt((int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED]);
        boolean device = t != null && t.hardware;
        boolean ready = device && opener.isReady(t);
        MidiInKeeper.Step step = keeper.onRefresh(bridge.liveOn(), midiInOpening, state == PlayerBridge.STATE_STOPPED, device, ready,
            android.os.SystemClock.elapsedRealtime());
        if (step == MidiInKeeper.Step.RECONNECT) {
            android.util.Log.i("midibn-reconnect", "MIDI In is on but the output \"" + t.name + "\" is not open: opening it again (attempt " + keeper.attempts() + ")");
            midiInTurnOff();
            midiInTurnOn(null);
            setStatusNote("the MIDI output was lost; reconnecting MIDI In");
        } else if (step == MidiInKeeper.Step.GIVE_UP) {
            android.util.Log.w("midibn-reconnect", "giving up after " + MidiInKeeper.MAX_ATTEMPTS + " attempts");
            midiInTurnOff();
            midiInFailed(MidiInKeeper.GAVE_UP, null);
        }
    }

    private void updateService() {
        final int state = (int) bridge.n[PlayerBridge.N_STATE];
        // MIDI In keeps the app in the foreground state too, so the live input is not cut when the user opens another app
        final boolean wanted = state == PlayerBridge.STATE_PLAYING || state == PlayerBridge.STATE_PAUSED || bridge.liveOn();
        // a stop asked for before the service has reached the foreground is left to the service (ServiceGate):
        // stopping it earlier crashes the app on Android 8 and later (Play on a song already at its end).
        ServiceGate.Do step = serviceGate.onWanted(wanted);
        if (step == ServiceGate.Do.START) {
            Intent intent = new Intent(app, PlayerService.class);
            try {
                if (Build.VERSION.SDK_INT >= 26) app.startForegroundService(intent); else app.startService(intent);
                serviceGate.startSent();
            } catch (RuntimeException e) {
                // not allowed right now (app in the background): playback still runs; the next refresh tries again
            }
        } else if (step == ServiceGate.Do.STOP) {
            app.stopService(new Intent(app, PlayerService.class));
        }
        serviceRunning = serviceGate.active();
        if (serviceRunning) {
            boolean liveOnly = state != PlayerBridge.STATE_PLAYING && state != PlayerBridge.STATE_PAUSED;
            PlayerService.update(liveOnly ? "MIDI In" : bridge.t[PlayerBridge.T_FILE], liveOnly ? "MIDI In is on" : bridge.t[PlayerBridge.T_STATE]);
        }
    }

    /** Opens a file chosen with ACTION_OPEN_DOCUMENT: read through a descriptor, no path. Null on success, else a message. */
    String openUri(Uri uri) {
        ContentResolver resolver = app.getContentResolver();
        String name = "MIDI file";
        if ("file".equals(uri.getScheme()) && uri.getLastPathSegment() != null) name = uri.getLastPathSegment();   // a path from the player's own picker
        Cursor cursor = null;
        try {
            cursor = resolver.query(uri, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null);
            if (cursor != null && cursor.moveToFirst() && !cursor.isNull(0)) name = cursor.getString(0);
        } catch (RuntimeException ignored) {
        } finally {
            if (cursor != null) cursor.close();
        }
        try {
            ParcelFileDescriptor pfd = resolver.openFileDescriptor(uri, "r");
            if (pfd == null) return "The file could not be opened.";
            lastUri = uri;
            bridge.openFile(pfd.detachFd(), name);   // the bridge owns the descriptor now
        } catch (java.io.FileNotFoundException e) {
            return "The file could not be opened: " + e.getMessage();
        } catch (SecurityException e) {
            return "No permission to read the file.";
        } catch (RuntimeException e) {   // Android passes on an exception thrown inside the app that provides the file
            return "The file could not be opened: the app it comes from reported an error.";
        }
        refresh();
        return null;
    }

    /**
     * loads another song of the loaded file ({@link SongListDialog}). Null on success, else a message; the present song
     * stays loaded then. A file streamed by an online provider can be read only once, so it is asked for again first.
     */
    String openListedSong(int index, String name) {
        if (!PagesModel.isListedSong(bridge.listedSongs(), index, name)) return "Another file was loaded meanwhile.";
        if (bridge.songFileIsStream()) {
            try {
                ParcelFileDescriptor pfd = lastUri == null ? null : app.getContentResolver().openFileDescriptor(lastUri, "r");
                if (pfd == null) return "The file could not be opened again.";
                bridge.renewSongFile(pfd.detachFd());
            } catch (java.io.FileNotFoundException e) {
                return "The file could not be opened again: " + e.getMessage();
            } catch (SecurityException e) {
                return "No permission to read the file again. Open it once more.";
            } catch (RuntimeException e) {   // as in openUri
                return "The file could not be opened again: the app it comes from reported an error.";
            }
        }
        bridge.openListedSong(index);
        refresh();
        return null;
    }

    /**
     * Lists the output devices again while stopped. The controller keeps the loaded file and every option; the selected
     * output stays selected by name, or becomes None with a warning (shown by the screen) when that device is gone.
     */
    void rescanOutputs() {
        if (bridge.n[PlayerBridge.N_STATE] != PlayerBridge.STATE_STOPPED) return;
        refreshDevicesChecked();
        refresh();
        warmSelected();
    }

    /**
     * The position in the core's list of the entry the user tapped, checked by its text: the screen's list and the core's
     * list can differ for a moment (a device came or went), and a position alone would then be another entry. -1 when no
     * entry with that text is listed now (the caller redraws and nothing changes). {@code shownText} is what the user saw.
     */
    int itemPosition(int shownPosition, String shownText) {
        bridge.snapshot();
        String[] items = OutputChoice.items(bridge.t[PlayerBridge.T_OUTPUT_ITEMS]);
        if (shownPosition >= 0 && shownPosition < items.length && items[shownPosition].equals(shownText)) return shownPosition;
        return OutputChoice.indexOf(items, shownText);   // -1: not listed now; the screen is redrawn from the core and nothing is selected
    }

    /** The USB identity of the entry with this text ("" when it has none), kept with the remembered output. */
    String identityOfItem(String text) { return catalog.identityOf(catalog.resolveByName(text)); }

    /**
     * The user picked entry {@code position} of the output list. A "(direct USB)" entry the user has not yet allowed
     * brings up Android's permission dialog now (and nothing is opened until the answer); every other entry is opened
     * ahead of Play as before.
     */
    void selectOutput(int position) {
        bridge.snapshot();
        RouteCatalog.Target t = targetAt(position);
        statusNote = null;
        missingAtStart = "";   // the user chose: the remembered output that was missing no longer matters
        unplugWait.userPicked();   // the user chose: an unplugged device is no longer waited for (the red entry goes)
        endBluetoothMark();        // and a Bluetooth device's amber or red entry goes too
        autoAskName = null;
        bridge.snapshot();
        final int state = (int) bridge.n[PlayerBridge.N_STATE];
        if (state == PlayerBridge.STATE_PLAYING || state == PlayerBridge.STATE_PAUSED) {
            changeOutputLive(position, t);
            return;
        }
        noteChosen(position);
        opener.want(t);   // every pick, None too, cancels an open still queued for another device
        if (bridge.liveOn() && inputIsOutputDevice(t)) {   // one USB device, one route at a time: the later choice wins
            midiInTurnOff();
            setStatusNote("MIDI In was turned off: " + t.name + " is now the output, and one USB device cannot do both");
        }
        // With MIDI In on the core moves its live engine onto the new output in this call and needs the device open: wait for it (bounded).
        boolean live = bridge.liveOn();
        if (live) opener.setSwitching(true);
        try {
            bridge.selectOutput(position);
        } finally {
            if (live) opener.setSwitching(false);
        }
        boolean openAhead = flow.onPick(t);
        refresh();
        if (UsbPermissionFlow.warmAfterPick(t, openAhead)) warmSelected();   // None closes the open output
    }

    private boolean deviceSelected;         // at the last refresh the output was a listed device (not None)
    private String liveSwitchName;         // a USB device picked while playing that waits for Android's permission answer

    /**
     * The user picked another output while playing or paused. The core stops the old output (all notes off),
     * opens the new one and carries on from the same position. The core asks for the new device in one call on this
     * thread, so the opener is told to wait for the device during that call ({@link OutputOpener#setSwitching}); a USB
     * device Android has not allowed yet is asked for first, and playback carries on unchanged on the old output until
     * the answer (a refusal leaves the old output playing).
     */
    private void changeOutputLive(int position, RouteCatalog.Target t) {
        if (t != null && catalog.needsPermission(t)) {
            flow.onPick(t);   // asks Android's box now
            liveSwitchName = t.name;
            refresh();        // the list shows the output that is really in use until the answer
            return;
        }
        liveSwitchName = null;
        flow.onPick(t);
        noteChosen(position);
        opener.setSwitching(true);
        try {
            bridge.selectOutput(position);
        } finally {
            opener.setSwitching(false);
        }
        refresh();
    }

    private OutputReturn selectedId;         // who the selected hardware output is (read while it was listed), or null
    private final OutputReturn.Waiting unplugWait = new OutputReturn.Waiting();   // the unplugged output waited for (any state; Stop does not end it)
    private String autoAskName;              // the device whose USB permission box the player raised by itself on its return, or null

    /** Keeps {@link #selectedId} in step with the selected output; read while the device is listed (it is empty once it is gone). */
    private void noteSelectedIdentity() {
        int sel = (int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED];
        RouteCatalog.Target t = sel > 0 ? targetAt(sel) : null;
        if (sel > 0 && t == null && selectedId != null) return;   // not resolvable for a moment: keep who it was until the unplug is answered
        if (t == null || !t.hardware) { selectedId = null; return; }
        if (selectedId != null && selectedId.name.equals(t.name) && selectedId.directUsb == catalog.isDirectUsb(t.route)
                && !selectedId.hardware.isEmpty()) return;
        selectedId = OutputReturn.of(catalog, t);
    }

    /** The core found that the failed output was unplugged and carries on on None (main thread, inside its pump). */
    private void onOutputUnplugged() {
        unplugWait.unplugged(selectedId);
        // a Bluetooth output Android never reached keeps its own note ("did not answer ...") instead
        boolean btNote = btNotReachedNote != null && android.os.SystemClock.uptimeMillis() - btNotReachedAt < 5000
            && selectedId != null && BluetoothMidiPlan.isBluetoothIdentity(selectedId.hardware);
        outputLost(btNote ? btNotReachedNote : null);
        btNotReachedNote = null;
        startRecoveryPoll();
    }

    // a stuck Bluetooth write that finally completes brings the output back by itself (the native side has sent
    // only the owed releases by then); the player then takes it back by the existing return path ("the output is back: NAME").
    private static final long RECOVERY_POLL_MS = 500;
    private static final long RECOVERY_POLL_CAP_MS = 120000;
    private long recoveryPollEnds;
    private boolean recoveryPolling;
    /** Test seam: replaces the native recovery question. */
    interface RecoveryProbe { boolean take(); }
    private volatile RecoveryProbe recoveryProbe = new RecoveryProbe() {
        @Override public boolean take() { return RouteNative.takeSendRecovery(); }
    };
    void setRecoveryProbe(RecoveryProbe p) { recoveryProbe = p; }
    private final Runnable recoveryTick = new Runnable() {
        @Override public void run() { recoveryPollTick(); }
    };

    private void startRecoveryPoll() {
        recoveryPollEnds = android.os.SystemClock.uptimeMillis() + RECOVERY_POLL_CAP_MS;
        if (recoveryPolling) return;
        recoveryPolling = true;
        handler.postDelayed(recoveryTick, RECOVERY_POLL_MS);
    }

    void recoveryPollTick() {
        if (unplugWait.awaited() == null || android.os.SystemClock.uptimeMillis() > recoveryPollEnds) {
            recoveryPolling = false;   // the output was taken back, another was chosen, or it never recovered
            return;
        }
        if (recoveryProbe.take()) {
            recoveryPolling = false;
            refreshDevicesChecked();   // the device is still listed: the return path finds it there
            returnToDevice();
            return;
        }
        handler.postDelayed(recoveryTick, RECOVERY_POLL_MS);
    }

    /**
     * the device list was read again while an unplugged output is waited for (playing, paused or stopped).
     * When the same device (route kind, name, USB serial) is listed again it becomes the output by itself: while playing or
     * paused as a live change (the core sends all-notes-off and reset to the old output, then the instrument state to the
     * returning one before any further song event, so no note hangs and the order holds); while stopped it is selected and
     * opened ahead of Play. A direct USB device that Android must allow again is asked for once per replug.
     */
    private void returnToDevice() {
        OutputReturn want = unplugWait.awaited();
        if (want == null) return;
        bridge.snapshot();
        int state = (int) bridge.n[PlayerBridge.N_STATE];
        boolean none = bridge.n[PlayerBridge.N_OUTPUT_SELECTED] == 0;
        int p = none ? OutputReturn.find(catalog, want) : -1;
        RouteCatalog.Target t = p > 0 ? catalog.resolve(p) : null;   // p counts the catalog's fresh list (just read); the core position is found by text below
        int corePos = t != null ? corePosition(t.name) : -1;          // by the entry's text in the core's list, not by the catalog's count
        boolean listed = corePos > 0;
        boolean live = state == PlayerBridge.STATE_PLAYING || state == PlayerBridge.STATE_PAUSED;
        switch (unplugWait.onList(listed, none, listed && catalog.needsPermission(t))) {
            case TAKE_BACK:
                takeBack(corePos, t, live, false);
                break;
            case ASK:
                if (!live && startedActivities == 0) {   // stopped and no screen shown: no box over another app; Play asks as usual
                    takeBack(corePos, t, false, false);
                    break;
                }
                autoAskName = t.name;
                takeBack(corePos, t, live, true);
                break;
            default:
                break;
        }
    }

    /** Makes the returning device {@code t} (core position {@code corePos}) the output; {@code ask}: Android's box is raised now. */
    private void takeBack(int corePos, RouteCatalog.Target t, boolean live, boolean ask) {
        boolean midiInOff = bridge.liveOn() && inputIsOutputDevice(t);
        if (midiInOff) midiInTurnOff();   // one USB device, one route at a time (the rule of a pick)
        if (live) {
            changeOutputLive(corePos, t);   // with the permission still needed: asks, and switches on Allow (permissionAnswered)
        } else {
            noteChosen(corePos);
            opener.want(t);
            boolean midiIn = bridge.liveOn();
            if (midiIn) opener.setSwitching(true);
            try {
                bridge.selectOutput(corePos);
            } finally {
                if (midiIn) opener.setSwitching(false);
            }
            if (ask) flow.onPick(t);   // the one ask of this replug; Play would ask again after a Deny (the user's own action)
        }
        bridge.snapshot();
        if (bridge.n[PlayerBridge.N_OUTPUT_SELECTED] > 0) {
            unplugWait.end();
            endBluetoothMark();   // a red "(not connected)" entry of the same device goes with it
            if (!ask) setStatusNote("the output is back: " + t.name);
        }
        if (ask) setStatusNote(t.name + " is back - allow it in Android's box to use it again");
        if (midiInOff) setStatusNote("MIDI In was turned off: " + t.name + " is back as the output, and one USB device cannot do both");
        refresh();
        if (!live && !ask) warmSelected();
    }

    /** Status line text shown in place of the state while it is set (an unplugged device); null = none. */
    private String statusNote;
    private static final long NOTE_MS = 10000;

    private void setStatusNote(String text) {
        statusNote = text;
        if (text == null) return;
        final String mine = text;
        handler.postDelayed(new Runnable() {
            @Override public void run() { if (mine.equals(statusNote)) { statusNote = null; refresh(); } }
        }, NOTE_MS);
    }

    /** The remembered output is put back at start-up: like a pick, but it never asks for a USB permission. */
    void selectRemembered(int position) {
        missingAtStart = "";
        noteChosen(position);
        bridge.selectOutput(position);
        refresh();
        warmSelected();
    }

    /** Android answered the USB permission dialog (main thread). */
    private void permissionAnswered(String name, boolean granted) {
        String problem = flow.onAnswer(name, granted);
        if (!granted) opener.clearFailure(null);   // an earlier failed open must not colour the next Play
        // the box the player raised by itself for a returning device: a refusal is a short note, not a dialog
        // (the red entry stays and the box is not raised again until the next replug)
        boolean auto = autoAskName != null && name != null && name.equals(autoAskName);
        if (auto) autoAskName = null;
        String liveName = liveSwitchName;
        if (liveName != null && name != null && name.equals(liveName)) {
            liveSwitchName = null;
            bridge.snapshot();
            int st = (int) bridge.n[PlayerBridge.N_STATE];
            if (granted && (st == PlayerBridge.STATE_PLAYING || st == PlayerBridge.STATE_PAUSED)) {
                int p = corePosition(name);   // the entry may have moved in the list meanwhile: find it by its text
                RouteCatalog.Target c = p > 0 ? targetAt(p) : null;
                if (c != null) {
                    changeOutputLive(p, c);
                    bridge.snapshot();
                    if (auto && bridge.n[PlayerBridge.N_OUTPUT_SELECTED] > 0) { setStatusNote("the output is back: " + name); refresh(); }
                    return;
                }
            }
            if (granted && auto) { returnToDevice(); return; }   // stopped meanwhile: taken back as while stopped (now allowed)
            if (!granted && auto) setStatusNote(OutputReturn.deniedNote(name));
            else if (!granted) { notice = problem; noticeTitle = "USB device not allowed"; }
            refresh();
            return;
        }
        RouteCatalog.Target waiting = playTarget;
        boolean forPlay = waiting != null && name != null && name.equals(waiting.name);
        if (auto && !granted && !forPlay) {   // stopped: the device is selected; Play asks again (the user's own action)
            setStatusNote(name + " was not allowed - press Play or choose it in the Output list to be asked again");
            refresh();
            return;
        }
        if (granted) {
            if (forPlay) opener.request(waiting, openCallback);   // Play was waiting: open, then play
            else warmSelected();                                   // a pick: open it ahead of Play
            refresh();
            return;
        }
        if (forPlay) clearPlayWait();
        notice = problem;
        noticeTitle = forPlay ? "Unable to start playback" : "USB device not allowed";
        refresh();
    }

    /**
     * Opens the selected hardware device on a worker thread while stopped, so that Play finds it open: the player core
     * opens the output synchronously on the main thread when Play is tapped (a device can take up to 5 seconds to open
     * and the core cannot be changed from this work item), and a device that is already open costs nothing there. If the
     * worker's open fails, Play tries again and shows the error. Selecting None closes the open device. A route that
     * is not hardware (the built-in synthesizer) is not opened ahead.
     */
    private void warmSelected() {
        if (bridge.n[PlayerBridge.N_STATE] != PlayerBridge.STATE_STOPPED) return;
        final int selected = (int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED];
        final RouteCatalog.Target target = targetAt(selected);
        opener.want(target);   // an open still queued for another device now does nothing (also for the built-in synthesizer, which queues nothing)
        if (selected > 0 && (target == null || !target.hardware)) return;
        if (!chosen.mayWarm(target)) return;   // start-up rule: never an output the user did not choose (opens at Play)
        if (!flow.mayOpenAhead(target)) return;   // a USB device not yet allowed is never opened (or asked for) ahead of Play; an idle output released in the background stays released
        if (target == null) {
            clearPlayWait();
            opener.closeAllAsync();
        } else {
            opener.request(target, openCallback);
        }
    }

    // ------------------------------------------------------------------------------------------ Play without waiting

    /** What the screen shows instead of the state while the output opens, or null. */
    String openingText() {
        if (openingText != null) return openingText;
        if (statusNote == null) return null;
        String state = bridge.t[PlayerBridge.T_STATE];
        return (state == null || state.isEmpty() ? "" : state + " - ") + statusNote;
    }

    /** A dialog to show (a failed open, a refused USB permission) as {title, message}, or null; reading it clears it. */
    String[] takeNotice() {
        String n = notice;
        String t = noticeTitle;
        notice = null;
        noticeTitle = null;
        if (n != null && n.trim().isEmpty()) n = "Nothing more was reported.\n\nDetails: the player had no further information about this failure.";
        return n == null ? null : new String[] { t == null ? "Unable to start playback" : t, n };
    }

    /**
     * Play: when the selected output is open (or None) the player starts at once; otherwise the output is opened on the
     * worker and Play starts as soon as it is ready, or a plain message is shown if the device does not answer. The
     * screen never waits. Pause and resume go straight to the player.
     */
    void play() {
        bridge.snapshot();
        if (bridge.n[PlayerBridge.N_STATE] != PlayerBridge.STATE_STOPPED) {
            bridge.play();
            refresh();
            return;
        }
        final RouteCatalog.Target target = targetAt((int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED]);
        opener.want(target);   // Play on this output; an open queued for another device must not close it
        UsbPermissionFlow.PlayStep step = flow.onPlay(target, target == null || opener.isReady(target));
        if (step == UsbPermissionFlow.PlayStep.START) {
            clearPlayWait();
            bridge.play();
            refresh();
            return;
        }
        playTarget = target;
        if (step == UsbPermissionFlow.PlayStep.WAIT_FOR_PERMISSION) {
            openingText = PERMISSION_TEXT;   // Android's dialog is open: the answer opens the device and starts playing
        } else {
            openingText = OPENING_TEXT;
            opener.request(target, openCallback);
        }
        refresh();
    }

    /** Stop: also cancels a Play that is waiting for the output to open. */
    void stop() {
        // an unplugged output stays waited for (the red entry stays until it returns or the user picks)
        clearPlayWait();
        flow.forgetAsked();
        if (companion != null) companion.releaseHold();   // a hold must not delay the Stop
        SynthMidiRoute.releaseWaitingSenders();           // nor a sender waiting in the built-in synth's event buffer
        bridge.stop();
        refresh();
    }

    private void clearPlayWait() {
        playTarget = null;
        openingText = null;
    }

    private final OutputOpener.Callback openCallback = new OutputOpener.Callback() {
        @Override public void onOpened(final RouteCatalog.Target target, final String problem) {
            handler.post(new Runnable() {
                @Override public void run() { openFinished(target, problem); }
            });
        }
    };

    /** The worker finished opening {@code target} (main thread). */
    private void openFinished(RouteCatalog.Target target, String problem) {
        switch (PlayWaitRules.onOpenFinished(playTarget, target, problem, opener.stillWanted(target))) {
            case START: {
                clearPlayWait();
                bridge.snapshot();
                RouteCatalog.Target now = targetAt((int) bridge.n[PlayerBridge.N_OUTPUT_SELECTED]);
                if (bridge.n[PlayerBridge.N_STATE] == PlayerBridge.STATE_STOPPED && now != null
                        && now.route == target.route && now.name.equals(target.name)) {
                    bridge.play();
                }
                break;
            }
            case KEEP_WAITING:
                openingText = PERMISSION_TEXT;   // keep waiting: the permission answer reopens the device
                break;
            case CLEAR_WITH_NOTICE:
                clearPlayWait();
                notice = RouteCatalog.NOT_WANTED.equals(problem) ? BUSY_NOTICE : problem;   // busy, not given up
                noticeTitle = "Unable to start playback";
                break;
            case CLEAR:   // a superseded open: no error box, but the Play wait ends (it used to stay on "Opening the output..." for ever)
                clearPlayWait();
                break;
            default:
                break;
        }
        refresh();
    }

    /** From the notification's Stop button. */
    void stopFromService() {
        // an unplugged output stays waited for, as with the screen's Stop
        clearPlayWait();
        if (companion != null) companion.releaseHold();   // a hold must not delay the Stop
        SynthMidiRoute.releaseWaitingSenders();
        bridge.stop();
        if (midiInOpening) midiInStopWanted = true;   // still being opened: midiInInputsReady leaves it off
        if (bridge.liveOn()) midiInTurnOff();   // the notification's Stop also ends MIDI In (it is what kept the service running)
        refresh();
    }
}
