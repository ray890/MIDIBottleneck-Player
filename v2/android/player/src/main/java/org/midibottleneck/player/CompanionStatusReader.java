package org.midibottleneck.player;

import android.content.Context;
import android.content.pm.ServiceInfo;
import android.media.midi.MidiDevice;
import android.media.midi.MidiDeviceInfo;
import android.media.midi.MidiManager;
import android.media.midi.MidiOutputPort;
import android.media.midi.MidiReceiver;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;

import org.midibottleneck.core.route.RouteNative;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

/**
 * Reads the status messages of the BASSMIDI Synth companion app while that synth is the player's output.
 *
 * The companion has a second MIDI port, an OUTPUT port ("status"), that sends one System Exclusive message every 250 ms
 * ({@link CompanionStatus}). This class opens that port as an input of the player, through the same off-the-UI-thread,
 * time-limited path as MIDI In ({@link MidiInPrep}: every Android call that can hang runs on its own thread with a 3 s limit,
 * the screen thread only looks up the outcome). The device is found by identity, never by name or position: the device
 * whose service belongs to the companion's package ({@link #PACKAGE}; if Android does not show the service, the declared manufacturer and product of a virtual device) and which has an output port named "status" (or exactly
 * one output port). An older companion build has no status port: that is not an error and nothing is shown about it except
 * the one sentence "no status" (the link says {@code LINK_NO_PORT}); it is looked for again every {@link #RETRY_MS}.
 *
 * Messages are cut by {@link CompanionStatusStream}, counted by {@link CompanionStatusState} and fed to {@link BusyHold}, whose
 * rule holds the player's sending through {@code RouteNative.holdSends} while the synth says BUSY. All of it is plain Java
 * apart from this class and is host-tested.
 *
 * Threads: {@link #update} and the model getters run on the main thread; opening runs on {@code MidiInPrep} threads; the bytes
 * arrive on an Android MIDI thread.
 */
final class CompanionStatusReader {
    /** The companion's package: how the right device is recognised. */
    static final String PACKAGE = "org.midibottleneck.bassynth";
    /** Text of the output list entry that makes the player read the status. */
    static final String OUTPUT_NAME = "BASSMIDI Synth";
    /** The manufacturer the companion declares in res/xml/midi_device_info.xml. */
    static final String MANUFACTURER = "MIDIBottleneck";
    private static final String SERVICE_INFO_KEY = "service_info";
    static final long RETRY_MS = CompanionLinkRules.RETRY_MS;
    /** Nothing for this long on an open link: close it and open it again (the companion may have been restarted). */
    static final long REOPEN_AFTER_MS = CompanionLinkRules.REOPEN_AFTER_MS;

    private static final String KEY = "companion-status";

    private final Context app;
    private final MidiManager manager;
    private final HandlerThread worker = new HandlerThread("midibn-companion-status");
    private final Handler handler;          // the worker's: Android calls back here
    private final Handler mainHandler = new Handler(android.os.Looper.getMainLooper());
    private final CompanionStatusState state = new CompanionStatusState();
    private final BusyHold hold = new BusyHold(new BusyHold.Gate() {
        @Override public void holdFor(long ms) { RouteNative.holdSends(ms); }
    });
    // The tight backpressure: while the companion is in Wait mode, hold writes when too many are not yet applied.
    private final SendGateControl gateControl = new SendGateControl(new SendGateControl.Gate() {
        @Override public void arm(long limit, long base, long applied) { RouteNative.armSendGate(limit, base, applied); }
        @Override public void applied(long applied) { RouteNative.sendGateApplied(applied); }
        @Override public void disarm() { RouteNative.disarmSendGate(); }
        @Override public void release() { RouteNative.releaseSendGate(); }
        @Override public void maxWait(long ms) { RouteNative.setSendGateMaxWait(ms); }
    });
    private final CompanionStatusStream stream;
    private final MidiInPrep prep;
    private final Object lock = new Object();

    private volatile boolean wanted;              // the synth is the output (main thread)
    private volatile boolean opening;             // a prepare is running
    private volatile boolean connected;
    private long token;
    private long lastTry = Long.MIN_VALUE / 4;
    private long linkOpenedAt;
    private int statusPort = -1;         // the output port number found by the last openDevice
    private volatile boolean noPort;     // the last look found the companion but no status port
    private long baselineHeldMs;         // the native hold counter when this link opened
    private long[] baselineGate, baselineBusy;   // {waits, ms} of the send gate and of the busy-synth hold when this link opened

