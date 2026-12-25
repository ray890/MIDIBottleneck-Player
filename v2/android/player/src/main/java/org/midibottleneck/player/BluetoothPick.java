package org.midibottleneck.player;

import android.annotation.TargetApi;
import android.app.Activity;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.le.ScanFilter;
import android.bluetooth.le.ScanRecord;
import android.bluetooth.le.ScanResult;
import android.companion.AssociationRequest;
import android.companion.BluetoothLeDeviceFilter;
import android.companion.CompanionDeviceManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentSender;
import android.os.Build;
import android.os.ParcelUuid;

import org.midibottleneck.core.route.BluetoothMidiPlan;

import java.util.UUID;

/**
 * Android's own device picker for Bluetooth MIDI (Android 8 and newer). Android searches for devices that offer the
 * Bluetooth MIDI service (on Android 8 to 10 for all Bluetooth LE devices nearby, which Android lists by name: their pickers
 * cannot filter by the service, see BluetoothMidiPlan.PICKER_SERVICE_FILTER_FROM_API) and shows them in its own box; the player gets only the device the user chose, and needs no
 * location or "Nearby devices" permission for it. The player never pairs (bonds) the device: Android's Bluetooth MIDI
 * service does not need it. Opens only when the user taps "Connect a Bluetooth MIDI device...", never by itself.
 */
@TargetApi(26)
final class BluetoothPick {
    private BluetoothPick() {}

    /** The chosen device. */
    static final class Chosen {
        final String address, name;

        Chosen(String address, String name) {
            this.address = address;
            this.name = name;
        }
    }

    interface Failed {
        /** The picker could not be shown or Android's search failed ({@code reason}: Android's own words, may be empty). */
        void failed(String reason);
    }

    /** Asks Android for its picker; the choice comes back through the activity's onActivityResult with {@code requestCode}. */
    static boolean start(final Activity activity, final int requestCode, final Failed failed) {
        if (Build.VERSION.SDK_INT < BluetoothMidiPlan.PICKER_FROM_API) return false;
        final CompanionDeviceManager cdm;
        try {
            cdm = (CompanionDeviceManager) activity.getSystemService(Context.COMPANION_DEVICE_SERVICE);
        } catch (RuntimeException e) {
            return false;
        }
        if (cdm == null) return false;
        BluetoothLeDeviceFilter.Builder fb = new BluetoothLeDeviceFilter.Builder();
        if (BluetoothMidiPlan.pickerFiltersByService(Build.VERSION.SDK_INT)) {   // Android 8-10 cannot (see the plan)
            fb.setScanFilter(new ScanFilter.Builder()
                .setServiceUuid(new ParcelUuid(UUID.fromString(BluetoothMidiPlan.MIDI_SERVICE_UUID))).build());
        }
        BluetoothLeDeviceFilter filter = fb.build();
        AssociationRequest request = new AssociationRequest.Builder().addDeviceFilter(filter).setSingleDevice(false).build();
        try {
            cdm.associate(request, new CompanionDeviceManager.Callback() {
                @SuppressWarnings("deprecation")
                @Override public void onDeviceFound(IntentSender chooser) { launch(activity, chooser, requestCode, failed); }   // Android 8 to 12L

                @Override public void onAssociationPending(IntentSender chooser) { launch(activity, chooser, requestCode, failed); }   // Android 13+

                @Override public void onFailure(CharSequence error) {
                    String reason = error == null ? "" : error.toString();
                    // The user's Cancel also arrives here ("canceled"; Android 13+ "user_rejected" for Cancel and
                    // "Don't allow"); the activity result already says so.
                    if (BluetoothTexts.pickerClosedByUser(reason)) return;
                    failed.failed(reason);
                }
            }, null);
        } catch (RuntimeException e) {
            failed.failed(e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage());
        }
        return true;
    }

    private static void launch(Activity activity, IntentSender chooser, int requestCode, Failed failed) {
        if (activity.isFinishing() || activity.isDestroyed()) return;
        try {
            activity.startIntentSenderForResult(chooser, requestCode, null, 0, 0, 0);
        } catch (IntentSender.SendIntentException | RuntimeException e) {
            failed.failed(e.getMessage() == null ? "" : e.getMessage());
        }
    }

    /** The device chosen in Android's picker, or null (Cancel, nothing usable). Reads only what Android hands over: no permission. */
    @SuppressWarnings("deprecation")
    static Chosen result(int resultCode, Intent data) {
        if (resultCode != Activity.RESULT_OK || data == null) return null;
        String address = "";
        String name = "";
        try {
            Object extra = data.getParcelableExtra(CompanionDeviceManager.EXTRA_DEVICE);
            if (extra instanceof ScanResult) {
                ScanResult r = (ScanResult) extra;
                if (r.getDevice() != null) address = r.getDevice().getAddress();
                ScanRecord record = r.getScanRecord();
                if (record != null && record.getDeviceName() != null) name = record.getDeviceName();   // the advertised name: no permission
            } else if (extra instanceof BluetoothDevice) {
                address = ((BluetoothDevice) extra).getAddress();
            }
            if (Build.VERSION.SDK_INT >= 33) {
                Object a = data.getParcelableExtra(CompanionDeviceManager.EXTRA_ASSOCIATION);
                if (a instanceof android.companion.AssociationInfo) {
                    android.companion.AssociationInfo info = (android.companion.AssociationInfo) a;
                    if ((address == null || address.isEmpty()) && info.getDeviceMacAddress() != null) address = info.getDeviceMacAddress().toString();
                    if (name.isEmpty() && info.getDisplayName() != null) name = info.getDisplayName().toString();
                }
            }
        } catch (RuntimeException e) {
            return null;
        }
        String usable = DialogGuards.usableAddress(address);
        if (usable == null) return null;
        return new Chosen(usable, name);
    }
}
