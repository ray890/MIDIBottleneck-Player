package org.midibottleneck.player;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Set;
import java.util.TreeSet;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Android's status line (SynthStatusLine.java) and the desktop players' copy of the same rules
 * (v2/core/include/midibn/app/synth_status_line.h) must keep the same words, hold and thresholds. Reads the C++ header and checks
 * its constants and every line text against the Java class. (The scenarios themselves run on both sides: SynthStatusLineHostTest
 * here, test_synth_status_line in ui_tests.) Arguments: the header, then SynthStatusLine.java.
 */
public final class SynthStatusLineMatchHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static long constant(String header, String name) {
        final Matcher m = Pattern.compile(name + "\\s*=\\s*(\\d+)").matcher(header);
        return m.find() ? Long.parseLong(m.group(1)) : -1;
    }

    /** Every string literal that is a line text: one of the six names, alone or with its reason in brackets. */
    private static Set<String> lineTexts(String source) {
        final Set<String> out = new TreeSet<String>();
        final Matcher m = Pattern.compile("\"((?:Playing normally|Held by the send limit|Synth busy|Synth too slow|Sound gaps|Stopped)[^\"]*)\"").matcher(source);
        while (m.find()) out.add(m.group(1));
        return out;
    }

    public static void main(String[] args) throws IOException {
        final String header = new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8);
        final String java = new String(Files.readAllBytes(Paths.get(args[1])), StandardCharsets.UTF_8);

        check(constant(header, "kHoldMs") == SynthStatusLine.HOLD_MS, "the hold: header " + constant(header, "kHoldMs") + " ms, Java " + SynthStatusLine.HOLD_MS + " ms");
        check(constant(header, "kHeldMsPerSecond") == SynthStatusLine.HELD_MS_PER_SECOND, "held time per second: header " + constant(header, "kHeldMsPerSecond") + ", Java " + SynthStatusLine.HELD_MS_PER_SECOND);
        check(constant(header, "kHeldRunMs") == SynthStatusLine.HELD_RUN_MS, "one hold in a row: header " + constant(header, "kHeldRunMs") + ", Java " + SynthStatusLine.HELD_RUN_MS);

        final Set<String> h = lineTexts(header), j = lineTexts(java);
        for (String name : SynthStatusLine.NAMES) check(h.contains(name), "the header has the decided name \"" + name + "\"");
        check(h.equals(j), "the same line texts in the header and in Java: header " + h + ", Java " + j);

        if (failures == 0) System.out.println("SynthStatusLineMatchHostTest: PASS (" + h.size() + " texts)");
        else { System.out.println("SynthStatusLineMatchHostTest: " + failures + " failure(s)"); System.exit(1); }
    }
}
