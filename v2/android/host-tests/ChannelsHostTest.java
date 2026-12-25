package org.midibottleneck.player;

import org.midibottleneck.core.PlayerBridge;

import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Plain-Java test of the pure parts of the Channels page: the touch wording ({@link ChannelText}; every mouse word in the core's
 * own tooltip texts must be gone), the cell colours in light and dark ({@link ChannelColors}), the grid arithmetic
 * ({@link ChannelGridLayout}), and that the CN_*, CT_*, ED_* and NAV_* constants of PlayerBridge equal the enums of
 * player_jni.cpp and of the shared channel_navigation.h. Arguments: the path of player_jni.cpp, of channel_grid.cpp and of
 * channel_navigation.h (each optional).
 */
public final class ChannelsHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static void sameEnum(String cpp, String header, Class<?> bridge, String cppPrefix, String javaPrefix, String lastName) throws Exception {
        int at = cpp.indexOf(header);
        check(at >= 0, header + " found");
        if (at < 0) return;
        String list = cpp.substring(cpp.indexOf('{', at) + 1, cpp.indexOf('}', at));
        int index = 0;
        for (String raw : list.split(",")) {
            String name = raw.trim();
            if (name.isEmpty()) continue;
            Field f = bridge.getField(javaPrefix + name.substring(cppPrefix.length()));
            check(f.getInt(null) == index, name + " is " + f.getInt(null) + " in PlayerBridge, " + index + " in the C++ code");
            index++;
        }
        if (lastName != null) check(bridge.getField(lastName).getInt(null) == index - 1, lastName + " is the last entry");
    }

    /** "Adjust channels": what the sheet opens on, the choice of channels, a turn of the phone, the steps, the spoken names. */
    private static void adjust() {
        ChannelAdjustModel m = new ChannelAdjustModel();
        m.openOn(0, -1, -1);
        check(m.open && m.channels == 1 && m.value == 0 && m.number == ChannelAdjustModel.TRANSPOSE, "the first time: channel 1, Transpose");
        m.openOn(0x0208, 5, 1);
        check(m.channels == 0x0208 && m.value == 1 && m.number == ChannelAdjustModel.SCALE, "the selected channels come before the open cell");
        m.openOn(0, 5, 3);
        check(m.channels == 0x20 && m.value == 3, "the open cell's channel and value");
        m.number = ChannelAdjustModel.MAXIMUM;
        m.moveTo(9, -1);
        check(m.channels == 0x0200 && m.value == 3 && m.number == ChannelAdjustModel.MAXIMUM, "a cell that is none of the list changes only the channel");
        m.openOn(0, -1, -1);
        check(m.channels == 0x0200, "opened again without a choice: the channels of the last time");
        m.toggle(0);
        check(m.channels == 0x0201 && m.chosen(0) && m.chosen(9) && !m.chosen(1), "a channel more");
        m.toggleAll();
        check(m.all(), "all");
        ChannelAdjustModel drag = new ChannelAdjustModel();
        check(drag.touch(true, false) && drag.dragging() && !drag.touch(true, false), "only the first touch of a drag is the first");
        check(!drag.touch(true, true) && !drag.dragging(), "a drag ends with the finger");
        drag.touch(true, false);
        check(!drag.touch(false, true) && !drag.dragging(), "the finger lifted while the next song loads ends the drag too");
        check(drag.touch(true, false), "and the first touch after it counts again");
        drag.touch(true, true);
        check(!drag.touch(false, false) && !drag.dragging(), "without a song no drag begins");
        ChannelAdjustModel turned = new ChannelAdjustModel();
        turned.restore(m.save());
        check(turned.open && turned.all() && turned.value == 3 && turned.number == ChannelAdjustModel.MAXIMUM, "a turn of the phone keeps everything");
        for (String bad : new String[] { null, "", "1,70000,0,0", "1,1,6,0", "1,1,0,5", "1,x,0,0", "1,1,0" }) {
            ChannelAdjustModel fresh = new ChannelAdjustModel();
            fresh.restore(bad);
            check(!fresh.open && fresh.channels == 0 && fresh.value == 0, "not restored: " + bad);
        }
        m.toggleAll();
        check(m.channels == 0, "none");
        check(ChannelAdjustModel.step(200, 1, 0, 200) == 200 && ChannelAdjustModel.step(0, -1, 0, 200) == 0 && ChannelAdjustModel.step(5, -1, 0, 200) == 4, "a step stays within the limits");
        String[] names = { "Velocity", "Volume", "Expression", "Pan", "Pitch bend", "Aftertouch", "Transpose", "Scale", "Shift", "Minimum", "Maximum" };
        check("Transpose, +12".equals(ChannelAdjustModel.spoken(names, 1, 0, "+12", true)), "spoken: Transpose");
        check("Volume: Scale, different on the chosen channels".equals(ChannelAdjustModel.spoken(names, 1, 1, "", true)), "spoken: channels that differ");
        check("Volume: Scale".equals(ChannelAdjustModel.spoken(names, 1, 1, "", false)), "spoken: nothing chosen");
    }

    public static void main(String[] args) throws Exception {
        // ---- the touch wording
        String edit = " Click to type a value, or drag it sideways. Right-click a value you set to give it back to the song; right-click a gray value to send the song's own value again.";
        String t = ChannelText.touch("Latest Volume (CC7)." + edit);
        check(t.equals("Latest Volume (CC7). Tap to type a value, or drag it sideways. Touch and hold a value you set to give it back to the song; touch and hold a gray value to send the song's own value again."), "edit help: " + t);
        check(ChannelText.touch("The table shows what was last sent to each channel. Click a Ch cell to mute or unmute the channel. Click a value to type it, or drag it sideways. Right-click a value you set to give it back to the song; right-click a gray value to send the song's own value again. Blue and bold: set by you. Gray and italic: from earlier, perhaps not what you hear now.")
                .equals("The table shows what was last sent to each channel. Tap a Ch cell to mute or unmute the channel. Tap a value to type it, or drag it sideways. Touch and hold a value you set to give it back to the song; touch and hold a gray value to send the song's own value again. Blue and bold: set by you. Gray and italic: from earlier, perhaps not what you hear now."), "explanation");
        check(ChannelText.touch("This channel plays. Click to mute it.").equals("This channel plays. Tap to mute it."), "enabled tip");
        check(ChannelText.touch("0 is the middle. Dragging changes it in steps of 16, or of 1 while you hold Shift.").equals("0 is the middle. Dragging changes it in steps of 16, or of 1 with Fine turned on."), "pitch bend tip");
        check(ChannelText.touch("a\r\nb").equals("a\nb") && ChannelText.touch(null).isEmpty(), "line ends and null");
        check(ChannelText.pageTitle("MIDIBottleneck Player — MIDI Channel Monitor — song.mid").equals("MIDI Channel Monitor — song.mid")
                && ChannelText.pageTitle("other").equals("other") && ChannelText.pageTitle(null).isEmpty(), "page title");
        check(ChannelText.info("Sent", "Successfully dispatched.", "").equals("Sent: Successfully dispatched.")
                && ChannelText.info("Sent", "Tip.", "12\r\nextra").equals("Sent: Tip.\n12\nextra"), "info text");
        check(!ChannelText.routingButtonShown(0) && ChannelText.routingButtonShown(1), "Track routing button hidden while N_ROUTING_AVAILABLE is 0, shown otherwise");
        check(ChannelText.editorName(2, "Volume").equals("Channel 3, Volume"), "editor name");
        check(ChannelText.autoLabel(true, false).equals("Return to Auto") && ChannelText.autoLabel(false, true).equals("Restore source value")
                && ChannelText.autoLabel(false, false).equals("Auto"), "auto label");

        // Every string of the core's grid that names the mouse or the Shift key must read in touch words.
        if (args.length > 1) {
            String cpp = new String(Files.readAllBytes(Paths.get(args[1])), StandardCharsets.UTF_8);
            Matcher m = Pattern.compile("\"((?:[^\"\\\\]|\\\\.)*)\"").matcher(cpp);
            int seen = 0;
            while (m.find()) {
                String lit = m.group(1);
                if (lit.equals("Shift")) continue;   // the name of an amount in "Adjust channels" (Windows and Linux only), not the key
                if (!(lit.contains("lick")|| lit.contains("Shift") || lit.contains("pixel") || lit.contains("mouse"))) continue;
                seen++;
                String out = ChannelText.touch(lit);
                check(!out.contains("lick") && !out.contains("Shift") && !out.contains("pixel") && !out.contains("mouse"), "touch wording of: " + lit + " -> " + out);
            }
            check(seen >= 8, "found the core's mouse-worded texts (" + seen + ")");
        }

        // ---- colours of the touch table (ChannelPalette): grid lines 3:1 and text 4.5:1 against every fill they meet
        for (Palette p : new Palette[] { Palette.light(), Palette.dark() }) {
            final String mode = p.dark ? "dark " : "light ";
            for (Object[] pair : ChannelPalette.pairs(p)) {
                double ratio = Palette.contrast((Integer) pair[1], (Integer) pair[2]);
                check(ratio * 10 >= (Integer) pair[3], mode + pair[0] + " contrast " + ratio + " needs " + ((Integer) pair[3]) / 10.0);
            }
            // forced and historical must not look like a normal value, a forced cell has a second cue (the wash), a disabled row differs
            check(ChannelPalette.text(p, ChannelColors.FORCED, true) != ChannelPalette.text(p, ChannelColors.NORMAL, true)
                    && ChannelPalette.text(p, ChannelColors.HISTORICAL, true) != ChannelPalette.text(p, ChannelColors.NORMAL, true), mode + "kinds differ");
            check(ChannelPalette.cellWash(p, ChannelColors.FORCED) != 0 && ChannelPalette.cellWash(p, ChannelColors.NORMAL) == 0
                    && ChannelPalette.cellWash(p, ChannelColors.HISTORICAL) == 0, mode + "only a forced cell has the wash");
            check(ChannelPalette.rowFill(p, 0, true) != ChannelPalette.rowFill(p, 0, false) && ChannelPalette.rowFill(p, 0, true) != ChannelPalette.rowFill(p, 1, true)
                    && ChannelPalette.rowFill(p, 1, false) == ChannelPalette.rowFill(p, 0, false), mode + "off row and band differ");
            // the old table lines were about 1.3:1 against the surface; the new ones must be clearly visible
            check(Palette.contrast(ChannelPalette.gridLine(p), p.surface) >= 3.0 && Palette.contrast(ChannelPalette.gridStrong(p), p.surface) >= 4.5, mode + "lines on the surface");
            check(Palette.contrast(ChannelPalette.gridLine(p), p.surface) > Palette.contrast(p.outline, p.surface) * 2, mode + "lines are much stronger than Palette.outline");
        }

        // ---- the column groups
        for (int g = 0; g < ChannelGroups.COUNT; g++) {
            int[] ids = ChannelGroups.columns(g);
            check(ids[0] == 0, "group " + g + " starts with the Ch column");
            for (int i = 1; i < ids.length; i++) check(ids[i] > ids[i - 1] && ids[i] < 16, "group " + g + " ascending");
        }
        check(ChannelGroups.columns(ChannelGroups.ALL).length == 16, "All shows every column");
        boolean[] covered = new boolean[16];
        for (int g = 0; g < ChannelGroups.ALL; g++) for (int c : ChannelGroups.columns(g)) covered[c] = true;
        for (int c = 0; c < 16; c++) check(covered[c], "column " + c + " is in Mix, Sound or Activity (nothing is only in All)");
        check(ChannelGroups.auto(true) == ChannelGroups.ALL && ChannelGroups.auto(false) == ChannelGroups.MIX && ChannelGroups.columns(99).length == 16, "automatic group");
        check(ChannelGroups.groupOf(9) == ChannelGroups.MIX && ChannelGroups.groupOf(8) == ChannelGroups.SOUND && ChannelGroups.groupOf(15) == ChannelGroups.ACTIVITY, "group of a column");
        int[] nat = new int[16];
        for (int i = 0; i < 16; i++) nat[i] = 100;
        int[] fit = ChannelGroups.fit(nat, ChannelGroups.columns(ChannelGroups.SOUND), 700);   // 4 columns, 400 natural, 300 spare for 3 value columns
        check(fit[0] == 100 && fit[1] + fit[2] + fit[3] == 600 && fit[1] >= 199 && fit[3] >= 199, "a narrow group is stretched to the screen: " + java.util.Arrays.toString(fit));
        fit = ChannelGroups.fit(nat, ChannelGroups.columns(ChannelGroups.ALL), 700);
        check(fit[0] == 100 && fit[15] == 100, "a wide group keeps its natural widths");
        nat[8] = 300;
        fit = ChannelGroups.fit(nat, ChannelGroups.columns(ChannelGroups.SOUND), 1000);
        check(fit[0] + fit[1] + fit[2] + fit[3] == 1000 && fit[3] > fit[1], "stretching is proportional and exact: " + java.util.Arrays.toString(fit));

        // ---- the sheet: slider arithmetic, the exact-value text, the controls a range needs
        check(ChannelSheetModel.valueAt(0f, 0, 127) == 0 && ChannelSheetModel.valueAt(1f, 0, 127) == 127 && ChannelSheetModel.valueAt(0.5f, 0, 127) == 64
                && ChannelSheetModel.valueAt(-3f, 0, 127) == 0 && ChannelSheetModel.valueAt(9f, 0, 127) == 127, "slider value");
        check(ChannelSheetModel.valueAt(0.5f, -8192, 8191) == 0 || ChannelSheetModel.valueAt(0.5f, -8192, 8191) == -1, "pitch bend centre");
        for (int v = 0; v <= 127; v++) check(ChannelSheetModel.valueAt(ChannelSheetModel.fraction(v, 0, 127), 0, 127) == v, "slider round trip " + v);
        check(ChannelSheetModel.fraction(5, 5, 5) == 0f && ChannelSheetModel.fraction(-9, 0, 10) == 0f && ChannelSheetModel.fraction(99, 0, 10) == 1f, "fraction edges");
        check(ChannelSheetModel.typedText(0, 1, false).equals("1") && ChannelSheetModel.typedText(127, 1, false).equals("128")
                && ChannelSheetModel.typedText(-5, 0, false).equals("-5") && ChannelSheetModel.typedText(1, 0, true).equals("On")
                && ChannelSheetModel.typedText(0, 0, true).equals("Off"), "typed text for an exact value (Program shows 1 to 128)");
        check(ChannelSheetModel.showFine(-8192, 8191) && !ChannelSheetModel.showFine(0, 127) && ChannelSheetModel.hasCentre(-8192, 8191) && !ChannelSheetModel.hasCentre(0, 127), "range controls");
        check(!ChannelSheetModel.shouldSend(100, 0, 5, 5, true, 40) && !ChannelSheetModel.shouldSend(10, 0, 6, 5, false, 40)
                && ChannelSheetModel.shouldSend(50, 0, 6, 5, false, 40) && ChannelSheetModel.shouldSend(10, 0, 6, 5, true, 40), "slider send rate");
        check(ChannelSheetModel.neighbourChannel(0, -1) == -1 && ChannelSheetModel.neighbourChannel(15, 1) == -1 && ChannelSheetModel.neighbourChannel(3, 1) == 4, "channel neighbours");
        boolean[] attr = new boolean[16];
        for (int c : new int[] { 6, 7, 8, 9, 10, 11, 12, 13, 14 }) attr[c] = true;
        check(ChannelSheetModel.neighbourAttribute(9, 1, attr) == 10 && ChannelSheetModel.neighbourAttribute(14, 1, attr) == -1
                && ChannelSheetModel.neighbourAttribute(6, -1, attr) == -1 && ChannelSheetModel.neighbourAttribute(0, 1, attr) == 6, "column neighbours");
        // what counts as a change, and undoing them: midibn-channels-app-tests (test_rule_page)
        check(ChannelSheetModel.resetLabel(0).equals("No changes") && ChannelSheetModel.resetLabel(1).equals("Undo 1 change")
                && ChannelSheetModel.resetLabel(4).equals("Undo 4 changes") && ChannelSheetModel.resetAllLabel(0).isEmpty()
                && ChannelSheetModel.resetAllLabel(3).equals("Reset all (3)"), "reset wording");
        check(ChannelSheetModel.resetAllQuestion(1).startsWith("Undo the change to") && ChannelSheetModel.resetAllQuestion(3).startsWith("Undo all 3 changes to"), "reset question");

        check(ChannelColors.color(1 | (1 << 2) | 16) == ChannelColors.FORCED && ChannelColors.font(1 | (1 << 2) | 16) == ChannelColors.BOLD
                && ChannelColors.pending(16) && !ChannelColors.pending(5) && ChannelColors.font(2 << 2) == ChannelColors.ITALIC, "style decoding");

        // ---- grid arithmetic
        int[] w = new int[16];
        for (int i = 0; i < 16; i++) w[i] = 100 + i;   // 100, 101, ..., 115
        check(ChannelGridLayout.columnAt(0, 0, w) == 0 && ChannelGridLayout.columnAt(99, 500, w) == 0, "fixed column wins");
        check(ChannelGridLayout.columnAt(100, 0, w) == 1 && ChannelGridLayout.columnAt(200, 0, w) == 1 && ChannelGridLayout.columnAt(201, 0, w) == 2, "scrolled columns");
        check(ChannelGridLayout.columnAt(100, 101, w) == 2, "scrolled by one column");
        check(ChannelGridLayout.columnAt(-1, 0, w) == ChannelGridLayout.NONE && ChannelGridLayout.columnAt(100 + 1000000, 0, w) == ChannelGridLayout.NONE, "outside columns");
        check(ChannelGridLayout.rowAt(5, 0, 48, 44) == ChannelGridLayout.HEADER && ChannelGridLayout.rowAt(48, 0, 48, 44) == 0
                && ChannelGridLayout.rowAt(91, 0, 48, 44) == 0 && ChannelGridLayout.rowAt(92, 0, 48, 44) == 1, "rows");
        check(ChannelGridLayout.rowAt(48, 44, 48, 44) == 1 && ChannelGridLayout.rowAt(48 + 16 * 44, 0, 48, 44) == ChannelGridLayout.NONE
                && ChannelGridLayout.rowAt(-3, 0, 48, 44) == ChannelGridLayout.NONE, "scrolled and outside rows");
        check(ChannelGridLayout.maxScroll(1000, 400) == 600 && ChannelGridLayout.maxScroll(300, 400) == 0, "max scroll");
        check(ChannelGridLayout.clamp(-5, 10) == 0 && ChannelGridLayout.clamp(5, 10) == 5 && ChannelGridLayout.clamp(50, 10) == 10, "clamp");
        int[] grow = { 50, 60 };
        check(!ChannelGridLayout.widen(grow, 1, 60) && !ChannelGridLayout.widen(grow, 1, 10) && grow[1] == 60, "a column never shrinks");
        check(ChannelGridLayout.widen(grow, 1, 90) && grow[1] == 90 && !ChannelGridLayout.widen(grow, 5, 90) && !ChannelGridLayout.widen(grow, -1, 90), "a column grows");
        check(ChannelGridLayout.scrolledLeft(1, w) == 0 && ChannelGridLayout.scrolledLeft(3, w) == 101 + 102, "scrolled left edge");
        // viewport 400: fixed column 100, so 300 wide for the scrolled ones
        check(ChannelGridLayout.scrollToColumn(2, 0, w, 400) == 0, "a visible column does not scroll");
        check(ChannelGridLayout.scrollToColumn(5, 0, w, 400) == (101 + 102 + 103 + 104 + 105) - 300, "a column at the right edge scrolls into view");
        check(ChannelGridLayout.scrollToColumn(1, 500, w, 400) == 0 && ChannelGridLayout.scrollToColumn(0, 77, w, 400) == 77, "back to the left");
        check(ChannelGridLayout.scrollToRow(0, 0, 44, 220) == 0 && ChannelGridLayout.scrollToRow(7, 0, 44, 220) == 8 * 44 - 220
                && ChannelGridLayout.scrollToRow(1, 300, 44, 220) == 44, "rows scroll into view");
        // rows of different heights (song values): row 1 is 20 taller than the others
        int[] hts = new int[16];
        java.util.Arrays.fill(hts, 44);
        hts[1] = 64;
        int[] tops = ChannelGridLayout.tops(hts);
        check(tops[0] == 0 && tops[1] == 44 && tops[2] == 108 && tops[16] == 15 * 44 + 64, "row tops");
        check(ChannelGridLayout.rowAt(48 + 43, 0, 48, tops) == 0 && ChannelGridLayout.rowAt(48 + 44, 0, 48, tops) == 1
                && ChannelGridLayout.rowAt(48 + 107, 0, 48, tops) == 1 && ChannelGridLayout.rowAt(48 + 108, 0, 48, tops) == 2
                && ChannelGridLayout.rowAt(48 + tops[16], 0, 48, tops) == ChannelGridLayout.NONE && ChannelGridLayout.rowAt(5, 0, 48, tops) == ChannelGridLayout.HEADER
                && ChannelGridLayout.rowAt(48, 44, 48, tops) == 1, "rows with different heights");
        check(ChannelGridLayout.scrollToRow(1, 0, tops, 120) == 0 && ChannelGridLayout.scrollToRow(2, 0, tops, 100) == 108 + 44 - 100
                && ChannelGridLayout.scrollToRow(0, 90, tops, 100) == 0, "taller rows scroll into view");
        check(ChannelGridLayout.firstRow(0, tops) == 0 && ChannelGridLayout.firstRow(50, tops) == 1 && ChannelGridLayout.firstRow(108, tops) == 2
                && ChannelGridLayout.lastRow(0, 100, tops) == 1 && ChannelGridLayout.lastRow(0, 109, tops) == 2 && ChannelGridLayout.lastRow(0, 44, tops) == 0 && ChannelGridLayout.lastRow(10000, 100, tops) == 15, "visible rows");
        // the lines above the table on a small screen: heading 190, rows of 192, lines of 500 pixels
        check(!ChannelGridLayout.linesAway(false, false, 1200, 0, 500, 190, 192) && !ChannelGridLayout.linesAway(true, false, 1200, 0, 500, 190, 192),
                "no sheet: the lines are there");
        check(ChannelGridLayout.linesAway(false, true, 1600, 1100, 500, 190, 192), "a sheet that leaves no row: the lines go");
        check(!ChannelGridLayout.linesAway(false, true, 1000 + 500 + 190 + 3 * 192, 1000, 500, 190, 192)
                && ChannelGridLayout.linesAway(false, true, 1000 + 500 + 190 + 3 * 192 - 1, 1000, 500, 190, 192), "three rows are enough");
        check(ChannelGridLayout.linesAway(true, true, 1000 + 500 + 190 + 4 * 192 - 1, 1000, 500, 190, 192)
                && !ChannelGridLayout.linesAway(true, true, 1000 + 500 + 190 + 4 * 192, 1000, 500, 190, 192), "they come back when four rows fit");
        for (int body = 500; body < 4000; body += 7) {
            boolean away = ChannelGridLayout.linesAway(false, true, body, 1000, 500, 190, 192);
            check(ChannelGridLayout.linesAway(away, true, body, 1000, 500, 190, 192) == away, "the same heights give the same answer again: " + body);
        }
        check(ChannelGridLayout.sheetLimit(2880, 2400) == 1584 && ChannelGridLayout.sheetLimit(2880, -1) == 1584, "the sheet: at most 55 % of the screen");
        check(ChannelGridLayout.sheetLimit(2880, 396) == 396 && ChannelGridLayout.sheetLimit(2880, 0) == 0, "keyboard open: the sheet is no higher than the page's room");
        // "Fit to screen": widths for a text size of 1, three columns and all sixteen; one word headings, one of two words
        float[] cell3 = { 2, 2, 2 }, word3 = { 1, 3, 3 }, line3 = { 1, 3, 6 };
        ChannelGridLayout.Fit wide = ChannelGridLayout.fit(2600, 960, 24, 64, 192, cell3, word3, line3, 2);
        check(wide.whole && wide.head == ChannelGridLayout.HEAD_LINE && wide.tops[16] + wide.header <= 960 && wide.tops[16] + wide.header >= 959, "low and wide: 16 rows and the heading fill the height");
        check(wide.widths[0] + wide.widths[1] + wide.widths[2] == 2600 && wide.text > 43 && wide.text < 46, "low and wide: the full width, text by the height: " + wide.text);
        float[] cell16 = new float[16], word16 = new float[16], line16 = new float[16];
        for (int i = 0; i < 16; i++) { cell16[i] = 1.8f; word16[i] = 5; line16[i] = 8; }
        ChannelGridLayout.Fit narrow = ChannelGridLayout.fit(1408, 1600, 24, 64, 192, cell16, word16, line16, 2);
        int across = 0;
        for (int one : narrow.widths) across += one;
        check(narrow.whole && narrow.head == ChannelGridLayout.HEAD_TURNED && across == 1408 && narrow.tops[16] + narrow.header <= 1600, "sixteen narrow columns: headings turned upright, all on the screen");
        ChannelGridLayout.Fit tiny = ChannelGridLayout.fit(500, 300, 24, 64, 192, cell16, word16, line16, 2);
        check(!tiny.whole && tiny.text == 24 && tiny.tops[16] > 300, "too small to read: the least text, and the table scrolls");
        ChannelGridLayout.Fit large = ChannelGridLayout.fit(4000, 9000, 24, 64, 192, cell3, word3, line3, 2);
        check(large.whole && large.text == 64 && large.tops[16] == 16 * 192, "a large screen: never larger than the usual table");
        // upright with all sixteen columns the long values are written short, and the text grows by it
        float[] full16 = cell16.clone(), short16 = cell16.clone();
        full16[8] = 10.5f; full16[15] = 4.7f; short16[15] = 2.6f;
        ChannelGridLayout.Fit small16 = ChannelGridLayout.fit(1408, 1800, 24, 64, 192, full16, word16, line16, 2);
        ChannelGridLayout.Fit read16 = ChannelGridLayout.fitReadable(1408, 1800, 24, 36, 64, 192, full16, short16, word16, line16, 2);
        int readAcross = 0;
        for (int one : read16.widths) readAcross += one;
        check(read16.shorter && read16.whole && read16.text >= small16.text * 1.25f && readAcross == 1408, "short values: a quarter larger text or more: " + small16.text + " to " + read16.text);
        check(!ChannelGridLayout.fitReadable(2700, 960, 24, 36, 64, 192, full16, short16, word16, line16, 2).shorter, "a wide screen keeps the names");
        check(!ChannelGridLayout.fitReadable(1408, 600, 6, 36, 64, 192, cell3, cell3, word3, line3, 2).shorter, "a low screen: short values would not help, so the full ones stay");
        check(ChannelGridLayout.shortText(8, "50 \u2014 String Ensemble 2").equals("50") && ChannelGridLayout.shortText(8, "\u2014").equals("\u2014")
                && ChannelGridLayout.shortText(15, "01:29.921").equals("01:29") && ChannelGridLayout.shortText(3, "8.1").equals("8.1"), "short values: Program's number, Position to the second, nothing else");
        check(ChannelGridLayout.shortSong("song 64").equals("64") && ChannelText.cellWords(2, "Volume", "100", "song 64").equals("Channel 3, Volume: 100, in the song 64")
                && ChannelText.describeCell(2, 8, "Program", "50 \u2014 Strings", "song 12").equals("Channel 3, Program: 50 \u2014 Strings, in the song 12"), "the whole value in the bubble and for a screen reader");
        check(ChannelPresetStore.shortHint(0, false).equals(ChannelPresetStore.selectionHint(0)) && ChannelPresetStore.shortHint(0, true).equals("Hold a Ch number to select")
                && ChannelPresetStore.shortHint(1, false).equals("1 channel selected.") && ChannelPresetStore.shortHint(3, false).equals("3 channels selected.") && ChannelPresetStore.shortHint(3, true).isEmpty(), "the hint in the fitted heading");
        for (int h = 700; h < 2400; h += 13) {
            ChannelGridLayout.Fit f = ChannelGridLayout.fit(1408, h, 1, 64, 192, cell16, word16, line16, 2);
            check(f.tops[16] + f.header <= h && f.tops[1] >= f.text, "every height holds all rows: " + h);
        }
        check(java.util.Arrays.equals(ChannelGridLayout.flowLines(new int[] { 100, -1, 100, 100 }, 320, 10), new int[] { 0, -1, 0, 0 })
                && java.util.Arrays.equals(ChannelGridLayout.flowLines(new int[] { 100, 100, 100, 100 }, 319, 10), new int[] { 0, 0, 1, 1 }), "the tools: one line, or two when they do not fit");
        check(java.util.Arrays.equals(ChannelGridLayout.flowTogether(new int[] { 100, 100, 100, 100 }, 2, 340, 10), new int[] { 0, 0, 1, 1 })
                && java.util.Arrays.equals(ChannelGridLayout.flowTogether(new int[] { 100, 100, 100, 100 }, 2, 430, 10), new int[] { 0, 0, 0, 0 })
                && java.util.Arrays.equals(ChannelGridLayout.flowTogether(new int[] { 100, -1, 100, 200, 100 }, 3, 320, 10), new int[] { 0, -1, 0, 1, 1 })
                && java.util.Arrays.equals(ChannelGridLayout.flowTogether(new int[] { 100, 100, 200, 200 }, 2, 310, 10), new int[] { 0, 0, 1, 2 })
                && java.util.Arrays.equals(ChannelGridLayout.flowTogether(new int[] { 250, 100, 150, 300 }, 2, 320, 10), new int[] { 0, 1, 1, 2 }),
                "the two switches stand on one line together, unless that takes a line more");
        check(ChannelGridLayout.stripOneLine(672, 1.0f, false) && !ChannelGridLayout.stripOneLine(672, 1.0f, true)
                && !ChannelGridLayout.stripOneLine(672, 1.3f, false) && !ChannelGridLayout.stripOneLine(560, 0.85f, false) && ChannelGridLayout.stripOneLine(900, 1.3f, false), "the changer sideways: one line where the slider keeps its room");
        // the presets store and the selection sentences
        ChannelPresetStore.Namer namer = new ChannelPresetStore.Namer() {
            public String nameOf(String line) { int i = line.indexOf('|'); return i < 0 ? "" : line.substring(0, i); }
            public String rename(String line, String name) { int i = line.indexOf('|'); return i < 0 ? "" : name + line.substring(i); }
        };
        java.util.List<String> saved = ChannelPresetStore.parse("Lead|a\nbad\n\nPad|b", namer);
        check(saved.size() == 2 && ChannelPresetStore.join(saved).equals("Lead|a\nPad|b"), "preset lines");
        String[] builtins = { "Strings", "Drums" };
        java.util.List<ChannelPresetStore.Entry> menu = ChannelPresetStore.menu(builtins, saved, namer, false, ChannelPresetStore.MODE_RELEASE);
        check(menu.size() == 2 + 2 + 1 + 1 && menu.get(0).kind == ChannelPresetStore.Entry.BUILTIN && menu.get(3).label.equals("Pad")
                && menu.get(4).kind == ChannelPresetStore.Entry.SAVE && menu.get(4).label.equals("Save current as...")
                && menu.get(5).kind == ChannelPresetStore.Entry.MANAGE, "menu rows");
        check(ChannelPresetStore.menu(builtins, new java.util.ArrayList<String>(), namer, true, ChannelPresetStore.MODE_ADD).size() == 2 + 1 + 1
                && ChannelPresetStore.saveLabel(true).startsWith("Save selected"), "menu without saved presets, selection");
        // preset import and export: the merge (same name replaced in place, new names added up to the maximum) and the sentences
        {
            java.util.List<String> have = new java.util.ArrayList<>(ChannelPresetStore.parse("Lead|a\nPad|b", namer));
            java.util.List<String> got = new java.util.ArrayList<>();
            got.add("Pad|new");
            got.add("Bass|c");
            int[] r = ChannelPresetStore.merge(have, got, namer);
            check(r[0] == 1 && r[1] == 1 && have.size() == 3 && have.get(1).equals("Pad|new") && have.get(2).equals("Bass|c"), "import: same name replaced in place, new name added");
            java.util.List<String> full = new java.util.ArrayList<>();
            for (int i = 0; i < ChannelPresetStore.MAXIMUM; i++) full.add("P" + i + "|x");
            java.util.List<String> more = new java.util.ArrayList<>();
            more.add("Extra|y");
            more.add("P3|z");
            int[] r2 = ChannelPresetStore.merge(full, more, namer);
            check(r2[0] == 0 && r2[1] == 1 && r2[2] == 1 && full.size() == ChannelPresetStore.MAXIMUM && full.get(3).equals("P3|z"), "import: a full list still replaces, never exceeds the maximum");
            check(ChannelPresetStore.importMessage(2, 1, 0, 0).equals("2 preset(s) added, 1 with the same name replaced.")
                    && ChannelPresetStore.importMessage(0, 0, 0, 3).equals("0 preset(s) added, 0 with the same name replaced; 3 line(s) could not be read.")
                    && ChannelPresetStore.importMessage(1, 0, 2, 3).equals("1 preset(s) added, 0 with the same name replaced; 2 did not fit (the list is full); 3 line(s) could not be read."), "import result sentence is the Windows one");
        }
        check(ChannelPresetStore.cleanMode(7) == ChannelPresetStore.MODE_RELEASE && ChannelPresetStore.cleanMode(1) == ChannelPresetStore.MODE_ADD, "mode default is release");
        check(ChannelPresetStore.renameProblem("", -1, builtins, saved, namer).length() > 0 && ChannelPresetStore.renameProblem("Drums", -1, builtins, saved, namer).length() > 0
                && ChannelPresetStore.renameProblem("Pad", 0, builtins, saved, namer).length() > 0 && ChannelPresetStore.renameProblem("Pad", 1, builtins, saved, namer).isEmpty()
                && ChannelPresetStore.renameProblem("New", 0, builtins, saved, namer).isEmpty(), "name problems");
        String[] sentences = { ChannelPresetStore.selectionHint(1), ChannelPresetStore.selectionHint(3), ChannelPresetStore.clearSelectionLabel(3), ChannelPresetStore.fullMessage(),
                ChannelPresetStore.replaceQuestion(), ChannelPresetStore.deleteQuestion("X"), ChannelPresetStore.saveTitle(true), ChannelPresetStore.saveLabel(false) };
        boolean words = true;
        for (String s : sentences) words &= !s.toLowerCase().matches("(?s).*(click|shift|ctrl|mouse|right-click).*");
        String[] hints = { ChannelPresetStore.selectionHint(0), ChannelPresetStore.selectionHint(1), ChannelPresetStore.selectionHint(16) };
        boolean oneLine = true;
        for (String h : hints) oneLine &= h.length() <= 56 && h.length() > 0;
        check(oneLine && ChannelPresetStore.selectionHint(0).startsWith("Touch and hold") && ChannelPresetStore.selectionHint(16).equals("All 16 channels selected.") && ChannelPresetStore.selectionHint(2).equals("2 channels selected.") && ChannelPresetStore.MODE_LABELS.length == 2, "selection hint: always one short line");
        check(words && ChannelPresetStore.clearSelectionLabel(3).equals("Clear selection (3)") && ChannelPresetStore.selectionHint(3).startsWith("3 channels"), "touch words and labels");

        // ---- the Analysis page's inspection text (same file set: the earlier change's page got the touch wording)
        check(AnalysisText.inspection(AnalysisText.DESKTOP_PLACEHOLDER).equals(AnalysisText.TOUCH_PLACEHOLDER)
                && AnalysisText.inspection(AnalysisText.DESKTOP_PLACEHOLDER + "\r\n").equals(AnalysisText.TOUCH_PLACEHOLDER)
                && AnalysisText.inspection("Time 1.5 s\r\nEvents 3").equals("Time 1.5 s\nEvents 3") && AnalysisText.inspection(null).isEmpty(), "inspection placeholder in touch words");
        check(!AnalysisText.TOUCH_PLACEHOLDER.contains("lick") && !AnalysisText.TOUCH_PLACEHOLDER.contains("Hover"), "touch placeholder has no mouse words");
        if (args.length > 3) {
            String summary = new String(Files.readAllBytes(Paths.get(args[3])), StandardCharsets.UTF_8);
            check(summary.contains("kInspectionPlaceholder = \"" + AnalysisText.DESKTOP_PLACEHOLDER + "\""), "the placeholder equals the core's (analysis_summary.cpp)");
        }

        // ---- constants in step with the C++ code
        if (args.length > 0) {
            String cpp = new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8);
            sameEnum(cpp, "enum ChannelsNum {", PlayerBridge.class, "CN_", "CN_", "CN_COUNT");
            sameEnum(cpp, "enum ChannelsText {", PlayerBridge.class, "CT_", "CT_", "CT_COUNT");
            sameEnum(cpp, "enum ChannelsEditorOp {", PlayerBridge.class, "ED_", "ED_", null);
            check(PlayerBridge.CELL_STYLES == 288 && PlayerBridge.COLUMN_FIELDS == 4, "array sizes");
        }
        if (args.length > 2) {
            String nav = new String(Files.readAllBytes(Paths.get(args[2])), StandardCharsets.UTF_8);
            Matcher m = Pattern.compile("enum class ChannelNavKey \\{([^}]*)\\}").matcher(nav);
            check(m.find(), "ChannelNavKey found");
            if (m.find(0)) {
                String[] names = m.group(1).split(",");
                String[] java = { "NAV_LEFT", "NAV_RIGHT", "NAV_UP", "NAV_DOWN", "NAV_HOME", "NAV_END", "NAV_CTRL_HOME", "NAV_CTRL_END", "NAV_PAGE_UP", "NAV_PAGE_DOWN" };
                check(names.length == java.length, "ten navigation keys");
                for (int i = 0; i < java.length && i < names.length; i++) {
                    check(PlayerBridge.class.getField(java[i]).getInt(null) == i, java[i] + " is " + i);
                    check(names[i].trim().replace("_", "").equalsIgnoreCase(java[i].substring(4).replace("_", "")), java[i] + " matches " + names[i].trim());
                }
            }
        }
        adjust();
        if (args.length > 0) {
            String own = new String(Files.readAllBytes(Paths.get(args[0]).resolveSibling("channels_adjust.h")), StandardCharsets.UTF_8);
            sameEnum(own, "enum { ADJ_MIXED", PlayerBridge.class, "ADJ_", "ADJ_", "ADJ_FIELDS");
        }
        if (failures > 0) {
            System.out.println(failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("ChannelsHostTest: all checks passed");
    }
}
