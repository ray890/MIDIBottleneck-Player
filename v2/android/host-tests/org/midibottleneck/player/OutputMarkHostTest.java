package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import org.midibottleneck.core.route.BluetoothLinks;

/**
 * the Output box's coloured entry (red for a device that went away or a Bluetooth connection
 * that failed, amber while a Bluetooth device connects), its texts, colours and brief tooltips, and source checks that the
 * open list keeps the colour and that a failed Bluetooth connection from the Output list no longer raises a box.
 * Usage: OutputMarkHostTest [v2/android folder]
 */
public class OutputMarkHostTest {
    static int failures = 0, checks = 0;

    static void check(boolean ok, String what) {
        checks++;
        System.out.println((ok ? "  ok   " : "  FAIL ") + what);
        if (!ok) failures++;
    }

    /** Hue in degrees (0..360) of an 0xAARRGGBB colour. */
    static double hue(int c) {
        double r = ((c >> 16) & 0xFF) / 255.0, g = ((c >> 8) & 0xFF) / 255.0, b = (c & 0xFF) / 255.0;
        double max = Math.max(r, Math.max(g, b)), min = Math.min(r, Math.min(g, b)), d = max - min;
        if (d == 0) return 0;
        double h = max == r ? ((g - b) / d) % 6 : max == g ? (b - r) / d + 2 : (r - g) / d + 4;
        h *= 60;
        return h < 0 ? h + 360 : h;
    }

    /** The tooltip is brief: at most two lines of at most 46 characters (fits the Sony's and the G6's widths at 14 sp). */
    static boolean brief(String tip) {
        String[] lines = tip.split("\n", -1);
        if (lines.length > 2) return false;
        for (String l : lines) if (l.isEmpty() || l.length() > 46) return false;
        return true;
    }

