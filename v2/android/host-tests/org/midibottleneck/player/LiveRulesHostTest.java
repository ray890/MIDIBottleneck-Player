package org.midibottleneck.player;

/**
 * Plain-Java test of the time rules of the screens that follow the display ({@link LiveRules}): "changed within
 * the last second" (the moment of the change included), work that keeps its old interval however often it is asked, and
 * the figure that is "the highest since the last reading" gathered over its half second. With a made-up clock.
 *
 * Arguments: the player source folder (source checks: the screens use the rules and the one pacer).
 */
public final class LiveRulesHostTest {
    private static int failures, checks;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static String read(String folder, String name) throws java.io.IOException {
        return new String(java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(folder, name)), "UTF-8");
    }

    public static void main(String[] args) throws Exception {
        // ---- Recent
        LiveRules.Recent r = new LiveRules.Recent();
        check(!r.recent(false, 0), "nothing seen yet: not recent (also at time 0)");
        check(!r.recent(false, 5000), "nothing seen yet: not recent later either");
        check(r.recent(true, 5000), "a change this very moment is recent (the Windows review's case)");
        check(r.recent(false, 5000), "and still at the same millisecond");
        check(r.recent(false, 5999), "999 ms after the change: recent");
        check(!r.recent(false, 6000), "1000 ms after the change: quiet");
        check(r.recent(true, 6000) && r.recent(false, 6999) && !r.recent(false, 7000), "a new change starts the second again");
        LiveRules.Recent z = new LiveRules.Recent();
        check(z.recent(true, 0) && z.recent(false, 999) && !z.recent(false, 1000), "a change at time 0 counts (0 is not 'never')");
        z.reset();
        check(!z.recent(false, 1), "after reset: quiet until the next change");
        LiveRules.Recent big = new LiveRules.Recent();
        check(big.recent(true, Long.MAX_VALUE - 10) && big.recent(false, Long.MAX_VALUE), "no trouble at the end of the clock's range");

        // ---- Every
        LiveRules.Every e = new LiveRules.Every(25);
        check(e.due(1000), "the first call is due");
        int n = 0;
        for (long t = 1001; t <= 2000; t++) if (e.due(t)) n++;   // asked every millisecond for a second
        check(n == 40, "asked 1000 times in a second, due every 25 ms: 40 times, got " + n);
        LiveRules.Every e60 = new LiveRules.Every(25);
        int m = 0;
        for (int f = 0; f < 60; f++) if (e60.due(f * 1000L / 60)) m++;   // asked on the frames of a 60 Hz screen
        check(m >= 29 && m <= 31, "on a 60 Hz screen a 25 ms step is taken on every second frame (never faster than 25 ms), got " + m);
        LiveRules.Every e10 = new LiveRules.Every(25);
        int k = 0;
        for (int f = 0; f < 10; f++) if (e10.due(f * 100L)) k++;
        check(k == 10, "asked less often than the interval: due every time");
        e.reset();
        check(e.due(2001), "after reset the next call is due");
        check(e.due(100), "a clock that went back: due (never stuck)");

        // ---- LatestReading: the FM load at the screen rate; the last figure is kept while no new reading came
        LiveRules.LatestReading lr = new LiveRules.LatestReading();
        check(lr.take(40, true) == 40, "a fresh reading is shown at once");
        check(lr.take(90, true) == 90 && lr.take(5, true) == 5, "every fresh reading is shown as it is (no half-second gathering)");
        check(lr.take(0, false) == 5 && lr.take(0, false) == 5, "no new reading: the last figure stays (no flicker to 0)");
        check(lr.take(0, true) == 0, "a fresh reading of 0 is shown");
        lr.take(33, true);
        lr.reset();
        check(lr.take(7, false) == 0 && lr.take(7, true) == 7, "after reset nothing is kept");

        // ---- Settle: after a run, at least 1 s, then until a quarter second without a change, at most 5 s
        LiveRules.Settle st = new LiveRules.Settle(1000, 5000, 250);
        check(!st.keep(100, 0) && !st.on(), "no run ended yet: nothing to settle");
        st.start(10000, 7);
        long t = 10000, last = 0;
        int looks = 0;
        while (st.keep(t, 7)) { last = t; looks++; t += 16; }   // looked at on every frame, no figure changes
        check(last >= 10984 && last < 11000 && t >= 11000 && t < 11016, "nothing changes: the settling lasts its one second, then ends (last look kept at " + last + ")");
        check(looks >= 60, "and the screen was looked at on every frame of it, not four times (" + looks + ")");
        check(!st.keep(t + 16, 99) && !st.on(), "once ended it stays ended, whatever changes later");
        st.start(20000, 0);
        long changes = 0;
        for (t = 20000; t < 23000 && st.keep(t, changes); t += 16) if (t < 21700 && t % 200 < 16) changes++;   // a figure that changes five times a second until 21.7 s
        check(t >= 21750 && t <= 22266, "a figure that changes five times a second keeps it settling from frame to frame; it ends within two quarter seconds after the last change (" + t + ")");
        st.start(30000, 0);
        changes = 0;
        for (t = 30000; st.keep(t, ++changes); t += 16) { }   // the figures never rest
        check(t >= 35000 && t < 35016, "figures that never rest: the settling ends at five seconds (" + t + ")");
        // the same end as the old quarter-second timer's, looked at on its ticks
        st.start(40000, 0);
        check(st.keep(40000, 0) && st.keep(40250, 1) && st.keep(40500, 1) && st.keep(40750, 1), "under a second: kept, changed or not");
        check(!st.keep(41000, 1), "at one second with no change in the last quarter second: ended, as the timer did");
        st.start(50000, 0);
        check(st.keep(50750, 0) && st.keep(51000, 1) && !st.keep(51250, 1), "a change in the quarter second before one second: one more step, then ended");
        st.start(60000, 0);
        st.end();
        check(!st.keep(60016, 0), "ended from outside (playing started again): not kept");
        st.start(70000, 0);
        check(!st.keep(69000, 0), "a clock that went back: ended (never stuck)");

        // ---- the screens use the rules and the one pacer (source checks: they are Android classes)
        if (args.length > 0) {
            final String host = read(args[0], "PlayerHost.java"), main = read(args[0], "MainActivity.java"), frames = read(args[0], "LiveFrames.java");
            check(host.split("new PlayerBridge.RefreshPacing\\(").length == 2, "PlayerHost makes the one pacer");
            check(!main.contains("new PlayerBridge.RefreshPacing(") && main.contains("pacer = host.pacer();"), "the main screen takes the pacer from the host");
            check(!frames.contains("new PlayerBridge.RefreshPacing(") && frames.contains("pacer = host.pacer();"), "the other screens take the same pacer");
            check(frames.contains("pacer.onFrame(") && frames.contains("pacer.updateStarted(") && frames.contains("pacer.callbackDone(") && frames.contains("pacer.frameDrawn("),
                "LiveFrames gives each update's whole cost to the pacer");
            for (String name : new String[] { "ChannelsActivity.java", "AnalysisActivity.java", "PlaybackBar.java", "FmSettingsActivity.java", "SynthSettingsActivity.java" }) {
                final String s = read(args[0], name);
                check(s.contains("LiveFrames.Screen") && !s.contains("Choreographer"), name + " is refreshed through LiveFrames, with no frame callback of its own");
            }
            final String channels = read(args[0], "ChannelsActivity.java"), analysis = read(args[0], "AnalysisActivity.java"), bar = read(args[0], "PlaybackBar.java");
            // after a cancelled first calculation the chosen line of the Resolution list, chosen again, starts it; the page passes it on
            final int list = analysis.indexOf("showChoices(stepChip,"), sent = analysis.indexOf("bridge.analysisSelectResolution(index);", list);
            check(list > 0 && sent > list && !analysis.substring(analysis.indexOf("chosen(int index)", list), sent).contains("Y_RES_SELECTED"),
                "Analysis: the Resolution list passes on the line that is already chosen too");
            // the prompt for a custom resolution must not be opened again by a page that is going away (dark mode switched)
            final int gone = analysis.indexOf("protected void onDestroy()"), shut = analysis.indexOf("closing = true;", gone), dismissed = analysis.indexOf("customDialog.dismiss();", gone);
            check(gone > 0 && shut > gone && dismissed > shut, "Analysis: the page counts as closed before its open prompt is dismissed");
            check(!channels.contains("postDelayed(tick") && !bar.contains("postDelayed(this, 100)"), "the Channels page's and the bar's fixed timers are gone");
            check(!analysis.contains("delay = 50") && !analysis.contains("delay = 16"), "the Analysis page's 50 ms and 16 ms timers are gone");
            check(channels.contains("followUpStep.due("), "the Channels page's settling step keeps its 25 ms");
            check(read(args[0], "FmSettingsActivity.java").contains("busy.take(load[1]"), "the FM page gathers the load over its half second");
            check(!main.contains("postDelayed(settleTick") && main.contains("settle.keep(") && main.split("postFrameCallback\\(frameCallback\\)").length == 3,
                "the main screen's settling after a run goes through its frame callback and the pacer, with no timer of its own");
            check(read(args[0], "UsbSendDialog.java").contains("void frame()") && main.contains("usbSendDialog.frame()"), "the USB sending dialog's figure is refreshed inside the main screen's updates");
        } else {
            check(false, "the runner passes the player source folder");
        }
        System.out.println("LiveRulesHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
