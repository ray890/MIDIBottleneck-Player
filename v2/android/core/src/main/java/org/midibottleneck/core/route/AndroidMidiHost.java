package org.midibottleneck.core.route;

import android.content.Context;
import android.content.pm.PackageManager;
import android.media.midi.MidiDevice;
import android.media.midi.MidiDeviceInfo;
import android.media.midi.MidiManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

/**
 * The part both routes share: listing the MIDI devices through MidiManager, opening one (the system opens it
 * asynchronously, so open() waits up to {@link #OPEN_TIMEOUT_SECONDS} seconds on a background looper) and telling the
 * route when the open device is unplugged.
 *
 * Permission: none is needed. Android itself opens a class-compliant USB MIDI device when it is plugged in and offers it
 * to every app through MidiManager; there is no USB permission dialog and no manifest permission. Bluetooth MIDI devices
 * appear here only once some app has asked Android to connect them (Android does not connect them by itself, even when they
 * are paired); the player does that with {@link BluetoothMidi}. They are listed as "name (Bluetooth)", and their
 * identity for the unplugged-device return is their Bluetooth address ({@link BluetoothMidiPlan#identity}).
 */
final class AndroidMidiHost {
    static final int OPEN_TIMEOUT_SECONDS = 5;

    interface Events {
        void onDevicesChanged();
        void onDeviceRemoved(int deviceId);
    }

    private final MidiManager manager;
    private final boolean hasFeature;
    private final HandlerThread thread;
    private final Handler handler;
    private final MidiManager.DeviceCallback callback;
    private volatile Events events;

    private final List<RouteDevice> snapshot = new ArrayList<RouteDevice>();
    private final List<MidiDeviceInfo> snapshotInfos = new ArrayList<MidiDeviceInfo>();
    private final List<String> snapshotIds = new ArrayList<String>();   // "bt-<address>" for a Bluetooth entry, else ""

    private int deviceId = -1;
    private int portNumber = -1;
    private String openedName = "";
    private int livePort = -1;   // the opened device is the BASSMIDI Synth companion: its live input port (Port 2 = number 1), else -1

    AndroidMidiHost(Context context) {
        Context app = context.getApplicationContext() != null ? context.getApplicationContext() : context;
        hasFeature = app.getPackageManager().hasSystemFeature(PackageManager.FEATURE_MIDI);
        manager = hasFeature ? (MidiManager) app.getSystemService(Context.MIDI_SERVICE) : null;
        thread = new HandlerThread("midibn-midi-host");
        thread.start();
        handler = new Handler(thread.getLooper());
        callback = new MidiManager.DeviceCallback() {
            @Override public void onDeviceAdded(MidiDeviceInfo info) {
                Events e = events;
                if (e != null) e.onDevicesChanged();
            }
            @Override public void onDeviceRemoved(MidiDeviceInfo info) {
                Events e = events;
                if (e != null) {
                    e.onDeviceRemoved(info.getId());
                    e.onDevicesChanged();
                }
            }
        };
        if (manager != null) manager.registerDeviceCallback(callback, handler);
    }

    boolean isAvailable() { return manager != null; }

    void setEvents(Events events) { this.events = events; }

    /** Stops listening and the background thread. The host cannot be used afterwards. */
    void release() {
        closeDevice();
        if (manager != null) manager.unregisterDeviceCallback(callback);
        thread.quitSafely();
    }

    /** Reads the device list again: one entry per output port (a port the player sends to). Replaces the snapshot. */
    @SuppressWarnings("deprecation")
    synchronized List<RouteDevice> refresh() {
        snapshot.clear();
        snapshotInfos.clear();
        snapshotIds.clear();
        if (manager == null) return snapshot;
        MidiDeviceInfo[] infos = manager.getDevices();
        if (infos == null) return snapshot;
        for (MidiDeviceInfo info : infos) {
            if (info.isPrivate()) continue;                       // another app's private device
            int ports = info.getInputPortCount();                  // the device's input ports are where we send
            if (ports <= 0) continue;
            Bundle p = info.getProperties();
            String name = text(p, MidiDeviceInfo.PROPERTY_NAME);
            String manufacturer = text(p, MidiDeviceInfo.PROPERTY_MANUFACTURER);
            String product = text(p, MidiDeviceInfo.PROPERTY_PRODUCT);
            if (name.isEmpty()) name = !product.isEmpty() ? product : "MIDI device " + info.getId();
            String typeName = MidiCodec.typeName(info.getType());
            String identity = "";
            if (info.getType() == MidiDeviceInfo.TYPE_BLUETOOTH) {   // "FM-1_BLE (Bluetooth)", told apart from a USB entry of the same device
                name = BluetoothMidiPlan.entryName(name);
                identity = BluetoothMidiPlan.identity(BluetoothMidi.addressOf(info));
            }
            MidiDeviceInfo.PortInfo[] portInfos = info.getPorts();
            for (MidiDeviceInfo.PortInfo port : portInfos) {
                if (port.getType() != MidiDeviceInfo.PortInfo.TYPE_INPUT) continue;
                snapshot.add(new RouteDevice(snapshot.size(), info.getId(), name, manufacturer, product, typeName,
                    port.getPortNumber(), port.getName() == null ? "" : port.getName(), ports));
                snapshotInfos.add(info);
                snapshotIds.add(identity);
            }
        }
        return new ArrayList<RouteDevice>(snapshot);
    }

