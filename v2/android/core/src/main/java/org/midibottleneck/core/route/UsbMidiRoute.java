package org.midibottleneck.core.route;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbEndpoint;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;
import android.os.Build;

import java.util.ArrayList;
import java.util.List;

/**
 * The direct USB route: drives a class-compliant USB MIDI 1.0 device (interface class 1 "audio", subclass 3 "MIDI
 * streaming", with a bulk OUT endpoint) through {@link UsbManager} alone, without Android's MIDI service. Reasons: that
 * service opens the device's ALSA ports in a way that makes some devices hang every app that uses it (the "USB2.0-MIDI"
 * cable with a CH345 chip does), and a bulk transfer returns when the device has taken the data, so the time inside each
 * write is the real time the device needed.
 *
 * Sending: the engine's bytes go to {@link UsbMidiSender} (USB-MIDI packets, one sender thread, bulk transfers; how many packets
 * go into a transfer is the live {@link #SEND_MODE}: one packet each by default, "honest"; finite timeout). Cable 0 only. Permission: a device is listed as soon as it is plugged in (listing needs
 * no permission) and the player asks Android for it only when the user is about to use it ({@link #askPermission}, called
 * for a pick or Play; there is no USB_DEVICE_ATTACHED filter in the manifest any more); {@link #needsPermission} tells the
 * player whether to ask, the answer arrives as {@link Listener#onPermissionAnswer}, and a granted answer also reports a
 * device change. {@link #open} without the permission asks as a safety net and returns {@link #PERMISSION_PENDING}.
 *
 * Works from Android 6 (both flavors); nothing here needs the native library except attaching to the engine's output.
 */
public final class UsbMidiRoute implements MidiRoute, ByteSink {
    /** Same text as the player's catalog constant: the dialog is open, not an error. */
    public static final String PERMISSION_PENDING = "Waiting for permission to use the USB device.";

    private static final int USB_CLASS_AUDIO = 1;
    private static final int USB_SUBCLASS_MIDISTREAMING = 3;
    private static final int BULK_TIMEOUT_MS = 1000;
    private static final int QUEUE_BYTES = 4096;
    private static final int STUCK_MS = 1000;
    /** Option "USB sending" (default Honest: one packet per transfer). Applies live, also to an open device. */
    public static final java.util.concurrent.atomic.AtomicReference<UsbSendMode> SEND_MODE = UsbSendChoice.NORMAL;

    private final Context context;
    private final UsbManager manager;
    private final String permissionAction;
    private final MidiBatcher batcher = new MidiBatcher(this);
    private volatile Listener listener;
    private volatile UsbMidiSender sender;
    private volatile UsbDevice openDevice;
    private volatile String error;
    private volatile boolean lost;
    /** The plain sentence of the unplug once the system (or the failed-transfer check) found the open device gone, else null. */
    private volatile String detachMessage;
    private volatile boolean unpluggedTold;   // the player was told "really unplugged" for the device that is open
    /** The sender of the open device of the app (one at a time), for the statistics. */
    private static volatile UsbMidiSender activeSender;
    private static volatile String activeKey = "";
    private static volatile String activeLabel = "";

    /** The {@link UsbSendChoice#key} of the open direct USB output, or "" when none is open. Any thread. */
    public static String activeDeviceKey() { return activeSender == null ? "" : activeKey; }

    /** The name of the open direct USB output for the "USB sending" window, or "". */
    public static String activeDeviceLabel() { return activeSender == null ? "" : activeLabel; }

    /** Key of a device for the mark: ids, product text, and the serial when Android lets the app read it. */
    static String sendKey(UsbDevice d) {
        String product = null, serial = null;
        try { if (Build.VERSION.SDK_INT >= 21) product = d.getProductName(); } catch (RuntimeException ignored) { }
        try { if (Build.VERSION.SDK_INT >= 21) serial = d.getSerialNumber(); } catch (RuntimeException ignored) { }   // SecurityException without permission
        return UsbSendChoice.key(d.getVendorId(), d.getProductId(), product, serial);
    }
    private boolean attachedToEngine;
    private boolean receiverRegistered;
    private volatile List<Found> found = new ArrayList<Found>();
    private String openedName = "";

