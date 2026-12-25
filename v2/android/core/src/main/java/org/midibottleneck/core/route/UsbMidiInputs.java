package org.midibottleneck.core.route;

import android.content.Context;
import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbEndpoint;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;

/**
 * The direct USB inputs: the MIDI IN of every class-compliant USB MIDI device (interface class 1 "audio",
 * subclass 3 "MIDI streaming", with a bulk IN endpoint) read through {@link UsbManager} alone, without Android's MIDI
 * service. Reason: for the "USB2.0-MIDI" cable (a CH345 chip) the service's {@code openOutputPort} never returns on the
 * user's phone, so MIDI In through the service is impossible; reading the bulk IN endpoint ourselves works whenever the
 * output does, and one cable can then send and receive at once (the output and the input share one connection,
 * {@link UsbConnections}).
 *
 * An entry is called "&lt;device&gt; (direct USB)", the same text as the device's direct USB output entry. Android's own
 * entries for the same device stay in the MIDI In list next to it. Nothing here needs the native library; the bytes go to a
 * {@link UsbMidiReader.Sink} (the player's {@code PlayerBridge.inputData}).
 *
 * Permission: Android's allow box is shown when the entry is first used (turning MIDI In on), never at start-up. Nothing in
 * this class blocks for long except {@link #open}, which the caller runs off the UI thread.
 */
public final class UsbMidiInputs {
    private static final int USB_CLASS_AUDIO = 1;
    private static final int USB_SUBCLASS_MIDISTREAMING = 3;
    private static final String DIRECT = " (direct USB)";

    private static final class Entry {
        final UsbDevice device;
        final UsbInterface iface;
        final UsbEndpoint in;
        final String name;

        Entry(UsbDevice device, UsbInterface iface, UsbEndpoint in, String name) {
            this.device = device;
            this.iface = iface;
            this.in = in;
            this.name = name;
        }
    }

    private final Context context;
    private final UsbManager manager;
    private volatile List<Entry> entries = new ArrayList<Entry>();

    public UsbMidiInputs(Context context) {
        this.context = context.getApplicationContext();
        UsbManager m = null;
        try {
            m = (UsbManager) this.context.getSystemService(Context.USB_SERVICE);
        } catch (RuntimeException ignored) {
        }
        this.manager = m;
    }

    /** True when this phone can list USB devices at all. */
    public boolean available() {
        if (manager == null) return false;
        try {
            return context.getPackageManager().hasSystemFeature(android.content.pm.PackageManager.FEATURE_USB_HOST);
        } catch (RuntimeException e) {
            return false;
        }
    }

    /** Reads the system's USB device list again: one "(direct USB)" entry per device that has a MIDI streaming interface with an IN endpoint. */
    public String[] list() {
        List<Entry> found = new ArrayList<Entry>();
        if (manager != null) {
            java.util.HashMap<String, UsbDevice> devices;
            try {
                devices = manager.getDeviceList();
            } catch (RuntimeException e) {
                devices = new HashMap<String, UsbDevice>();
            }
            List<String> keys = new ArrayList<String>(devices.keySet());
            Collections.sort(keys);
            for (String key : keys) {
                UsbDevice d = devices.get(key);
                for (int i = 0; i < d.getInterfaceCount(); i++) {
                    UsbInterface iface = d.getInterface(i);
                    if (iface.getInterfaceClass() != USB_CLASS_AUDIO || iface.getInterfaceSubclass() != USB_SUBCLASS_MIDISTREAMING) continue;
                    UsbEndpoint in = null;
                    for (int e = 0; e < iface.getEndpointCount() && in == null; e++) {
                        UsbEndpoint ep = iface.getEndpoint(e);
                        if (ep.getType() == UsbConstants.USB_ENDPOINT_XFER_BULK && ep.getDirection() == UsbConstants.USB_DIR_IN) in = ep;
                    }
                    if (in != null) {
                        found.add(new Entry(d, iface, in, UsbMidiRoute.displayName(d) + DIRECT));
                        break;   // one entry per device
                    }
                }
            }
        }
        entries = found;
        String[] names = new String[found.size()];
        for (int i = 0; i < names.length; i++) names[i] = found.get(i).name;
        return names;
    }

