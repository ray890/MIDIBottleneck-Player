package org.midibottleneck.player;

/**
 * the values of the "Test switches (experimental)" screen of the debug builds (plain Java, so a host test can check it).
 * They are the five measurement switches of the built-in synth in Wait mode, until now only flippable from a computer with adb:
 * the Wait time limit (adb property debug.midibn.wait_limit), render time as a wait cause (render_wait) and its sub-toggle A
 * (render_wait_offs), sub-toggle B (render_wait_stuck) and target (render_wait_target); adds the floor (wait_floor).
 * the Drop modes' switch of an earlier change (drop_mixlimit) is retired: its rule is the setting "Keep each audio block on
 * time" now, with every "When full" choice; a remembered value is removed and the adb property is ignored.
 *
 * <p>Precedence (per switch): once the user has set a value here, that value wins; until then the adb property applies; with
 * neither, the switch keeps its default. {@link #UNSET} (-1) means "not set here". The native side does the same resolution (test_switch_override.h,
 * resolve_test_switch) and reads the values within about 3 seconds, also during playback. "Back to defaults" clears every value
 * (so an adb property applies again); the synth then returns to the defaults when no property is set. Values are remembered
 * (a key exists only for a switch the user set) and sent to the synth at every start of the app.
 */
final class TestSwitches {
    static final int UNSET = -1;
    static final int WAIT_LIMIT = 0, RENDER_WAIT = 1, OFFS = 2, STUCK = 3, TARGET = 4, WAIT_FLOOR = 5, COUNT = 6;
    /** The synth's defaults, as the adb properties have them (all off/default, target 70 %, 8 messages per block). */
    static final int[] DEFAULTS = { 0, 0, 1, 2, 70, 8 };
    static final int TARGET_MIN = 30, TARGET_MAX = 95;
    /** The Wait time limit's values (debug.midibn.wait_limit): off, on (hand-over time only). the third value of
     *  (2, on counting the mixing time) is retired: it is the setting "Keep each audio block on time" now; a remembered 2
     *  is read as "not set here". */
    static final int LIMIT_OFF = 0, LIMIT_ON = 1;
    /** the choices of "Messages always let through per block" (debug.midibn.wait_floor). */
    static final int[] FLOOR_CHOICES = { 8, 4, 2, 1 };
    /** Sub-toggle B: the numbers of the synth (debug.midibn.render_wait_stuck). */
    static final int STUCK_LET_CONTINUE = 0, STUCK_KEEP_WAITING = 1, STUCK_WHILE_HELPS = 2;
    static final String[] KEYS = { Prefs.TEST_WAIT_LIMIT, Prefs.TEST_RENDER_WAIT, Prefs.TEST_OFFS, Prefs.TEST_STUCK, Prefs.TEST_TARGET, Prefs.TEST_WAIT_FLOOR };
    static final String[] PROPERTIES = { "debug.midibn.wait_limit", "debug.midibn.render_wait", "debug.midibn.render_wait_offs",
            "debug.midibn.render_wait_stuck", "debug.midibn.render_wait_target", "debug.midibn.wait_floor" };

    // ---- the words of the screen (the names are the ones of the design note: Wait time limit, render wait, sub-toggles A and B)
    static final String TITLE = "Test switches (experimental)";
    static final String INTRO = "For comparing the built-in synthesizer's Wait and Drop modes. They matter only with the built-in synthesizer; the floor only while \"Keep each audio block on time\" is on, the others only with \"When full\" set to Wait. "
            + "Changes take effect within about 3 seconds, also while a song plays. A switch you have not touched here still follows a value set from a computer (adb); "
            + "once you change it here, the value here wins. They are remembered until you press Back to defaults.";
    static final String[] NAMES = { "Wait time limit", "Render time as a wait cause", "Only note starts can make the song wait",
            "When the notes already sounding cost too much", "Target", "Messages always let through per block" };
    static final String[] LINES = {
        "On: Wait also stops handing messages over once an audio block's time is used up, as the Drop modes do. Off: Wait never stops its hand-over (the default). "
            + "The choice that also counts the mixing time is now the setting \"Keep each audio block on time\" on the Synth tab; while that setting is on, it wins and this switch has no effect.",
        "On: in Wait, the song also waits for a new note start when the phone could not mix it in time, so nothing is skipped but the song may fall behind. Off (the default): Wait works as before.",
        "On (the default): note-offs, the pedal and controllers never make the song wait. Off: any message can. Only matters while the render-time switch is on.",
        "Wait while it helps (the default): wait only while the phone's load is still falling, then let the song continue. Keep waiting: wait until the load is lower or your Wait limit runs out. Let the song continue: do not wait. Only matters while the render-time switch is on.",
        "The share of each audio block that mixing may use, 30 to 95 percent (default 70). A higher share means less slowdown. Only matters while the render-time switch is on.",
        "How many messages every audio block hands over before it first looks at the time, with \"Keep each audio block on time\" on (in Wait and in the Drop choices). "
            + "Fewer keeps the sound closer to on time when mixing alone fills the block; more keeps the song moving faster. 8 is the default. "
            + "At least 1 always goes, so the song never stops. Only matters while that setting is on." };
    static final String[] STUCK_LABELS = { "Let the song continue", "Keep waiting", "Wait while it helps" };
    static final String BACK_TO_DEFAULTS = "Back to defaults";
    static final String NOT_CHANGED = "not changed here";
    static final String CHANGED = "set here";
    static final String CLEARED_NOTE = "Back to defaults clears every value set here. A value set from a computer (adb) then applies again; with none, the default.";

