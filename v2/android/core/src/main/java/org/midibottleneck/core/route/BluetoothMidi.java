package org.midibottleneck.core.route;

import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothManager;
import android.content.Context;
import android.content.pm.PackageManager;
import android.media.midi.MidiDevice;
import android.media.midi.MidiDeviceInfo;
import android.media.midi.MidiManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;

import java.util.List;

/**
 * The Android side of Bluetooth MIDI: asks Android's own Bluetooth MIDI service to connect a device
 * ({@link MidiManager#openBluetoothDevice}) and holds the connection in {@link BluetoothLinks}. Once connected the device is
 * listed by Android's MIDI service like a USB device, so the player's ordinary routes list and open it ("FM-1_BLE
 * (Bluetooth)").
 *
 * Permissions (the user's words put the fewest first): none of the calls here needs one. openBluetoothDevice runs in
 * Android's MIDI service under its own identity; {@link BluetoothAdapter#getRemoteDevice} only builds a device object from
 * an address; {@link BluetoothDevice#getAddress} reads a field. Never called here: getName (needs "Nearby devices" on
 * Android 12+), createBond, getBondedDevices (only the Android 6-7 paired list in the player uses it, under the install-time
 * permission), scanning, isEnabled (needs the "Bluetooth" permission on Android 11 and older; {@link #bluetoothOn} reads the adapter state on 12+ and the global setting before).
 */
public final class BluetoothMidi {
    /** Told when a device the player connected went away (switched off, out of range); background thread. */
    public interface Events {
        /** {@code loss}: what the removal meant (a working connection lost, a retry that failed, a connect that never got through). */
        void onLinkLost(String address, String name, BluetoothLinks.Loss loss);
    }

    private final Context appContext;
    private final MidiManager manager;
    private final BluetoothAdapter adapter;
    private final boolean pickerFeature;
    private final HandlerThread thread;
    private final Handler handler;
    private final MidiManager.DeviceCallback callback;
    private final BluetoothLinks<MidiDevice> links;
    private volatile Events events;

    public BluetoothMidi(Context context) {
        Context app = context.getApplicationContext() != null ? context.getApplicationContext() : context;
        appContext = app;
        PackageManager pm = app.getPackageManager();
        manager = pm.hasSystemFeature(PackageManager.FEATURE_MIDI) ? (MidiManager) app.getSystemService(Context.MIDI_SERVICE) : null;
        BluetoothAdapter a = null;
        try {
            BluetoothManager bm = (BluetoothManager) app.getSystemService(Context.BLUETOOTH_SERVICE);
            a = bm == null ? null : bm.getAdapter();
        } catch (RuntimeException e) {
            a = null;
        }
        adapter = a;
        pickerFeature = Build.VERSION.SDK_INT >= BluetoothMidiPlan.PICKER_FROM_API
            && pm.hasSystemFeature("android.software.companion_device_setup");
        thread = new HandlerThread("midibn-bluetooth");
        thread.start();
        handler = new Handler(thread.getLooper());
        links = new BluetoothLinks<MidiDevice>(new BluetoothLinks.Opener<MidiDevice>() {
            @Override public boolean bluetoothOn() { return BluetoothMidi.this.bluetoothOn(); }

            @Override public boolean start(String address, final DeviceSlot.OpenAttempt<MidiDevice> attempt) {
                if (manager == null || adapter == null) return false;
                BluetoothDevice device;
                try {
                    device = adapter.getRemoteDevice(address);
                } catch (RuntimeException e) {   // IllegalArgumentException for a bad address; SecurityException on an unusual phone
                    return false;
                }
                try {
                    manager.openBluetoothDevice(device, new MidiManager.OnDeviceOpenedListener() {
                        @Override public void onDeviceOpened(MidiDevice opened) { attempt.deliver(opened); }
                    }, handler);
                } catch (RuntimeException e) {
                    return false;
                }
                return true;
            }
        }, AndroidMidiHost.CLOSER);
        callback = new MidiManager.DeviceCallback() {
            @Override public void onDeviceRemoved(MidiDeviceInfo info) {
                if (info == null || info.getType() != MidiDeviceInfo.TYPE_BLUETOOTH) return;
                String address = addressOf(info);
                if (address.isEmpty() || !links.isHeld(address)) return;
                String name = links.nameOf(address);
                BluetoothLinks.Loss loss = links.lose(address, now());
                Events e = events;
                if (e != null && loss != BluetoothLinks.Loss.IGNORED) e.onLinkLost(address, name, loss);
            }
        };
        if (manager != null) manager.registerDeviceCallback(callback, handler);
    }

