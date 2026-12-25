package org.midibottleneck.player;

import android.content.Context;
import android.media.midi.MidiDevice;
import android.media.midi.MidiDeviceInfo;
import android.media.midi.MidiManager;
import android.media.midi.MidiOutputPort;
import android.media.midi.MidiReceiver;
import android.os.Handler;
import android.os.HandlerThread;

import org.midibottleneck.core.PlayerBridge;
import org.midibottleneck.core.route.UsbMidiInputs;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

/**
 * MIDI In on Android (DD-234): the input devices are the devices of android.media.midi that have an output
 * port (a keyboard, an interface, a USB class-compliant device: Android lists those too). An opened device's port is
 * connected to a receiver that hands the raw bytes to the native player ({@link PlayerBridge#inputData}).
 *
 * no Android call that can hang runs on the UI thread, and none runs while the player core holds its lock.
 * The opening is done by {@link MidiInPrep} (each Android call on its own thread, 3 s limit, plain "did not answer"
 * sentence); the player calls {@link #prepare} before it asks the core to turn MIDI In on, so the core's {@link #open}
 * only connects an input that is already open, or returns the stored plain sentence. {@link #close} never waits for
 * Android either: the receiver is disconnected at once, the port and device are closed on a background thread.
 */
final class MidiInputHub implements PlayerBridge.InputCatalog {
    static final long OPEN_WAIT_MS = MidiInPrep.DEFAULT_DEADLINE_MS;

    private final MidiManager manager;
    private final HandlerThread worker = new HandlerThread("midibn-midi-in");
    private final Handler handler;
    private final Object lock = new Object();
    private final Map<Long, MidiReceiver> receivers = new HashMap<Long, MidiReceiver>();
    private final Map<Long, MidiDeviceInfo> infoByToken = new HashMap<Long, MidiDeviceInfo>();
    private MidiDeviceInfo[] infos = new MidiDeviceInfo[0];
    private String[] listedNames = new String[0];
    private final MidiInPrep prep;
    private final UsbMidiInputs direct;                       // the "(direct USB)" entries
    private volatile java.util.Set<String> directNames = java.util.Collections.emptySet();

    /**
     * debug aid: when the file files/latencylog exists (made with run-as ... touch files/latencylog), each
     * note-on that arrives is logged (logcat tag midibn-lat) with the time from Android's own timestamp of the message (the
     * moment the MIDI service received it, System.nanoTime clock) to its arrival here. The native side logs the later stages.
     */
    private final boolean latencyLog;

    private static void logArrival(byte[] msg, int offset, int count, long timestamp) {
        for (int i = offset; i + 2 < offset + count; i++) {
            if ((msg[i] & 0xF0) == 0x90 && msg[i + 2] != 0) {
                long now = System.nanoTime();
                android.util.Log.i("midibn-lat", "note " + msg[i + 1] + ": Android MIDI timestamp -> player's receiver "
                    + String.format(java.util.Locale.ROOT, "%.2f", (now - timestamp) / 1e6) + " ms; now_us " + now / 1000);
                return;
            }
        }
    }

