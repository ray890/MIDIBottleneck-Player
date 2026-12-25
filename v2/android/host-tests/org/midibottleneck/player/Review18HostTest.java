package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import org.midibottleneck.words.SpokenNumber;

/** figures and channel cells in words, keys on Android 6 and 7, three texts. Argument: the v2/android folder. */
public final class Review18HostTest {
    private static int checks, failures;

    private static void check(boolean ok, String what) { checks++; if (!ok) { failures++; System.out.println("FAIL: " + what); } }

    private static String player(String root, String name) throws Exception { return read(root, "player/src/main/java/org/midibottleneck/player/" + name + ".java"); }

    private static String read(String root, String name) throws Exception {
        final Path p = Paths.get(root, name);
        if (!Files.isRegularFile(p)) { System.out.println("ERROR: missing " + p); System.exit(2); }
        return new String(Files.readAllBytes(p), StandardCharsets.UTF_8).replace("\r\n", "\n");
    }

    private static int count(String s, String part) { return s.split(java.util.regex.Pattern.quote(part), -1).length - 1; }

    public static void main(String[] a) throws Exception {
        if (a.length < 1) { System.out.println("ERROR: usage: Review18HostTest <v2/android>"); System.exit(2); }
        check(SpokenNumber.figure("Sounding", "12").equals("Sounding: 12"), "a figure has its number");
        check(SpokenNumber.figure("Queue fill", "3 %", "Send limit used 73 %").equals("Queue fill: 3 %, Send limit used 73 %"), "the second line is said too");
        check(SpokenNumber.figure("Late", "2\nworst 9.0 ms").equals("Late: 2, worst 9.0 ms"), "a value in two lines");
        check(SpokenNumber.figure("Voices", "0\n/ 64").equals("Voices: 0 / 64"), "a number and its limit in two lines");
        check(SpokenNumber.figure("Voices", "--").equals("Voices: no value"), "two dashes have a word");
        check(SpokenNumber.figure("Late", "", null).equals("Late"), "no value yet: only the name");

        check(ChannelText.describeCell(2, 0, "Ch", "3", null).equals("Channel 3"), "the number cell says the channel once");
        check(ChannelText.describeCell(2, 0, "Ch", "3 off", null).equals("Channel 3, off"), "a channel that is off");
        check(ChannelText.describeCell(2, 4, "Vol", "100", null).equals("Channel 3, Vol: 100"), "a cell with its value");
        check(ChannelText.describeCell(2, 4, "Vol", "\u2014", null).equals("Channel 3, Vol: no value"), "a dash has a word");
        check(ChannelText.describeCell(2, 4, "Vol", "100", "64").equals("Channel 3, Vol: 100, in the song 64"), "the song's own value is said too");

        final String grid = player(a[0], "ChannelGridView"), tab = player(a[0], "SynthTabView"), main = player(a[0], "MainActivity");
        check(grid.contains("action == AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS && readerNode") && grid.contains("dispatchHoverEvent"), "a screen reader can stand on a cell");
        check(count(tab, "speakFigure(") == 5 && count(tab, "Tap for the description") == 1, "all three kinds of figures use the one place that adds the number");
        check(main.contains("SpokenNumber.figure(((TextView) values[i].getTag()).getText().toString(), values[i].getText())"), "the statistics box of the main page says its figures");

        final String[] keys = { "ChannelSheet", "title", "ClipMeterView", "lamp", "EditableValueBox", "this", "PickerActivity", "t" };
        for (int i = 0; i < keys.length; i += 2) check(player(a[0], keys[i]).contains("Ui.keys(" + keys[i + 1] + ", "), keys[i] + ": keys reach it on Android 6 and 7");
        check(count(tab, "Ui.keys(") == 5, "Synth tab: headings, figures and recent banks by keys");

        check(player(a[0], "TopTabs").contains("choose Sonivox or MIDIBottleneck Synth as the output"), "the grey tab names the output as the list does");
        check(!player(a[0], "AboutActivity").contains("is not copied anywhere"), "About: a passing copy can exist");
        check(SpokenNumber.of("Output-paced timeline allowance in milliseconds: type a value", "None").equals("Output-paced timeline allowance in milliseconds: None, type a value")
                && player(a[0], "OutputPacedDialog").contains("allowance in milliseconds: type a value"), "the allowance box says its value after its name");
        check(player(a[0], "TestSwitchesDialog").contains("need > MeasureSpec.getSize(w) ? VERTICAL : HORIZONTAL"), "choices that do not fit side by side stand under each other");
        final String adv = read(a[0], "companion-bass/src/main/java/org/midibottleneck/bassynth/AdvancedActivity.java");
        check(adv.contains("buttons.setBaselineAligned(false)"), "Synth app: the two bottom buttons stand level");
        System.out.println("Review18HostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
