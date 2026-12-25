package org.midibottleneck.player;

import org.midibottleneck.core.PlayerBridge;

/**
 * The state of the "Adjust channels" sheet without any Android class: which channels it changes, which value is picked, which of the
 * five numbers the slider moves. The numbers themselves, their limits and their texts come from the shared core.
 */
final class ChannelAdjustModel {
    static final String TITLE = "Adjust channels";
    static final int TRANSPOSE = 0, SCALE = 1, SHIFT = 2, MINIMUM = 3, MAXIMUM = 4;

    boolean open;
    int channels;                // bit 0: channel 1
    int value;                   // 0 Velocity ... 5 Aftertouch
    int number = TRANSPOSE;      // what the slider moves

    /** Opens on the channels selected in the table, else on the channel in use there, else on those of the last time (first: channel 1). */
    void openOn(int selection, int row, int columnValue) {
        open = true;
        if (selection != 0) channels = selection & 0xFFFF;
        else if (row >= 0 && row < 16) channels = 1 << row;
        else if (channels == 0) channels = 1;
        pick(columnValue);
    }

    /** A tap on a cell of the table while the sheet is open: that channel, and that value when it is one of the list. */
    void moveTo(int row, int columnValue) {
        if (row >= 0 && row < 16) channels = 1 << row;
        pick(columnValue);
    }

    private void pick(int columnValue) {
        if (columnValue < 0 || columnValue >= PlayerBridge.ADJ_VALUES) return;
        value = columnValue;
        if (number == TRANSPOSE) number = SCALE;   // the value the user pointed at, not the notes' key
    }

    boolean chosen(int channel) { return (channels >> channel & 1) != 0; }
    boolean all() { return channels == 0xFFFF; }
    void toggle(int channel) { channels ^= 1 << channel; }
    void toggleAll() { channels = all() ? 0 : 0xFFFF; }

    /** "1,0,3,1,2" for a turn of the phone. */
    String save() { return (open ? 1 : 0) + "," + channels + "," + value + "," + number; }

    void restore(String s) {
        if (s == null) return;
        final String[] p = s.split(",");
        if (p.length != 4) return;
        try {
            final int c = Integer.parseInt(p[1]), v = Integer.parseInt(p[2]), n = Integer.parseInt(p[3]);
            if (c < 0 || c > 0xFFFF || v < 0 || v >= PlayerBridge.ADJ_VALUES || n < 0 || n >= PlayerBridge.ADJ_NUMBERS) return;
            open = "1".equals(p[0]);
            channels = c;
            value = v;
            number = n;
        } catch (NumberFormatException ignored) { }
    }

    private boolean dragging;

    boolean dragging() { return dragging; }

    /**
     * A finger on the slider. While no song is open (the next one loads, say) nothing is changed, and the drag is over: its end used to be
     * missed then, and the page kept its layout as during a drag from there on.
     * @return true for the first touch of a drag, which always counts: with an empty number it sets all chosen channels
     */
    boolean touch(boolean ready, boolean finished) {
        final boolean first = ready && !dragging;
        dragging = ready && !finished;
        return first;
    }

    /** The name of what the slider moves: "Transpose", "Volume: Scale". */
    static String fullName(String[] names, int value, int number) {
        final String n = names[PlayerBridge.ADJ_VALUES + number];
        return number == TRANSPOSE ? n : names[value] + ": " + n;
    }

    /** What a screen reader says of a number's button. */
    static String spoken(String[] names, int value, int number, String text, boolean ready) {
        return fullName(names, value, number) + (!ready ? "" : text.isEmpty() ? ", different on the chosen channels" : ", " + text.replace("−", "minus "));
    }

    /** One step of the buttons beside the slider, kept within the limits. */
    static int step(int value, int direction, int min, int max) { return (int) Math.max(min, Math.min(max, (long) value + direction)); }
}
