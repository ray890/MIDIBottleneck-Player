package org.midibottleneck.player;

/**
 * The wording of the Channels page. The shared core writes the tooltips, the editor hints and the explanation for the
 * desktop (mouse and Shift key); the page keeps their meaning and changes only the words that name the mouse into the words
 * of touch ("Click" to "Tap", "Right-click" to "Touch and hold", "Shift" to the Fine switch). Pure Java, host-tested.
 */
final class ChannelText {
    private ChannelText() { }

    // Longer, more exact phrases first; the catch-alls at the end change what is left.
    private static final String[] FROM = {
        "Drag by 16 units per pixel or hold Shift for single-unit changes.",
        "Dragging changes it in steps of 16, or of 1 while you hold Shift.",
        "Drag by 16 units per pixel; hold Shift for one unit per pixel.",
        "Drag one step per eight pixels, or one per sixteen with Shift.",
        "drag one step per eight pixels or one per sixteen with Shift.",
        "Drag one step per sixteen pixels, or one per thirty-two with Shift.",
        "Right-click",
        "right-click",
        "Click",
        "click",
    };
    private static final String[] TO = {
        "Drag by 16 units per step, or turn on Fine for single-unit changes.",
        "Dragging changes it in steps of 16, or of 1 with Fine turned on.",
        "Drag by 16 units per step; turn on Fine for one unit per step.",
        "Drag for one step per short distance, or turn on Fine for smaller steps.",
        "drag for one step per short distance, or turn on Fine for smaller steps.",
        "Drag for one step per longer distance (Program moves half as fast), or turn on Fine for smaller steps.",
        "Touch and hold",
        "touch and hold",
        "Tap",
        "tap",
    };

    /** The core's desktop wording with the mouse words replaced by the touch words (line ends become plain line breaks). */
    static String touch(String s) {
        if (s == null) return "";
        String out = s.replace("\r\n", "\n").replace("\r", "\n");
        for (int i = 0; i < FROM.length; i++) out = out.replace(FROM[i], TO[i]);
        return out;
    }

    /** The window title of the core ("MIDIBottleneck Player — MIDI Channel Monitor — file") without the product name, which the app bar has. */
    static String pageTitle(String windowTitle) {
        if (windowTitle == null) return "";
        final String product = "MIDIBottleneck Player — ";
        return windowTitle.startsWith(product) ? windowTitle.substring(product.length()) : windowTitle;
    }

    /** What a tap on a heading or a read-only cell shows: "Caption: what the column means", then the cell's own tooltip. */
    static String info(String caption, String columnTip, String cellTip) {
        StringBuilder b = new StringBuilder();
        b.append(caption).append(": ").append(touch(columnTip));
        String cell = touch(cellTip).trim();
        if (!cell.isEmpty()) b.append("\n").append(cell);
        return b.toString();
    }

    /** "Channel 3, Volume". */
    static String editorName(int channel, String caption) {
        return "Channel " + (channel + 1) + ", " + caption;
    }

    /**
     * A cell in words for a screen reader. The number cell says the channel once ("Channel 3", "Channel 3, off"); a dash, which a
     * screen reader passes over, is "no value"; the song's own value, the second line of a cell the user has set, comes last.
     */
    static String describeCell(int channel, int column, String caption, String text, String song) {
        final String name = "Channel " + (channel + 1);
        if (column == 0) { final int space = text.indexOf(' '); return space < 0 ? name : name + ", " + text.substring(space + 1); }
        return name + ", " + caption + ": " + spoken(text) + (song == null || song.isEmpty() ? "" : ", in the song " + spoken(ChannelGridLayout.shortSong(song)));
    }

    /** A cell in words for the finger that slides over the fitted table: "Channel 3, Program: 50 - String Ensemble 2, in the song 12". */
    static String cellWords(int channel, String caption, String text, String song) {
        return editorName(channel, caption) + ": " + text + (song == null || song.isEmpty() ? "" : ", in the song " + ChannelGridLayout.shortSong(song));
    }

    private static String spoken(String text) { return text.equals("\u2014") ? "no value" : text; }

    /** The text of the "Auto" button of the editor: it depends on what the shared editor would do on a right-click. */
    static String autoLabel(boolean forced, boolean historical) {
        return forced ? "Return to Auto" : historical ? "Restore source value" : "Auto";
    }

    /** Whether the Track routing button shows: only while routing can be changed (N_ROUTING_AVAILABLE is not 0). */
    static boolean routingButtonShown(long routingAvailable) {
        return routingAvailable != 0;
    }
}
