package org.midibottleneck.player;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.HashMap;
import java.util.Map;

/**
 * the "Test switches (experimental)" screen of the debug builds. The model (defaults, ranges, what is remembered),
 * the precedence rule (a value set in the app wins; until then the adb property applies; with neither, nothing says anything),
 * and that the native side, the Java side and the Pages sheet agree (source checks: the five property names, the same rule in
 * the synth, the JNI name, the debug-only row, the start-up restore). Plain Java, no JUnit.
 * Arguments: sonivox_synth.cpp, test_switch_override.h, synth_jni.cpp, SynthMidiRoute.java, PagesSheet.java, SynthRestore.java.
 */
public final class TestSwitchesHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static Prefs memory(final Map<String, String> map) {
        return new Prefs(new Prefs.Store() {
            @Override public String get(String key) { return map.get(key); }
            @Override public void put(String key, String value) { map.put(key, value); }
            @Override public void remove(String key) { map.remove(key); }
        });
    }

    private static String read(String path) throws IOException {
        return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8);
    }

    public static void main(String[] args) throws IOException {
        // ---- defaults: nothing set, the screen shows the synth's defaults
        TestSwitches t = new TestSwitches();
        check(!t.anySet(), "nothing set at first");
        for (int i = 0; i < TestSwitches.COUNT; i++) check(t.raw(i) == TestSwitches.UNSET && !t.isSet(i), "switch " + i + " is not set at first");
        check(t.shown(TestSwitches.WAIT_LIMIT) == 0 && t.shown(TestSwitches.RENDER_WAIT) == 0, "Wait time limit and render time: off by default");
        check(t.shown(TestSwitches.OFFS) == 1, "sub-toggle A: on by default");
        check(t.shown(TestSwitches.STUCK) == 2 && "Wait while it helps".equals(TestSwitches.valueText(TestSwitches.STUCK, t.shown(TestSwitches.STUCK))), "sub-toggle B: Wait while it helps by default");
        check(t.shown(TestSwitches.TARGET) == 70, "target: 70 % by default");
        int[] none = t.forSynth();
        boolean allUnset = none.length == 6;   // the floor added; the Drop modes' switch retired
        for (int v : none) allUnset &= v == -1;
        check(allUnset, "nothing set: the synth gets six times -1 (adb property or default applies)");


        // ---- setting and ranges
        t.set(TestSwitches.RENDER_WAIT, 1);
        check(t.isSet(TestSwitches.RENDER_WAIT) && t.raw(TestSwitches.RENDER_WAIT) == 1 && t.anySet() && !t.isSet(TestSwitches.WAIT_LIMIT), "setting one switch marks only that one");
        t.set(TestSwitches.WAIT_LIMIT, 0);
        check(t.isSet(TestSwitches.WAIT_LIMIT) && t.raw(TestSwitches.WAIT_LIMIT) == 0, "Off set here is a set value (0 beats a property of 1)");
        t.set(TestSwitches.TARGET, 10); check(t.raw(TestSwitches.TARGET) == 30, "target below 30 is kept at 30");
        t.set(TestSwitches.TARGET, 99); check(t.raw(TestSwitches.TARGET) == 95, "target above 95 is kept at 95");
        t.set(TestSwitches.TARGET, 85); check(t.raw(TestSwitches.TARGET) == 85, "target 85 stays");
        t.set(TestSwitches.STUCK, 7); check(t.raw(TestSwitches.STUCK) == 2, "sub-toggle B above 2 is kept at 2");
        t.set(TestSwitches.STUCK, -3); check(t.raw(TestSwitches.STUCK) == 0, "sub-toggle B below 0 is kept at 0");
        t.set(TestSwitches.STUCK, 1);
        t.set(TestSwitches.OFFS, 0);
        int[] v = t.forSynth();
        check(v[0] == 0 && v[1] == 1 && v[2] == 0 && v[3] == 1 && v[4] == 85, "the synth gets the five values in order: limit, render wait, A, B, target");
        check("On".equals(TestSwitches.valueText(TestSwitches.RENDER_WAIT, 1)) && "Off".equals(TestSwitches.valueText(TestSwitches.OFFS, 0))
                && "Keep waiting".equals(TestSwitches.valueText(TestSwitches.STUCK, 1)) && "Let the song continue".equals(TestSwitches.valueText(TestSwitches.STUCK, 0))
                && "85 %".equals(TestSwitches.valueText(TestSwitches.TARGET, 85)), "the words of the values");

        // ---- the Wait time limit's third choice of an earlier change ("On, counting mixing time", 2) is retired: it is the
        // setting "Keep each audio block on time" now. Only On and Off are left; a remembered 2 is read as "not set here".
        TestSwitches w = new TestSwitches();
        w.set(TestSwitches.WAIT_LIMIT, 2); check(w.raw(TestSwitches.WAIT_LIMIT) == 0, "Wait time limit: the retired 2 is Off");
        w.set(TestSwitches.WAIT_LIMIT, 1); check(w.raw(TestSwitches.WAIT_LIMIT) == 1 && w.forSynth()[0] == 1, "Wait time limit: On reaches the synth as 1");
        w.set(TestSwitches.WAIT_LIMIT, -4); check(w.raw(TestSwitches.WAIT_LIMIT) == 0, "Wait time limit below 0 is Off");
        check("On".equals(TestSwitches.valueText(TestSwitches.WAIT_LIMIT, 1)) && "Off".equals(TestSwitches.valueText(TestSwitches.WAIT_LIMIT, 0)), "Wait time limit: the words of its two values");
        { Map<String, String> ws = new HashMap<String, String>(); ws.put(Prefs.TEST_WAIT_LIMIT, "2");
          TestSwitches wb = new TestSwitches(); wb.load(memory(ws));
          check(wb.raw(TestSwitches.WAIT_LIMIT) == TestSwitches.UNSET, "a remembered 2 from an older version is not set here"); }
        check(TestSwitches.LINES[0].contains("Keep each audio block on time") && !TestSwitches.LINES[0].contains("On, counting mixing time"), "the screen points to the setting");
        check(TestSwitches.COUNT == 6 && new TestSwitches().forSynth().length == 6, "six switches, six numbers for the synth");
        // greying: while the setting is on the Wait time limit switch has no effect; the floor only matters with a budget counting mixing time
        TestSwitches gk = new TestSwitches();
        check(gk.enabled(TestSwitches.WAIT_LIMIT) && !gk.enabled(TestSwitches.WAIT_FLOOR), "setting off: the Wait time limit is offered, the floor greyed");
        gk.keepBlockOnTime = true;
        check(!gk.enabled(TestSwitches.WAIT_LIMIT) && gk.enabled(TestSwitches.WAIT_FLOOR), "setting on: the Wait time limit greyed, the floor offered");



        // ---- "Messages always let through per block" 1, 2, 4 or 8 (the default)
        TestSwitches fl = new TestSwitches();
        check(fl.shown(TestSwitches.WAIT_FLOOR) == 8 && !fl.isSet(TestSwitches.WAIT_FLOOR), "the floor is 8 by default and not set here");
        fl.set(TestSwitches.WAIT_FLOOR, 2); check(fl.raw(TestSwitches.WAIT_FLOOR) == 2 && fl.forSynth()[TestSwitches.WAIT_FLOOR] == 2, "floor 2 reaches the synth");
        fl.set(TestSwitches.WAIT_FLOOR, 3); check(fl.raw(TestSwitches.WAIT_FLOOR) == 4, "floor 3 becomes 4");
        fl.set(TestSwitches.WAIT_FLOOR, 0); check(fl.raw(TestSwitches.WAIT_FLOOR) == 1, "floor 0 becomes 1 (at least one always goes)");
        fl.set(TestSwitches.WAIT_FLOOR, 50); check(fl.raw(TestSwitches.WAIT_FLOOR) == 8, "floor 50 becomes 8");
        { Map<String, String> fs = new HashMap<String, String>(); fl.set(TestSwitches.WAIT_FLOOR, 1); fl.save(memory(fs));
          TestSwitches fb = new TestSwitches(); fb.load(memory(fs));
          check("1".equals(fs.get(Prefs.TEST_WAIT_FLOOR)) && fb.raw(TestSwitches.WAIT_FLOOR) == 1, "floor 1 is remembered across restarts"); }
        check("4".equals(TestSwitches.valueText(TestSwitches.WAIT_FLOOR, 4)) && "debug.midibn.wait_floor".equals(TestSwitches.PROPERTIES[TestSwitches.WAIT_FLOOR]), "floor words and property");

        // ---- the Drop modes' switch of an earlier change is retired (its rule is "Keep each audio block on time" in every
        // "When full" choice); a value remembered by an older build is never read and is removed at the next save
        check(TestSwitches.COUNT == 6 && TestSwitches.PROPERTIES.length == 6 && TestSwitches.NAMES.length == 6 && TestSwitches.LINES.length == 6, "six switches (the Drop modes' switch is retired)");
        for (String nm : TestSwitches.NAMES) check(!nm.contains("Drop modes"), "no Drop modes switch on the screen: " + nm);
        for (String pr : TestSwitches.PROPERTIES) check(!pr.contains("drop_mixlimit"), "the retired adb property is not read: " + pr);
        { Map<String, String> ds = new HashMap<String, String>(); ds.put(Prefs.TEST_DROP_MIXLIMIT_RETIRED, "1");
          TestSwitches db = new TestSwitches(); db.load(memory(ds));
          check(!db.anySet(), "a remembered Drop switch value is ignored");
          db.save(memory(ds));
          check(!ds.containsKey(Prefs.TEST_DROP_MIXLIMIT_RETIRED), "and removed at the next save"); }

        // ---- back to defaults
        t.clear();
        check(!t.anySet() && t.shown(TestSwitches.TARGET) == 70 && t.forSynth()[1] == -1, "Back to defaults clears every value (the adb property applies again)");

        // ---- precedence (the same rule as the synth's resolve_test_switch)
        check(TestSwitches.resolve(1, true, 0) == 1, "app On beats the property Off");
        check(TestSwitches.resolve(0, true, 1) == 0, "app Off beats the property On");
        check(TestSwitches.resolve(60, true, 85) == 60, "the app's target beats the property's");
        check(TestSwitches.resolve(-1, true, 1) == 1, "not set in the app: the property applies");
        check(TestSwitches.resolve(-1, true, 0) == 0, "not set in the app: a property of 0 applies as 0");
        check(TestSwitches.resolve(-1, false, 0) == -1, "neither: nothing says anything");
        check(TestSwitches.resolve(0, false, 0) == 0, "only the app: the app's value");

        // ---- remembered across restarts: a key exists only for a switch the user set
        Map<String, String> store = new HashMap<String, String>();
        Prefs p = memory(store);
        t.save(p);
        check(store.isEmpty(), "nothing set: nothing stored");
        t.set(TestSwitches.RENDER_WAIT, 1);
        t.set(TestSwitches.TARGET, 60);
        t.set(TestSwitches.STUCK, 0);
        t.save(p);
        check(store.size() == 3 && "1".equals(store.get(Prefs.TEST_RENDER_WAIT)) && "60".equals(store.get(Prefs.TEST_TARGET)) && "0".equals(store.get(Prefs.TEST_STUCK)),
                "only the three set switches are stored");
        TestSwitches back = new TestSwitches();
        back.load(memory(store));
        check(back.raw(TestSwitches.RENDER_WAIT) == 1 && back.raw(TestSwitches.TARGET) == 60 && back.raw(TestSwitches.STUCK) == 0
                && back.raw(TestSwitches.WAIT_LIMIT) == -1 && back.raw(TestSwitches.OFFS) == -1, "after a restart the same values come back, the others stay unset");
        store.put(Prefs.TEST_TARGET, "500");
        store.put(Prefs.TEST_STUCK, "x");
        store.put(Prefs.TEST_WAIT_LIMIT, "3");   // out of range (0 and 1 only; retired 2)
        TestSwitches damaged = new TestSwitches();
        damaged.load(memory(store));
        check(damaged.raw(TestSwitches.TARGET) == -1 && damaged.raw(TestSwitches.STUCK) == -1 && damaged.raw(TestSwitches.WAIT_LIMIT) == -1 && damaged.raw(TestSwitches.RENDER_WAIT) == 1,
                "damaged or out-of-range stored values count as not set");
        back.clear();
        back.save(memory(store));
        check(store.isEmpty(), "Back to defaults removes the stored values");

        // ---- the sub-toggles and the target are offered only while "Render time as a wait cause" is on
        TestSwitches g = new TestSwitches();
        check(g.enabled(TestSwitches.WAIT_LIMIT) && g.enabled(TestSwitches.RENDER_WAIT), "the two main switches are always offered");
        check(!g.enabled(TestSwitches.OFFS) && !g.enabled(TestSwitches.STUCK) && !g.enabled(TestSwitches.TARGET), "render time off (the default): sub-toggles and target greyed out");
        g.set(TestSwitches.RENDER_WAIT, 1);
        check(g.enabled(TestSwitches.OFFS) && g.enabled(TestSwitches.STUCK) && g.enabled(TestSwitches.TARGET), "render time on: sub-toggles and target offered");
        g.set(TestSwitches.TARGET, 40);
        g.set(TestSwitches.RENDER_WAIT, 0);
        check(!g.enabled(TestSwitches.TARGET) && g.shown(TestSwitches.TARGET) == 40 && g.forSynth()[TestSwitches.TARGET] == 40, "greying out keeps the value");

        // ---- the words
        check("Test switches (experimental)".equals(TestSwitches.TITLE), "the screen's name");
        check("Wait time limit".equals(TestSwitches.NAMES[0]) && TestSwitches.NAMES.length == 6 && TestSwitches.LINES.length == 6
                && TestSwitches.KEYS.length == 6 && TestSwitches.PROPERTIES.length == 6 && TestSwitches.DEFAULTS.length == 6, "six names, lines, keys, properties and defaults");
        check("Messages always let through per block".equals(TestSwitches.NAMES[TestSwitches.WAIT_FLOOR]) && TestSwitches.DEFAULTS[TestSwitches.WAIT_FLOOR] == 8, "the floor switch's name and default");
        check("Back to defaults".equals(TestSwitches.BACK_TO_DEFAULTS), "the button's name");
        check(TestSwitches.INTRO.contains("still follows a value set from a computer") && TestSwitches.INTRO.contains("value here wins"), "the screen explains the precedence");

        // ---- the native side and the Java side agree (source checks)
        if (args.length >= 6) {
            String synth = read(args[0]), header = read(args[1]), jni = read(args[2]), route = read(args[3]), sheet = read(args[4]), restore = read(args[5]);
            for (String prop : TestSwitches.PROPERTIES) check(synth.contains("\"" + prop + "\""), "the synth reads " + prop);
            check(header.contains("inline int resolve_test_switch(int app_value, bool prop_set, int prop_value)")
                    && header.contains("if (app_value >= 0) return app_value;") && header.contains("return prop_set ? prop_value : -1;"), "the native precedence rule is the one tested here");
            check(synth.contains("resolve_test_switch(app == 1 ? 1 : (app >= 0 ? 0 : -1), prop_set,")&& synth.contains("resolve_test_switch(app_rw, set, p)") && synth.contains("resolve_test_switch(ov.offs.load()")
                    && synth.contains("resolve_test_switch(ov.stuck.load()") && synth.contains("resolve_test_switch(ov.target.load()"), "the synth resolves all five values through it");
            check(synth.contains("switch_from_app_") && synth.contains("rw_from_app_") && synth.contains("back to the default"), "clearing the app's values returns the synth to the defaults when no property is set");
            check(synth.contains("test_switch_override().wait_limit") && synth.contains("ov.render_wait"), "the synth reads the app's values");
            check(jni.contains("Java_org_midibottleneck_core_route_SynthMidiRoute_nativeSetTestSwitches(JNIEnv*, jclass, jint waitLimit, jint renderWait, jint offs, jint stuck, jint target, jint waitFloor)")
                    && route.contains("private static native void nativeSetTestSwitches(int waitLimit, int renderWait, int offs, int stuck, int target, int waitFloor);"), "the JNI function matches the Java declaration");
            check(!synth.contains("drop_mixlimit\")") && !jni.contains("dropMixLimit") && !header.contains("drop_mixlimit{") && !synth.contains("drop_limit_counts_mix_"), "the Drop modes' switch is gone from the synth and the JNI");
            check(jni.contains("o.target.store(target < 0 ? -1 : (target < 30 ? 30 : (target > 95 ? 95 : target)))"), "the native side keeps the target between 30 and 95");
            check(jni.contains("o.wait_limit.store(waitLimit < 0 ? -1 : (waitLimit == 1 ? 1 : 0))"), "the native side passes the Wait time limit on as 0 or 1 (the retired 2 is off)");
            check(jni.contains("o.wait_floor.store(waitFloor <= 0 ? -1 : midibn::android::SonivoxSynth::wait_floor_choice(waitFloor))") && header.contains("std::atomic<int> wait_floor{-1}"), "the floor reaches the synth as 1, 2, 4 or 8");
            check(!synth.contains("value[0] == '2' ? 2 : 0") && synth.contains("Messages always let through per block (test switch debug.midibn.wait_floor)"), "the property's 2 is retired; the floor is read and logged");
            check(synth.contains("settings_->keep_block_on_time.load(std::memory_order_relaxed)") && jni.contains("nativeSetKeepBlockOnTime"), "the setting reaches the synth's per-block hand-over");
            {   // one default, the same on the Java side (SynthHooks) and in the shared C++ constant
                java.io.File v2 = new java.io.File(args[0]).getAbsoluteFile().getParentFile().getParentFile().getParentFile().getParentFile();
                String stage = read(new java.io.File(v2, "core/include/midibn/synth_event_stage.h").getPath());
                String hooks = read(new java.io.File(new java.io.File(args[4]).getParentFile(), "SynthHooks.java").getPath());
                boolean cpp = stage.contains("static constexpr bool kKeepBlockOnTimeDefault = true;");
                check(cpp || stage.contains("static constexpr bool kKeepBlockOnTimeDefault = false;"), "the C++ default is found");
                check(hooks.contains("static final boolean KEEP_BLOCK_DEFAULT = " + cpp + ";"), "the Java default equals the C++ default (" + cpp + ")");
                check(synth.contains("(is_wait ? wait_counts_mix : keep_block)"), "the setting's budget applies in the Drop choices too");
                // the two ADVANCED boxes keep the synth's defaults (off; on), reach the synth through the JNI, and
                // are put back by the app's reset and at the start
                String view = read(new java.io.File(new java.io.File(args[4]).getParentFile(), "SynthTabView.java").getPath());
                String svh = read(new java.io.File(new java.io.File(args[0]).getParentFile(), "sonivox_synth.h").getPath());
                check(svh.contains("std::atomic<bool> wait_block_limit{false};") && hooks.contains("static final boolean WAIT_BLOCK_LIMIT_DEFAULT = false;"), "Per-block time limit in Wait is off by default on both sides");
                check(svh.contains("std::atomic<bool> cheap_steal_when_behind{true};") && hooks.contains("static final boolean CHEAP_STEAL_DEFAULT = true;") && svh.contains("cheap_steal_when_behind = true;"), "Cheaper voice cutting when behind is on by default on both sides and after the synth's reset");
                check(jni.contains("SynthMidiRoute_nativeSetWaitBlockLimit(JNIEnv*, jclass, jboolean on)") && route.contains("private static native void nativeSetWaitBlockLimit(boolean on);") && jni.contains("set_wait_block_limit(on != JNI_FALSE)"), "the JNI function matches the Java declaration");
                check(jni.contains("SynthMidiRoute_nativeSetCheapStealWhenBehind(JNIEnv*, jclass, jboolean on)") && route.contains("private static native void nativeSetCheapStealWhenBehind(boolean on);") && jni.contains("set_cheap_steal_when_behind(on != JNI_FALSE)"), "the JNI function matches the Java declaration");
                check(hooks.contains("SynthMidiRoute.setWaitBlockLimit(waitBlockLimit(c));") && hooks.contains("SynthMidiRoute.setCheapStealWhenBehind(cheapSteal(c));") && hooks.contains("SynthMidiRoute.setCheapStealWhenBehind(CHEAP_STEAL_DEFAULT);") && hooks.contains("p.remove(Prefs.SYNTH_CHEAP_STEAL);"), "applied at the start, reset to the defaults");
                check(view.contains("SynthHooks.setCheapSteal(c, on)") && view.contains("SynthHooks.setWaitBlockLimit(c, on)"), "the Advanced screen has both tick boxes");
                // "Voice cutting" keeps the synth's default (0 Least audible), reaches the synth through the JNI, is remembered,
                // put back by the app's reset and at the start, and the Advanced screen offers every choice with its Reset
                check(svh.contains("std::atomic<int> steal_rule{0};") && svh.contains("steal_rule = 0;") && hooks.contains("static final int STEAL_RULE_DEFAULT = 0;") && svh.contains("kStealRuleCount = 4;") && hooks.contains("static final int STEAL_RULE_COUNT = 4;"), "Voice cutting is Least audible by default on both sides, with four choices");
                check(jni.contains("SynthMidiRoute_nativeSetStealRule(JNIEnv*, jclass, jint rule)") && route.contains("private static native void nativeSetStealRule(int rule);") && jni.contains("set_steal_rule("), "the JNI function matches the Java declaration");
                check(hooks.contains("SynthMidiRoute.setStealRule(stealRule(c));") && hooks.contains("SynthMidiRoute.setStealRule(STEAL_RULE_DEFAULT);") && hooks.contains("p.remove(Prefs.SYNTH_STEAL_RULE);") && hooks.contains("AppPrefs.get(c).putInt(Prefs.SYNTH_STEAL_RULE, rule);") && hooks.contains("Prefs.SYNTH_STEAL_RULE, 0, STEAL_RULE_COUNT - 1, STEAL_RULE_DEFAULT)"), "remembered (no key = Least audible), applied at the start, reset");
                check(view.contains("SynthHooks.setStealRule(c, rule)") && view.contains("UiWords.STEAL_RULE_LEAST") && view.contains("UiWords.STEAL_RULE_SONIVOX") && view.contains("UiWords.STEAL_RULE_OLDEST") && view.contains("UiWords.STEAL_RULE_QUIETEST") && view.contains("UiWords.STEAL_RULE_HELP") && view.contains("Reset Voice cutting"), "the Advanced screen has the four choices, the help and a Reset");
                check(synth.contains("lib_->SetBehind(data, !cheap ? 0 :"), "off, the synth is never told it is behind (the old rule)");
            }
            int at = sheet.indexOf("TestSwitchesDialog(activity, pal).show()");
            int guard = sheet.lastIndexOf("if (BuildConfig.SHOW_TEST_SWITCHES)", at);
            check(at > 0 && guard > 0 && at - guard < 1200, "the Pages sheet row is only built in debug builds");
            int r1 = restore.indexOf("TestSwitchesDialog.applyToSynth(switches)");
            int g1 = restore.lastIndexOf("BuildConfig.SHOW_TEST_SWITCHES", r1);
            check(r1 > 0 && g1 > 0 && r1 - g1 < 400, "the remembered values are sent to the synth at every start, in debug builds only");
            // the sender counts every note start it puts in, switched on or not (the handed-over count is kept always)
            check(synth.contains("rw_note_pushed(data, length);   // P19-RENDERWAIT") && !synth.contains("if (rw_on_.load(std::memory_order_relaxed)) rw_note_pushed"),
                    "the sender's note-start count is kept while the switch is off");
        } else {
            check(false, "the six source files were not passed");
        }

        if (failures == 0) System.out.println("TestSwitchesHostTest: OK");
        else { System.out.println("TestSwitchesHostTest: " + failures + " failure(s)"); System.exit(1); }
    }
}