    /** One usable USB MIDI output found on the bus. */
    private static final class Found {
        final UsbDevice device;
        final UsbInterface iface;
        final UsbEndpoint out;
        final String name;
        /** Whether Android has allowed this app to use the device (read at the last list, updated by the answer). */
        volatile boolean permitted;

        Found(UsbDevice device, UsbInterface iface, UsbEndpoint out, String name) {
            this.device = device;
            this.iface = iface;
            this.out = out;
            this.name = name;
        }
    }

    public UsbMidiRoute(Context context) {
        this.context = context.getApplicationContext();
        UsbManager m = null;
        try {
            m = (UsbManager) this.context.getSystemService(Context.USB_SERVICE);
        } catch (RuntimeException ignored) {
        }
        this.manager = m;
        this.permissionAction = this.context.getPackageName() + ".USB_MIDI_PERMISSION";
    }

    @Override public String name() { return "Direct USB MIDI"; }

    @Override public boolean isDirectUsb() { return true; }

    @Override public boolean isAvailable() {
        if (manager == null) return false;
        try {
            return context.getPackageManager().hasSystemFeature(PackageManager.FEATURE_USB_HOST);
        } catch (RuntimeException e) {
            return false;
        }
    }

    // ------------------------------------------------------------------------------------------ the device list

    private List<Found> scan() {
        List<Found> list = new ArrayList<Found>();
        if (manager == null) return list;
        java.util.HashMap<String, UsbDevice> devices;
        try {
            devices = manager.getDeviceList();
        } catch (RuntimeException e) {
            return list;
        }
        List<String> keys = new ArrayList<String>(devices.keySet());
        java.util.Collections.sort(keys);
        for (String key : keys) {
            UsbDevice d = devices.get(key);
            for (int i = 0; i < d.getInterfaceCount(); i++) {
                UsbInterface iface = d.getInterface(i);
                if (iface.getInterfaceClass() != USB_CLASS_AUDIO || iface.getInterfaceSubclass() != USB_SUBCLASS_MIDISTREAMING) continue;
                UsbEndpoint out = null;
                for (int e = 0; e < iface.getEndpointCount() && out == null; e++) {
                    UsbEndpoint ep = iface.getEndpoint(e);
                    if (ep.getType() == UsbConstants.USB_ENDPOINT_XFER_BULK && ep.getDirection() == UsbConstants.USB_DIR_OUT) out = ep;
                }
                if (out != null) {
                    // Listing needs no permission: the entry shows as soon as the device is plugged in.
                    Found f = new Found(d, iface, out, displayName(d) + " (direct USB)");
                    try {
                        f.permitted = manager.hasPermission(d);
                    } catch (RuntimeException ignored) {
                    }
                    list.add(f);
                    break;   // one entry per device
                }
            }
        }
        return list;
    }

    static String displayName(UsbDevice d) {
        String product = null;
        try {
            if (Build.VERSION.SDK_INT >= 21) product = d.getProductName();
        } catch (RuntimeException ignored) {
        }
        if (product != null && !product.trim().isEmpty()) return product.trim();
        return String.format("USB MIDI device %04x:%04x", d.getVendorId(), d.getProductId());
    }

    @Override public String[] listDevices() {
        ensureReceiver();
        List<Found> now = scan();
        found = now;
        String[] names = new String[now.size()];
        for (int i = 0; i < names.length; i++) names[i] = now.get(i).name;
        return names;
    }

    @Override public RouteDevice[] describeDevices() {
        listDevices();
        List<Found> now = found;
        RouteDevice[] devices = new RouteDevice[now.size()];
        for (int i = 0; i < devices.length; i++) {
            UsbDevice d = now.get(i).device;
            String maker = "", prod = "", ver = "";
            try {
                if (Build.VERSION.SDK_INT >= 21) {
                    String m = d.getManufacturerName(), p = d.getProductName();
                    maker = m == null ? "" : m;
                    prod = p == null ? "" : p;
                }
                if (Build.VERSION.SDK_INT >= 23) {
                    String v = d.getVersion();   // bcdDevice as "2.54"
                    ver = v == null ? "" : v;
                }
            } catch (RuntimeException ignored) {
            }
            String usbInfo = UsbDeviceNotes.info(d.getVendorId(), d.getProductId(), ver, now.get(i).out.getMaxPacketSize());
            devices[i] = new RouteDevice(i, d.getDeviceId(), now.get(i).name, maker, prod, "USB", 0, "", 1, usbInfo);
        }
        return devices;
    }