    synchronized List<RouteDevice> snapshot() { return new ArrayList<RouteDevice>(snapshot); }

    /** the identity of the listed entry with this name ("bt-<address>" for a Bluetooth device, else ""). Reads the last list. */
    synchronized String identityOf(String displayName) {
        if (displayName == null) return "";
        for (int i = 0; i < snapshot.size(); i++) if (displayName.equals(snapshot.get(i).displayName())) return snapshotIds.get(i);
        return "";
    }

    /** Opens entry {@code index} of the last refresh(). Returns null on success, else an error text. Do not call on this host's own thread. */
    String open(int index) {
        closeDevice();
        MidiDeviceInfo info;
        RouteDevice entry;
        synchronized (this) {
            if (manager == null) return "This phone has no MIDI support.";
            if (index < 0 || index >= snapshotInfos.size()) return "That MIDI device is not in the list. Refresh the list and choose again.";
            info = snapshotInfos.get(index);
            entry = snapshot.get(index);
        }
        // an open that answers after the wait is closed at once (it used to be forgotten: one more connection to
        // the MIDI service for good), and the device in use is replaced only through the slot, which closes the old one.
        final DeviceSlot.OpenAttempt<MidiDevice> attempt = new DeviceSlot.OpenAttempt<MidiDevice>(CLOSER);
        manager.openDevice(info, new MidiManager.OnDeviceOpenedListener() {
            @Override public void onDeviceOpened(MidiDevice opened) { attempt.deliver(opened); }
        }, handler);
        MidiDevice opened;
        try {
            opened = attempt.await(OPEN_TIMEOUT_SECONDS, TimeUnit.SECONDS);
            if (opened == null && !attempt.answered())
                return "The MIDI device did not answer within " + OPEN_TIMEOUT_SECONDS + " seconds. Unplug it and plug it in again.";
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return "Opening the MIDI device was interrupted.";
        }
        if (opened == null)
            return "Android could not open \"" + entry.displayName() + "\". It may have been unplugged, or another app may be using it.";
        synchronized (this) {
            deviceId = entry.deviceId;
            portNumber = entry.portNumber;
            openedName = entry.displayName();
            livePort = isBassCompanion(info) ? COMPANION_LIVE_PORT : -1;
        }
        slot.set(opened);
        return null;
    }

    static final DeviceSlot.Closer<MidiDevice> CLOSER = new DeviceSlot.Closer<MidiDevice>() {
        @Override public void close(MidiDevice d) {
            try { d.close(); } catch (java.io.IOException | RuntimeException ignored) { }
        }
    };

    private final DeviceSlot<MidiDevice> slot = new DeviceSlot<MidiDevice>(CLOSER);

    MidiDevice device() { return slot.get(); }
    synchronized int portNumber() { return portNumber; }
    synchronized int deviceId() { return deviceId; }
    /** The companion's live port number (live MIDI In goes there), or -1 for any other device. */
    synchronized int livePort() { return livePort; }

    /** The BASSMIDI Synth companion's live input port ("Port 2", number 1; the same number as SynthEngine.LIVE_PORT in the companion). */
    static final int COMPANION_LIVE_PORT = 1;
    private static final String COMPANION_PACKAGE = "org.midibottleneck.bassynth";

    /** True when the device's service belongs to the companion app (identity, not the name; the player's CompanionStatusReader uses the same test). */
    static boolean isBassCompanion(MidiDeviceInfo info) {
        try {
            Bundle p = info.getProperties();
            android.content.pm.ServiceInfo service = p == null ? null : (android.content.pm.ServiceInfo) p.getParcelable("service_info");
            return service != null && COMPANION_PACKAGE.equals(service.packageName) && info.getInputPortCount() > COMPANION_LIVE_PORT;
        } catch (RuntimeException e) {
            return false;
        }
    }
    synchronized String openedName() { return openedName; }

    void closeDevice() {
        synchronized (this) {
            deviceId = -1;
            portNumber = -1;
            livePort = -1;
        }
        slot.clear();
    }

    private static String text(Bundle bundle, String key) {
        if (bundle == null) return "";
        String value = bundle.getString(key);
        return value == null ? "" : value.trim();
    }
}
