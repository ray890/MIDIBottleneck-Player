package org.midibottleneck.player;

import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;

/**
 * MIDI In (post-2.0), the plain-Java parts: the wording of the Pages row, names that stay unique, the remembered
 * device names and the decoding of the core's list entries. Host-tested (MidiInHostTest); no Android classes.
 */
final class MidiInModel {
    private MidiInModel() {}

    /** The Pages-sheet row: "MIDI In: Off" or "MIDI In: On, 2 inputs". */
    static String rowText(boolean on, int ticked) {
        if (!on) return "MIDI In: Off" + (ticked > 0 ? " (" + ticked + (ticked == 1 ? " input chosen)" : " inputs chosen)") : "");
        if (ticked <= 0) return "MIDI In: On, waiting for an input";   //
        return "MIDI In: On, " + ticked + (ticked == 1 ? " input" : " inputs");
    }

    /** shown in the MIDI In dialog while MIDI In is on and no input is chosen. */
    static final String WAITING_LINE = "MIDI In is on and waiting for an input device to be chosen.";

    /** The Pages-sheet row while the inputs are being opened (the switch is not on yet and not failed). */
    static final String ROW_OPENING = "MIDI In: opening the inputs...";

    /**
     * The explanation line under the "Low latency while playing live" switch, with the present state in plain
     * words when it is on. Only the built-in synth is affected.
     */
    /**
     * the one line shown under the two live options while the output is the BASSMIDI Synth app: they change
     * only the built-in synth, so they do nothing for the app (its sound buffer is set in that app).
     */
    static final String COMPANION_NOTE = "Built-in synth only: with the MIDIBottleneck Synth app as the output this does nothing. Set that app's sound buffer in the app instead.";

    /** The visible line under "Smaller sound queue while playing live" saying when it does nothing ("" while it is in effect). */
    /** {@code mode} is the Mode in force (1 = Low delay w/ effects, 2 = Lowest delay, no FX). */
    static String smallQueueNote(boolean lowLatencyOn, boolean lowLatencyActive, boolean companionOutput, boolean aaudio, int mode) {
        if (companionOutput) return COMPANION_NOTE;
        if (!aaudio) return "Does nothing on this phone: it needs the AAudio sound output (Android 8.1 or newer).";
        if (!lowLatencyOn) return "Does nothing while \"Low latency while playing live\" is off.";
        if (!lowLatencyActive) return "Does nothing right now: \"Low latency while playing live\" is not in use (MIDI In is off, or the output is not the built-in synth).";
        if (mode == 1) return WITH_EFFECTS_NOTE;
        return "";
    }

    /** with the Mode "Low delay w/ effects" Android keeps its own sound queue, so the smaller queue cannot apply. */
    static final String WITH_EFFECTS_NOTE = "Does nothing with the Mode \"Low delay w/ effects\": Android keeps its own longer sound queue. Choose the Mode \"Lowest delay, no FX\" for the smaller queue.";

    /** The hint with the companion case: when the output is the BASSMIDI Synth app the options are shown as not applying to it. */
    static String lowLatencyHint(boolean switchOn, boolean midiInOn, boolean active, boolean companionOutput) {
        return lowLatencyHint(switchOn, midiInOn, active, companionOutput, 2);
    }

    /** with {@code mode} 1 (with effects) the hint also says the smallest sound buffer cannot apply. */
    static String lowLatencyHint(boolean switchOn, boolean midiInOn, boolean active, boolean companionOutput, int mode) {
        return companionOutput ? COMPANION_NOTE : hint(switchOn, midiInOn, active, mode);
    }

    static String lowLatencyHint(boolean switchOn, boolean midiInOn, boolean active) {
        return hint(switchOn, midiInOn, active, 2);
    }

    private static String hint(boolean switchOn, boolean midiInOn, boolean active, int mode) {
        String what = "Shortens the time between a key and its sound while MIDI In is on with the built-in synth. It uses the smallest sound buffer, the AAudio sound output where the phone has it, and no fixed delay; effects stay as they are. Your own synth settings come back afterwards.";
        if (mode == 1) what += " With the Mode \"Low delay w/ effects\", Android keeps its own minimum sound queue (about 80 ms on some phones), so the smallest sound buffer does not apply.";
        if (!switchOn) return what;
        if (active) return what + " Now: in use.";
        if (!midiInOn) return what + " Now: waiting for MIDI In to be turned on.";
        return what + " Now: not in use, because the output is not the built-in synth.";
    }

