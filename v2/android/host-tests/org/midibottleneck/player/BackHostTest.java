package org.midibottleneck.player;

import java.nio.file.Files;
import java.nio.file.Paths;

/** the Back rules (main screen double press, picker one level up) and that both screens are wired to them. Plain Java. */
public final class BackHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    public static void main(String[] args) throws Exception {
        BackModel m = new BackModel();
        check(!m.confirmClose(10_000), "first Back does not close");
        check(m.confirmClose(11_500), "second Back within 2 s closes");
        check(!m.confirmClose(12_000), "after closing, the next Back asks again");
        check(!m.confirmClose(14_500), "a second Back after more than 2 s only asks again");
        check(m.confirmClose(16_500), "exactly 2 s after the last ask closes");
        check(!m.confirmClose(20_000) && !m.confirmClose(19_000), "a clock that goes backwards never closes");

        check(BackModel.pickerBack(true, "/sdcard/Music/Jazz", "/sdcard/Music", 2) == BackModel.UP, "inside a folder: up");
        check(BackModel.pickerBack(true, "/sdcard", null, 2) == BackModel.STORAGE_LIST, "storage root with several places: storage list");
        check(BackModel.pickerBack(true, "/sdcard", null, 1) == BackModel.CLOSE, "storage root, one place: close");
        check(BackModel.pickerBack(true, null, null, 2) == BackModel.CLOSE, "storage list: close");
        check(BackModel.pickerBack(false, "/sdcard", null, 2) == BackModel.CLOSE, "Latest tab at a root: close");
        check(BackModel.pickerBack(false, null, null, 2) == BackModel.CLOSE, "Latest tab, nothing remembered: close");

        if (args.length > 0) {
            String dir = args[0];
            String main = new String(Files.readAllBytes(Paths.get(dir, "MainActivity.java")), "UTF-8");
            String pick = new String(Files.readAllBytes(Paths.get(dir, "PickerActivity.java")), "UTF-8");
            check(main.contains("BackHook.register(") && main.contains("public void onBackPressed()") && main.contains("Press Back again to close"), "main screen wired (callback, onBackPressed, message)");
            check(pick.contains("BackHook.register(") && pick.contains("public void onBackPressed()") && pick.contains("BackModel.pickerBack("), "picker wired");
            for (String f : new String[] { "SynthSettingsActivity", "TrackRoutingActivity", "HelpActivity", "AboutActivity" }) {
                String s = new String(Files.readAllBytes(Paths.get(dir, f + ".java")), "UTF-8");
                check(!s.contains("BackModel"), f + " keeps its normal Back");
            }
        }
        System.out.println("BackHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