    private Found byName(String deviceName) {
        if (deviceName == null) return null;
        for (Found f : found) if (deviceName.equals(f.name)) return f;
        return null;
    }

    /** "vendor:product:serial" in hex of the listed device; the serial is empty when Android does not let the app read it. Never blocks. */
    @Override public String deviceIdentity(String deviceName) {
        Found f = byName(deviceName);
        if (f == null) return "";
        String serial = "";
        try {
            if (Build.VERSION.SDK_INT >= 21 && f.permitted) {
                String s = f.device.getSerialNumber();
                if (s != null) serial = s.trim();
            }
        } catch (RuntimeException ignored) {   // SecurityException without the permission
        }
        return String.format("%04x:%04x:%s", f.device.getVendorId(), f.device.getProductId(), serial);
    }

    /** True when the device is listed and Android has not (yet) allowed this app to use it. Reads the last list; never blocks. */
    @Override public boolean needsPermission(String deviceName) {
        Found f = byName(deviceName);
        return f != null && !f.permitted;
    }

    /**
     * Shows Android's "Allow the app to access the USB device?" dialog and returns at once. Called only when the user is
     * about to use the device (picked it, or pressed Play): never at start-up and never when the device is plugged in.
     * The answer comes through {@link Listener#onPermissionAnswer}.
     */
    @Override public void askPermission(String deviceName) {
        ensureReceiver();
        Found f = byName(deviceName);
        if (f == null || manager == null) return;
        boolean already = false;
        try {
            already = manager.hasPermission(f.device);
        } catch (RuntimeException ignored) {
        }
        if (already) {   // allowed meanwhile (for example "use by default" was ticked earlier): no dialog needed
            f.permitted = true;
            Listener l = listener;
            if (l != null) l.onPermissionAnswer(f.name, true);
            return;
        }
        requestPermission(f.device);
    }

    // ----------------------------------------------------------------------------------------- open and close

    @Override public String open(int index) {
        close();
        error = null;
        lost = false;
        ensureReceiver();
        List<Found> now = found;
        if (index < 0 || index >= now.size()) { now = scan(); found = now; }
        if (index < 0 || index >= now.size()) return "That USB MIDI device is no longer available. Choose the output again.";
        Found f = now.get(index);
        if (manager == null) return "This phone does not offer USB host mode.";
        if (!manager.hasPermission(f.device)) {
            // The player asks before it opens (PlayerHost: pick or Play); this is only the safety net when an open arrives
            // without the permission, and it still never happens at start-up or on plug-in (those do not open).
            f.permitted = false;
            requestPermission(f.device);
            return PERMISSION_PENDING;
        }
        f.permitted = true;
        final UsbDevice toOpen = f.device;
        // One connection per device, shared with the direct USB input of the same device: a cable that sends
        // and receives uses one claim of its interface.
        UsbConnections.Result got = UsbConnections.SHARED.acquire(f.device.getDeviceId(), new UsbConnections.Opener() {
            @Override public UsbConnections.Link open() {
                UsbDeviceConnection c = manager.openDevice(toOpen);
                return c == null ? null : new UsbDeviceLink(c);
            }
        }, new UsbDeviceLink.Ref(f.iface));
        if (got.lease == null) {
            if (got.failure == UsbConnections.OPEN_FAILED) return "The USB device could not be opened. Unplug it and plug it in again.";
            return "Another app or the system is using the USB device and would not let go. Close the other app, or unplug the device and plug it in again.";
        }
        RouteNative.claimRoute(this);
        batcher.clear();
        detachMessage = null;
        unpluggedTold = false;
        int packet = f.out.getMaxPacketSize();
        UsbMidiSender s = UsbMidiSender.withSource(new ConnectionTransport(got.lease, f.out), 0, packet <= 0 ? 32 : packet,
            BULK_TIMEOUT_MS, QUEUE_BYTES, STUCK_MS, new UsbMidiSender.Events() {
                @Override public void onFailed(String message) { if (!lost) deviceGone(message, true); }   // an unplug was told already

                @Override public String deviceUnplugged(long graceMs) { return checkUnplugged(toOpen, graceMs); }
            }, UsbSendChoice.sourceFor(sendKey(f.device)));
        sender = s;
        activeKey = sendKey(f.device);
        activeLabel = f.name + " [USB " + String.format("%04x:%04x", f.device.getVendorId(), f.device.getProductId()) + "]";
        activeSender = s;
        openDevice = f.device;
        openedName = f.name;
        if (RouteNative.nativeAvailable()) {
            String problem = RouteNative.attachJava(this);
            if (problem != null) {
                detachAll();
                RouteNative.releaseRoute(this);
                return problem;
            }
            attachedToEngine = true;
        }
        return null;
    }