    CompanionStatusReader(Context app) {
        this.app = app.getApplicationContext();
        manager = (MidiManager) this.app.getSystemService(Context.MIDI_SERVICE);
        worker.start();
        handler = new Handler(worker.getLooper());
        stream = new CompanionStatusStream(new CompanionStatusStream.Sink() {
            @Override public void message(byte[] data, int length) { received(data, length); }
        });
        prep = new MidiInPrep(new MidiInPrep.Backend() {
            @Override public Object openDevice(String name) throws Exception {
                if (manager == null) return null;
                MidiDeviceInfo found = null;
                int port = -1;
                for (MidiDeviceInfo info : manager.getDevices()) {
                    if (!isCompanion(info)) continue;
                    port = statusPortOf(info);
                    found = info;
                    break;
                }
                if (found == null || port < 0) {
                    noPort = found != null;   // the companion is there, only without the status port (an older build)
                    return null;
                }
                noPort = false;
                synchronized (lock) { statusPort = port; }
                final CountDownLatch done = new CountDownLatch(1);
                final AtomicReference<MidiDevice> box = new AtomicReference<MidiDevice>();
                manager.openDevice(found, new MidiManager.OnDeviceOpenedListener() {
                    @Override public void onDeviceOpened(MidiDevice device) {
                        box.set(device);
                        done.countDown();
                    }
                }, handler);
                done.await(30, TimeUnit.SECONDS);   // MidiInPrep gives up after its own limit; this only ends the thread eventually
                return box.get();
            }

            @Override public Object openPort(Object device) throws Exception {
                int port;
                synchronized (lock) { port = statusPort; }
                return ((MidiDevice) device).openOutputPort(port);   // a binder call: only ever on a MidiInPrep thread
            }

            @Override public void connect(Object port, long tok) {
                ((MidiOutputPort) port).connect(new MidiReceiver() {
                    @Override public void onSend(byte[] msg, int offset, int count, long timestamp) {
                        synchronized (lock) { stream.feed(msg, offset, count); }
                    }
                });
            }

            @Override public void disconnect(Object port) { }

            @Override public void closeQuietly(Object device, Object port) {
                try { if (port != null) ((MidiOutputPort) port).close(); } catch (Exception ignored) { }
                try { if (device != null) ((MidiDevice) device).close(); } catch (Exception ignored) { }
            }
        }, MidiInPrep.DEFAULT_DEADLINE_MS);
    }

    /** True when the device is the companion's: its service belongs to {@link #PACKAGE} (identity, not the name). */
    static boolean isCompanion(MidiDeviceInfo info) {
        try {
            android.os.Bundle p = info.getProperties();
            // (MidiDeviceInfo.PROPERTY_SERVICE_INFO is not in the public SDK; its value is this key)
            ServiceInfo service = p.getParcelable(SERVICE_INFO_KEY);
            if (service != null) return PACKAGE.equals(service.packageName);
            // The service is not readable: the manufacturer and product the companion declares in its midi_device_info.xml,
            // and only a device of an app (virtual), never a hardware port that happens to be named alike.
            return info.getType() == MidiDeviceInfo.TYPE_VIRTUAL
                && MANUFACTURER.equals(p.getString(MidiDeviceInfo.PROPERTY_MANUFACTURER))
                && OUTPUT_NAME.equals(p.getString(MidiDeviceInfo.PROPERTY_PRODUCT));
        } catch (RuntimeException e) {
            return false;
        }
    }

    /** The number of the output port named "status" (any case), else the only output port, else -1. */
    static int statusPortOf(MidiDeviceInfo info) {
        List<Integer> outputs = new ArrayList<Integer>();
        for (MidiDeviceInfo.PortInfo p : info.getPorts()) {
            if (p.getType() != MidiDeviceInfo.PortInfo.TYPE_OUTPUT) continue;
            outputs.add(p.getPortNumber());
            String name = p.getName();
            if (name != null && name.toLowerCase(java.util.Locale.US).contains("status")) return p.getPortNumber();
        }
        return outputs.size() == 1 ? outputs.get(0) : -1;
    }

    /** One status message came out of the stream. */
    private void received(byte[] data, int length) {
        long now = SystemClock.elapsedRealtime();
        int why = state.offer(data, length, now);
        if (why == CompanionStatus.OK) {
            CompanionStatus s = state.fresh(now);
            if (s != null) {
                hold.onStatus(s.busy(), now);
                // version 5: every finished message (dropped ones too); older: applied only. Version 6: the companion's
                // Wait limit; a sound or companion restart starts the count again.
                gateControl.onStatus(s.hasV3, (s.evFlags & CompanionStatus.EV_WAIT) != 0, s.evSize, s.gateFigure(), s.gateArmFigure(), s.soundEpoch(), s.gateMaxWaitMs());
            }
        }
    }

