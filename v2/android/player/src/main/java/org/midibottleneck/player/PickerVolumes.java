package org.midibottleneck.player;

import android.content.Context;
import android.os.Build;
import android.os.Environment;
import android.os.StatFs;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;

import org.midibottleneck.player.picker.FileBackend;
import org.midibottleneck.player.picker.Volume;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/**
 * The storage places the phone sees: internal storage first, then every mounted card or USB disk found under /storage (and, on
 * Android 11 and newer, the ones Android's storage service lists). A disk is called a USB disk when Android describes it as
 * one, else an SD card. Free space comes from the file system. Reads only.
 */
final class PickerVolumes implements FileBackend.VolumeSource {
    private final Context context;

    PickerVolumes(Context c) { context = c.getApplicationContext(); }

    @Override public List<Volume> volumes() {
        List<Volume> out = new ArrayList<Volume>();
        File primary = Environment.getExternalStorageDirectory();
        String primaryPath = primary.getPath();
        out.add(make("Internal storage", primary, Volume.INTERNAL));
        List<File> others = new ArrayList<File>();
        File[] kids = new File("/storage").listFiles();
        if (kids != null) for (File k : kids) {
            String n = k.getName();
            if (n.equals("self") || n.equals("emulated") || !k.isDirectory() || !k.canRead()) continue;
            others.add(k);
        }
        StorageManager sm = null;
        try { sm = (StorageManager) context.getSystemService(Context.STORAGE_SERVICE); } catch (RuntimeException ignored) { }
        if (Build.VERSION.SDK_INT >= 30 && sm != null) {
            try {
                for (StorageVolume sv : sm.getStorageVolumes()) {
                    File d = sv.getDirectory();
                    if (d != null && !sv.isPrimary() && !others.contains(d) && d.canRead()) others.add(d);
                }
            } catch (RuntimeException ignored) { }
        }
        int sdCount = 0, usbCount = 0;
        for (File f : others) {
            if (f.getPath().equals(primaryPath)) continue;
            boolean usb = false;
            if (Build.VERSION.SDK_INT >= 24 && sm != null) {
                try {
                    StorageVolume sv = sm.getStorageVolume(f);
                    if (sv != null) {
                        if (!Environment.MEDIA_MOUNTED.equals(sv.getState()) && !Environment.MEDIA_MOUNTED_READ_ONLY.equals(sv.getState())) continue;
                        String d = sv.getDescription(context);
                        usb = d != null && d.toLowerCase(java.util.Locale.ROOT).contains("usb");
                    }
                } catch (RuntimeException ignored) { }
            }
            String label = usb ? (++usbCount == 1 ? "USB storage" : "USB storage " + usbCount) : (++sdCount == 1 ? "SD card" : "SD card " + sdCount);
            out.add(make(label, f, usb ? Volume.USB : Volume.SD));
        }
        return out;
    }

    private static Volume make(String label, File root, int kind) {
        long free = -1, total = -1;
        try {
            StatFs s = new StatFs(root.getPath());
            free = s.getAvailableBytes();
            total = s.getTotalBytes();
        } catch (RuntimeException ignored) { }
        return new Volume(label, root.getPath(), kind, free, total);
    }
}
