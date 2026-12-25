package org.midibottleneck.core.route;

import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbInterface;

/** A {@link UsbDeviceConnection} as the link of {@link UsbConnections}: claim takes the interface from Android's own driver (forced). */
final class UsbDeviceLink implements UsbConnections.Link {
    /** An interface by its number (the same interface read from two device lists is the same key). */
    static final class Ref {
        final UsbInterface iface;
        final int id;

        Ref(UsbInterface iface) {
            this.iface = iface;
            this.id = iface.getId();
        }

        @Override public boolean equals(Object o) { return o instanceof Ref && ((Ref) o).id == id; }

        @Override public int hashCode() { return id; }
    }

    final UsbDeviceConnection connection;

    UsbDeviceLink(UsbDeviceConnection connection) { this.connection = connection; }

    @Override public boolean claim(Object iface) { return connection.claimInterface(((Ref) iface).iface, true); }

    @Override public void release(Object iface) { connection.releaseInterface(((Ref) iface).iface); }

    @Override public void close() { connection.close(); }
}
