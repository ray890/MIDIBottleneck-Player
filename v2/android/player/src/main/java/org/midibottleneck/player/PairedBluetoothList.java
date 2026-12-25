package org.midibottleneck.player;

import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothManager;
import android.content.Context;
import android.os.Build;

import org.midibottleneck.core.route.BluetoothMidiPlan;

import java.util.ArrayList;
import java.util.List;
import java.util.Set;

/**
 * Android 6 and 7 only (the private Android 6+ build): those versions have no device picker, so the player lists the
 * devices already paired in Android's Bluetooth settings. Reading that list and the devices' names needs the old
 * "Bluetooth" permission, which Android grants at install without a box; the Android 6+ build declares it only up to
 * Android 7.1 (API 25). This is the only place in the player that reads the paired list or a device name; on Android 8
 * and newer it returns nothing (the picker is used there).
 */
final class PairedBluetoothList {
    private PairedBluetoothList() {}

    /** The paired devices that may speak Bluetooth MIDI (Bluetooth LE or dual), as {name, address}; empty on Android 8+. */
    static List<String[]> read(Context context) {
        List<String[]> out = new ArrayList<String[]>();
        if (Build.VERSION.SDK_INT > BluetoothMidiPlan.PAIRED_LIST_UP_TO_API) return out;
        try {
            BluetoothManager bm = (BluetoothManager) context.getSystemService(Context.BLUETOOTH_SERVICE);
            BluetoothAdapter adapter = bm == null ? null : bm.getAdapter();
            if (adapter == null) return out;
            Set<BluetoothDevice> paired = adapter.getBondedDevices();
            if (paired == null) return out;
            for (BluetoothDevice d : paired) {
                if (d.getType() == BluetoothDevice.DEVICE_TYPE_CLASSIC) continue;   // Bluetooth MIDI is Bluetooth LE
                String name = d.getName();
                out.add(new String[] { name == null || name.trim().isEmpty() ? d.getAddress() : name.trim(), d.getAddress() });
            }
        } catch (RuntimeException e) {   // SecurityException if the install-time permission is missing on an unusual phone
            return new ArrayList<String[]>();
        }
        return out;
    }
}
