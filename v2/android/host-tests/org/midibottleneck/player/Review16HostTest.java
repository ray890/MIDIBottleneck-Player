package org.midibottleneck.player;

import org.midibottleneck.core.route.BluetoothMidiPlan;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;

/**
 * The repairs of an earlier change in the player's texts and pages. Argument: the folder of the player's Java files
 * (player/src/main/java/org/midibottleneck/player). What only a phone can show is checked as source text here.
 */
public final class Review16HostTest {
    private static int checks, failed;
    private static void check(boolean ok, String what) { checks++; if (!ok) { failed++; System.out.println("FAIL: " + what); } }
    private static String source(Path dir, String name) throws Exception {
        return new String(Files.readAllBytes(dir.resolve(name + ".java")), StandardCharsets.UTF_8).replaceAll("\\s+", " ");
    }

    public static void main(String[] a) throws Exception {
        if (a.length != 1 || !Files.isRegularFile(Paths.get(a[0], "PagesSheet.java"))) {
            System.out.println("ERROR: no folder with the player's Java files given");
            System.exit(2);
        }
        final Path dir = Paths.get(a[0]);

        // two Bluetooth devices of one name: the entry means the one that is not in the Output list already
        BluetoothTexts.Known first = new BluetoothTexts.Known("AA:BB:CC:00:00:01", "WIDI Master"), second = new BluetoothTexts.Known("AA:BB:CC:00:00:02", "WIDI Master");
        List<BluetoothTexts.Known> two = new ArrayList<BluetoothTexts.Known>();
        two.add(first);
        two.add(second);
        HashSet<String> listed = new HashSet<String>(Collections.singleton(BluetoothMidiPlan.identity(first.address)));
        List<String> entries = BluetoothTexts.actions(two, listed, true);
        check(entries.size() == 2, "one entry for the device that is not listed, one general entry: " + entries);
        check(BluetoothTexts.knownFor(entries.get(0), two, listed) == second, "the entry connects the device that is not listed");
        check(BluetoothTexts.knownFor(entries.get(0) + BluetoothTexts.OFF_SUFFIX, two, listed) == second, "the same with Bluetooth off");
        check(BluetoothTexts.knownFor(entries.get(0), two) == first, "none listed: the device used last");
        listed.add(BluetoothMidiPlan.identity(second.address));
        check(BluetoothTexts.knownFor(entries.get(0), two, listed) == first, "both listed by now: still a device, not the search");
        check(BluetoothTexts.knownFor(BluetoothTexts.CONNECT_ENTRY, two, listed) == null, "the general entry opens the search");

        // the rows of the Pages sheet say their value, and the first row what a tap does now
        check(PagesModel.midiInDescription("MIDI In: On, 2 inputs").startsWith("MIDI In: On, 2 inputs. "), "MIDI In says its state");
        check(PagesModel.usbDescription(PagesModel.usbText("Adaptive")).startsWith("USB sending: Adaptive. "), "USB sending says its choice");
        check(PagesModel.allowanceDescription(PagesModel.allowanceText(125000)).contains("allowance: 125 ms. "), "the allowance says its value");
        check(PagesModel.openDescription("Cancel loading").equals("Cancel loading"), "while a file loads the row says that it cancels");
        check(PagesModel.openDescription(PagesModel.OPEN_MIDI).equals(PagesModel.OPEN_MIDI_DESCRIPTION), "else it opens the chooser");
        String sheet = source(dir, "PagesSheet");
        for (String s : new String[] { "showRow(allowanceRow, allowance, PagesModel.allowanceDescription(", "showRow(usbRow, usb, PagesModel.usbDescription(",
                "showRow(midiRow, midi, PagesModel.midiInDescription(", "showRow(openRow, open, PagesModel.openDescription(" })
            check(sheet.contains(s), "the sheet keeps the spoken text up to date: " + s);

        // the status line: with larger texts it ends no sooner than at the normal size
        final float normal = 42f, avail = 852f, widest = 1071f;          // 14 sp at density 3, 284 dp, a text of 357 dp
        check(PairFit.statusSize(normal, normal, 500f, avail) == normal, "a text that fits keeps its size");
        check(PairFit.statusSize(normal, normal, widest * 3, avail) == normal * 0.75f, "at the normal size not below 75 %, as before");
        for (float scale : new float[] { 1f, 1.3f, 2f }) {
            float size = PairFit.statusSize(normal * scale, normal, widest * scale, avail);
            check(widest * size / normal <= avail + 0.5f, "the longest status fits at a font size of " + scale);
        }
        check(source(dir, "StatusLineView").contains("PairFit.statusSize(basePx, Ui.LABEL * density, tw, avail)"), "the status line uses it");

        // at a large font size of the phone nothing on a button is cut off, and at the normal size nothing changes
        check(PairFit.fittedSizeLarge(20f, 20f, 50f, 100f) == 20f, "a label that fits keeps its size");
        for (float w : new float[] { 90f, 101f, 130f, 400f })
            check(PairFit.fittedSizeLarge(20f, 20f, w, 100f) == PairFit.fittedSize(20f, w, 100f), "the normal font size: as before, " + w);
        for (float scale : new float[] { 1.3f, 2f })
            check(100f * PairFit.fittedSizeLarge(20f * scale, 20f, 100f * scale, 100f) / 20f <= 100.5f, "a label that fits at the normal size fits at " + scale);
        // a word beside a tick box ("limit", "Off") as wide as its room keeps 2 pixels to spare, or it is drawn broken inside
        for (float room : new float[] { 180f, 180.5f, 182f })
            check(180f * PairFit.boxValueSize(60f, 46f, 180f, room, 0f) / 60f <= room - 1.9f, "a value's word is narrower than its room of " + room);
        check(PairFit.boxValueSize(60f, 46f, 170f, 182f, 0f) == 60f, "a value with room to spare keeps its size");
        // Android may round every letter's width up to whole pixels: "limit" is 5 letters
        PairFit.WidthAt whole = new PairFit.WidthAt() { @Override public float of(float px) { return 5f * (float) Math.ceil(px * 0.6f); } };
        for (float room = 150f; room <= 215f; room += 1f) {
            float size = PairFit.boxValueSize(72.8f, 56f, room, 0f, whole);
            check(whole.of(size) + 2f <= room, "with whole-pixel letters the word fits a room of " + room);
            check(size >= room / 3f - 3f, "and is not made needlessly small in a room of " + room);
        }
        check(PairFit.boxValueSize(72.8f, 56f, 230f, 0f, whole) == 72.8f, "with whole-pixel letters a value with room keeps its size");
        check(source(dir, "EditableValueBox").contains("PairFit.boxValueSize(valueBasePx") && source(dir, "EditableValueBox").contains("getLetterSpacing(), valueWidth)"), "the setting's box uses it");
        String channelSheet = source(dir, "ChannelSheet");
        check(!java.util.regex.Pattern.compile("addView\\((typed|enabledSwitch|[a-zA-Z]*(Button|Done|Channel)|close|grows\\([^)]*\\)), *(lp|new LayoutParams)\\([^;]*, *dp\\(4[48]\\)").matcher(channelSheet).find(),
                "no button with words on the value sheet has a fixed height");
        check(!channelSheet.contains("b.setMaxLines(2)"), "their lines are not limited either");
        check(channelSheet.split("enabledSwitch\\.setChecked\\(", -1).length == 2 && channelSheet.contains("if (enabledSwitch.isChecked() != enabled) enabledSwitch.setChecked(enabled);"),
                "the refresh during a song sets the channel's switch only when it changed: else its knob never slides over");
        check(source(dir, "Ui").contains("capToBox(b, HELP_ICON)") && source(dir, "EditableValueBox").contains("Ui.capToBox(t, Ui.HELP_ICON)"), "a ? stays whole in its circle");

        check(source(dir, "ClipMeterView").replaceAll("\\s+", " ").contains("if (on != external) { cleared(); limitPeakDb = 0; }"),
                "another synth on the page: its Peak does not begin with the one before it");

        // pages
        check(source(dir, "HelpActivity").contains("scroll.setId(Ui.SCROLL_ID)"), "Help keeps the reading place when the phone turns");
        String synth = source(dir, "SynthSettingsActivity");
        check(synth.contains("scroll.setId(Ui.SCROLL_ID)"), "the Synth page keeps its place when the phone turns");
        check(synth.contains("| WindowInsets.Type.ime()"), "the Synth page makes room for the keyboard on Android 15 and later");
        check(source(dir, "OutputPacedDialog").contains("scroll.addView(box)") && source(dir, "OutputPacedDialog").contains(".setView(scroll)"), "the allowance dialog scrolls");

        System.out.println("Review16HostTest: " + (failed == 0 ? "PASS" : "FAIL") + " (" + checks + " checks, " + failed + " failed)");
        System.exit(failed == 0 ? 0 : 1);
    }
}
