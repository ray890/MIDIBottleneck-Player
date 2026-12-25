package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;

/** a soundfont chosen during a load, and its message after the screen was built again. */
public final class WaitingBankHostTest {
    private static int failed, passed;

    private static void check(boolean ok, String what) {
        if (ok) { passed++; return; }
        failed++;
        System.out.println("FAIL " + what);
    }

    /** The text from {@code from} to the next {@code to}; "" when it is not there. */
    private static String part(String s, String from, String to) {
        final int a = s.indexOf(from);
        if (a < 0) return "";
        final int b = s.indexOf(to, a + from.length());
        return b < 0 ? s.substring(a) : s.substring(a, b);
    }

    public static void main(String[] args) throws Exception {
        final Path view = args.length > 0 ? Paths.get(args[0]) : null;
        if (view == null || !Files.isRegularFile(view)) { System.out.println("NOT RUN: SynthTabView.java was not given"); System.exit(2); }
        final String s = new String(Files.readAllBytes(view), StandardCharsets.UTF_8).replace("\r\n", "\n");

        final WaitingBank<String> w = new WaitingBank<String>();
        check(!w.waits() && w.take(false) == null, "nothing waits at first");
        w.put("a.sf2");
        check(w.waits() && w.take(true) == null && w.waits(), "a choice made during a load stays until the load is over");
        w.put("b.sf2");
        check("b.sf2".equals(w.take(false)), "the newest choice is loaded");
        check(!w.waits() && w.take(false) == null, "and only once");
        w.put("c.sf2");
        w.clear();
        check(!w.waits(), "the built-in sounds chosen meanwhile take its place");

        final String load = part(s, "private void startLoad(", "\n    }\n");
        check(load.contains("WAITING.put("), "startLoad keeps a choice made during a load");
        check(load.contains("isAttachedToWindow()") && load.contains("DlsLoader.setNote("), "a message for a screen that is gone reaches the new one");
        check(part(s, "void update() {", "private static boolean hasOutline").contains("takeWaiting();"), "a rebuilt screen takes up the waiting choice");
        final String builtIn = part(s, "SynthMidiRoute.useBuiltInSounds();", "showBank();");
        check(builtIn.contains("WAITING.clear();") && builtIn.contains("showProblem(\"\")"), "Built-in sounds drops the waiting choice and closes the message line");

        System.out.println("WaitingBankHostTest: " + passed + " passed, " + failed + " failed");
        System.exit(failed == 0 ? 0 : 1);
    }
}