    /** "vendor:product" of an identity "vendor:product:serial" ("" when it has none). */
    static String usbKeyOf(String identity) {
        if (identity == null) return "";
        String[] f = identity.split(":", -1);
        return f.length >= 2 && !f[0].isEmpty() && !f[1].isEmpty() ? f[0] + ":" + f[1] : "";
    }

    /**
     * True when a MIDI In input and a "(direct USB)" output entry are the same physical device (rule: one USB
     * device is open through one route at a time). Compared by "vendor:product" when both are known, else by name: the
     * output entry without " (direct USB)" and an input name that are equal, or one starting with the other, ignoring case.
     */
    static boolean sameDevice(String inputName, String inputUsbKey, String outputEntry, String outputUsbKey) {
        if (inputUsbKey != null && !inputUsbKey.isEmpty() && outputUsbKey != null && !outputUsbKey.isEmpty()) return inputUsbKey.equals(outputUsbKey);
        if (inputName == null || outputEntry == null) return false;
        String base = outputEntry.endsWith(" (direct USB)") ? outputEntry.substring(0, outputEntry.length() - " (direct USB)".length()) : outputEntry;
        String a = inputName.trim().toLowerCase(), b = base.trim().toLowerCase();
        if (a.isEmpty() || b.isEmpty()) return false;
        return a.equals(b) || a.startsWith(b) || b.startsWith(a);
    }

    /** The names of the ticked inputs of the core's list entries. */
    static List<String> tickedNames(String[] entries) {
        List<String> out = new ArrayList<String>();
        for (String e : entries) if (ticked(e)) out.add(name(e));
        return out;
    }

    /** Two devices with the same name get " (2)", " (3)" ... so the list entries (and what is remembered) stay distinct. */
    static String[] uniqueNames(String[] names) {
        String[] out = new String[names.length];
        for (int i = 0; i < names.length; i++) {
            String base = names[i] == null || names[i].trim().isEmpty() ? "MIDI input" : names[i].trim();
            String name = base;
            int n = 1;
            boolean again = true;
            while (again) {
                again = false;
                for (int j = 0; j < i; j++) if (name.equals(out[j])) { n++; name = base + " (" + n + ")"; again = true; break; }
            }
            out[i] = name;
        }
        return out;
    }

    /** True for a core list entry ("1name" ticked, "0name" not). */
    static boolean ticked(String entry) { return entry != null && !entry.isEmpty() && entry.charAt(0) == '1'; }

    static String name(String entry) { return entry == null || entry.isEmpty() ? "" : entry.substring(1); }

    /** The remembered names, stored one per line. */
    static List<String> parseRemembered(String stored) {
        List<String> out = new ArrayList<String>();
        if (stored == null) return out;
        for (String line : stored.split("\n")) if (!line.trim().isEmpty() && !out.contains(line)) out.add(line);
        return out;
    }

    static String joinRemembered(Set<String> names) {
        StringBuilder sb = new StringBuilder();
        for (String n : names) { if (sb.length() > 0) sb.append('\n'); sb.append(n); }
        return sb.toString();
    }

    /**
     * The names to remember after the user ticked or unticked {@code changed}: the old set with that name added or
     * removed. A remembered device that is not plugged in now stays remembered.
     */
    static Set<String> remember(List<String> before, String changed, boolean nowTicked) {
        Set<String> out = new LinkedHashSet<String>(before);
        if (nowTicked) out.add(changed); else out.remove(changed);
        return out;
    }

    /** The indexes of the listed devices (core entries) that are remembered but not ticked yet: tick these once at start. */
    static List<Integer> toTick(String[] entries, List<String> remembered) {
        List<Integer> out = new ArrayList<Integer>();
        for (int i = 0; i < entries.length; i++) if (!ticked(entries[i]) && remembered.contains(name(entries[i]))) out.add(i);
        return out;
    }
}
