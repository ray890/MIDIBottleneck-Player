package org.midibottleneck.player;

import org.midibottleneck.core.route.FakeMidiRoute;
import org.midibottleneck.core.route.MidiRoute;

/**
 * safety bug: the output is chosen only by what the entry IS (text, USB identity), never by its position in the
 * list. Each scenario here fails on the old behaviour (a kept list position: with the remembered USB entry missing, the
 * old position 1 was "MS-1", another app's port that drives a real mixer). Plain Java, no Android classes.
 */
public final class OutputChoiceHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    /** Kind over a fixed list: hardware = everything except the built-in synthesizer; identity from a parallel array. */
    static OutputChoice.Kind kind(final String[] items, final String[] ids) {
        return new OutputChoice.Kind() {
            @Override public boolean hardware(int p) { return !items[p].startsWith("Sonivox"); }
            @Override public String identity(int p) { return ids == null || p >= ids.length ? "" : ids[p]; }
        };
    }

    static final String USB = "USB2.0-MIDI (direct USB)";

    static void testMissingAtStart() {
        // The remembered USB entry was the old position 1; now it is not connected and "MS-1" is position 1.
        String[] items = {"None", "MS-1", "MS-2", "MS-3", "MS-4", "Sonivox (built-in)"};
        OutputChoice.Start s = OutputChoice.start(items, USB, "1a86:752d:", kind(items, null));
        check(s.index == 0, "remembered USB entry missing: the output is None (the old code kept position 1 = MS-1)");
        check(s.missing.equals(USB), "the missing entry is named for the status line");
        check(OutputChoice.missingLine(USB).equals("USB2.0-MIDI (direct USB) is not connected; the output is None"), "the plain line");
        check(OutputChoice.missingLine("").startsWith("The remembered output") && OutputChoice.missingLine(null).startsWith("The remembered output"), "an empty name never gives a line that starts with ' is not connected'");
        // the top bar's second line: the beginning (file, output) comes first, no nested brackets
        String sub = OutputChoice.subtitle("No file loaded", "None", USB, false);
        check(sub.equals("No file loaded  ·  None: USB2.0-MIDI (direct USB) is not connected"), "subtitle with a missing remembered output: " + sub);
        check(OutputChoice.subtitle("a.mid", "Sonivox", "", false).equals("a.mid  ·  Sonivox") && OutputChoice.subtitle("a.mid", "None", USB, true).equals("a.mid  ·  None") && OutputChoice.subtitle("a.mid", null, USB, false).equals("a.mid"), "subtitle otherwise");
        for (int i = 1; i < items.length; i++) {
            OutputChoice.Start t = OutputChoice.start(items, "something else", "", kind(items, null));
            check(t.index == 0, "any missing remembered entry gives None, never entry " + i);
        }
    }

    static void testPresentAtStart() {
        String[] items = {"None", USB, "MS-1", "MS-2", "Sonivox (built-in)"};
        OutputChoice.Start s = OutputChoice.start(items, USB, "1a86:752d:", kind(items, new String[] {"", "1a86:752d:ABC", "", "", ""}));
        check(s.index == 1 && s.missing.isEmpty(), "remembered entry present: selected, nothing missing");
        // The same entry later in the list (list grew in front of it): found by text.
        String[] grown = {"None", "Other (direct USB)", USB, "MS-1", "MS-2", "Sonivox (built-in)"};
        s = OutputChoice.start(grown, USB, "", kind(grown, null));
        check(s.index == 2, "the list grew before the entry: still the same entry, not the same position");
        // Another device with the same name (another serial) is not the remembered one.
        s = OutputChoice.start(items, USB, "1a86:752d:AAA", kind(items, new String[] {"", "1a86:752d:BBB", "", "", ""}));
        check(s.index == 0, "same text but another physical device: None");
        s = OutputChoice.start(items, "None", "", kind(items, null));
        check(s.index == 0 && s.missing.isEmpty(), "None remembered stays None");
        s = OutputChoice.start(items, "Sonivox (built-in)", "", kind(items, null));
        check(s.index == 4, "the built-in synthesizer remembered is found");
    }

    static void testDefault() {
        String[] items = {"None", "MS-1", "MS-2", "Sonivox (built-in)"};
        check(OutputChoice.start(items, "", "", kind(items, null)).index == 3, "nothing remembered: the built-in synthesizer, not the first hardware port");
        String[] hardwareOnly = {"None", "MS-1", "MS-2"};
        check(OutputChoice.start(hardwareOnly, "", "", kind(hardwareOnly, null)).index == 0, "nothing remembered and no built-in synthesizer: None");
        check(OutputChoice.start(new String[] {"None"}, "", "", kind(new String[] {"None"}, null)).index == 0, "empty list: None");
        check(OutputChoice.start(new String[0], "x", "", kind(new String[0], null)).index == 0, "no list at all: None");
    }

    /** What the core does on a rescan, plus the player's check: the selection survives only as the same entry or None. */
    static void testCorrection() {
        String[] old = {"None", USB, "MS-1", "Sonivox (built-in)"};
        // The list shrinks around the selection (the USB device is unplugged); a kept position 1 would be MS-1.
        String[] shrunk = {"None", "MS-1", "Sonivox (built-in)"};
        check(OutputChoice.correction(USB, shrunk, 1) == 0, "list shrank, the position was kept: corrected to None, not MS-1");
        check(OutputChoice.correction(USB, shrunk, 0) == -1, "list shrank and the core already chose None: nothing to do");
        // The list grows in front of the selection.
        String[] grown = {"None", "Keyboard (direct USB)", USB, "MS-1", "Sonivox (built-in)"};
        check(OutputChoice.correction(USB, grown, 1) == 2, "list grew in front, the position was kept: moved to the same entry");
        check(OutputChoice.correction(USB, grown, 2) == -1, "the selection is on the same entry: nothing to do");
        // None stays None whatever happens to the list.
        check(OutputChoice.correction("", grown, 0) == -1, "None stays None");
        check(OutputChoice.correction("", grown, 3) == 0, "None must not become an entry because the list changed");
        check(OutputChoice.correction(null, grown, 1) == 0, "None (unknown before) must not become an entry");
        // The entry reappears later: the selection is not taken over by it (the user did not choose it again here).
        check(OutputChoice.correction("", old, 0) == -1, "an entry that reappears does not change a None selection");
        check(OutputChoice.textAt(old, 1).equals(USB) && OutputChoice.textAt(old, 0).isEmpty() && OutputChoice.textAt(old, 9).isEmpty(), "text of the selection");
    }

    /** A rescan step by step with a core that keeps the position (the old behaviour) and one that keeps the name. */
    static void testSimulatedRescan() {
        String[][] lists = {
            {"None", USB, "MS-1", "MS-2", "Sonivox (built-in)"},
            {"None", "MS-1", "MS-2", "Sonivox (built-in)"},             // unplugged
            {"None", USB, "MS-1", "MS-2", "Sonivox (built-in)"},         // plugged in again
            {"None", "Keyboard (direct USB)", USB, "MS-1", "MS-2", "Sonivox (built-in)"},
        };
        int selected = 1;                                                // the USB entry
        String before = OutputChoice.textAt(lists[0], selected);
        for (int step = 1; step < lists.length; step++) {
            // a core that kept the position
            int kept = selected < lists[step].length ? selected : 0;
            int fix = OutputChoice.correction(before, lists[step], kept);
            int result = fix >= 0 ? fix : kept;
            String now = OutputChoice.textAt(lists[step], result);
            check(now.isEmpty() || now.equals(before), "step " + step + ": the selection is the same entry or None, got '" + now + "'");
            check(!now.startsWith("MS-"), "step " + step + ": never an MS port");
            selected = result;
            before = now;
        }
        // After the unplug the selection is None and stays None when the device comes back (the user did not choose it).
        check(selected == 0, "after unplug and re-plug the output stays None until the user (or the remembered setting at start) chooses it");
    }

    /** The catalog finds an entry by its text; a count over a newer list lands on another entry. */
    static void testResolveByName() {
        final String[][] names = {{USB, "Keyboard (direct USB)"}};
        MidiRoute usb = new OutputReturnHostTest.UsbLike(names[0], new String[] {"", ""});
        FakeMidiRoute service = new FakeMidiRoute();
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {usb, service});
        catalog.list(0);
        catalog.list(1);
        RouteCatalog.Target t = catalog.resolveByName(catalog.resolve(3).name);
        check(t != null && t.name.equals(catalog.resolve(3).name), "found by text");
        String chosen = catalog.resolve(3).name;
        ((OutputReturnHostTest.UsbLike) usb).names = new String[] {"Keyboard (direct USB)"};   // the cable is unplugged: the catalog list shrinks
        catalog.list(0);
        check(catalog.resolve(3) == null || !catalog.resolve(3).name.equals(chosen), "a position now lands on another entry");
        RouteCatalog.Target again = catalog.resolveByName(chosen);
        check(again != null && again.name.equals(chosen), "the entry chosen is still found by its text");
        check(catalog.resolveByName(USB) == null, "the unplugged entry is not found: no guess");
        check(catalog.resolveByName("") == null && catalog.resolveByName(null) == null, "no text, no entry");
    }

    // / S6C: the native list "None|BASSMIDI Synth|Built-in synth (Sonivox)|Built-in synth (FM)" keeps FM in the drop-down list
    static void testFmListed() {
        String[] nativeList = "None\nBASSMIDI Synth\nBuilt-in synth (Sonivox)\nBuilt-in synth (FM)".split("\n");
        String[] shown = OutputChoice.shownAll(nativeList);
        check(shown.length == 4 && "Built-in synth (FM)".equals(shown[3]), "FM is the fourth shown entry, under the Windows name");
        check(OutputChoice.device(shown[3]).equals("Built-in synth (FM)") && OutputChoice.indexOf(shown, "Built-in synth (FM)") == 3, "FM's shown text maps back to its device name and is found");
        check(java.util.Arrays.equals(OutputChoice.dividersAbove(shown, 4), new int[] { 2 }), "FM gets no line of its own beside Sonivox");
        check(OutputChoice.withPlaceholder(shown, null).length == 4, "FM survives the list the screen draws");
    }

    // the thin line sits only where devices meet the built-in synth, never beside "None" or the extra entries
    static void testDividers() {
        String s = OutputChoice.SONIVOX_SHOWN;
        String fm = OutputChoice.FM_SHOWN;
        check(OutputChoice.isBuiltIn(fm) && OutputChoice.FM_SHOWN.equals("Built-in synth (FM)"), "Built-in synth (FM) counts as a built-in synth");
        check(java.util.Arrays.equals(OutputChoice.dividersAbove(new String[] { "None", "USB A", s, fm }, 4), new int[] { 2 }), "one line above the first built-in synth, none between FM and Sonivox");
        check(java.util.Arrays.equals(OutputChoice.dividersAbove(new String[] { "None", "USB A", fm }, 3), new int[] { 2 }), "line above FM after devices");
        check(java.util.Arrays.equals(OutputChoice.dividersAbove(new String[] { "None", "USB A", "USB B", s }, 4), new int[] { 3 }), "line above the synth after devices");
        check(java.util.Arrays.equals(OutputChoice.dividersAbove(new String[] { "None", s, "USB A" }, 3), new int[] { 2 }), "line below the synth before devices");
        check(OutputChoice.dividersAbove(new String[] { "None", s }, 2).length == 0, "no devices: no line");
        check(OutputChoice.dividersAbove(new String[] { "None", "USB A", "MIDIBottleneck Synth" }, 3).length == 0, "no built-in synth: no line");
        check(OutputChoice.dividersAbove(new String[] { "None", s, "USB A (unplugged)" }, 2).length == 0, "the placeholder never counts");
        check(OutputChoice.dividersAbove(null, 0).length == 0, "empty list");
    }

    public static void main(String[] args) {
        testMissingAtStart();
        testPresentAtStart();
        testDefault();
        testCorrection();
        testSimulatedRescan();
        testResolveByName();
        testDividers();
        testFmListed();
        System.out.println("OutputChoiceHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
