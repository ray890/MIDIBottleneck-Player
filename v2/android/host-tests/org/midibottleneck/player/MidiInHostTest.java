package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Arrays;
import java.util.List;
import java.util.Set;

/**
 * MIDI In (post-2.0) plain-Java checks, no device and no Android classes: the row wording, unique names, the remembered
 * names, and that every native method of PlayerBridge for MIDI In has its C++ function in player_jni.cpp.
 * Arguments: player_jni.cpp, PlayerBridge.java.
 */
public final class MidiInHostTest {
    private static int failures, checks;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL " + what); }
    }

    public static void main(String[] args) throws Exception {
        check("MIDI In: Off".equals(MidiInModel.rowText(false, 0)), "off, nothing chosen");
        check("MIDI In: Off (1 input chosen)".equals(MidiInModel.rowText(false, 1)), "off, one chosen");
        check("MIDI In: Off (2 inputs chosen)".equals(MidiInModel.rowText(false, 2)), "off, two chosen");
        check("MIDI In: On, 1 input".equals(MidiInModel.rowText(true, 1)), "on, one");
        check("MIDI In: On, 2 inputs".equals(MidiInModel.rowText(true, 2)), "on, two");
        check("MIDI In: On, waiting for an input".equals(MidiInModel.rowText(true, 0)), "on, nothing chosen");
        check(MidiInModel.WAITING_LINE.contains("waiting for an input device") && MidiInModel.tickedNames(new String[] { "0Keystation" }).isEmpty(), "waiting line; no ticked entry");

        String[] unique = MidiInModel.uniqueNames(new String[] { "Keystation", "Keystation", " ", null, "Keystation" });
        check(Arrays.equals(unique, new String[] { "Keystation", "Keystation (2)", "MIDI input", "MIDI input (2)", "Keystation (3)" }), "duplicate names are numbered: " + Arrays.toString(unique));

        check(MidiInModel.ticked("1Keystation") && !MidiInModel.ticked("0Keystation") && !MidiInModel.ticked(""), "ticked flag");
        check("Keystation".equals(MidiInModel.name("1Keystation")) && "".equals(MidiInModel.name("")), "name part");

        List<String> before = MidiInModel.parseRemembered("A\nB\n\nA\n");
        check(before.equals(Arrays.asList("A", "B")), "remembered names are read once each: " + before);
        Set<String> added = MidiInModel.remember(before, "C", true);
        check(MidiInModel.joinRemembered(added).equals("A\nB\nC"), "a ticked name is added");
        Set<String> removed = MidiInModel.remember(before, "A", false);
        check(MidiInModel.joinRemembered(removed).equals("B"), "an unticked name is removed, a device that is not plugged in stays");
        List<Integer> tick = MidiInModel.toTick(new String[] { "0A", "1B", "0Z" }, before);
        check(tick.equals(Arrays.asList(0)), "only remembered, listed and not yet ticked devices are ticked at start: " + tick);
        check(MidiInModel.parseRemembered(null).isEmpty(), "nothing remembered is empty");

        if (args.length >= 2) {
            String jni = new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8);
            String bridge = new String(Files.readAllBytes(Paths.get(args[1])), StandardCharsets.UTF_8);
            for (String n : new String[] { "nativeLiveAvailable", "nativeLiveItems", "nativeLiveToggle", "nativeLiveOn", "nativeLiveSetOn",
                    "nativeLiveFeedback", "nativeLiveText", "nativeInputData", "nativeInputLost" }) {
                check(bridge.contains(n + "("), "PlayerBridge declares " + n);
                check(jni.contains("Java_org_midibottleneck_core_PlayerBridge_" + n + "("), "player_jni.cpp implements " + n);
            }
            check(jni.contains("nativeCreate(JNIEnv* env, jobject self, jobject catalog, jobject inputs)") && bridge.contains("nativeCreate(OutputCatalog catalog, InputCatalog inputs)"),
                "nativeCreate takes the input catalog on both sides");
            check(jni.contains("g_input_targets.erase(token_)") && jni.indexOf("catalog_->close(token_)") < jni.indexOf("g_input_targets.erase(token_)"),
                "close stops the Java side before the target is unregistered");
        }
        System.out.println(checks + " checks, " + failures + " failures");
        System.out.println(failures == 0 ? "PASS" : "FAIL");
        if (failures != 0) System.exit(1);
    }
}
