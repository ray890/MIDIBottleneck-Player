package org.midibottleneck.player;

import java.nio.file.Files;
import java.nio.file.Paths;
import org.midibottleneck.words.SpokenNumber;

/** number boxes say their number, the Channels slider takes keys. Argument: the folder v2/android. */
public final class Review15HostTest {
    private static int failed;
    private static void check(boolean ok, String what) { if (!ok) { failed++; System.out.println("FAIL " + what); } }

    public static void main(String[] a) throws Exception {
        if (a.length != 1 || !Files.isDirectory(Paths.get(a[0], "words"))) { System.out.println("ERROR: give the folder v2/android"); System.exit(2); }
        check(SpokenNumber.of("Voice limit: tap to type a number", "64").equals("Voice limit: 64, tap to type a number"), "the number stands after the name");
        check(SpokenNumber.of("Voice limit, a number from 1 to 9", "7").equals("Voice limit, a number from 1 to 9: 7"), "a description without a colon ends with the number");
        check(SpokenNumber.of("Voice limit: tap", " ").equals("Voice limit: tap"), "an empty box says only its description");
        check(SpokenNumber.of(null, "5").equals("5"), "no description: the number");
        check(SpokenNumber.help("Volume", -8, 100).equals("Volume: tap to type a number from -8 to 100, or drag sideways on the box to change it"), "help names the box and its range");
        check(SpokenNumber.tooLong("99999999999999999999") && SpokenNumber.tooLong(" 1000000000000000000 ") && !SpokenNumber.tooLong("999999999999999999") && !SpokenNumber.tooLong("12.5") && !SpokenNumber.tooLong(""), "only a number with more digits than fit is too long");
        check(read(a[0], "player/src/main/java/org/midibottleneck/player/MainActivity.java").contains("SpokenNumber.tooLong(e.getText())") && read(a[0], "player/src/main/java/org/midibottleneck/player/FmSettingsActivity.java").contains("SpokenNumber.tooLong(nb.getText())"), "both pages take the highest number for it");
        check(read(a[0], "player/src/main/java/org/midibottleneck/player/PlaybackBar.java").contains("Position in the song: "), "the timeline has a name");
        final String field = read(a[0], "words/src/main/java/org/midibottleneck/words/NumberField.java");
        check(field.contains("info.setContentDescription(SpokenNumber.of(getContentDescription(), getText()))"), "every number box gives its number to a screen reader");
        check(field.contains("ACTION_LONG_CLICK && onHold != null"), "a hold without a finger opens the list");
        final String p = "player/src/main/java/org/midibottleneck/player/";
        check(read(a[0], p + "FmSettingsActivity.java").contains("nb.setContentDescription(org.midibottleneck.words.SpokenNumber.help(text"), "the FM page's boxes have names");
        check(read(a[0], p + "PlaybackBar.java").contains("SpokenNumber.help(\"Tempo in percent\""), "the tempo box has a name");
        final String main = read(a[0], p + "MainActivity.java");
        check(main.contains("nameNumber(processingValue, serviceLabel)") && main.contains("nameNumber(queueValue, queueCheck)"), "the main page's boxes have names");
        check(ValueSlider.stepOf(22) == 1 && ValueSlider.stepOf(21) == -1 && ValueSlider.stepOf(81) == 1 && ValueSlider.stepOf(69) == -1, "arrows, + and - step the slider");
        check(ValueSlider.stepOf(19) == 0 && ValueSlider.stepOf(20) == 0 && ValueSlider.stepOf(61) == 0, "up, down and Tab still leave it");
        check(read(a[0], p + "ValueSlider.java").contains("setFocusable(true)"), "the slider can take the keys");
        System.out.println(failed == 0 ? "Review15HostTest: all passed" : "Review15HostTest: " + failed + " FAILED");
        System.exit(failed == 0 ? 0 : 1);
    }

    private static String read(String root, String name) throws Exception { return new String(Files.readAllBytes(Paths.get(root, name.split("/"))), "UTF-8"); }
}
