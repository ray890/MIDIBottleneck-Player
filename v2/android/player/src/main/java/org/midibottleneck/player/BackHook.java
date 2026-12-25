package org.midibottleneck.player;

import android.app.Activity;
import android.os.Build;

/**
 * from Android 13 Back (button and gesture alike) reaches an activity only through a registered
 * OnBackInvokedCallback (Android 16 apps no longer get onBackPressed); before that onBackPressed is called. An activity
 * calls {@link #register} in onCreate and {@link #unregister} in onDestroy, and routes onBackPressed to the same method.
 */
final class BackHook {
    private BackHook() { }

    static Object register(Activity a, final Runnable onBack) {
        if (Build.VERSION.SDK_INT < 33) return null;
        try {
            android.window.OnBackInvokedCallback cb = new android.window.OnBackInvokedCallback() {
                @Override public void onBackInvoked() { onBack.run(); }
            };
            a.getOnBackInvokedDispatcher().registerOnBackInvokedCallback(android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, cb);
            return cb;
        } catch (RuntimeException e) {
            return null;
        }
    }

    static void unregister(Activity a, Object token) {
        if (token == null || Build.VERSION.SDK_INT < 33) return;
        try {
            a.getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback((android.window.OnBackInvokedCallback) token);
        } catch (RuntimeException ignored) { }
    }
}
