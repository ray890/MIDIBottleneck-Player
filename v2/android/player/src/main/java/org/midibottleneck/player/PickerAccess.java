package org.midibottleneck.player;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.Settings;

/**
 * Whether the picker may read the phone's files, and the way to ask. Android 11 and newer: the "All files access" switch on
 * Android's own settings page (the picker opens that page and checks the switch again when the user comes back).
 * Android 10 and older: the normal "allow access to photos and files" box (READ_EXTERNAL_STORAGE; Android 10 reads like
 * older versions because the manifest sets requestLegacyExternalStorage). Backend B (folders granted once) is not built;
 * the picker's Backend interface leaves room for it.
 */
final class PickerAccess {
    private PickerAccess() { }

    static final int REQUEST_READ = 41;

    /** True when plain file reading works now. */
    static boolean granted(Context c) {
        if (Build.VERSION.SDK_INT >= 30) {
            try { return Environment.isExternalStorageManager(); } catch (RuntimeException e) { return false; }
        }
        return c.checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    /** True when the way to get access is a settings page (Android 11 and newer), false for the permission box. */
    static boolean usesSettingsPage() { return Build.VERSION.SDK_INT >= 30; }

    /** Asks (permission box). Android 10 and older only. */
    static void request(Activity a) {
        a.requestPermissions(new String[] { Manifest.permission.READ_EXTERNAL_STORAGE }, REQUEST_READ);
    }

    /** The settings page of this app's "All files access" switch (Android 11 and newer). */
    static Intent allFilesPage(Context c) {
        return new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + c.getPackageName()));
    }

    /** The list of apps with the switch, for a phone that has no page for one app. */
    static Intent allFilesList() { return new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION); }

    /** The app's own settings page (where a refused permission box can be turned on after "don't ask again"). */
    static Intent appDetails(Context c) {
        return new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:" + c.getPackageName()));
    }

    /** True when the permission box will not show again (refused with "don't ask again"). */
    static boolean boxBlocked(Activity a) {
        return Build.VERSION.SDK_INT < 30 && !granted(a) && !a.shouldShowRequestPermissionRationale(Manifest.permission.READ_EXTERNAL_STORAGE);
    }
}
