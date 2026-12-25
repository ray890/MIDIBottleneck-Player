package org.midibottleneck.player;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.Handler;
import android.os.Looper;

/**
 * debug builds only (see src/debug/AndroidManifest.xml). Shows the Output box's coloured entry and its brief tooltip
 * without a Bluetooth or USB device, for pictures and checks (choose None in the Output list first):
 *
 *   adb shell am broadcast -n org.midibottleneck.player/org.midibottleneck.player.OutputMarkDebugReceiver --es what lost --es name "FM1 Community_BLE (Bluetooth)" --es address 00:11:22:33:44:55
 *   ... --es what connecting --es name "FM1 Community_BLE" --es address 00:11:22:33:44:55
 *   ... --es what failed --es name "FM1 Community_BLE" --es address 00:11:22:33:44:55
 *   ... --es what lost --es name "FM-1 (direct USB)"       (a USB device: no address)
 *   ... --es what clear
 *
 * (the android6 flavor's package is org.midibottleneck.player.android6). Nothing is saved.
 */
public final class OutputMarkDebugReceiver extends BroadcastReceiver {
    @Override public void onReceive(final Context context, Intent intent) {
        final String what = intent.getStringExtra("what");
        final String name = intent.getStringExtra("name");
        final String address = intent.getStringExtra("address");
        new Handler(Looper.getMainLooper()).post(new Runnable() {
            @Override public void run() {
                PlayerHost.get(context).debugOutputMark(what == null ? "clear" : what, name == null ? "" : name, address == null ? "" : address);
            }
        });
    }
}
