package org.midibottleneck.player;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/**
 * Debug builds only (see src/debug/AndroidManifest.xml). Only Android itself may send the notice "headphones were pulled out"; this
 * does what the player does when it arrives, and logs the outcome:
 *
 *   adb shell am broadcast -n org.midibottleneck.player/org.midibottleneck.player.HeadphonesDebugReceiver
 *
 * (the android6 flavor's package is org.midibottleneck.player.android6)
 */
public final class HeadphonesDebugReceiver extends BroadcastReceiver {
    @Override public void onReceive(Context context, Intent intent) {
        android.util.Log.i("midibn-headphones", PlayerHost.get(context).debugHeadphonesPulledOut());
    }
}
