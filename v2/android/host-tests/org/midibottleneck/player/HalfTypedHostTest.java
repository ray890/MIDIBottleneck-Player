package org.midibottleneck.player;

import org.midibottleneck.words.TypedPlace;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

/** half-typed text over a turn, dark mode or a text size change: the box it goes back to, and that every page and window with a typed field keeps it. Argument: v2/android. */
public final class HalfTypedHostTest {
    private static int failed;

    private static void check(boolean ok, String what) {
        System.out.println((ok ? "ok   " : "FAIL ") + what);
        if (!ok) failed++;
    }

    private static String read(String file) throws Exception {
        return new String(Files.readAllBytes(Paths.get(file)), StandardCharsets.UTF_8).replace("\r\n", "\n");
    }

    private static boolean order(String s, String first, String then) {
        final int a = s.indexOf(first);
        return a >= 0 && s.indexOf(then, a) > a;
    }

    public static void main(String[] args) throws Exception {
        final String[] fm = { "Volume", "Reverb", "Buffer" };
        check(TypedPlace.find(fm, "Reverb", 1) == 1, "the same page: the same box");
        check(TypedPlace.find(fm, "Buffer", 1) == 2, "the boxes stand in another order: found by name");
        check(TypedPlace.find(fm, "Voices", 1) == -1, "the box is gone: the text goes into no other box");
        check(TypedPlace.find(new String[] { "" }, "", 0) == 0, "a box without a name: by its place");
        check(TypedPlace.find(new String[] { "", "" }, "", 2) == -1, "a box without a name whose place is gone: nowhere");
        check(TypedPlace.find(null, "a", 0) == -1 && TypedPlace.find(fm, null, 0) == -1, "nothing saved: nothing restored");
        check(TypedPlace.cursor(5, 2) == 2 && TypedPlace.cursor(-1, 2) == 0 && TypedPlace.cursor(1, 2) == 1, "the cursor stays inside the text");

        final String p = args[0] + "/player/src/main/java/org/midibottleneck/player/", y = args[0] + "/companion-bass/src/main/java/org/midibottleneck/bassynth/";
        for (String f : new String[] { p + "MainActivity", p + "FmSettingsActivity", p + "SynthSettingsActivity", y + "SettingsActivity" }) {
            final String s = read(f + ".java");
            check(s.contains("HalfTyped.save(this") && s.contains("HalfTyped.restore(this") && s.contains("HalfTyped.resume(this)"), new java.io.File(f).getName() + " keeps the number box that is typed in");
        }
        for (String f : new String[] { p + "TrackRoutingActivity", p + "AnalysisActivity", p + "ChannelsActivity", y + "AdvancedActivity" }) {
            final String s = read(f + ".java");
            check(s.contains("HalfTyped.save(this") && s.contains("HalfTyped.restore(this"), new java.io.File(f).getName() + " keeps its small windows' text");
        }
        for (String f : new String[] { p + "TrackRoutingActivity", p + "AnalysisActivity", p + "ChannelsActivity", p + "FmSettingsActivity", p + "SynthSettingsActivity", p + "MainActivity" })
            check(order(read(f + ".java"), "HalfTyped.restore(this", f.endsWith("ChannelsActivity") ? "HalfTyped.waiting(" : "setContentView(build())"), new java.io.File(f).getName() + ": known before the bar joins the page");
        for (String f : new String[] { p + "OutputPacedDialog", p + "AnalysisActivity", p + "ChannelPresetDialogs", p + "ChannelAdjustFace", p + "PlaybackBar", y + "AdvancedActivity", y + "MainSettingsView" })
            check(read(f + ".java").contains("HalfTyped.dialog("), new java.io.File(f).getName() + "'s typed window is known");
        final String bar = read(p + "PlaybackBar.java");
        final String dismiss = bar.substring(bar.indexOf("    void dismiss()"));
        check(order(dismiss, "isChangingConfigurations()", "HalfTyped.capture(") && order(dismiss, "setOnDismissListener(null)", "tempoDialog.dismiss()"), "a turn does not apply a half-typed tempo");
        check(read(y + "SettingsActivity.java").contains("HalfTyped.whileMoving(this"), "the Synth app's columns move without applying a half-typed number");
        final String picker = read(p + "PickerActivity.java");
        check(picker.contains("out.putString(\"search\"") && picker.contains("saved.getString(\"search\")"), "the file page keeps an open search");
        final String box = read(p + "EditableValueBox.java");
        check(box.contains("corner.hideLater();\n        super.onDetachedFromWindow()"), "a box leaving its window does not change the window's root at that moment (it closed the app on a turn)");
        // a new typed field anywhere must be thought about here
        int fields = 0;
        for (String dir : new String[] { p, y, args[0] + "/words/src/main/java/org/midibottleneck/words/" })
            for (java.io.File f : new java.io.File(dir).listFiles()) if (f.getName().endsWith(".java")) fields += read(f.getPath()).split("new EditText\\(", -1).length - 1;
        check(fields == 9, "the plain typed fields are the 9 known ones (found " + fields + "): a new one needs HalfTyped too");
        System.out.println(failed == 0 ? "HalfTypedHostTest: all passed" : "HalfTypedHostTest: " + failed + " FAILED");
        if (failed != 0) System.exit(1);
    }
}
