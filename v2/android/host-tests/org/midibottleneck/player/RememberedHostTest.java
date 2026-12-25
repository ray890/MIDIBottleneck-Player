package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.HashMap;
import java.util.Map;

/**
 * Plain-Java test of the remembered menu options and of the file-picker rotation fix (P3-2).
 *
 * "Queue age limit" (toggle 1) and "Apply queue limit without slowdown" (toggle 0) exclude each other, and the rate
 * model "None" switches toggle 0 off by itself. Only the tapped toggle used to be stored, so the one the core had switched off
 * kept its stored "on" and the next start brought back the opposite of what was left. The fake core below switches the
 * partner off exactly as the real one does; a second {@link RememberedToggles} on the same stored values plays "the next start".
 *
 * P3-2: the export text waiting for the file picker has to be saved and restored by the screen (source checks: the dialogs
 * class and the activity). Arguments: ChannelPresetDialogs.java, ChannelsActivity.java, MainActivity.java.
 */
public final class RememberedHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    /** A core with the real exclusions: toggle 0 and toggle 1 exclude each other; the rate model None switches toggle 0 off. */
    private static final class FakeCore implements RememberedToggles.Core {
        final boolean[] on = new boolean[RememberedToggles.COUNT];
        final boolean[] seen = new boolean[RememberedToggles.COUNT];   // what the screen last read (a flip is seen only after refresh)
        boolean applyQueueEnabled = true;
        @Override public boolean checked(int i) { return seen[i]; }
        @Override public boolean enabled(int i) { return i != 0 || applyQueueEnabled; }
        @Override public void flip(int i) {
            on[i] = !on[i];
            if (on[i] && i == 0) on[1] = false;
            if (on[i] && i == 1) on[0] = false;
        }
        @Override public void refresh() { System.arraycopy(on, 0, seen, 0, on.length); }
        void rateNone() { on[0] = false; applyQueueEnabled = false; refresh(); }
    }

    private static final class Mem implements Prefs.Store {
        final Map<String, String> m = new HashMap<>();
        @Override public String get(String k) { return m.get(k); }
        @Override public void put(String k, String v) { m.put(k, v); }
        @Override public void remove(String k) { m.remove(k); }
    }

    private static boolean[] startAgain(Mem mem) {
        FakeCore core = new FakeCore();
        RememberedToggles t = new RememberedToggles(new Prefs(mem));
        t.step(core);
        return core.on;
    }

    private static String read(String path) throws Exception {
        return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8);
    }

    public static void main(String[] args) throws Exception {
        // ---- age limit on, then "Apply queue limit" on (the age limit unticks by itself), restart
        {
            Mem mem = new Mem();
            FakeCore core = new FakeCore();
            RememberedToggles t = new RememberedToggles(new Prefs(mem));
            t.userToggled(core, 1);
            check(core.on[1] && !core.on[0], "age limit on");
            t.userToggled(core, 0);
            check(core.on[0] && !core.on[1], "the core unticked the age limit when Apply queue limit was ticked");
            boolean[] after = startAgain(mem);
            check(after[0], "restart: Apply queue limit is on, as it was left");
            check(!after[1], "restart: the age limit is off, as it was left");
        }
        // ---- the other way round
        {
            Mem mem = new Mem();
            FakeCore core = new FakeCore();
            RememberedToggles t = new RememberedToggles(new Prefs(mem));
            t.userToggled(core, 0);
            t.userToggled(core, 1);
            boolean[] after = startAgain(mem);
            check(after[1] && !after[0], "restart: age limit on, Apply queue limit off, as left");
        }
        // ---- every state is stored, also the ones that were not tapped
        {
            Mem mem = new Mem();
            FakeCore core = new FakeCore();
            RememberedToggles t = new RememberedToggles(new Prefs(mem));
            t.userToggled(core, 3);
            for (int i = 0; i < RememberedToggles.COUNT; i++)
                check(mem.get(Prefs.MENU_TOGGLE + i) != null, "state " + i + " is stored after toggle 3 was tapped");
            check("1".equals(mem.get(Prefs.MENU_TOGGLE + 3)) && "0".equals(mem.get(Prefs.MENU_TOGGLE + 0)), "the stored values are the core's");
        }
        // ---- the rate model None switches Apply queue limit off by itself
        {
            Mem mem = new Mem();
            FakeCore core = new FakeCore();
            RememberedToggles t = new RememberedToggles(new Prefs(mem));
            t.userToggled(core, 0);
            check(core.on[0], "Apply queue limit on");
            core.rateNone();
            t.storeAll(core);      // what Remembered.rememberToggles() does after the rate choice
            check("0".equals(mem.get(Prefs.MENU_TOGGLE + 0)), "Apply queue limit is remembered as off after rate model None");
            FakeCore next = new FakeCore();
            new RememberedToggles(new Prefs(mem)).step(next);
            check(!next.on[0], "restart: Apply queue limit stays off");
        }
        // ---- a stored value that is waiting (not enabled yet) is not overwritten by the core's default
        {
            Mem mem = new Mem();
            mem.put(Prefs.MENU_TOGGLE + 0, "1");
            FakeCore core = new FakeCore();
            core.applyQueueEnabled = false;
            RememberedToggles t = new RememberedToggles(new Prefs(mem));
            t.step(core);
            check(t.pending(), "toggle 0 is still waiting while it is disabled");
            t.userToggled(core, 4);
            check("1".equals(mem.get(Prefs.MENU_TOGGLE + 0)), "the waiting value of toggle 0 is kept");
            core.applyQueueEnabled = true;
            check(t.step(core) && core.on[0], "put back once it is enabled");
            check(!t.pending(), "nothing is waiting any more");
        }
        // ---- P3-2: the export waiting for the file picker survives a recreation of the screen (source checks)
        if (args.length >= 3) {
            String dialogs = read(args[0]), channels = read(args[1]), main = read(args[2]);
            // only a flag goes into the bundle, never the file text; the text is built when the picker answers
            check(dialogs.contains("void saveState(Bundle out)") && dialogs.contains("out.putBoolean(STATE_EXPORT, true)"),
                    "the preset dialogs save the pending export flag into the bundle");
            check(dialogs.contains("void restoreState(Bundle saved)") && dialogs.contains("saved.getBoolean(STATE_EXPORT, false)"),
                    "the preset dialogs restore the pending export flag from the bundle");
            check(!dialogs.contains("putString(STATE_EXPORT") && !dialogs.contains("pendingExport"),
                    "the export text itself is not kept in the saved screen state");
            check(dialogs.contains("wasPending && !saved.isEmpty() ? PlayerBridge.channelsExportPresets("),
                    "the export text is built from the stored presets when the picker answers");
            check(channels.contains("presetDialogs.saveState(out)"), "the channels screen saves it in onSaveInstanceState");
            check(channels.contains("presetDialogs.restoreState(savedInstanceState)"), "the channels screen restores it in onCreate");
            check(main.contains("b.selectRateChoice(pos);") && main.contains("remembered.rememberToggles();"),
                    "the rate model choice remembers all six toggles again");
        }
        System.out.println(failures == 0 ? "RememberedHostTest: all passed" : "RememberedHostTest: " + failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }
}
