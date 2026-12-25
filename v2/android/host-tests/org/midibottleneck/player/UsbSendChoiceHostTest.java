package org.midibottleneck.player;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

import org.midibottleneck.core.route.UsbDeviceNotes;
import org.midibottleneck.core.route.UsbSendChoice;
import org.midibottleneck.core.route.UsbSendMode;

/**
 * plain-Java checks: the two remembered USB sending choices and the mark by device identity (UsbSendChoice), the
 * stored text of the marks, the diagnostics text of a device (UsbDeviceNotes), the MIDI In duplicate filter (step 1.8) and that
 * the words of the "USB sending" window exist and explain "now" and "overall".
 */
public final class UsbSendChoiceHostTest {
    private static int checks, failures;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    public static void main(String[] args) {
        UsbSendChoice.setMarks(new ArrayList<String>());
        UsbSendChoice.NORMAL.set(UsbSendMode.HONEST_MODE);
        UsbSendChoice.MARKED.set(UsbSendMode.HONEST_MODE);

        String cable = UsbSendChoice.key(0x1a86, 0x752d, "USB2.0-MIDI", "");
        String cableSerial = UsbSendChoice.key(0x1a86, 0x752d, "USB2.0-MIDI", "SN1");
        String other = UsbSendChoice.key(0x1a86, 0x752d, "Another cable", "");
        String x2 = UsbSendChoice.key(0x04d8, 0x0001, "Synth", "");
        check(cable.equals("1a86:752d|USB2.0-MIDI|"), "key text: " + cable);

        // defaults: nothing marked, Honest everywhere
        check(!UsbSendChoice.isMarked(cable), "nothing is marked at first");
        check(UsbSendChoice.modeFor(cable).kind == UsbSendMode.HONEST, "default for a normal device: Honest");
        check(UsbSendChoice.modeFor(cable).perTransfer == 1, "one message per transfer");

        // two groups with their own choices
        UsbSendChoice.NORMAL.set(UsbSendMode.CLASSIC_MODE);
        check(UsbSendChoice.modeFor(x2).kind == UsbSendMode.CLASSIC, "unmarked device uses the normal choice");
        check(UsbSendChoice.setMarked(cable, true), "marking reports a change");
        check(!UsbSendChoice.setMarked(cable, true), "marking twice changes nothing");
        check(UsbSendChoice.modeFor(cable).kind == UsbSendMode.HONEST, "marked device uses the marked choice (default Honest)");
        check(UsbSendChoice.modeFor(x2).kind == UsbSendMode.CLASSIC, "other device keeps the normal choice");
        UsbSendChoice.MARKED.set(UsbSendMode.large(2, 0, 1));
        check(UsbSendChoice.modeFor(cable).perTransfer == 2 && UsbSendChoice.modeFor(cable).kind == UsbSendMode.LARGE, "marked choice is separate and live");
        check(UsbSendChoice.NORMAL.get().kind == UsbSendMode.CLASSIC, "normal choice untouched by it");

        // identity: same ids and product; serial only compared when both known; other product = other device
        check(UsbSendChoice.isMarked(cableSerial), "same device seen with a readable serial is still marked");
        check(!UsbSendChoice.isMarked(other), "same ids, other product text: not marked");
        check(!UsbSendChoice.isMarked(x2), "other ids: not marked");
        UsbSendChoice.setMarks(Arrays.asList(cableSerial));
        check(UsbSendChoice.isMarked(cable), "marked with serial, seen without serial: marked");
        check(!UsbSendChoice.isMarked(UsbSendChoice.key(0x1a86, 0x752d, "USB2.0-MIDI", "SN2")), "another serial: a different unit, not marked");

        // unmarking
        check(UsbSendChoice.setMarked(cable, false), "unmark reports a change");
        check(!UsbSendChoice.isMarked(cableSerial), "unmarked");

        // storing
        UsbSendChoice.setMarks(new ArrayList<String>());
        UsbSendChoice.setMarked(cableSerial, true);
        UsbSendChoice.setMarked(x2, true);
        String text = UsbSendChoice.encodeMarks(UsbSendChoice.marks());
        List<String> back = UsbSendChoice.decodeMarks(text);
        check(back.size() == 2 && back.contains(cableSerial) && back.contains(x2), "marks survive store and read: " + back);
        check(UsbSendChoice.decodeMarks("garbage\n\n12:34|x|\n").isEmpty(), "damaged lines are skipped");
        check(UsbSendChoice.decodeMarks(null).isEmpty(), "no text, no marks");
        String odd = UsbSendChoice.key(1, 2, "A|B\nC", "");
        check(!odd.contains("\n") && UsbSendChoice.decodeMarks(odd).size() == 1, "a product text with a bar or a line break is made safe: " + odd.replace("\n", "?"));

        // diagnostics text
        String info = UsbDeviceNotes.info(0x1a86, 0x752d, "2.54", 32);
        check(info.startsWith("1a86:752d, version 2.54, output packet 32 bytes"), "details start with the ids: " + info);
        check(info.contains("CH345"), "known chip is named in the details: " + info);
        check(!UsbDeviceNotes.info(0x1234, 0x5678, "", 64).contains(";"), "unknown device: ids only");

        // step 1.8: MIDI In duplicates
        List<String> direct = Arrays.asList("1a86:752d", "04d8:0001");
        List<String> names = Arrays.asList("USB2.0-MIDI", "Synth", "Bluetooth keyboard", "Virtual thing");
        List<String> keys = Arrays.asList("1a86:752d", "04d8:0001", "", "");
        check(MidiInDuplicates.visibleServiceNames(direct, names, keys, false).equals(Arrays.asList("Bluetooth keyboard", "Virtual thing")),
            "default: a device with a direct entry shows only that one; non-USB entries stay");
        check(MidiInDuplicates.visibleServiceNames(direct, names, keys, true).equals(names), "option on: all of Android's own entries too");
        check(MidiInDuplicates.visibleServiceNames(new ArrayList<String>(), names, keys, false).equals(names), "no direct entries: nothing hidden");
        check(MidiInDuplicates.visibleServiceNames(direct, Arrays.asList("A"), Arrays.asList("ffff:0000"), false).size() == 1, "a USB device without a direct entry keeps its service entry");
        check(!MidiInDuplicates.showAndroidEntries, "the option is off by default");

        // words of the window
        check(UsbSendTexts.FIGURE_HELP.contains("Now") && UsbSendTexts.FIGURE_HELP.contains("Overall"), "the help says what now and overall mean");
        check(UsbSendTexts.WAIT_HELP.length() > 40 && UsbSendTexts.FLIGHT_HELP.length() > 40, "wait and in flight say when they matter");
        for (String s : new String[] { UsbSendTexts.SUMMARY, UsbSendTexts.HONEST_SUMMARY, UsbSendTexts.ADAPTIVE_SUMMARY, UsbSendTexts.CLASSIC_SUMMARY,
                UsbSendTexts.LARGE_SUMMARY, UsbSendTexts.PER_SUMMARY, UsbSendTexts.WAIT_SUMMARY, UsbSendTexts.FLIGHT_SUMMARY }) {
            check(s.length() < 170 && !s.contains("\n"), "one-line summary stays short: " + s);
        }
        check(UsbSendTexts.MARK_HELP.contains("no list of devices"), "mark help says there is no built-in list");

        // the user's Large numbers survive a switch to Honest/Adaptive, apart for the normal and the marked choice.
        UsbSendChoice.restoreLarge("", "honest", false);
        UsbSendChoice.restoreLarge("", "honest", true);
        check(UsbSendChoice.largeFor(false).equals(UsbSendMode.defaultLarge()), "never set: the defaults");
        UsbSendChoice.rememberLarge(UsbSendMode.large(128, 0, 1), false);
        check(!UsbSendChoice.rememberLarge(UsbSendMode.HONEST_MODE, false) && !UsbSendChoice.rememberLarge(UsbSendMode.ADAPTIVE_MODE, false),
            "choosing Honest or Adaptive does not touch the Large numbers");
        check(UsbSendChoice.largeFor(false).equals(UsbSendMode.large(128, 0, 1)), "Large 128 comes back after Honest/Adaptive (was 8)");
        check(UsbSendChoice.largeFor(true).equals(UsbSendMode.defaultLarge()), "the marked group keeps its own numbers");
        UsbSendChoice.rememberLarge(UsbSendMode.large(16, 2, 4), true);
        check(UsbSendChoice.largeFor(false).equals(UsbSendMode.large(128, 0, 1)) && UsbSendChoice.largeFor(true).equals(UsbSendMode.large(16, 2, 4)),
            "normal and marked numbers stay apart");
        UsbSendChoice.restoreLarge("large:64:1:2", "honest", false);
        check(UsbSendChoice.largeFor(false).equals(UsbSendMode.large(64, 1, 2)), "stored separate numbers are read back");
        UsbSendChoice.restoreLarge("", "large:96:0:3", false);
        check(UsbSendChoice.largeFor(false).equals(UsbSendMode.large(96, 0, 3)), "upgrade: an old stored Large choice seeds the numbers");
        UsbSendChoice.restoreLarge("damaged", "adaptive", true);
        check(UsbSendChoice.largeFor(true).equals(UsbSendMode.defaultLarge()), "damaged text gives the defaults");

        UsbSendChoice.setMarks(new ArrayList<String>());
        System.out.println("UsbSendChoiceHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
