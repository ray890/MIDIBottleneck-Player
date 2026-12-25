package org.midibottleneck.player.picker;

/** A storage place the phone sees: internal storage, a microSD card or a USB disk. */
public final class Volume {
    public static final int INTERNAL = 0, SD = 1, USB = 2;

    public final String label, root;
    public final int kind;
    public final long freeBytes, totalBytes;   // -1 when unknown

    public Volume(String label, String root, int kind, long freeBytes, long totalBytes) {
        this.label = label; this.root = root; this.kind = kind; this.freeBytes = freeBytes; this.totalBytes = totalBytes;
    }

    public static String kindName(int kind) { return kind == INTERNAL ? "Internal storage" : kind == SD ? "SD card" : "USB storage"; }

    /** True when {@code path} is this volume's root or below it. */
    public boolean contains(String path) {
        return path != null && (path.equals(root) || path.startsWith(root.endsWith("/") ? root : root + "/"));
    }
}
