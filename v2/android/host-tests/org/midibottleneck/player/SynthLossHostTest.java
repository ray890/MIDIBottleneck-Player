package org.midibottleneck.player;

import org.midibottleneck.core.route.LostMessages;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * the sentence when the Synth app goes away, and a soundfont that did not fit in memory staying in the recent
 * list. Arguments: JavaMidiRoute.java, amidi_route_target.cpp, SynthTabView.java, SynthRestore.java (the classes that must use the rules).
 */
public final class SynthLossHostTest {
    private static int failed;

    private static void check(boolean ok, String what) {
        System.out.println((ok ? "  ok   " : "  FAIL ") + what);
        if (!ok) failed++;
    }

    private static String read(String path) throws Exception {
        return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8);
    }

    public static void main(String[] args) throws Exception {
        if (args.length != 4) { System.out.println("ERROR: four source files expected"); System.exit(2); }
        String javaRoute = "", amidi = "", view = "", restore = "";
        try { javaRoute = read(args[0]); amidi = read(args[1]); view = read(args[2]); restore = read(args[3]); }
        catch (java.io.IOException e) { System.out.println("ERROR: cannot read " + e.getMessage()); System.exit(2); }
        String companion = "The connection to MIDIBottleneck Synth was lost. Press Play to continue.";

        check(companion.equals(LostMessages.writeFailed(true)), "Synth app: its own sentence");
        String cable = LostMessages.writeFailed(false);
        check(cable.contains("may have been unplugged") && !cable.contains("("), "cable: unplugging, no code in brackets");
        check(javaRoute.contains("LostMessages.writeFailed(host.livePort() >= 0)"), "Android MIDI route uses the rule");
        check(!javaRoute.contains("e.getMessage()"), "Android MIDI route puts no exception text on the screen");
        check(amidi.contains(companion) && amidi.split("liveIndex_ >= 0 \\? ", -1).length == 3, "native MIDI route: both send failures tell the Synth app apart");

        String whole = "There is not enough free memory to load this sound bank (it needs about 961 MB).";
        check(LoadFailure.wasMemory(whole), "not enough free memory is a memory reason");
        check(LoadFailure.wasMemory(whole + " The sound bank used before was loaded again."), "also when the earlier one came back");
        check(LoadFailure.wasMemory("This sound bank is too large to load on this phone."), "out of memory in Java");
        check(!LoadFailure.leavesList(whole), "a soundfont that did not fit stays in the list");
        check(!LoadFailure.leavesList(null), "a load that worked stays");
        check(LoadFailure.leavesList("The file could not be opened."), "a file that cannot be opened leaves");
        check(LoadFailure.leavesList("The file could not be read."), "a file that cannot be read leaves");
        check(LoadFailure.removedNotice("a.sf2", "X.").equals("\"a.sf2\" could not be opened and was removed from the list. X."), "the removal note");
        check(view.contains("LoadFailure.leavesList(problem)"), "the Sonivox tab asks before it takes an entry out");

        check(!LoadFailure.forgetsChoice(whole), "at app start a soundfont that did not fit stays chosen");
        check(!LoadFailure.forgetsChoice(null), "at app start a load that worked stays chosen");
        check(LoadFailure.forgetsChoice("The file could not be opened."), "at app start a missing file is given up");
        check(LoadFailure.forgetsChoice("The file is damaged."), "at app start a damaged file is given up");
        check(LoadFailure.startNotice("a.sf2", whole).contains(whole), "the start note gives the reason");
        check(!LoadFailure.startNotice("a.sf2", whole).contains("could not be opened"), "the start note does not say it could not be opened");
        check(LoadFailure.startNotice("a.sf2", "The file could not be opened.").equals(
            "The sound bank used last time (a.sf2) could not be opened; the built-in sounds are used."), "a missing file: the note as before");
        check(restore.contains("if (LoadFailure.forgetsChoice(problem)) DlsLoader.forgetCurrent(app);")
            && restore.contains("LoadFailure.startNotice(name, problem)"), "the app start asks before it gives the choice up");

        String back = whole + " The sound bank used before was loaded again.";
        String part = "Loaded 2 of 3 instruments of a.sf2.";
        check(LoadFailure.shown(back, part).equals(back + " " + part), "an earlier soundfont that came back in part says so");
        check(LoadFailure.shown(back, null).equals(back), "an earlier soundfont that came back whole: the reason alone");
        check(LoadFailure.shown(whole, part).equals(whole), "a failure that left the earlier one alone adds nothing");
        check(LoadFailure.shown(null, part).equals(part) && LoadFailure.shown(null, null).isEmpty(), "a load that worked: its note, if any");
        check(view.contains("showProblem(LoadFailure.shown(problem, notice));"), "the Sonivox tab shows both");

        System.out.println(failed == 0 ? "SynthLossHostTest: all passed" : "SynthLossHostTest: " + failed + " FAILED");
        System.exit(failed == 0 ? 0 : 1);
    }
}
