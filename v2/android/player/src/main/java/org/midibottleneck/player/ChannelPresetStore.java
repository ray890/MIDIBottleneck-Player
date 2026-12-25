package org.midibottleneck.player;

import java.util.ArrayList;
import java.util.List;

/**
 * The saved channel-override presets of the Channels page (item 2), without any Android class: the stored lines (one
 * per preset, written and read by the shared core), what the Presets menu lists and does, name checks, and the sentences of the
 * dialogs. The page keeps the lines in the player's preferences ({@link #join} / {@link #parse}); the preset itself (which
 * forced values and which channels are on or off) is only ever read and written by the shared core. Pure Java, host-tested.
 */
final class ChannelPresetStore {
    private ChannelPresetStore() { }

    static final int MAXIMUM = 64;
    /** What applying a preset does with the other forced values. */
    static final int MODE_RELEASE = 0, MODE_ADD = 1;

    /** The core's name of a stored line, and the line under another name (empty when unusable). */
    interface Namer {
        String nameOf(String line);
        String rename(String line, String name);
    }

    /** The stored text of the list: the lines, one per row. */
    static String join(List<String> lines) {
        final StringBuilder b = new StringBuilder();
        for (String l : lines) {
            if (l == null || l.isEmpty() || l.indexOf('\n') >= 0 || l.indexOf('\r') >= 0) continue;
            if (b.length() > 0) b.append('\n');
            b.append(l);
        }
        return b.toString();
    }

    /** The lines of the stored text (at most {@link #MAXIMUM}); lines the core cannot read are dropped. */
    static List<String> parse(String stored, Namer namer) {
        final List<String> out = new ArrayList<>();
        if (stored == null) return out;
        for (String l : stored.split("\n")) {
            if (out.size() >= MAXIMUM) break;
            if (!l.isEmpty() && namer != null && !namer.nameOf(l).isEmpty()) out.add(l);
        }
        return out;
    }

    static int cleanMode(int mode) { return mode == MODE_ADD ? MODE_ADD : MODE_RELEASE; }

    /** One row of the Presets menu. */
    static final class Entry {
        static final int BUILTIN = 0, USER = 1, SAVE = 2, MANAGE = 3;
        final int kind, index;
        final String label;
        Entry(int kind, int index, String label) { this.kind = kind; this.index = index; this.label = label; }
    }

    /**
     * The rows of the Presets menu: the built-in presets, the saved ones, "Save current as...", "Manage saved presets..." (always, because Import and Export are there).
     * The two choices for what applying does are a separate group under the list (see {@link #MODE_LABELS}). The button itself never shows a preset name.
     */
    static List<Entry> menu(String[] builtin, List<String> saved, Namer namer, boolean selectionOnly, int mode) {
        final List<Entry> rows = new ArrayList<>();
        for (int i = 0; i < builtin.length; i++) rows.add(new Entry(Entry.BUILTIN, i, builtin[i]));
        for (int i = 0; i < saved.size(); i++) rows.add(new Entry(Entry.USER, i, namer.nameOf(saved.get(i))));
        rows.add(new Entry(Entry.SAVE, -1, saveLabel(selectionOnly)));
        rows.add(new Entry(Entry.MANAGE, -1, "Manage saved presets..."));
        return rows;
    }

    /** The heading and the two choices of the group under the menu list (index = MODE_RELEASE / MODE_ADD). */
    static final String MODE_HEADING = "When you apply a preset:";
    static final String[] MODE_LABELS = { "Release other forced values first", "Keep the forced values already set" };

    static String saveLabel(boolean selectionOnly) { return selectionOnly ? "Save selected channels as..." : "Save current as..."; }

    static String saveTitle(boolean selectionOnly) { return selectionOnly ? "Save the selected channels as a preset" : "Save current as a preset"; }

    /** Whether the name belongs to a built-in preset, or to a saved one other than {@code ignoreIndex} (-1: none). */
    static boolean builtinName(String name, String[] builtin) {
        for (String b : builtin) if (b.equals(name)) return true;
        return false;
    }

