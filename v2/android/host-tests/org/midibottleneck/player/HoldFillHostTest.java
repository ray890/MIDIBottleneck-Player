package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * the drag decision of the hold fill, and source checks that every control with a hold action shows the
 * fill. Plain main. Argument 0: the player source folder.
 */
public final class HoldFillHostTest {
    private static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static String read(String path) throws Exception { return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8); }

    public static void main(String[] args) throws Exception {
        check(!HoldMath.movedAway(10, 10, 10, 10, 8), "a finger that did not move is still holding");
        check(!HoldMath.movedAway(10, 10, 15, 16, 8), "a small wobble (7.8 px) within the slop is still holding");
        check(HoldMath.movedAway(10, 10, 10, 19, 8), "9 px straight down is a drag");
        check(HoldMath.movedAway(10, 10, 1, 10, 8), "9 px to the left is a drag");
        check(!HoldMath.movedAway(10, 10, 18, 10, 8), "exactly the slop is not yet a drag");
        String box = read(args[0] + "/EditableValueBox.java");
        int n = 0, at = -1;
        while ((at = box.indexOf("HoldFill.attach(", at + 1)) >= 0) n++;
        check(n == 2, "EditableValueBox attaches the fill twice (number box with a list, box with help); found " + n);
        check(box.contains("if (hasCommon) HoldFill.attach(this"), "the number box with a list of common values shows the fill");
        check(box.contains("if (!help.isEmpty()) HoldFill.attach(this"), "a box with help (tick-only or choice) shows the fill");
        check(box.contains("if (!checkOnly && !help.isEmpty()) {"), "a choice box with help opens it on hold");
        String fill = read(args[0] + "/HoldFill.java");
        check(fill.contains("getLongPressTimeout"), "the sweep lasts the system's long-press time");
        check(fill.contains("return false;"), "the fill only watches touches");
        // the scrolled text box, and every other control with a hold
        check(fill.contains("c.translate(host.getScrollX(), host.getScrollY())"), "the fill follows the host's scroll (a single-line text box)");
        check(fill.contains("durationMs > 0 ? durationMs : ViewConfiguration.getLongPressTimeout()"), "a control's own hold time, else the system's");
        String main = read(args[0] + "/MainActivity.java");
        check(main.contains("HoldFill.attach(e, pal.accent"), "the Setup page's Queue limit and Processing boxes show the fill");
        check(main.contains("HoldFill.attach(title, pal.accent"), "the app name (its hold opens the live update counters) shows the fill");
        check(read(args[0] + "/PlaybackBar.java").contains("HoldFill.attach(value, pal.accent"), "the Tempo box shows the fill");
        check(read(args[0] + "/ChannelGridView.java").contains("HoldFill.attach(this, p.accent, 0, new HoldFill.Area()"), "a channel grid cell shows the fill");
        check(read(args[0] + "/ChannelGridView.java").contains("ChannelColors.color(styles[row * 16 + shown[idx]]) == ChannelColors.NORMAL) return null;"), "an attribute cell that is neither forced nor historical (its hold does nothing) shows no fill");
        check(read(args[0] + "/PickerActivity.java").contains("HoldFill.attach(list, pal.accent, 0, new HoldFill.Area()"), "a song list row shows the fill");
        String clip = read(args[0] + "/ClipMeterView.java");
        check(clip.contains("HoldFill.watcher(lamp, p.accent, Ui.dp(c, Ui.CONTROL_RADIUS), HOLD_MS,") && clip.contains("fill.onTouch(v, e);"),
                "the CLIP light shows the fill over its own one-second hold, from its own touch listener");
        System.out.println(checks + " checks, " + failures + " failures");
        if (failures > 0) System.exit(1);
    }
}
