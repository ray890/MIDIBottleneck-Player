package org.midibottleneck.player;

/**
 * The report text of the Analysis page. The shared core makes it with CR LF line ends and counts the heading offsets in
 * UTF-16 units of that text (what a Windows edit control does); the phone's text view wants plain line breaks. This removes
 * the CRs and moves the heading offsets with them. No Android classes, so the host test runs it.
 */
final class AnalysisText {
    /** The shared label "Length of one step:" with its unit before the colon: "Length of one step (ms):". */
    static String unitLabel(String label, String unit) {
        final boolean colon = label.endsWith(":");
        return (colon ? label.substring(0, label.length() - 1) : label) + " (" + unit + ")" + (colon ? ":" : "");
    }

    /**
     * The interval a person typed, as the decimal text the core wants (invariant culture: a point). A comma used as the
     * decimal mark, as on many keyboards, becomes a point; spaces around the number go. Nothing else is changed, so the
     * core still rejects what is not a number.
     */
    static String decimalText(String typed) {
        return typed == null ? "" : typed.trim().replace(',', '.');
    }

    /** The core's inspection text while nothing is pinned (kInspectionPlaceholder; the desktop windows use it with the mouse words). */
    static final String DESKTOP_PLACEHOLDER = "Hover over the graph to inspect a time. Click to pin; double-click to seek.";
    /** The same instruction in touch words (Android only; the desktop and Linux windows keep the core's text). */
    static final String TOUCH_PLACEHOLDER = "Tap the graph to inspect a time. Double-tap to seek there.";

    /** The inspection text of the core for the phone: the placeholder in touch words, a pinned time's figures unchanged. */
    static String inspection(String core) {
        if (core == null) return "";
        String s = core.replace("\r", "");
        return s.trim().equals(DESKTOP_PLACEHOLDER) ? TOUCH_PLACEHOLDER : s;
    }

    /** How the core's report begins when the first calculation was cancelled (kAnalysisCancelledMessage); how to go on follows on the same line. */
    static final String CANCELLED = "Analysis calculation cancelled.";

    /**
     * the way on after a cancelled first calculation ("To start it again, choose a Resolution."), for the row under the Resolution
     * list: the report that says it lies below the graph, out of sight. Empty for every other report.
     */
    static String cancelledAdvice(String report) {
        final String s = report == null ? "" : report.trim();
        return s.startsWith(CANCELLED) && s.indexOf('\n') < 0 ? s.substring(CANCELLED.length()).trim() : "";
    }

    // ---- the compact controls of the page (chips), the graph's height and the full-screen view

    /** The choices of the Follow list, as the core numbers them (0 Off, 1 Playback timeline, 2 MIDI output). */
    static final String[] FOLLOW_ITEMS = { "Off", "Playback timeline", "MIDI output" };

    /** The slim label of the Follow chip. */
    static String followChip(int follow) {
        switch (follow) {
            case 1: return "Follow Playback";
            case 2: return "Follow MIDI output";
            default: return "Follow Off";
        }
    }

    /** The slim label of the resolution chip: "Resolution" and the selected item of the Resolution list ("Auto (25 ms)", "100 ms", "Custom: 12.5 ms"). */
    static String stepChip(String item) {
        return item == null || item.isEmpty() ? "Resolution" : "Resolution " + item;
    }

    /** The label of the Playback statistics chip; the tick is drawn by the chip itself. */
    static final String STATS_CHIP = "Stats";

    /** What a screen reader says for the buttons of the zoom bar inside the graph. */
    static final String ZOOM_IN_DESCRIPTION = "Zoom in", ZOOM_OUT_DESCRIPTION = "Zoom out", RESET_ZOOM_DESCRIPTION = "Reset zoom: show the whole song";

    /**
     * Splits a drop-down chip's text into its caption (the first word, drawn quietly) and its value (the rest, drawn
     * bold), as design C shows "Follow" and "Playback": {caption, value}; a text of one word has no value.
     */
    static String[] captionAndValue(String label) {
        if (label == null) label = "";
        final int space = label.indexOf(' ');
        if (space <= 0) return new String[] { label, "" };
        return new String[] { label.substring(0, space), label.substring(space + 1) };
    }

    /** What a screen reader says for the Follow chip. */
    static String followDescription(int follow) {
        final String item = follow >= 0 && follow < FOLLOW_ITEMS.length ? FOLLOW_ITEMS[follow] : FOLLOW_ITEMS[0];
        return "Follow: " + item + ". Choose what the graph follows.";
    }