    static int savedIndex(String name, List<String> saved, Namer namer) {
        for (int i = 0; i < saved.size(); i++) if (namer.nameOf(saved.get(i)).equals(name)) return i;
        return -1;
    }

    /** Why a name cannot be used for a rename (empty: it can). {@code clean} is the core's cleaned name. */
    static String renameProblem(String clean, int renaming, String[] builtin, List<String> saved, Namer namer) {
        if (clean == null || clean.isEmpty()) return "Type a name for the preset.";
        if (builtinName(clean, builtin)) return "That name belongs to a built-in preset. Choose another name.";
        final int at = savedIndex(clean, saved, namer);
        if (at >= 0 && at != renaming) return "That name is already used by another preset.";
        return "";
    }

    /** The question before a saved preset is deleted. */
    static String deleteQuestion(String name) { return "Delete the preset \"" + name + "\"? This cannot be undone."; }


    /**
     * Adds the imported stored lines to {@code saved} the way the Windows player's Import does: a preset with the name of a saved one
     * replaces it (in place); a new name is added while there is room (at most {@link #MAXIMUM}), else it is left out. Returns
     * {added, replaced, left out}.
     */
    static int[] merge(List<String> saved, List<String> imported, Namer namer) {
        int added = 0, replaced = 0, out = 0;
        for (String line : imported) {
            final int at = savedIndex(namer.nameOf(line), saved, namer);
            if (at >= 0) { saved.set(at, line); replaced++; }
            else if (saved.size() < MAXIMUM) { saved.add(line); added++; }
            else out++;
        }
        return new int[] { added, replaced, out };
    }

    /** The result sentence of an import (the Windows player's words); {@code out} counts the presets a full list had no room for, {@code bad} counts the lines that could not be read. */
    static String importMessage(int added, int replaced, int out, int bad) {
        String m = added + " preset(s) added, " + replaced + " with the same name replaced";
        if (out > 0) m += "; " + out + " did not fit (the list is full)";
        if (bad > 0) m += "; " + bad + " line(s) could not be read";
        return m + ".";
    }

    static String exportEmptyMessage() { return "There are no saved presets to export."; }

    static String exportedMessage(int count) { return count + " preset(s) exported."; }

    static final String FILE_NAME = "MIDIBottleneck channel presets.txt";

    /** An import file larger than this is refused with {@link #tooLargeMessage}; an exported list of long presets can pass 1 MB. */
    static final int MAX_IMPORT_BYTES = 16 << 20;

    /** The whole stream, or null when it holds more than {@code max} bytes (never a silently shortened file). */
    static byte[] readWhole(java.io.InputStream in, int max) throws java.io.IOException {
        final java.io.ByteArrayOutputStream bytes = new java.io.ByteArrayOutputStream();
        final byte[] buf = new byte[16384];
        for (int n; (n = in.read(buf)) >= 0; ) {
            if (n > max - bytes.size()) return null;
            bytes.write(buf, 0, n);
        }
        return bytes.toByteArray();
    }

    static String tooLargeMessage() { return "The file is too large to be a preset file; nothing was imported."; }

    static String fullMessage() { return "The list of presets is full. Delete one in Manage saved presets first."; }

    static String replaceQuestion() { return "A preset with this name exists. Replace it?"; }

    /** The one-line hint above the table: always shown (so the table never moves); with nothing selected it says how to start. */
    static String selectionHint(int count) {
        if (count <= 0) return "Touch and hold a Ch number to select channels.";
        if (count == 1) return "1 channel selected. Tap other Ch numbers to add them.";
        if (count >= 16) return "All 16 channels selected.";
        return count + " channels selected.";
    }

    /** {@link #selectionHint} for the heading of the fitted upright page: room for a few words; with both buttons there none, "Clear selection (3)" says the number. */
    static String shortHint(int count, boolean resetShown) {
        if (count <= 0) return resetShown ? "Hold a Ch number to select" : selectionHint(0);
        if (resetShown) return "";
        return count == 1 ? "1 channel selected." : selectionHint(count);
    }

    /** The top-row button that ends the selection: "Clear selection (3)". */
    static String clearSelectionLabel(int count) { return "Clear selection (" + count + ")"; }
}
