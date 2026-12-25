package org.midibottleneck.player;

/**
 * Which output the player may select, decided only by what the entry IS (its text, which carries the route kind and the
 * device name, and the USB identity where there is one), never by its place in the list.
 *
 * The bug it replaces: with the remembered "USB2.0-MIDI (direct USB)" missing, the list was one entry shorter and the old
 * list position now pointed at "MS-1", another app's port that drives a real mixer. Rules:
 *  - at start the remembered entry is selected only when an entry with the same text (and a compatible USB identity) is
 *    listed; if it is missing the output is None and a plain line says so;
 *  - with nothing remembered the default is the built-in synthesizer when it is listed, else None, never a hardware port;
 *  - whenever the list is rebuilt the selection stays on the same entry or becomes None, never on another entry.
 * Plain Java (host-tested).
 */
final class OutputChoice {
    private OutputChoice() {}

    /** What the chooser needs to know about the entries of the list. */
    interface Kind {
        /** True when the entry (position 1 and up) is a hardware port (USB, Bluetooth, another app's port). */
        boolean hardware(int position);

        /** "vendor:product:serial" of a USB entry, or "" when there is none or it cannot be read. */
        String identity(int position);
    }

    /** The decision: the position to select and the remembered entry that is missing ("" = none missing). */
    static final class Start {
        final int index;
        final String missing;

        Start(int index, String missing) { this.index = index; this.missing = missing; }
    }

    // P16: the player's names of its two synths. The core and the remembered choice keep the device names ("Built-in synth
    // (Sonivox)", "BASSMIDI Synth": the companion still announces itself so); only what the list shows is renamed.
    static final String SONIVOX_DEVICE = "Built-in synth (Sonivox)", SONIVOX_SHOWN = "Sonivox (Built-in)";
    static final String BASS_DEVICE = "BASSMIDI Synth", BASS_SHOWN = "MIDIBottleneck Synth";
    /** the FM synth's entry (its device name is also what the list shows), listed next to Sonivox on the built-in side of the divider. */
    static final String FM_SHOWN = "Built-in synth (FM)";

    /** The name the output list shows for a device name. */
    static String shown(String device) {
        if (device == null) return null;
        if (device.equals(SONIVOX_DEVICE)) return SONIVOX_SHOWN;
        if (device.equals(BASS_DEVICE)) return BASS_SHOWN;
        return device;
    }

    /** The device name behind a shown name (the inverse of {@link #shown}). */
    static String device(String shownName) {
        if (shownName == null) return null;
        if (shownName.equals(SONIVOX_SHOWN)) return SONIVOX_DEVICE;
        if (shownName.equals(BASS_SHOWN)) return BASS_DEVICE;
        return shownName;
    }

    /** Every entry of a list as shown. */
    static String[] shownAll(String[] devices) {
        String[] out = new String[devices.length];
        for (int k = 0; k < devices.length; k++) out[k] = shown(devices[k]);
        return out;
    }

    /** The text of the red placeholder entry for an unplugged output: the name as the list showed it, then " (unplugged)". */
    static String unpluggedText(String device) { return unpluggedText(device, false); }

    /** a Bluetooth device is "(disconnected)" (it is switched off or out of reach), a USB device "(unplugged)". */
    static String unpluggedText(String device, boolean bluetooth) {
        String name = shown(device);
        return name == null || name.trim().isEmpty() ? "" : name + (bluetooth ? " (disconnected)" : " (unplugged)");
    }

    /** The short status line when the output went away: "the output was unplugged and is now None" (USB) or "...disconnected..." (Bluetooth). */
    static String lostLine(boolean bluetooth) {
        return "the output was " + (bluetooth ? "disconnected" : "unplugged") + " and is now None";
    }

    /**
     * The list the screen draws while a device is away: the core's entries (already as shown) and, last, the
     * red placeholder. The core's own list and selection are untouched (it plays as None); the placeholder is only drawn. With
     * no placeholder text the entries come back unchanged (a copy).
     */
    static String[] withPlaceholder(String[] shownItems, String placeholder) {
        int n = shownItems == null ? 0 : shownItems.length;
        boolean add = placeholder != null && !placeholder.isEmpty();
        String[] out = new String[n + (add ? 1 : 0)];
        for (int i = 0; i < n; i++) out[i] = shownItems[i];
        if (add) out[n] = placeholder;
        return out;
    }

