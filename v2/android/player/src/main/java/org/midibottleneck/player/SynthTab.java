package org.midibottleneck.player;

/**
 * The rules of the one synth tab (P15, Step 3), as plain Java (no Android classes, so the host tests run it).
 *
 * <b>Which synth.</b> {@link #kindFor} says from the text of the chosen output entry (the way every other output decision of
 * the app is made) which layout the tab shows. The tab's title is {@code TabModel.synthTitle}.
 *
 * <b>Sound output.</b> Two choices, AAudio and OpenSL ES; the old "Automatic" entry is gone. {@link #DEFAULT_SOUND_OUTPUT}
 * is the recommended one and the single line to change when the phone measurements say otherwise. AAudio needs Android 8.1
 * (API 27); below that only OpenSL ES is offered and chosen. The synth itself still knows 0 = Automatic (what an older
 * version stored); {@link #effectiveOutput} turns that into the recommended choice the first time it is seen.
 */
final class SynthTab {
    private SynthTab() { }

    /** What the tab shows for the kinds of output. */
    static final int NONE = 0, SONIVOX = 1, BASSMIDI = 2;

    /** Which synth an output entry is: by the entry's text, as the rest of the app does. {@code null} = none. */
    static int kindFor(String outputText) {
        if (outputText == null) return NONE;
        if (outputText.contains("Sonivox")) return SONIVOX;
        if (outputText.contains("BASSMIDI") || outputText.equals(OutputChoice.BASS_SHOWN)) return BASSMIDI;   // "BASSMIDI Synth", the companion app's entry
        return NONE;
    }

    // (The tab's title, greyed "Synth" / "Sonivox" / "BASSMIDI", is TabModel.synthTitle and TopTabs.setLabel, from an earlier change.)

    // ---- sound output (values of SynthMidiRoute.setSoundOutput: 0 Automatic, 1 AAudio, 2 OpenSL ES)

    static final int AUTOMATIC = 0, AAUDIO = 1, OPENSL = 2;

    /** The default sound output: OpenSL ES (decided by project decision of 2026-11-17). Only a setting that was never saved gets it: a saved choice stays. The one line to change. */
    static final int DEFAULT_SOUND_OUTPUT = OPENSL;

    /** AAudio exists from Android 8.1 (API 27). */
    static boolean aaudioAvailable(int sdk) { return sdk >= 27; }

    /** The recommended output on this Android version. */
    static int defaultOutput(int sdk) { return aaudioAvailable(sdk) ? DEFAULT_SOUND_OUTPUT : OPENSL; }

    /** The choices offered, as values of the setting: AAudio and OpenSL ES, or only OpenSL ES below Android 8.1. */
    static int[] outputChoices(int sdk) { return aaudioAvailable(sdk) ? new int[] { AAUDIO, OPENSL } : new int[] { OPENSL }; }

    static String outputName(int output) { return output == AAUDIO ? "AAudio" : (output == OPENSL ? "OpenSL ES" : "Automatic"); }

    /** The names of {@link #outputChoices}. */
    static String[] outputNames(int sdk) {
        int[] c = outputChoices(sdk);
        String[] names = new String[c.length];
        for (int i = 0; i < c.length; i++) names[i] = outputName(c[i]);
        return names;
    }

    // ---- Mode (values of SynthMidiRoute.setOutputMode: 0 not chosen, 1 low delay with effects, 2 lowest delay (no effects))

    /** The two choices of the Mode row, in this order (the same for both outputs). */
    static final String[] MODE_NAMES = { "Low delay w/ effects", "Lowest delay, no FX" };
    static final int[] MODE_VALUES = { 1, 2 };

    /** The Mode used while the user has not chosen one, for this output. The one line to change after the phone measurements (the native
     *  effects_for_mode in sonivox_route_target.cpp states the same default for "not chosen"; change both). Decided 2026-11-17: "Low delay with
     *  effects" for both outputs (OpenSL ES: "Lets go with OpenSL with effects"; AAudio already had it). */
    static int defaultMode(int output) { return 1; }

    /** The mode in force: the stored one, or the output's default when the user has not chosen (0). */
    static int effectiveMode(int stored, int output) { return stored == 1 || stored == 2 ? stored : defaultMode(output); }

    /** Index into {@link #MODE_NAMES} of a mode value (1 or 2; anything else is the default of {@code output}). */
    static int modeIndex(int stored, int output) { return effectiveMode(stored, output) == 1 ? 0 : 1; }

    /** The setting to use for a stored one: Automatic (0, from an older version) and a choice this Android lacks become the recommended output. */
    static int effectiveOutput(int stored, int sdk) {
        for (int c : outputChoices(sdk)) if (c == stored) return stored;
        return defaultOutput(sdk);
    }

    // ---- reverb: one list, "Off" is the first type

    /** "Off" followed by the synth's reverb presets. */
    static String[] reverbTypes(String[] presets) {
        String[] all = new String[presets.length + 1];
        all[0] = "Off";
        System.arraycopy(presets, 0, all, 1, presets.length);
        return all;
    }

    /** Position in {@link #reverbTypes} of the stored reverb (0 = off). */
    static int reverbIndex(boolean on, int preset, int presets) {
        return on ? 1 + Math.max(0, Math.min(preset, presets - 1)) : 0;
    }
}