    /**
     * How long close() waits for the interface to be released. The rule: one USB MIDI device is open through
     * ONE route at a time. This route claims the device's interface (forcing Android's own driver off it); while it is
     * claimed, a port of the same device opened through Android's MIDI service (MIDI In) never answers. So the claim is
     * given back (releaseInterface + close) before any service port of that device is opened, and a service port of the
     * device is closed before this route opens it. close() is called off the UI thread.
     */
    static final long RELEASE_WAIT_MS = 1500;

    @Override public void close() {
        UsbMidiSender s = sender;
        detachAll();
        RouteNative.releaseRoute(this);
        if (s != null) s.awaitReleased(RELEASE_WAIT_MS);   // returns after the interface is released, or after the wait (a stuck transfer)
    }

    private void detachAll() {
        if (attachedToEngine) {
            attachedToEngine = false;
            RouteNative.detach();
        }
        UsbMidiSender s = sender;
        sender = null;
        openDevice = null;
        if (activeSender == s) activeSender = null;
        batcher.reset();
        if (s != null) s.close(300);   // lets the last messages (the panic) out, then releases the interface off-thread
    }

    /**
     * The "Messages per transfer" figure of the open USB device (real counts of finished transfers), or null when no direct
     * USB output is open. Any thread.
     */
    public static UsbSendStats statistics() {
        UsbMidiSender s = activeSender;
        return s == null ? null : s.sendStats();
    }

    private String unpluggedText() { return "The USB MIDI device \"" + openedName + "\" was unplugged. Choose the output again."; }

    /**
     * A transfer failed (sender thread, before the failure is visible): was the device unplugged? The failed transfer comes a
     * little before the system's detach notice, so this waits up to {@code graceMs} for the notice or for the device to
     * leave the system's list. When it was, the player is told here (device lost, then really unplugged: DD-220's quiet
     * path) and the plain sentence is returned; a failing cable that stays listed returns null.
     */
    private String checkUnplugged(final UsbDevice device, long graceMs) {
        String known = detachMessage;
        if (known != null) return known;
        if (manager == null) return null;
        boolean gone = UsbUnplugCheck.await(new UsbUnplugCheck.Probe() {
            @Override public boolean yes() { return detachMessage != null; }
        }, new UsbUnplugCheck.Probe() {
            @Override public boolean yes() {
                try {
                    for (UsbDevice d : manager.getDeviceList().values()) if (d.getDeviceId() == device.getDeviceId()) return true;
                    return false;
                } catch (RuntimeException e) {
                    return true;   // cannot tell: not an unplug
                }
            }
        }, graceMs);
        if (!gone) return null;
        String message = detachMessage;
        if (message == null) {
            message = unpluggedText();
            detachMessage = message;
        }
        if (!lost) deviceGone(message, true);
        if (!unpluggedTold) {
            unpluggedTold = true;
            Listener l = listener;
            if (l != null) l.onDeviceUnplugged(message);   // before the failure reaches the engine
        }
        return message;
    }

    @Override public boolean isOpen() { return sender != null; }

    /** Messages the open device has actually taken (lock-free, cheap), or 0 when nothing is open; with {@link #packetsAccepted} it gives the lag. */
    public long packetsCompleted() { UsbMidiSender s = sender; return s == null ? 0 : s.packetsCompleted(); }

    public long packetsAccepted() { UsbMidiSender s = sender; return s == null ? 0 : s.packetsAccepted(); }

    @Override public boolean isLost() { return lost; }

    @Override public String lastError() { return error; }

    @Override public void setListener(Listener l) { listener = l; }

    // ----------------------------------------------------------------------------------------------- sending

    @Override public boolean sendBytes(byte[] data, int offset, int length) { return write(data, offset, length); }