    MidiInputHub(Context app) {
        boolean log = false;
        try { log = new java.io.File(app.getFilesDir(), "latencylog").exists(); } catch (RuntimeException ignored) { }
        latencyLog = log;
        direct = new UsbMidiInputs(app);
        manager = (MidiManager) app.getSystemService(Context.MIDI_SERVICE);
        worker.start();
        handler = new Handler(worker.getLooper());
        if (manager != null) {
            manager.registerDeviceCallback(new MidiManager.DeviceCallback() {
                @Override public void onDeviceRemoved(MidiDeviceInfo removed) { deviceRemoved(removed); }
            }, handler);
        }
        prep = new MidiInPrep(new MidiInPrep.Backend() {
            @Override public Object openDevice(String name) throws Exception {
                if (isDirect(name)) {   // our own direct USB input: Android's MIDI service is not used
                    String[] problem = new String[1];
                    UsbMidiInputs.Port port = direct.open(name, problem);
                    if (port == null) throw new MidiInPrep.PlainProblem(problem[0]);
                    return port;
                }
                final MidiDeviceInfo info = infoOf(name);
                if (info == null || manager == null) return null;
                final CountDownLatch done = new CountDownLatch(1);
                final AtomicReference<MidiDevice> box = new AtomicReference<MidiDevice>();
                manager.openDevice(info, new MidiManager.OnDeviceOpenedListener() {
                    @Override public void onDeviceOpened(MidiDevice device) {
                        box.set(device);
                        done.countDown();
                    }
                }, handler);
                done.await(30, TimeUnit.SECONDS);   // MidiInPrep gives up after its own limit; this only ends the thread eventually
                return box.get();
            }

            @Override public Object openPort(Object device) throws Exception {
                if (device instanceof UsbMidiInputs.Port) return device;   // direct USB: the device is the port
                return ((MidiDevice) device).openOutputPort(0);   // a binder call: only ever on a MidiInPrep thread
            }

            @Override public void connect(Object port, final long token) {
                if (port instanceof UsbMidiInputs.Port) { connectDirect((UsbMidiInputs.Port) port, token); return; }
                MidiReceiver receiver = new MidiReceiver() {
                    @Override public void onSend(byte[] msg, int offset, int count, long timestamp) {
                        synchronized (lock) { if (!receivers.containsKey(token)) return; }
                        if (latencyLog) logArrival(msg, offset, count, timestamp);
                        PlayerBridge.inputData(token, msg, offset, count);
                    }
                };
                synchronized (lock) { receivers.put(token, receiver); }
                ((MidiOutputPort) port).connect(receiver);
            }

            @Override public void disconnect(Object port) { }

            @Override public void closeQuietly(Object device, Object port) {
                if (device instanceof UsbMidiInputs.Port || port instanceof UsbMidiInputs.Port) {
                    try { ((UsbMidiInputs.Port) (device instanceof UsbMidiInputs.Port ? device : port)).close(); } catch (RuntimeException ignored) { }
                    return;
                }
                try { if (port != null) ((MidiOutputPort) port).close(); } catch (Exception ignored) { }
                try { if (device != null) ((MidiDevice) device).close(); } catch (Exception ignored) { }
            }
        }, OPEN_WAIT_MS);
    }

    /** True when this phone has the MIDI service at all, or can list USB devices (the direct USB inputs). */
    boolean available() { return manager != null || direct.available(); }

    /** True when {@code name} is a "(direct USB)" input of this hub (read from the USB device list, not Android's MIDI service). */
    boolean isDirect(String name) { return name != null && directNames.contains(name); }

    /** Starts reading a direct USB input for {@code token}: the bytes go to the player like those of Android's receivers. */
    private void connectDirect(UsbMidiInputs.Port port, final long token) {
        synchronized (lock) {
            receivers.put(token, new MidiReceiver() {   // only marks the token as delivering; the bytes come from the USB reader
                @Override public void onSend(byte[] msg, int offset, int count, long timestamp) { }
            });
        }
        port.start(new org.midibottleneck.core.route.UsbMidiReader.Sink() {
            @Override public void bytes(byte[] data, int offset, int length) {
                synchronized (lock) { if (!receivers.containsKey(token)) return; }
                PlayerBridge.inputData(token, data, offset, length);
            }
        }, new org.midibottleneck.core.route.UsbMidiReader.Events() {
            @Override public void onLost(String message, boolean unplugged) {
                PlayerBridge.inputLost(token, message + " MIDI In keeps running with the other inputs. "
                    + "Connect it again and turn MIDI In off and on to use it.");
            }
        });
    }

    /** The pure opener (the player prepares the ticked inputs through it before it turns MIDI In on). */
    MidiInPrep prep() { return prep; }

    private static String nameOf(MidiDeviceInfo info) {
        android.os.Bundle p = info.getProperties();
        String name = p.getString(MidiDeviceInfo.PROPERTY_NAME);
        if (name == null || name.trim().isEmpty()) name = p.getString(MidiDeviceInfo.PROPERTY_PRODUCT);
        // a Bluetooth keyboard is "name (Bluetooth)", the same suffix as in the Output list
        if (info.getType() == MidiDeviceInfo.TYPE_BLUETOOTH) return org.midibottleneck.core.route.BluetoothMidiPlan.entryName(name);
        return name == null ? "" : name;
    }

