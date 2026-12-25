package org.midibottleneck.player;

import android.content.Context;
import android.content.SharedPreferences;

/** the marker of {@link BluetoothPending} in its own small preferences file, written with commit() (synchronous). */
final class BluetoothPendingStore implements BluetoothPending.Store {
    private static final String KEY = "pending";
    private final SharedPreferences sp;

    BluetoothPendingStore(Context context) {
        sp = context.getApplicationContext().getSharedPreferences("midibn_bt_pending", Context.MODE_PRIVATE);
    }

    @Override public String get() {
        try { return sp.getString(KEY, null); } catch (RuntimeException e) { return null; }
    }

    @Override public void put(String value) { sp.edit().putString(KEY, value).commit(); }

    @Override public void clear() { sp.edit().remove(KEY).commit(); }
}
