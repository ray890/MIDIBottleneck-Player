package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * host checks for what the G6 could not test without extra hardware: (a) a choice dialog whose list changes while
 * open, (b) the Track routing error box across a rotation, (c) a Bluetooth pick's answer.
 * Not covered: Android's own picker and its Intent (a phone with a Bluetooth MIDI device is needed for the real search).
 * Usage: DialogGuardsHostTest [v2/android folder]
 */
public class DialogGuardsHostTest {
    static int failures = 0, checks = 0;

    static void check(boolean ok, String what) {
        checks++;
        System.out.println((ok ? "  ok   " : "  FAIL ") + what);
        if (!ok) failures++;
    }

    static String read(String path) throws Exception { return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8); }

    public static void main(String[] args) throws Exception {
        // (a) choice dialog
        Object listA = new Object(), listB = new Object();
        DialogGuards.ListGuard g = new DialogGuards.ListGuard();
        g.opened(listA);
        check(g.tapApplies(listA), "(a) a tap on the list the dialog was opened on applies");
        check(!g.closeOnReplace(true, listA, listA), "(a) the same list set again keeps the dialog open");
        check(g.closeOnReplace(true, listA, listB), "(a) a different list closes the open dialog");
        check(!g.closeOnReplace(false, listA, listB), "(a) a different list with no dialog open has nothing to close");
        check(!g.tapApplies(listB), "(a) a tap after the list was replaced does not select a row of the new list");
        g.closed();
        check(!g.tapApplies(listA), "(a) after the dialog closed no tap applies");

        // (b) routing error across rotations
        DialogGuards.ErrorMemory m = new DialogGuards.ErrorMemory();
        check(m.toSave() == null && !DialogGuards.ErrorMemory.showAgain(m.toSave()), "(b) no box on screen: nothing saved, normal page");
        m.shown("The route could not be applied.\nDetails: x");
        String saved = m.toSave();
        check("The route could not be applied.\nDetails: x".equals(saved) && DialogGuards.ErrorMemory.showAgain(saved), "(b) the box text is saved and shown again after a rotation");
        DialogGuards.ErrorMemory m2 = new DialogGuards.ErrorMemory();
        m2.shown(saved);   // the recreated screen calls showError(saved)
        check(saved.equals(m2.toSave()), "(b) a second rotation keeps the same text");

        // (c) Bluetooth pick after a result
        final StringBuilder log = new StringBuilder();
        DialogGuards.PickSink sink = new DialogGuards.PickSink() {
            public void nothingChosen() { log.append("nothing;"); }
            public void connect(String a, String n, boolean o) { log.append(a).append('|').append(n).append('|').append(o).append(';'); }
        };
        DialogGuards.deliverPick(null, "x", true, sink);
        DialogGuards.deliverPick("garbage", "x", true, sink);
        DialogGuards.deliverPick("a1:b2:c3:d4:e5:f6", "Keys", false, sink);
        DialogGuards.deliverPick("A1:B2:C3:D4:E5:F6", null, true, sink);
        check(log.toString().equals("nothing;nothing;A1:B2:C3:D4:E5:F6|Keys|false;A1:B2:C3:D4:E5:F6||true;"),
            "(c) Cancel or an unreadable address gives the hint; a device connects for the list that asked, address upper case: " + log);

        if (args.length > 0) {
            String dir = args[0] + "/player/src/main/java/org/midibottleneck/player/";
            String cs = read(dir + "ChoiceSpinner.java"), tr = read(dir + "TrackRoutingActivity.java"), main = read(dir + "MainActivity.java"), bp = read(dir + "BluetoothPick.java");
            check(cs.contains("guard.tapApplies(getAdapter())") && cs.contains("guard.closeOnReplace(open != null && open.isShowing(), getAdapter(), adapter)") && cs.contains("guard.opened(base)"),
                "ChoiceSpinner uses the guard for the tap and for a replaced list");
            check(tr.contains("DialogGuards.ErrorMemory") && tr.contains("errorMemory.toSave()") && tr.contains("DialogGuards.ErrorMemory.showAgain(savedError)"),
                "TrackRoutingActivity saves and restores the error box through the memory");
            check(main.contains("DialogGuards.deliverPick(") && main.contains("bluetoothForOutput"), "MainActivity answers the Bluetooth pick through deliverPick with the saved list flag");
            check(bp.contains("DialogGuards.usableAddress("), "BluetoothPick.result uses the same address rule");
        }
        if (failures > 0) { System.out.println("DialogGuardsHostTest: " + failures + " FAILED of " + checks); System.exit(1); }
        System.out.println("DialogGuardsHostTest: all " + checks + " checks passed");
    }
}