    /**
     * The main thread, at each refresh: opens the status port while the synth is the output ({@code on}), closes it
     * otherwise, and ends a hold that the rule says is over. Never waits.
     */
    void update(boolean on) {
        final long now = SystemClock.elapsedRealtime();
        if (!on) {
            if (wanted) stop();
            return;
        }
        synchronized (linkLock) {
            if (!wanted) {
                wanted = true;
                SendGateControl.loadMarginOverride(app.getFilesDir(), (app.getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0);
                state.clear();
                long[] st = RouteNative.holdStats();
                baselineHeldMs = st == null ? 0 : st[1];
                baselineGate = pair(RouteNative.sendGateStats(), 3, 4);
                baselineBusy = pair(RouteNative.busyHoldStats(), 0, 1);
                lastTry = Long.MIN_VALUE / 4;
                // the reopen and retry rules and the MIDIBN-gate log line run from this timer on the worker thread, so they
                // keep working while the player is in the background (this method then no longer runs).
                handler.removeCallbacks(linkTimer);
                handler.post(linkTimer);
            }
        }
        hold.tick(now);
        if (manager == null) state.setLink(CompanionStatusState.LINK_NO_PORT);
    }

    private final Object linkLock = new Object();   // guards the link fields below and wanted's changes; never held across a wait
    private final Runnable linkTimer = new Runnable() {
        @Override public void run() {
            synchronized (linkLock) {
                if (!wanted) return;   // stop() ended it; not scheduled again
                try { linkTick(SystemClock.elapsedRealtime()); }
                finally {
                    handler.removeCallbacks(this);   // collapses a doubled chain after a quick stop and start
                    handler.postDelayed(this, CompanionLinkRules.TICK_MS);
                }
            }
        }
    };

    /** The worker thread, every {@link CompanionLinkRules#TICK_MS} while wanted (with {@link #linkLock}): the gate log line, the reopen rule, the retry rule. */
    private void linkTick(long now) {
        logGate(now);
        if (manager == null) return;
        if (connected) {
            CompanionStatusState.Snapshot snap = state.snapshot(now);
            if (CompanionLinkRules.shouldClose(true, snap.status != null, snap.ageMs, now - linkOpenedAt)) closeLink();   // the companion went silent: look again (it may have been restarted)
            return;
        }
        if (!CompanionLinkRules.shouldTryOpen(false, opening, now, lastTry)) return;
        lastTry = now;
        opening = true;
        state.setLink(CompanionStatusState.LINK_OPENING);
        final List<String> names = new ArrayList<String>();
        names.add(KEY);
        prep.prepare(names, new MidiInPrep.Done() {
            @Override public void done() { linkPrepared(); }
        });
    }

    /** A worker thread: the open finished (or failed). */
    private void linkPrepared() {
        String problem = prep.problemOf(KEY);
        if (problem == null) {
            synchronized (lock) { stream.reset(); }
            problem = prep.take(KEY, ++token);
        }
        final boolean ok = problem == null;
        synchronized (linkLock) {   // no longer through the main thread, so it also finishes while the player is in the background
            opening = false;
            if (!wanted) {
                if (ok) prep.release(token);   // switched away meanwhile
                return;
            }
            if (ok) {
                connected = true;
                linkOpenedAt = SystemClock.elapsedRealtime();
                state.setLink(CompanionStatusState.LINK_OPEN);
            } else {
                state.setLink(noPort ? CompanionStatusState.LINK_NO_PORT : CompanionStatusState.LINK_FAILED);
            }
        }
    }

    private void closeLink() {
        if (connected) prep.release(token);
        connected = false;
        synchronized (lock) { stream.reset(); }
        state.linkReset();   // the next message is a "first" one: a synth that was restarted meanwhile is then a ready event
        state.setLink(CompanionStatusState.LINK_OPENING);
        lastTry = Long.MIN_VALUE / 4;   // look again at the next timer tick
    }

    /** The synth is no longer the output (or the app is going to the background): close the port, end any hold. */
    void stop() {
        synchronized (linkLock) {
            wanted = false;
            handler.removeCallbacks(linkTimer);
            hold.release();
            gateControl.stop();
            if (connected) prep.release(token);
            connected = false;
            synchronized (lock) { stream.reset(); }
            state.clear();
        }
    }

    private long lastGateLog;

    /** For the measurements: once a second, while the gate is following the companion, one line in logcat (tag MIDIBN-gate). */
    private void logGate(long now) {
        if (now - lastGateLog < 1000 || !gateControl.armed()) return;
        lastGateLog = now;
        long[] g = RouteNative.sendGateStats();
        if (g == null) return;
        android.util.Log.i("MIDIBN-gate", "written=" + g[0] + " limit=" + g[1] + " peakBacklog=" + g[2] + " waits=" + g[3] + " waitedMs=" + g[4] + " timeouts=" + g[5] + " backlogNow=" + g[6]
            + " maxWaitMs=" + (g.length > 7 ? g[7] : -1));
    }

    /** Ends a hold at once (Stop, Pause, output changed). */
    void releaseHold() { hold.release(); gateControl.release(); }

    /**
     * Every figure the companion reports, in screen units (see {@link CompanionSynthModel}). Never null: when
     * there is no fresh status the model says so ({@code available} false, one plain sentence in {@code message}). Main thread.
     */
    CompanionSynthModel synthModel() {
        final long now = SystemClock.elapsedRealtime();
        long held = -1;
        long[] st = RouteNative.holdStats();
        if (st != null) held = Math.max(0, st[1] - baselineHeldMs);
        // a new status arrives at most every 50 ms but the screen asks up to 60 times a second: the model is built
        // again only when something it shows changed (a message, the link, freshness, the hold figures; the status age only
        // while the tab shows it, see ageWanted)
        final long stamp = state.stamp(now);
        final boolean holding = hold.holding(now);
        final long ageKey = ageWanted ? now : 0;
        // the send limit used and the two holds, counted apart; a change of any of them builds the model again
        final HeldFigures figures = HeldFigures.from(RouteNative.sendGateStats(), RouteNative.busyHoldStats(), baselineGate, baselineBusy, holding);
        final long figKey = figures.sendWaits * 1_000_003L + figures.sendMs * 31 + figures.busyWaits * 7 + figures.busyMs + figures.usedPercent() * 101L
            + (figures.sendHeldNow ? 1L << 40 : 0) + figures.sendLongestMs * 13;
        final CompanionSynthModel c = cachedModel;
        if (c != null && stamp == cachedStamp && holding == cachedHolding && held == cachedHeld && ageKey == cachedAgeKey && figKey == cachedFigKey) return c;
        final CompanionSynthModel m = CompanionSynthModel.from(state.snapshot(now), holding, held, figures);
        cachedModel = m; cachedStamp = stamp; cachedHolding = holding; cachedHeld = held; cachedAgeKey = ageKey; cachedFigKey = figKey;
        return m;
    }

    /** {a[i], a[j]} or null when the array is missing or too short. */
    private static long[] pair(long[] a, int i, int j) { return a == null || a.length <= Math.max(i, j) ? null : new long[] { a[i], a[j] }; }

    /** true while the synth tab shows the "Status age" box (the model then counts the age exactly; else it is not rebuilt for it). */
    static volatile boolean ageWanted = true;
    private CompanionSynthModel cachedModel;
    private long cachedStamp, cachedHeld, cachedAgeKey, cachedFigKey;
    private boolean cachedHolding;

    /**
     * Sets the function that is called (on the main thread) every time the companion says it is READY: a soundfont load finished,
     * the synth was restarted, or the player has just connected to a synth that is already ready. The player's engine part
     * answers with a full chase of the MIDI state (program, bank, volume, pan, pedals, pitch bend ...) so that the instruments are
     * right. The call also happens when the companion reloads soundfonts while playing. Pass null to remove it.
     */
    void setReadyListener(final Runnable r) {
        if (r == null) { state.setListener(null); return; }
        state.setListener(new CompanionStatusState.Listener() {
            @Override public void ready() { mainHandler.post(r); }
        });
    }

    /** The model of the Live tab's BASSMIDI Synth section. */
    SynthStatsText.Model model() {
        final long now = SystemClock.elapsedRealtime();
        long held = -1;
        long[] st = RouteNative.holdStats();
        if (st != null) held = Math.max(0, st[1] - baselineHeldMs);
        final boolean holding = hold.holding(now);
        // the Live tab names the two holds as the synth tab does, from the same counters
        final HeldFigures figures = HeldFigures.from(RouteNative.sendGateStats(), RouteNative.busyHoldStats(), baselineGate, baselineBusy, holding);
        return CompanionStatsText.model(state.snapshot(now), holding, held, figures);
    }

    /** The same figures laid out for the synth tab ({@link SynthTabText#bass}). */
    SynthTabModel tabModel() {
        return SynthTabText.bass(synthModel());
    }

    /** True while the section should be on screen (the synth is the output and the link was asked for). */
    boolean wanted() { return wanted; }
}
