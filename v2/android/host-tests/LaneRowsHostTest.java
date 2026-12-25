package org.midibottleneck.player;

import org.midibottleneck.core.PlayerBridge;

import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * Plain-Java test of the pure parts of the Track routing page: the lane rows ({@link LaneRows}: parsing, row at a position,
 * previous / next), the row colours against the text colours in light and dark, and that the R_* indices of PlayerBridge are in
 * step with the enum RoutingNum of player_jni.cpp (path of that file as the first argument).
 */
public final class LaneRowsHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    public static void main(String[] args) throws Exception {
        final String B = String.valueOf(PlayerBridge.FILTER_CHANGED | PlayerBridge.FILTER_LEFT_OUT);
        String[] flat = {
            "Piano · ch 1", "Grand Piano", "Program 1 - Acoustic Grand Piano", "300", "300 notes, 1,200 MIDI events", "0", "Automatic (channel 1)", "Own channel", "", "0", "0",
            "Drums · ch 10", "Standard kit", "", "20", "20 notes, 40 MIDI events", "10", "Channel 10", "Set by you", "", "3", String.valueOf(PlayerBridge.FILTER_CHANGED),
            "Strings · ch 3", "Strings", "", "4", "", "0", "Automatic", "Left out (4 notes)", "", "2", B,
            "Bass · ch 4", "?", "", "0", "0 notes", "-1", "", "Not played: no free channel", "", "1", String.valueOf(PlayerBridge.FILTER_PROBLEM),
        };
        check(flat.length == 4 * PlayerBridge.PR_FIELDS, "sample has PR_FIELDS per row");
        LaneRows rows = new LaneRows(flat);
        check(rows.count() == 4, "four rows");
        check(rows.part(0).equals("Piano · ch 1") && rows.instrument(1).equals("Standard kit") && rows.playsOn(1).equals("Channel 10"), "fields");
        check(rows.playsOnIndex(0) == 0 && rows.playsOnIndex(1) == 10 && rows.playsOnIndex(3) == -1, "plays-on index");
        check(rows.style(0) == LaneRows.NORMAL && rows.style(1) == LaneRows.WARNING && rows.style(2) == LaneRows.OMITTED
                && rows.style(3) == LaneRows.UNRESOLVED, "styles");
        check(rows.notesWords(0).equals("300 notes") && rows.notesWords(2).equals("4") && rows.notesWords(3).equals("0 notes"), "notes words");
        check(rows.headline(0).equals("Piano · ch 1 — Grand Piano, 300 notes"), "headline: " + rows.headline(0));
        check(rows.detail(1, "Plays on").equals("Plays on: Channel 10 · Set by you"), "detail: " + rows.detail(1, "Plays on"));
        check(rows.describe(2, "Plays on").contains("Left out") && rows.describe(2, "Plays on").contains("Strings"), "describe");
        check(new LaneRows(null).count() == 0 && new LaneRows(new String[0]).count() == 0, "empty");
        check(java.util.Arrays.equals(rows.visible(LaneRows.SHOW_ALL), new int[] { 0, 1, 2, 3 }), "filter All");
        check(java.util.Arrays.equals(rows.visible(LaneRows.SHOW_CHANGED), new int[] { 1, 2 }), "filter Changed");
        check(java.util.Arrays.equals(rows.visible(LaneRows.SHOW_LEFT_OUT), new int[] { 2 }), "filter Left out");
        check(java.util.Arrays.equals(rows.visible(LaneRows.SHOW_PROBLEMS), new int[] { 3 }), "filter Problems");

        // rows end (exclusive) at 100, 230, 300, 420
        int[] bottoms = { 100, 230, 300, 420 };
        check(LaneRows.rowAt(bottoms, 4, 0) == 0 && LaneRows.rowAt(bottoms, 4, 99) == 0, "row 0");
        check(LaneRows.rowAt(bottoms, 4, 100) == 1 && LaneRows.rowAt(bottoms, 4, 229) == 1, "row 1");
        check(LaneRows.rowAt(bottoms, 4, 299) == 2 && LaneRows.rowAt(bottoms, 4, 419) == 3, "rows 2 and 3");
        check(LaneRows.rowAt(bottoms, 4, 420) == -1 && LaneRows.rowAt(bottoms, 4, -1) == -1 && LaneRows.rowAt(bottoms, 0, 5) == -1, "outside");
        check(LaneRows.rowAt(new int[] { 50 }, 1, 49) == 0 && LaneRows.rowAt(new int[] { 50 }, 1, 50) == -1, "single row");

        // The text drawn on a card or the banner must be readable on its fill; the banner's edge must be visible on it.
        Palette[] palettes = { Palette.light(), Palette.dark() };
        for (Palette p : palettes) {
            final String name = p.dark ? "dark" : "light";
            for (int style = LaneRows.NORMAL; style <= LaneRows.WARNING; style++) {
                int fill = LaneRows.tint(p, style);
                double c = Palette.contrast(p.text, fill);
                check(c >= 4.5, name + " style " + style + " text contrast " + c);
                if (style == LaneRows.NORMAL) {
                    double s = Palette.contrast(p.textSecondary, fill);
                    check(s >= 4.5, name + " secondary text contrast " + s);
                }
            }
            for (int state = PlayerBridge.BANNER_CALCULATING; state <= PlayerBridge.BANNER_FAILED; state++) {
                int fill = LaneRows.bannerFill(p, state);
                double c = Palette.contrast(p.text, fill);
                check(c >= 4.5, name + " banner " + state + " text contrast " + c);
                double e = Palette.contrast(LaneRows.bannerEdge(p, state), fill);
                check(e >= 3.0, name + " banner " + state + " edge contrast " + e);
            }
        }

        // R_* in PlayerBridge match the enum in player_jni.cpp.
        if (args.length > 0) {
            String cpp = new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8);
            int at = cpp.indexOf("enum RoutingNum {");
            check(at >= 0, "enum RoutingNum found");
            if (at >= 0) {
                String list = cpp.substring(cpp.indexOf('{', at) + 1, cpp.indexOf('}', at));
                String[] names = list.split(",");
                int index = 0;
                for (String raw : names) {
                    String name = raw.trim();
                    if (name.isEmpty()) continue;
                    Field f = PlayerBridge.class.getField(name);
                    check(f.getInt(null) == index, name + " is " + f.getInt(null) + " in PlayerBridge, " + index + " in player_jni.cpp");
                    index++;
                }
                check(index == PlayerBridge.R_COUNT + 1, "R_COUNT is the last entry");
            }
        }
        if (failures > 0) {
            System.out.println(failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("LaneRowsHostTest: all checks passed");
    }
}
