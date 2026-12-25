package org.midibottleneck.player;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/** the FM page's level meter: its figures and words, and that the page, the view and the native side are connected. */
public final class FmMeterHostTest {
    private static int checks, failures;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static String read(String dir, String name) throws Exception {
        return new String(Files.readAllBytes(new File(dir, name).toPath()), StandardCharsets.UTF_8).replace("\r", "");
    }

    /** The text from {@code from} to the next method end at its indent. */
    private static String part(String s, String from) {
        final int a = s.indexOf(from);
        if (a < 0) return "";
        final int b = s.indexOf("\n    }", a);
        return b < 0 ? s.substring(a) : s.substring(a, b);
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 3) { System.out.println("ERROR usage: PLAYER-SOURCES NATIVE-SOURCES WINDOWS-PAGE"); System.exit(2); }
        final int full = 1 << 24;
        FmMeter m = new FmMeter(new int[] { 1, 1, full * 2, full * 4, 66 });
        check(LevelText.level(m.level).equals("+6.0 dB") && LevelText.peak(m.peak).equals("+12.0 dB") && m.over == 66, "loud: above 0 dB is shown as it is");
        check(m.spoken(true).equals("Level meter. Level plus 6.0 dB. Peak plus 12.0 dB. Limited blocks 66. LIMIT light on."), "spoken, limiter: " + m.spoken(true));
        m = new FmMeter(new int[] { 1, 0, full / 10, full / 2, 0 });
        check(m.spoken(false).equals("Level meter. Level minus 20 dB. Peak minus 6.0 dB. Clipped blocks 0. CLIP light off."), "spoken, no limiter: " + m.spoken(false));
        m = new FmMeter(new int[] { 1, 1, full, 0, 0 });
        check(m.level == 0, "after a reset the falling level is not above the highest");
        check(m.spoken(false).contains("Level silent. Peak silent."), "silence is said in a word");
        for (int[] none : new int[][] { null, new int[2], new int[] { 0, 1, full, full, 5 } }) {
            m = new FmMeter(none);
            check(!m.running && m.level == 0 && m.peak == 0 && m.over == 0 && m.spoken(false).equals("Level meter. Nothing is playing."), "not running: no figures");
        }

        // ---- the words are the Windows window's, without mouse words
        final String win = new String(Files.readAllBytes(new File(args[2]).toPath()), StandardCharsets.UTF_8);
        check(win.contains(FmMeter.GAIN_HELP), "FM gain: the Windows tip");
        check(win.contains(FmMeter.LIMITER_HELP), "Limiter: the Windows tip");
        for (boolean limiter : new boolean[] { false, true }) {
            final String n = FmMeter.note(limiter);
            check(win.contains(n.substring(n.indexOf("To stop that"), n.indexOf(limiter ? " Limited blocks" : " Clipped blocks"))), "the light's advice is the Windows tip's");
            check(!n.toLowerCase().contains("click"), "no mouse words");
        }

        // ---- the page
        final String page = read(args[0], "FmSettingsActivity.java"), view = read(args[0], "ClipMeterView.java");
        check(part(page, "void onResume()").contains("meterWatch(true)"), "measured from the page's coming");
        check(part(page, "void onPause()").contains("if (!isChangingConfigurations()) FmMidiRoute.meterWatch(false)"), "not measured once the page has gone; turning the phone keeps the figures");
        check(part(page, "void buildSound()").contains("buildLevel()"), "the meter is on the Sound tab");
        check(part(page, "void buildLevel()").contains("FmMidiRoute.resetCounters()"), "Reset counters");
        check(part(page, "boolean refreshLevel()").contains("FmMidiRoute.meterReset()"), "switching the Limiter starts the figures again");
        final String advanced = part(page, "void buildAdvanced()");
        check(advanced.contains("GAIN_HELP") && advanced.contains("LIMITER_HELP"), "help under FM gain and Limiter");
        final String look = part(page, "boolean refreshFigures(");
        check(look.contains("refreshLevel()") && look.indexOf("refreshLevel()") < look.indexOf("if (!halfSecond) return"), "the meter is read at every look");
        // ---- the view: shows only, and one item for a screen reader
        final String only = part(view, "void showOnly()");
        check(only.contains("lamp.setOnClickListener(null)") && only.contains("lamp.setOnTouchListener(null)") && only.contains("lamp.setClickable(false)"), "a tap on the light does nothing");
        check(only.contains("IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS") && !view.contains("LiveRegion") && !part(view, "boolean updateFm(").contains("setContentDescription"), "a screen reader is not told of every change");
        check(!part(view, "boolean updateFm(").contains("setVolume"), "the meter never sets the volume");
        // ---- the native side: a new song and a jump
        final String routed = read(args[1], "routed_output.h"), jni = read(args[1], "player_jni.cpp"), fm = read(args[1], "fm_jni.cpp");
        check(routed.contains("void new_song_started() override { catalog_->restart_level_meter(); }"), "a new song reaches the meter");
        check(routed.contains("void restart_statistics() override { catalog_->restart_statistics(); statistics_restarts().fetch_add(1); }"), "Play after Stop, a jump and Reset statistics reach the synths, and are counted");
        final String again = part(jni, "void restart_statistics() override {");   // FM's own counts stayed as they were on all three
        check(again.contains("fm_route_instance().reset_counters();") && again.contains("fm_route_instance().meter_reset();") && again.contains("sonivox_route_restart_worst_render();"), "and there FM's counts, its meter and Sonivox's worst values start again");
        final String bridge = read(args[1], "../java/org/midibottleneck/core/PlayerBridge.java"), hostText = read(args[0], "PlayerHost.java");
        check(bridge.contains("N_LISTED_SONGS = 60, N_STAT_RESTARTS = 61, N_COUNT = 62;") && jni.replaceAll("//[^\n]*", "").replaceAll("\\s+", " ").contains("N_LISTED_SONGS, N_STAT_RESTARTS, N_COUNT }"), "the count stands at the same place on both sides");
        final int at = hostText.indexOf("RESET.restarted(bridge.n[PlayerBridge.N_STAT_RESTARTS])"), from = hostText.indexOf("    void refresh() {");
        check(from > 0 && at > from && at < hostText.indexOf("\n    }", from) && hostText.indexOf("SynthTabView.resetStatistics(); ClipMeterView.resetPeaks();", at) > at, "it is followed at every refresh, before the pages show anything, the level meters too");
        check(jni.contains("void restart_level_meter() override { midibn::android::fm_route_instance().meter_reset(); }"), "the FM meter starts again");
        check(fm.contains("reset_counters(); fm_route_instance().meter_reset();"), "Reset counters clears the meter too");

        System.out.println("FmMeterHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