    @Override public boolean write(byte[] data, int offset, int length) {
        UsbMidiSender s = sender;
        if (s == null) {
            if (error == null) error = "No MIDI output device is open.";
            return false;
        }
        if (s.send(data, offset, length)) return true;
        String f = s.failure();
        error = f != null ? f : "The USB MIDI device is closed.";
        return false;
    }

    @Override public void discardPending() {
        UsbMidiSender s = sender;
        batcher.reset();
        if (s != null) s.discardPending();
    }

    @Override public boolean sendShort(int packed) { return sender != null && batcher.sendShort(packed); }

    @Override public boolean sendLong(byte[] data, int offset, int length) { return sender != null && batcher.sendLong(data, offset, length); }

    @Override public void beginBatch() { batcher.beginBatch(); }

    @Override public void endBatch() { if (sender != null) batcher.endBatch(); }

    @Override public void panic() { if (sender != null) batcher.panic(); }

    // ----------------------------------------------------------------------------- unplugging and permission

    /** The device failed or went away: later sends fail with {@code message}, the player is told. */
    private void deviceGone(String message, boolean tellListener) {
        lost = true;
        error = message;
        batcher.markLost(message);
        if (attachedToEngine) RouteNative.setLost(message);
        Listener l = listener;
        if (tellListener && l != null) l.onDeviceLost(message);
    }

    private void requestPermission(UsbDevice device) { askPermissionFor(context, device); }