    /** whether a shown entry is a synth built into this app (Sonivox); the MIDIBottleneck Synth app is a device. */
    static boolean isBuiltIn(String shownName) {
        return SONIVOX_SHOWN.equals(shownName) || SONIVOX_DEVICE.equals(shownName) || FM_SHOWN.equals(shownName);
    }

    /**
     * "add the thin line"): the positions of the first {@code coreCount} shown entries that get a
     * thin line above them, where the MIDI output devices meet the built-in synth. "None" (position 0) is neither, and the
     * entries after the core list (the red placeholder, the Bluetooth actions) never count.
     */
    static int[] dividersAbove(String[] shown, int coreCount) {
        int n = shown == null ? 0 : Math.min(coreCount, shown.length);
        int[] tmp = new int[Math.max(0, n)];
        int k = 0;
        for (int i = 2; i < n; i++) if (isBuiltIn(shown[i]) != isBuiltIn(shown[i - 1])) tmp[k++] = i;
        int[] out = new int[k];
        System.arraycopy(tmp, 0, out, 0, k);
        return out;
    }

    /** True when {@code position} of a list built by {@link #withPlaceholder} is the placeholder (it is always the last entry). */
    static boolean isPlaceholder(int position, int coreItemCount, String placeholder) {
        return placeholder != null && !placeholder.isEmpty() && position == coreItemCount;
    }
    static String[] items(String joined) {
        if (joined == null || joined.isEmpty()) return new String[0];
        // asked several times on every live update with an unchanged list; the last split is kept.
        // One object with final fields, so another thread sees either the whole old or the whole new one. Callers only read.
        Split s = lastSplit;
        if (s == null || !s.of.equals(joined)) lastSplit = s = new Split(joined);
        return s.items;
    }

    private static final class Split {
        final String of;
        final String[] items;
        Split(String joined) { of = joined; items = joined.split("\n", -1); }
    }
    private static volatile Split lastSplit;

    /** Position of the entry with exactly this text, or -1. */
    static int indexOf(String[] items, String text) {
        if (text == null || text.isEmpty()) return -1;
        for (int i = 0; i < items.length; i++) if (text.equals(items[i])) return i;
        return -1;
    }

    /** The plain line shown when a remembered output is not there. */
    static String missingLine(String name) {
        if (name == null || name.trim().isEmpty()) return "The remembered output is not connected; the output is None";   // never a line that starts with " is not"
        return name + " is not connected; the output is None";
    }

    /**
     * The second line of the top bar: the file, then the output ("None: USB2.0-MIDI (direct USB) is not connected" when the
     * remembered output is missing). The line is one line of the bar and is ended with an ellipsis when it is too long, so the
     * beginning (the file and the output) always stays readable. {@code output} null = no output chosen yet.
     */
    static String subtitle(String file, String output, String missing, boolean outputSelected) {
        if (output == null) return file;
        boolean gone = missing != null && !missing.isEmpty() && !outputSelected;
        return file + "  ·  " + output + (gone ? ": " + missing + " is not connected" : "");
    }

    /**
     * The selection at start. {@code remembered} is the saved entry text ("" = nothing saved), {@code rememberedId} the
     * saved USB identity ("" = none). A saved entry whose text is listed but whose identity differs is another device.
     */
    static Start start(String[] items, String remembered, String rememberedId, Kind kind) {
        if (remembered != null && !remembered.isEmpty()) {
            int at = indexOf(items, remembered);
            if (at == 0) return new Start(0, "");
            if (at > 0 && OutputReturn.hardwareMatches(rememberedId == null ? "" : rememberedId, kind.identity(at))) return new Start(at, "");
            return new Start(0, remembered);
        }
        for (int i = 1; i < items.length; i++) if (!kind.hardware(i)) return new Start(i, "");
        return new Start(0, "");
    }

    /**
     * After the list was rebuilt: the position the selection must be moved to, or -1 when it is right. {@code before} is
     * the text of the selected entry before the rebuild (null or empty = None was selected, which stays None).
     */
    static int correction(String before, String[] items, int selected) {
        if (before == null || before.isEmpty()) return selected == 0 ? -1 : 0;
        int at = indexOf(items, before);
        if (at < 0) return selected == 0 ? -1 : 0;
        return at == selected ? -1 : at;
    }

    /** The text of the selected entry, or "" for None / out of range. */
    static String textAt(String[] items, int selected) {
        return selected > 0 && selected < items.length ? items[selected] : "";
    }
}