    private MidiDeviceInfo infoOf(String name) {
        synchronized (lock) {
            for (int i = 0; i < listedNames.length; i++) if (listedNames[i].equals(name)) return infos[i];
        }
        return null;
    }

    @Override public String[] list() {
        // The direct USB entries come first (a USB MIDI device read through our own USB connection: it works for devices whose
        // entry of Android's MIDI service never answers), then Android's own entries, which stay for every device.
        String[] usb = direct.available() ? direct.list() : new String[0];
        directNames = new java.util.HashSet<String>(java.util.Arrays.asList(usb));
        if (manager == null) return usb;
        List<MidiDeviceInfo> found = new ArrayList<MidiDeviceInfo>();
        List<String> raw = new ArrayList<String>();
        for (MidiDeviceInfo info : manager.getDevices()) {
            if (info.getOutputPortCount() <= 0) continue;   // nothing it sends to us
            found.add(info);
            raw.add(nameOf(info));
        }
        String[] names = MidiInModel.uniqueNames(raw.toArray(new String[0]));
        synchronized (lock) {
            infos = found.toArray(new MidiDeviceInfo[0]);
            listedNames = names.clone();
        }
        if (usb.length == 0) return names;
        if (!MidiInDuplicates.showAndroidEntries) {   // step 1.8: a device with a direct entry shows only that one
            List<String> directKeys = new ArrayList<String>(), svcKeys = new ArrayList<String>();
            for (String u : usb) directKeys.add(direct.usbKey(u));
            for (String n : names) svcKeys.add(usbKey(n));
            names = MidiInDuplicates.visibleServiceNames(directKeys, java.util.Arrays.asList(names), svcKeys, false).toArray(new String[0]);
        }
        String[] all = new String[usb.length + names.length];
        System.arraycopy(usb, 0, all, 0, usb.length);
        System.arraycopy(names, 0, all, usb.length, names.length);
        return all;
    }

    /** "vendor:product" in hex when the listed input is a USB device (so the player can tell it is the cable used for output), else "". */
    String usbKey(String inputName) {
        if (isDirect(inputName)) return direct.usbKey(inputName);
        MidiDeviceInfo info = infoOf(inputName);
        if (info == null) return "";
        try {
            android.os.Bundle p = info.getProperties();
            android.hardware.usb.UsbDevice usb = p.getParcelable(MidiDeviceInfo.PROPERTY_USB_DEVICE);
            if (usb == null) return "";
            return String.format("%04x:%04x", usb.getVendorId(), usb.getProductId());
        } catch (RuntimeException e) {
            return "";
        }
    }

    /** Opens the named inputs in the background; {@code done} runs on a background thread. Returns at once. */
    void prepare(List<String> names, MidiInPrep.Done done) {
        list();   // the infos of these names (a quick local read of the system's list)
        prep.prepare(names, done);
    }

    @Override public String open(int index, String name, long token) {
        if (manager == null && !isDirect(name)) return "This phone has no MIDI service, so MIDI In is not available.";
        if (name == null) return "The MIDI input is no longer available. Choose the inputs again.";
        String problem = prep.take(name, token);   // never waits and never calls Android's MIDI service (see MidiInPrep)
        if (problem == null) {
            MidiDeviceInfo info = infoOf(name);
            if (info != null) synchronized (lock) { infoByToken.put(token, info); }
        }
        return problem;
    }

    @Override public void close(long token) {
        synchronized (lock) { receivers.remove(token); infoByToken.remove(token); }   // no delivery for this token from here on
        prep.release(token);   // the close of the port and device runs on a background thread
    }

    private void deviceRemoved(MidiDeviceInfo removed) {
        List<Long> gone = new ArrayList<Long>();
        synchronized (lock) {
            for (Map.Entry<Long, MidiDeviceInfo> e : infoByToken.entrySet()) if (e.getValue().getId() == removed.getId()) gone.add(e.getKey());
        }
        for (Long token : gone) {
            PlayerBridge.inputLost(token, "The MIDI input \"" + nameOf(removed) + "\" was disconnected. MIDI In keeps running with the other inputs. "
                + "Connect it again and turn MIDI In off and on to use it.");
        }
    }

    /** Releases every open input (the app is going away). */
    void shutdown() {
        prep.releaseAll();
    }
}