    /**
     * Shows Android's "Allow the app to access the USB device?" box. The answer goes to the route's receiver (it is
     * registered as soon as the route lists devices), which tells the player; the direct USB input uses the same call.
     */
    static void askPermissionFor(Context ctx, UsbDevice device) {
        Context app = ctx.getApplicationContext();
        UsbManager m = (UsbManager) app.getSystemService(Context.USB_SERVICE);
        if (m == null) return;
        int flags = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= 31) flags |= PendingIntent.FLAG_MUTABLE;   // the system adds the answer to the intent
        Intent intent = new Intent(app.getPackageName() + ".USB_MIDI_PERMISSION").setPackage(app.getPackageName());
        PendingIntent pending = PendingIntent.getBroadcast(app, 0, intent, flags);
        try {
            m.requestPermission(device, pending);
        } catch (RuntimeException ignored) {
        }
    }

    private synchronized void ensureReceiver() {
        if (receiverRegistered) return;
        IntentFilter filter = new IntentFilter();
        filter.addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED);
        filter.addAction(UsbManager.ACTION_USB_DEVICE_DETACHED);
        filter.addAction(permissionAction);
        try {
            if (Build.VERSION.SDK_INT >= 33) context.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED);
            else context.registerReceiver(receiver, filter);
            receiverRegistered = true;
        } catch (RuntimeException ignored) {
        }
    }

    /** Frees the broadcast receiver. The route is not used afterwards. */
    public synchronized void release() {
        close();
        if (receiverRegistered) {
            receiverRegistered = false;
            try { context.unregisterReceiver(receiver); } catch (RuntimeException ignored) { }
        }
    }

    private final BroadcastReceiver receiver = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent intent) {
            String action = intent.getAction();
            if (action == null) return;
            UsbDevice device = intent.getParcelableExtra(UsbManager.EXTRA_DEVICE);
            Listener l = listener;
            if (UsbManager.ACTION_USB_DEVICE_DETACHED.equals(action)) {
                UsbDevice mine = openDevice;
                if (mine != null && device != null && mine.getDeviceId() == device.getDeviceId()) {
                    final String message = unpluggedText();
                    detachMessage = message;
                    if (!lost) deviceGone(message, true);   // the failed-transfer check may have told the player already
                    if (!unpluggedTold) {
                        unpluggedTold = true;
                        if (l != null) l.onDeviceUnplugged(message);   // the system reported the removal: not a failing cable
                    }
                    UsbMidiSender s = sender;
                    sender = null;
                    openDevice = null;
                    if (activeSender == s) activeSender = null;
                    if (s != null) s.close(0);
                }
                if (l != null) l.onDevicesChanged();
            } else if (UsbManager.ACTION_USB_DEVICE_ATTACHED.equals(action)) {
                if (l != null) l.onDevicesChanged();
            } else if (permissionAction.equals(action)) {
                boolean granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false);
                String name = null;
                if (device != null) {
                    for (Found f : found) {
                        if (f.device.getDeviceId() == device.getDeviceId()) { f.permitted = granted; name = f.name; }
                    }
                }
                if (l != null) {
                    if (name != null) l.onPermissionAnswer(name, granted);
                    if (granted) l.onDevicesChanged();   // allowed: the player opens the device (refused: it says so, no new request)
                }
            }
        }
    };

    // ------------------------------------------------------------------------------------- the real transport

    /**
     * UsbDeviceConnection.bulkTransfer on the MIDI OUT endpoint; from Android 8 also UsbRequest queueing (several transfers
     * in flight, only when the user chose "Large batches" with more than one in flight).
     */
    private static final class ConnectionTransport implements UsbTransport {
        private final UsbConnections.Lease lease;
        private final UsbDeviceConnection connection;
        private final UsbEndpoint out;
        private final int bufferSize;
        private final Object requestLock = new Object();
        private final java.util.ArrayDeque<android.hardware.usb.UsbRequest> free = new java.util.ArrayDeque<android.hardware.usb.UsbRequest>();
        private final java.util.ArrayDeque<android.hardware.usb.UsbRequest> busy = new java.util.ArrayDeque<android.hardware.usb.UsbRequest>();
        private boolean closed;

        ConnectionTransport(UsbConnections.Lease lease, UsbEndpoint out) {
            this.lease = lease;
            this.connection = ((UsbDeviceLink) lease.link()).connection;
            this.out = out;
            int packet = out.getMaxPacketSize();
            this.bufferSize = packet <= 0 ? 32 : Math.max(packet, 64);
        }

        @Override public int maxInFlight() { return Build.VERSION.SDK_INT >= 26 ? UsbSendMode.MAX_IN_FLIGHT : 1; }

        @Override public boolean submit(byte[] data, int offset, int length) {
            if (Build.VERSION.SDK_INT < 26 || length > bufferSize) return false;
            synchronized (requestLock) {
                if (closed) return false;
                android.hardware.usb.UsbRequest r = free.poll();
                if (r == null) {
                    r = new android.hardware.usb.UsbRequest();
                    if (!r.initialize(connection, out)) { r.close(); return false; }
                    r.setClientData(java.nio.ByteBuffer.allocateDirect(bufferSize));
                }
                java.nio.ByteBuffer b = (java.nio.ByteBuffer) r.getClientData();
                b.clear();
                b.put(data, offset, length);
                b.flip();
                if (!r.queue(b)) { r.close(); return false; }
                busy.add(r);
                return true;
            }
        }

        @Override public int awaitOne(int timeoutMs) {
            if (Build.VERSION.SDK_INT < 26) return -1;
            android.hardware.usb.UsbRequest done;
            try {
                done = connection.requestWait(timeoutMs);
            } catch (java.util.concurrent.TimeoutException e) {
                return -1;
            } catch (RuntimeException e) {
                return -1;
            }
            if (done == null) return -1;
            synchronized (requestLock) {
                if (!busy.remove(done)) return -1;
                java.nio.ByteBuffer b = (java.nio.ByteBuffer) done.getClientData();
                int n = b == null ? 0 : b.position();   // the system advances the position by the bytes transferred
                free.add(done);
                return n > 0 ? n : -1;
            }
        }

        @Override public int bulkOut(byte[] data, int offset, int length, int timeoutMs) {
            if (Build.VERSION.SDK_INT >= 18) return connection.bulkTransfer(out, data, offset, length, timeoutMs);
            byte[] copy = new byte[length];
            System.arraycopy(data, offset, copy, 0, length);
            return connection.bulkTransfer(out, copy, length, timeoutMs);
        }

        @Override public void close() {
            synchronized (requestLock) {
                closed = true;
                for (android.hardware.usb.UsbRequest r : busy) { try { r.cancel(); } catch (RuntimeException ignored) { } }
                for (android.hardware.usb.UsbRequest r : busy) { try { r.close(); } catch (RuntimeException ignored) { } }
                for (android.hardware.usb.UsbRequest r : free) { try { r.close(); } catch (RuntimeException ignored) { } }
                busy.clear();
                free.clear();
            }
            lease.release();   // the last user of the device releases the interface and closes the connection
        }
    }
}
