package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * the red "(unplugged)" Output entry. Plain Java: the pure helpers in OutputChoice, and source checks that the
 * entry is never saved as a choice and that a message never goes into the Timeline heading row.
 * Usage: OutputPlaceholderHostTest [MainActivity.java]
 */
public class OutputPlaceholderHostTest {
    static int failures = 0;

    static void check(boolean ok, String what) {
        System.out.println((ok ? "  ok   " : "  FAIL ") + what);
        if (!ok) failures++;
    }

    public static void main(String[] args) throws Exception {
        String direct = "FM-1 (direct USB)";
        String text = OutputChoice.unpluggedText(direct);
        check(text.equals("FM-1 (direct USB) (unplugged)"), "placeholder text names the device with its route, then (unplugged)");
        check(OutputChoice.unpluggedText(OutputChoice.BASS_DEVICE).equals("MIDIBottleneck Synth (unplugged)"), "the player's shown name is used");
        check(OutputChoice.unpluggedText("").isEmpty() && OutputChoice.unpluggedText(null).isEmpty(), "no name: no placeholder");

        String[] core = { "None", "Sonivox (Built-in)", direct };
        String[] with = OutputChoice.withPlaceholder(core, text);
        check(with.length == 4 && with[3].equals(text) && with[0].equals("None") && with[2].equals(direct), "the placeholder is added last, the rest unchanged");
        check(core.length == 3, "the core's list is not modified");
        String[] same = OutputChoice.withPlaceholder(core, null);
        check(same.length == 3 && same != core && same[2].equals(direct), "no placeholder text: the same entries (a copy)");
        check(OutputChoice.withPlaceholder(new String[0], text).length == 1 && OutputChoice.withPlaceholder(null, "").length == 0, "empty list cases");

        check(OutputChoice.isPlaceholder(3, 3, text) && !OutputChoice.isPlaceholder(2, 3, text) && !OutputChoice.isPlaceholder(3, 3, null)
                && !OutputChoice.isPlaceholder(0, 3, text), "only the last entry is the placeholder, and only while there is one");
        check(OutputChoice.indexOf(core, text) == -1, "the core cannot find the placeholder by text (a pick of it selects nothing)");

        if (args.length > 0) {
            String src = new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8);
            int pick = src.indexOf("OutputChoice.isPlaceholder(pos, outputCoreCount, outputPlaceholder)");
            int save = src.indexOf("remembered.userChoseOutput(text)");
            check(pick > 0 && save > pick, "MainActivity: a pick of the placeholder returns before the remembered output is written");
            check(src.contains("stateIcon.setSingleLine(true)") && src.contains("setIfChanged(stateIcon, sign);"), "MainActivity: the Timeline heading row holds only the state sign, on one line");
            check(src.contains("setIfChanged(noteLine, openingNow == null ? \"\" : openingNow)") && src.contains("noteLine.setVisibility(View.GONE)"), "MainActivity: the message has its own line, removed (GONE) when it ends");
        }
        if (failures > 0) { System.out.println(failures + " FAILED"); System.exit(1); }
        System.out.println("OutputPlaceholderHostTest: all passed");
    }
}