    private final int[] values = { UNSET, UNSET, UNSET, UNSET, UNSET, UNSET };
    /** the user's setting "Keep each audio block on time" (Synth tab), for greying: while it is on the Wait time limit
     *  switch has no effect (the setting wins); while it is off the floor switch has none. Set by the screen. */
    boolean keepBlockOnTime;

    int raw(int which) { return values[which]; }
    boolean isSet(int which) { return values[which] != UNSET; }
    /** What the screen shows: the value set here, else the default. */
    int shown(int which) { return values[which] == UNSET ? DEFAULTS[which] : values[which]; }
    boolean anySet() { for (int v : values) if (v != UNSET) return true; return false; }

    /** the two sub-toggles and the target only act while "Render time as a wait cause" is on; the screen greys them out otherwise. */
    static boolean followsRenderWait(int which) { return which == OFFS || which == STUCK || which == TARGET; }
    /** Whether the screen offers switch {@code which} now (a greyed-out one keeps its value and is still sent to the synth). */
    boolean enabled(int which) {
        if (which == WAIT_LIMIT) return !keepBlockOnTime;   // the setting wins while it is on
        if (which == WAIT_FLOOR) return keepBlockOnTime;   // the floor of the budget counting the mixing time (any "When full" choice)
        return !followsRenderWait(which) || shown(RENDER_WAIT) == 1;
    }

    /** a floor value brought to the nearest of 1, 2, 4, 8 (the synth's wait_floor_choice). */
    static int floorChoice(int n) { return n <= 1 ? 1 : (n <= 2 ? 2 : (n <= 4 ? 4 : 8)); }

    /** The legal range of a switch's value. */
    static int clamp(int which, int value) {
        switch (which) {
            case WAIT_LIMIT: return value == LIMIT_ON ? LIMIT_ON : LIMIT_OFF;
            case WAIT_FLOOR: return floorChoice(value);
            case RENDER_WAIT: case OFFS: return value != 0 ? 1 : 0;
            case STUCK: return value < 0 ? 0 : Math.min(value, STUCK_WHILE_HELPS);
            default: return value < TARGET_MIN ? TARGET_MIN : Math.min(value, TARGET_MAX);
        }
    }

    /** The user set a switch here: from now on the value here wins for it. */
    void set(int which, int value) { values[which] = clamp(which, value); }

    /** Back to defaults: nothing is set here any more. */
    void clear() { for (int i = 0; i < COUNT; i++) values[i] = UNSET; }

    /** The numbers for the synth, in the order of SynthMidiRoute.setTestSwitches (-1 = not set here). */
    int[] forSynth() { return values.clone(); }

    /** The same rule as the synth's resolve_test_switch: the value set here, else the adb property's, else -1 (nothing says anything). */
    static int resolve(int appValue, boolean propSet, int propValue) {
        if (appValue >= 0) return appValue;
        return propSet ? propValue : UNSET;
    }

    // ---- remembering (a key exists only for a switch the user set)

    void load(Prefs p) {
        for (int i = 0; i < COUNT; i++) {
            int lo = i == TARGET ? TARGET_MIN : (i == WAIT_FLOOR ? 1 : 0);
            int hi = i == TARGET ? TARGET_MAX : (i == STUCK ? STUCK_WHILE_HELPS : (i == WAIT_FLOOR ? 8 : 1));
            values[i] = p.getInt(KEYS[i], lo, hi, UNSET);   // a remembered Wait time limit of 2 (retired) is out of range: not set
            if (i == WAIT_FLOOR && values[i] != UNSET) values[i] = floorChoice(values[i]);
        }
    }

    void save(Prefs p) {
        for (int i = 0; i < COUNT; i++) {
            if (values[i] == UNSET) p.remove(KEYS[i]); else p.putInt(KEYS[i], values[i]);
        }
        p.remove(Prefs.TEST_DROP_MIXLIMIT_RETIRED);   // the retired Drop modes' switch (never read any more)
    }

    static String valueText(int which, int value) {
        switch (which) {
            case WAIT_LIMIT: return value == LIMIT_ON ? "On" : "Off";
            case WAIT_FLOOR: return String.valueOf(floorChoice(value));
            case RENDER_WAIT: case OFFS: return value != 0 ? "On" : "Off";
            case STUCK: return STUCK_LABELS[clamp(STUCK, value)];
            default: return value + " %";
        }
    }

    /** One line saying where the value of a switch comes from. */
    String sourceText(int which) { return isSet(which) ? CHANGED : NOT_CHANGED; }
}