    public static void main(String[] args) throws Exception {
        String bt = "FM1 Community_BLE (Bluetooth)", usb = "FM-1 (direct USB)";

        // ---- texts
        check(OutputChoice.unpluggedText(bt, true).equals("FM1 Community_BLE (Bluetooth) (disconnected)"), "a lost Bluetooth device says (disconnected)");
        check(OutputChoice.unpluggedText(usb, false).equals("FM-1 (direct USB) (unplugged)") && OutputChoice.unpluggedText(usb).equals("FM-1 (direct USB) (unplugged)"),
            "a lost USB device keeps (unplugged)");
        check(OutputChoice.lostLine(true).equals("the output was disconnected and is now None")
            && OutputChoice.lostLine(false).equals("the output was unplugged and is now None"), "the status line: disconnected (Bluetooth), unplugged (USB)");
        OutputMark lostBt = OutputMark.lost(bt, true), lostUsb = OutputMark.lost(usb, false);
        check(lostBt != null && lostBt.kind == OutputMark.Kind.LOST && lostBt.text.equals(OutputChoice.unpluggedText(bt, true)), "lost mark: the (disconnected) text");
        check(OutputMark.lost("", true) == null && OutputMark.lost(null, false) == null, "no name: no mark");
        OutputMark connecting = OutputMark.connecting("FM1 Community_BLE");
        check(connecting.kind == OutputMark.Kind.CONNECTING && connecting.text.equals(bt), "connecting: the device's Output entry name, NAME (Bluetooth)");
        check(OutputMark.connecting(bt).text.equals(bt), "connecting: a name that already ends in (Bluetooth) is not doubled");
        check(OutputMark.connecting("").text.equals("Bluetooth MIDI device (Bluetooth)"), "connecting: no name gives the general entry name");
        OutputMark failed = OutputMark.failed("FM1 Community_BLE");
        check(failed.kind == OutputMark.Kind.FAILED && failed.text.equals("FM1 Community_BLE (Bluetooth) (not connected)"), "failed: NAME (Bluetooth) (not connected)");
        check(!failed.text.equals(lostBt.text) && !connecting.text.equals(failed.text), "the three texts differ (the list is rebuilt on every change)");
        check(OutputMark.shown(connecting, lostBt) == connecting && OutputMark.shown(null, lostBt) == lostBt && OutputMark.shown(null, null) == null,
            "a connection started from the Output list wins over the lost device");
        String[] core = { "None", "Sonivox (Built-in)" };
        String[] with = OutputChoice.withPlaceholder(core, connecting.text);
        check(with.length == 3 && OutputChoice.isPlaceholder(2, 2, connecting.text) && OutputChoice.indexOf(core, connecting.text) < 0,
            "the amber entry is a placeholder like the red one (last, never a core entry, a pick of it changes nothing)");

        // ---- colours
        for (int k = 0; k < 2; k++) {
            Palette p = Palette.of(k == 1);
            String theme = k == 1 ? "dark" : "light";
            check(lostBt.colour(p) == p.warn && lostUsb.colour(p) == p.warn && failed.colour(p) == p.warn, theme + ": lost and failed entries are the error red");
            check(connecting.colour(p) == p.connecting() && connecting.barColour(p) == p.onBarConnecting(), theme + ": connecting is amber");
            check(failed.barColour(p) == p.onBarError && lostBt.barColour(p) == p.onBarError, theme + ": red in the top bar too");
            check(lostBt.red() && failed.red() && !connecting.red(), theme + ": only the connecting entry is not red");
            check(Palette.contrast(p.connecting(), p.surface) >= 4.5 && Palette.contrast(p.connecting(), p.tile) >= 4.5
                && Palette.contrast(p.connecting(), p.background) >= 4.5, theme + ": amber readable on the box, the pressed box and the page ("
                + String.format("%.1f", Palette.contrast(p.connecting(), p.surface)) + ":1 on surface)");
            check(Palette.contrast(p.onBarConnecting(), p.bar) >= 4.5, theme + ": amber readable in the top bar ("
                + String.format("%.1f", Palette.contrast(p.onBarConnecting(), p.bar)) + ":1)");
            double dh = Math.abs(hue(p.connecting()) - hue(p.extreme()));
            check(dh >= 12 && p.connecting() != p.extreme(), theme + ": amber is clearly not the extreme-values orange (hue "
                + Math.round(hue(p.connecting())) + " vs " + Math.round(hue(p.extreme())) + " degrees)");
            double dr = Math.abs(hue(p.connecting()) - hue(p.warn));
            check(dr >= 30, theme + ": amber is clearly not the error red");
        }

        // ---- tooltips: brief, one or two lines, what happened then what to do
        String[] tips = {
            OutputMark.connectingTip("FM1 Community_BLE"),
            OutputMark.failedTip("FM1 Community_BLE", BluetoothLinks.Result.NO_ANSWER),
            OutputMark.failedTip("FM1 Community_BLE", BluetoothLinks.Result.REFUSED),
            OutputMark.failedTip("FM1 Community_BLE", BluetoothLinks.Result.NOT_STARTED),
            OutputMark.notReachedTip("FM1 Community_BLE"),
            OutputMark.lostTip(bt, true),
            OutputMark.lostTip(usb, false),
        };
        for (String t : tips) check(brief(t), "brief tooltip: \"" + t.replace("\n", " / ") + "\"");
        check(OutputMark.connectingTip("FM1 Community_BLE").equals("Connecting to FM1 Community_BLE..."), "connecting tooltip: Connecting to NAME...");
        check(OutputMark.failedTip("FM1 Community_BLE", BluetoothLinks.Result.NO_ANSWER).startsWith("FM1 Community_BLE is not connected."), "failed tooltip names the device");
        check(OutputMark.lostTip(bt, true).startsWith("FM1 Community_BLE was disconnected.") && OutputMark.lostTip(usb, false).startsWith("FM-1 (direct USB) was unplugged."),
            "lost tooltip: disconnected (Bluetooth, the name without the route), unplugged (USB)");
        check(OutputMark.failedLine("FM1 Community_BLE", BluetoothLinks.Result.NO_ANSWER).equals("FM1 Community_BLE is not connected"), "failed status line: the first line, no full stop");
        check(!OutputMark.lostTip("", false).startsWith(" "), "no name: never a sentence that starts with a space");

        // ---- source checks
        if (args.length > 0) {
            String main = new String(Files.readAllBytes(Paths.get(args[0], "player/src/main/java/org/midibottleneck/player/MainActivity.java")), StandardCharsets.UTF_8);
            String host = new String(Files.readAllBytes(Paths.get(args[0], "player/src/main/java/org/midibottleneck/player/PlayerHost.java")), StandardCharsets.UTF_8);
            int dd = main.indexOf("public View getDropDownView", main.indexOf("class MarkedEntryAdapter"));
            int ddEnd = main.indexOf("private boolean isMarked", dd);
            String body = dd > 0 && ddEnd > dd ? main.substring(dd, ddEnd) : "";
            check(body.contains("if (isMarked(position)) row.setTextColor(color);") && body.contains("else if (rowColours != null) row.setTextColor(rowColours);") && body.contains("row = new WrapRow(parent.getContext());"),
                "MainActivity: the open list paints the marked row in its colour and every other row back in the list's own colour");
            check(main.contains("OutputMark mark = os == 0 ? host.outputMark() : null;") && main.contains("setItems(outputSpinner, all, shownSel, away, outputMarkColour);"),
                "MainActivity: the Output list takes the mark and its colour from the host");
            check(main.contains("outputPlaceholder != null ? outputMarkBarColour : pal.onBarSecondary"), "MainActivity: the top bar's output name has the mark's colour");
            check(main.contains("pw.showAsDropDown(anchor, 0, dp(4));") && main.contains("t.setMaxWidth(getResources().getDisplayMetrics().widthPixels - dp(32));"),
                "MainActivity: the tooltip hangs under the Output box and wraps within the screen (never cut off)");
            int conn = host.indexOf("private void bluetoothConnected(");
            int connEnd = host.indexOf("private OutputMark btMark;", conn);
            String connBody = conn > 0 && connEnd > conn ? host.substring(conn, connEnd) : "";
            int forOut = connBody.indexOf("if (forOutput) {   // P19-BTUI");
            int box = connBody.indexOf("notice = BluetoothTexts.connectFailed(name, r);");
            int elseAt = connBody.indexOf("} else {", forOut);
            check(forOut > 0 && elseAt > forOut && box > elseAt && connBody.indexOf("OutputMark.failedTip(name, r)") > forOut
                && connBody.indexOf("OutputMark.failedTip(name, r)") < elseAt,
                "PlayerHost: a failed connection from the Output list is a red entry and a tooltip; only MIDI In's keeps the box");
            check(host.contains("setTip(OutputMark.connectingTip(name), TIP_CONNECTING_MS);"), "PlayerHost: a Connect tap from the Output list shows the Connecting tooltip");
            check(host.contains("outputLost(null);") && host.contains("outputLost(btNote ? btNotReachedNote : null);"),
                "PlayerHost: both unplug paths (stopped, playing) give the line and the tooltip");
            int tick = host.indexOf("void recoveryPollTick()");
            String tickBody = tick > 0 ? host.substring(tick, Math.min(host.length(), tick + 900)) : "";
            check(host.contains("startRecoveryPoll();") && tickBody.contains("recoveryProbe.take()")
                && tickBody.indexOf("returnToDevice();") > tickBody.indexOf("recoveryProbe.take()")
                && tickBody.contains("unplugWait.awaited() == null") && host.contains("RouteNative.takeSendRecovery()"),
                "PlayerHost: a stuck output that recovers is taken back by the existing return path (polled while it is waited for)");
        }
        if (failures > 0) { System.out.println("OutputMarkHostTest: " + failures + " FAILED of " + checks); System.exit(1); }
        System.out.println("OutputMarkHostTest: all " + checks + " checks passed");
    }
}