    public void setEvents(Events events) { this.events = events; }

    /** the marker written just before Android is asked to connect, cleared when it answers (see {@link BluetoothLinks.Guard}). */
    public void setGuard(BluetoothLinks.Guard guard) { links.setGuard(guard); }

    /**
     * true only when Bluetooth is fully on. Android's Bluetooth MIDI service crashes the whole system (a phone
     * restart) when asked to connect while Bluetooth is off, so nothing asks then. No permission: API 31+ reads the
     * adapter state (no permission for an app targeting 31+; STATE_ON only, so also refused while turning on or off);
     * API 23-30 reads the global setting (the adapter's own state needs the BLUETOOTH permission there).
     */
    public boolean bluetoothOn() {
        if (adapter == null) return false;
        try {
            if (Build.VERSION.SDK_INT >= 31) return adapter.getState() == BluetoothAdapter.STATE_ON;
            return android.provider.Settings.Global.getInt(appContext.getContentResolver(), android.provider.Settings.Global.BLUETOOTH_ON, 0) == 1;
        } catch (RuntimeException e) {
            return false;
        }
    }

    /** The way this phone and this build offer (see {@link BluetoothMidiPlan}). {@code pairedListPermission}: the build declares it for this version. */
    public BluetoothMidiPlan.Way way(boolean pairedListPermission) {
        if (manager == null) return BluetoothMidiPlan.Way.NONE;
        return BluetoothMidiPlan.way(Build.VERSION.SDK_INT, pickerFeature, pairedListPermission && adapter != null);
    }

    /** True when the phone has MIDI and Bluetooth at all. */
    public boolean available() { return manager != null && adapter != null; }

    /** Connects the device and waits up to {@link BluetoothMidiPlan#CONNECT_TIMEOUT_SECONDS}. Blocks: never on the main thread. */
    public BluetoothLinks.Result connect(String address, String name) {
        return links.connect(address, name, BluetoothMidiPlan.CONNECT_TIMEOUT_SECONDS * 1000L, now());
    }

    /** Closes the connection at once and stops its retries. */
    public void disconnect(String address) { links.disconnect(address); }

    /** The user's Disconnect, first step: no more retries; the connection is kept until {@link #finishEnd} (see {@link BluetoothLinks#endSoon}). */
    public long endSoon(String address) { return links.endSoon(address); }
    public boolean finishEnd(String address, long token) { return links.finishEnd(address, token); }
    public void cancelEnd(String address, long token) { links.cancelEnd(address, token); }

    public boolean isHeld(String address) { return links.isHeld(address); }
    public boolean isConnecting(String address) { return links.isConnecting(address); }
    public boolean isRetrying(String address) { return links.isRetrying(address); }
    public boolean anyRetrying() { return links.anyRetrying(); }
    public List<String> retriesDue() { return links.retriesDue(now()); }
    public void retryFailed(String address) { links.retryFailed(address, now()); }
    public List<String> givenUp() { return links.givenUp(now()); }
    public String nameOf(String address) { return links.nameOf(address); }

    /** Closes every connection and the background thread (the app ends). */
    public void release() {
        links.disconnectAll();
        if (manager != null) manager.unregisterDeviceCallback(callback);
        thread.quitSafely();
    }

    private static long now() { return android.os.SystemClock.elapsedRealtime(); }

    /** The Bluetooth address of a MIDI device Android lists ("" when it is not a Bluetooth device or the address cannot be read). No permission. */
    @SuppressWarnings("deprecation")
    public static String addressOf(MidiDeviceInfo info) {
        try {
            if (info == null || info.getType() != MidiDeviceInfo.TYPE_BLUETOOTH) return "";
            Bundle p = info.getProperties();
            Object d = p == null ? null : p.getParcelable(MidiDeviceInfo.PROPERTY_BLUETOOTH_DEVICE);
            if (!(d instanceof BluetoothDevice)) return "";
            String a = ((BluetoothDevice) d).getAddress();
            return a == null ? "" : a.toUpperCase(java.util.Locale.ROOT);
        } catch (RuntimeException e) {
            return "";
        }
    }
}