    /** True when {@code name} is an entry of this class (the text ends with "(direct USB)"). */
    public static boolean isDirectName(String name) { return name != null && name.endsWith(DIRECT); }

    private Entry byName(String name) {
        if (name == null) return null;
        for (Entry e : entries) if (name.equals(e.name)) return e;
        return null;
    }

    /** "vendor:product" in hex of the listed device, or "" when {@code name} is not an entry here. */
    public String usbKey(String name) {
        Entry e = byName(name);
        return e == null ? "" : String.format("%04x:%04x", e.device.getVendorId(), e.device.getProductId());
    }

    /**
     * An input opened for reading: holds the shared connection. {@link #start} begins reading, {@link #close} stops it and
     * lets go of the connection (the output of the same device keeps working).
     */
    public static final class Port {
        private final UsbConnections.Lease lease;
        private final UsbDeviceConnection connection;
        private final UsbEndpoint in;
        private final UsbDevice device;
        private final UsbManager manager;
        private final String name;
        private UsbMidiReader reader;
        private boolean closed;

        Port(UsbConnections.Lease lease, UsbEndpoint in, UsbDevice device, UsbManager manager, String name) {
            this.lease = lease;
            this.connection = ((UsbDeviceLink) lease.link()).connection;
            this.in = in;
            this.device = device;
            this.manager = manager;
            this.name = name;
        }

        /** Starts reading; the sink gets raw MIDI bytes, {@code events} hears once when the device stops delivering. */
        public synchronized void start(UsbMidiReader.Sink sink, UsbMidiReader.Events events) {
            if (closed || reader != null) return;
            reader = new UsbMidiReader(new UsbInTransport() {
                @Override public int bulkIn(byte[] buffer, int offset, int length, int timeoutMs) {
                    return connection.bulkTransfer(in, buffer, length, timeoutMs);   // offset is always 0 here
                }

                @Override public boolean deviceGone() {
                    try {
                        for (UsbDevice d : manager.getDeviceList().values()) if (d.getDeviceId() == device.getDeviceId()) return false;
                        return true;
                    } catch (RuntimeException e) {
                        return false;
                    }
                }
            }, in.getMaxPacketSize(), name, sink, events);
            reader.start();
        }

        /** Stops reading and lets go of the connection. Slow (releases the interface when nobody else uses it): not on the UI thread. */
        public void close() {
            UsbMidiReader r;
            synchronized (this) {
                if (closed) return;
                closed = true;
                r = reader;
                reader = null;
            }
            if (r != null) r.close();
            lease.release();
        }
    }

    /**
     * Opens the entry: needs Android's permission (asked here, the answer comes later and MIDI In is turned on again) and
     * the shared connection. Returns the port, or null with a plain sentence in {@code problem[0]}.
     */
    public Port open(String name, String[] problem) {
        Entry e = byName(name);
        if (e == null) {
            list();
            e = byName(name);
        }
        if (e == null || manager == null) { problem[0] = "That USB MIDI device is no longer available. Choose the inputs again."; return null; }
        boolean allowed = false;
        try {
            allowed = manager.hasPermission(e.device);
        } catch (RuntimeException ignored) {
        }
        if (!allowed) {
            UsbMidiRoute.askPermissionFor(context, e.device);
            problem[0] = "Android is asking whether this app may use \"" + name + "\". Choose Allow, then turn MIDI In on again.";
            return null;
        }
        final UsbDevice toOpen = e.device;
        UsbConnections.Result got = UsbConnections.SHARED.acquire(e.device.getDeviceId(), new UsbConnections.Opener() {
            @Override public UsbConnections.Link open() {
                UsbDeviceConnection c = manager.openDevice(toOpen);
                return c == null ? null : new UsbDeviceLink(c);
            }
        }, new UsbDeviceLink.Ref(e.iface));
        if (got.lease == null) {
            problem[0] = got.failure == UsbConnections.OPEN_FAILED
                ? "The USB device could not be opened. Unplug it and plug it in again."
                : "Another app or the system is using the USB device and would not let go. Close the other app, or unplug the device and plug it in again.";
            return null;
        }
        return new Port(got.lease, e.in, e.device, manager, name);
    }
}
