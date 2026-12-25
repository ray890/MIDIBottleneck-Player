package org.midibottleneck.player;

/**
 * The kinds of a cell of the Channels table. The core names only the kind of a cell ({@code CellColor}: normal, forced,
 * historical; {@code CellFont}: regular, bold, italic); the touch page draws forced values blue and bold on a blue wash with a bar
 * at the left edge, historical values dim gray and italic, and a disabled channel's row on a darker fill (the colours are in
 * {@link ChannelPalette}, whose contrast the host test checks). Pure Java. The style number is the one
 * {@code PlayerBridge.channelsCells} returns: colour | font &lt;&lt; 2 | pending &lt;&lt; 4.
 */
final class ChannelColors {
    private ChannelColors() { }

    static final int NORMAL = 0, FORCED = 1, HISTORICAL = 2;
    static final int REGULAR = 0, BOLD = 1, ITALIC = 2;

    static int color(int style) { return style & 3; }
    static int font(int style) { return (style >> 2) & 3; }
    static boolean pending(int style) { return (style & 16) != 0; }
}