    /** The height of the graph on the page in dp for a display this high (dp): taller than the older 55 percent / 460 dp, never less than 340 or more than 520. */
    /**
     * the graph's height on a sideways phone: all that is left under the chips, so that it is whole on the screen with its scale;
     * when that is very little (a large text size, a split screen) the upright figure, and the page scrolls. All in pixels.
     */
    static int zoomButtonHeight(int graph, int top, int size, int least) { return Math.max(least, Math.min(size, (graph - top) / 4)); }   // the zoom bar's four buttons on a low graph

    static int graphHeightSideways(int page, int above, int least, int usual) { return page - above >= least ? page - above : usual; }

    static float graphHeightDp(float screenHeightDp) {
        return Math.max(340f, Math.min(520f, screenHeightDp * 0.62f));
    }

    /** The orientation requested for the full-screen graph: sideways (either way, by the sensor) while it is on, the user's own choice again when it ends. */
    static int fullScreenOrientation(boolean full) {
        return full ? SCREEN_ORIENTATION_SENSOR_LANDSCAPE : SCREEN_ORIENTATION_UNSPECIFIED;
    }
    /** The values of ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE and SCREEN_ORIENTATION_UNSPECIFIED (this class has no Android classes; the host test pins them). */
    static final int SCREEN_ORIENTATION_SENSOR_LANDSCAPE = 6, SCREEN_ORIENTATION_UNSPECIFIED = -1;

    /** The key under which a recreated page remembers that the graph was full screen. */
    static final String STATE_FULL_SCREEN = "analysis.fullScreen";

    /** What a screen reader says for the corner button. */
    static String fullScreenDescription(boolean full) {
        return full ? "Leave full screen and go back to the page" : "Show the graph alone, full screen";
    }

    final String text;
    /** (start, length) pairs in {@link #text}; each marks one whole line. */
    final int[] headings;

    /**
     * {@code rawHeadings} are the core's (start, length) pairs of the section headings. The core counts them in "RichEdit
     * positions": UTF-16 units of the text with every CR LF counted once (find_summary_headings in analysis_summary.cpp), so they
     * already index the text without its CRs. (Taking them as offsets into the text with its CRs, and moving them again for the
     * removed CRs, shifted every later heading one character per line to the left: random letters of the report were coloured.)
     * A pair is used only if it marks exactly one whole line of the cleaned text; should the core ever count the CRs, a pair
     * that fits as offsets into the raw text is used instead; any other pair is dropped, never guessed.
     */
    AnalysisText(String raw, int[] rawHeadings) {
        if (raw == null) raw = "";
        StringBuilder out = new StringBuilder(raw.length());
        int[] removedBefore = new int[raw.length() + 1];   // CRs removed before each raw offset
        int removed = 0;
        for (int i = 0; i < raw.length(); i++) {
            removedBefore[i] = removed;
            char c = raw.charAt(i);
            if (c == '\r') { removed++; continue; }
            out.append(c);
        }
        removedBefore[raw.length()] = removed;
        this.text = out.toString();
        int pairs = rawHeadings == null ? 0 : rawHeadings.length / 2;
        int[] mapped = new int[pairs * 2];
        int kept = 0;
        for (int k = 0; k < pairs; k++) {
            int start = rawHeadings[2 * k], length = rawHeadings[2 * k + 1];
            if (isWholeLine(text, start, length)) {
                mapped[2 * kept] = start;
                mapped[2 * kept + 1] = length;
                kept++;
            } else if (start >= 0 && length > 0 && (long) start + length <= raw.length()) {
                int s = start - removedBefore[start];
                int e = start + length - removedBefore[start + length];
                if (isWholeLine(text, s, e - s)) { mapped[2 * kept] = s; mapped[2 * kept + 1] = e - s; kept++; }
            }
        }
        this.headings = java.util.Arrays.copyOf(mapped, kept * 2);
    }

    /** True when (start, length) is a non-empty range of {@code s} that is exactly one line: it begins at the start of the text or after a line break and ends at the end of the text or before one. */
    static boolean isWholeLine(String s, int start, int length) {
        if (start < 0 || length <= 0 || (long) start + length > s.length()) return false;
        if (start > 0 && s.charAt(start - 1) != '\n') return false;
        int end = start + length;
        if (end < s.length() && s.charAt(end) != '\n') return false;
        return s.indexOf('\n', start) < 0 || s.indexOf('\n', start) >= end;
    }
}
