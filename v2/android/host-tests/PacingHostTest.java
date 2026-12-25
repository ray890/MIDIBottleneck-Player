import org.midibottleneck.core.PlayerBridge;

/**
 * Tests of PlayerBridge.RefreshPacing on a plain JVM. Since an earlier change RefreshPacing is a shell over the shared C++ display
 * adapter, which a plain JVM cannot load, so this test gives the shell a fake rule and checks what the shell itself does: the
 * order and arguments of its calls (a new run told on the run's first frame, the measured screen's rate and the late-frame
 * overrun handed over with each frame, the update's cost with each update), that it shows what the rule answers (tier, rate,
 * half statistics, budget, run or skip) and its own counters and summary line. The rule's numbers and decisions (budgets
 * 8 / 12 / 50 %, the ladder, the steps down and up, the rate cap's average, the new-run rule) are tested where the rule
 * lives: v2/tests/ui_tests.cpp, test_display_pacing_shell (the very code behind the JNI calls) and test_display_adapter.
 * Run through RouteHostTest.main.
 */
final class PacingHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    static final long SECOND = 1000000000L;

    /** A rule that records the calls and answers what the test sets. */
    static final class FakeRule implements PlayerBridge.RefreshPacing.Rule {
        final StringBuilder calls = new StringBuilder();
        int tier, rate = 60, budgetPermille = 500;
        boolean half, run = true;
        long lastOverrunNs, overrunSumNs, lastMovingNs, lastStatisticsNs, lastLagUs, lastNowNs;
        int lastScreenHz, frames, updates, runs;
        long pack(boolean withRun) {
            return tier | (half ? PlayerBridge.RefreshPacing.STATE_HALF : 0) | (withRun && run ? PlayerBridge.RefreshPacing.STATE_RUN : 0)
                    | ((long) rate << 16) | ((long) budgetPermille << 32);
        }
        @Override public long state() { calls.append('s'); return pack(false); }
        @Override public long beginRun(long nowNs) { calls.append('b'); runs++; lastNowNs = nowNs; return pack(false); }
        @Override public long frame(long nowNs, long overrunNs, int screenHz) {
            calls.append('f'); frames++; lastNowNs = nowNs; lastOverrunNs = overrunNs; overrunSumNs += overrunNs; lastScreenHz = screenHz;
            return pack(true);
        }
        @Override public long endUpdate(long nowNs, long movingNs, long statisticsNs, long lagUs, long drawingThreadNs) {
            calls.append('u'); updates++; lastNowNs = nowNs; lastMovingNs = movingNs; lastStatisticsNs = statisticsNs; lastLagUs = lagUs;
            return pack(false);
        }
    }

    static void testCallSequence() {
        FakeRule rule = new FakeRule();
        PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
        check(rule.calls.toString().equals("s"), "the state is read once at the start: " + rule.calls);
        check(p.tier() == 0 && p.tierRate() == 60 && !p.halfStatistics() && p.cellRate() == 60, "the start state is shown");
        check(p.budget() == 0.5, "the budget is the rule's (50 % in the fake, as the shared rule with 3 or more processors)");
        p.restart();
        check(rule.calls.toString().equals("s"), "restart() alone calls nothing (the run's start needs the frame time)");
        final long frame = SECOND / 60;
        long now = SECOND;
        check(p.onFrame(now), "the rule says run: the frame runs an update");
        check(rule.calls.toString().equals("sbf") && rule.lastNowNs == now, "the first frame of a run: begin, then the frame: " + rule.calls);
        p.onUpdateDone(3000000L, 1000000L, now, 1234L);
        check(rule.calls.toString().equals("sbfu"), "one call for the update's end: " + rule.calls);
        check(rule.lastMovingNs == 3000000L && rule.lastStatisticsNs == 1000000L && rule.lastLagUs == 1234L && rule.lastNowNs == now,
                "the update's cost, lag and frame time are handed over unchanged");
        for (int i = 0; i < 10; i++) { now += frame; p.onFrame(now); p.onUpdateDone(1000L, 0, now, 0); }
        check(rule.calls.toString().equals("sbfu" + "fufufufufufufufufufu"), "then two calls per update: " + rule.calls);
        check(rule.lastOverrunNs == 0 && rule.lastScreenHz == 60, "steady frames: no overrun, screen 60 Hz, got " + rule.lastScreenHz);
        rule.run = false;
        now += frame;
        check(!p.onFrame(now), "the rule says skip: no update on this frame");
        check(p.summary().contains("skipped by rate cap 1,"), "the skipped frame is counted: " + p.summary());
        rule.run = true;
        p.restart();
        now += 5 * SECOND;
        p.onFrame(now);
        check(rule.runs == 2 && rule.lastOverrunNs == 0, "a second run is told once; the pause between runs is not an overrun");
        check(rule.calls.toString().endsWith("fbf"), "begin comes before the run's first frame: " + rule.calls);
    }

    static void testShowsTheRulesAnswer() {
        FakeRule rule = new FakeRule();
        PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 90);
        p.restart();
        long now = SECOND;
        p.onFrame(now);
        rule.tier = 2; rule.rate = 60; rule.half = true;   // the rule steps down at the end of this update
        p.onUpdateDone(9000000L, 0, now, 0);
        check(p.tier() == 2 && p.tierRate() == 60 && p.halfStatistics() && p.cellRate() == 30, "the answer of the update's end is shown");
        check(p.summary().contains("tier 2 (highest 2, changes 1)"), "the change is counted: " + p.summary());
        rule.tier = 0; rule.rate = 90; rule.half = false;  // a new run starts at the top (the rule's answer to beginRun)
        p.restart();
        p.resetCounters();
        now += SECOND;
        p.onFrame(now);
        check(p.tier() == 0 && p.tierRate() == 90 && !p.halfStatistics() && p.cellRate() == 90, "the answer of a new run's start is shown");
        check(p.summary().contains("tier 0 (highest 0, changes 0)"), "a new run's counters start at the tier the run starts at (the last run's tier is not its highest, the step to the top not its change): " + p.summary());
        rule.tier = 1; rule.half = true;
        p.onUpdateDone(9000000L, 0, now, 0);
        check(p.summary().contains("tier 1 (highest 1, changes 1)"), "a step within the new run is counted: " + p.summary());
        rule.tier = 0; rule.half = false;
        rule.budgetPermille = 100;
        now += SECOND / 90;
        p.onFrame(now);
        check(p.summary().contains("budget 10 %, interface thread "), "the summary's budget is the rule's: " + p.summary());
    }

    static void testLateFramesAndScreenRate() {
        FakeRule rule = new FakeRule();
        PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
        final long frame = Math.round(1e9 / 60);
        p.restart();
        long now = SECOND;
        // each update takes 40 ms: callbacks arrive three frames apart; two frames of each gap are overrun of the update before
        for (int i = 0; i < 10; i++) { p.onFrame(now); p.onUpdateDone(40000000L, 0, now, 0); now += 3 * frame; }
        check(rule.lastOverrunNs == 2 * frame, "the gap beyond one frame after an update is handed over as overrun, got " + rule.lastOverrunNs);
        check(rule.overrunSumNs == 9 * 2 * frame, "each overrun is handed over once, got " + rule.overrunSumNs);
        check(p.summary().contains("late frames 18,"), "late frames are counted: " + p.summary());
        check(p.summary().contains("overrun 300 ms"), "the overrun total is in the summary: " + p.summary());
        check(rule.lastScreenHz == 60, "late frames do not move the measured screen rate, got " + rule.lastScreenHz);
        // one long stall counts at most 3 frames
        now += 60 * frame;
        p.onFrame(now);
        check(rule.lastOverrunNs == 3 * frame, "a stall counts at most 3 frames, got " + rule.lastOverrunNs);
        // a gap after a skipped frame is not the update's cost
        rule.run = false;
        now += frame; p.onFrame(now);
        now += 4 * frame; p.onFrame(now);
        check(rule.lastOverrunNs == 0, "a gap after a frame without an update is no overrun");
        // the screen turns out to be 90 Hz: the measured rate follows the frame times and is reported with each frame
        FakeRule r90 = new FakeRule();
        PlayerBridge.RefreshPacing q = new PlayerBridge.RefreshPacing(r90, 70);
        q.restart();
        now = SECOND;
        for (int i = 0; i < 200; i++) { q.onFrame(now); q.onUpdateDone(1000L, 0, now, 0); now += SECOND / 90; }
        check(r90.lastScreenHz >= 89 && r90.lastScreenHz <= 91 && q.nativeHz() == r90.lastScreenHz, "the measured rate reaches 90, got " + r90.lastScreenHz);
        // an unusable display rate falls back to 60
        check(new PlayerBridge.RefreshPacing(new FakeRule(), 0).nativeHz() == 60, "display rate 0 is read as 60");
    }

    static void testSummaryFormat() {
        FakeRule rule = new FakeRule();
        PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
        p.restart();
        long now = SECOND;
        for (int i = 0; i < 3; i++) { p.onFrame(now); p.onUpdateDone(1500000L, 500000L, now, 0); now += SECOND / 60; }
        final String want = "frames 3, updates 3, skipped by rate cap 0, late frames 0, update cost mean 2.00 ms, max 2.00 ms, overrun 0 ms, "
                + "screen 60 Hz, tier 0 (highest 0, changes 0), budget 50 %";
        final String whole = ", interface thread 2.00 ms per update including drawing (max 2.00 ms, 18 % of a processor), drawing thread not read yet, whole cost 18 %";
        check(p.summary().startsWith(want), "the MIDIBN-pace line keeps its older fields: " + p.summary());
        check(p.summary().equals(want + whole), "the whole cost follows them in plain words: " + p.summary());
        p.resetCounters();
        check(p.summary().startsWith("frames 0, updates 0,"), "resetCounters zeroes the counters");
    }

    /** the per-part timing of one update (marks give exclusive times, add() inside parts, mean and maximum per part). */
    static void testUpdateParts() {
        PlayerBridge.UpdateParts p = new PlayerBridge.UpdateParts("a", "b", "(c)");
        p.begin(1000);
        p.mark(0, 3000);          // a: 2000
        p.mark(1, 4000);          // b: 1000
        p.add(2, 500);            // c (inside the others)
        p.end();
        p.begin(10000);
        p.mark(0, 10500);         // a: 500
        p.mark(1, 16500);         // b: 6000
        p.end();
        check(p.updates() == 2, "two updates counted");
        check(p.meanNs(0) == 1250 && p.maxNs(0) == 2000, "part a mean 1250 max 2000");
        check(p.meanNs(1) == 3500 && p.maxNs(1) == 6000, "part b mean 3500 max 6000");
        check(p.meanNs(2) == 250 && p.maxNs(2) == 500, "inside part c mean 250 max 500");
        check(p.summary().contains("a 0.00/0.00") && p.summary().contains("(c) 0.00/0.00"), "summary prints ms with two decimals: " + p.summary());
        p.reset();
        check(p.updates() == 0 && p.meanNs(0) == 0 && p.maxNs(1) == 0, "reset clears");
        PlayerBridge.UpdateParts q = new PlayerBridge.UpdateParts("x");
        q.begin(0);
        q.mark(0, 6000000);
        q.end();
        check(q.summary().endsWith("x 6.00/6.00"), "6 ms prints 6.00/6.00: " + q.summary());
    }

    /** FastFormat gives exactly the text of String.format(Locale.US, ...) (numbers with commas, fixed decimals). */
    static void testFastFormat() {
        java.util.Random r = new java.util.Random(16);
        for (int i = 0; i < 200000; i++) {
            long v = r.nextInt(4) == 0 ? r.nextLong() : (long) (r.nextDouble() * Math.pow(10, r.nextInt(13)));
            if (r.nextInt(5) == 0) v = -v;
            if (!org.midibottleneck.player.FastFormat.num(v).equals(String.format(java.util.Locale.US, "%,d", v))) { check(false, "num " + v); return; }
        }
        for (int d = 0; d <= 3; d++) {
            for (int i = 0; i < 300000; i++) {
                double v;
                switch (i % 5) {
                    case 0: v = r.nextInt(200000) / 1000.0; break;                           // microseconds / 1000
                    case 1: v = r.nextDouble() * 100.0; break;                               // percent
                    case 2: v = r.nextInt(2000) / 20.0 + (r.nextInt(3) - 1) * 0.05; break;   // near ties at the next decimal
                    case 3: v = (r.nextInt(100000) + 0.5) / Math.pow(10, d); break;          // exact ties
                    default: v = r.nextInt(100) == 0 ? -r.nextDouble() * 5 : r.nextDouble() * 1e6; break;
                }
                String want = String.format(java.util.Locale.US, "%." + d + "f", v);
                String got = org.midibottleneck.player.FastFormat.fixed(v, d);
                if (!want.equals(got)) { check(false, "fixed " + v + " d=" + d + " want " + want + " got " + got); return; }
            }
        }
        // the formats now used in place of String.format in the synth texts (four decimals, unusual values, the memory size)
        for (int i = 0; i < 100000; i++) {
            double v = i % 3 == 0 ? r.nextDouble() * 1e5 : (i % 3 == 1 ? r.nextInt(100000) / 7.0 : r.nextInt(5000) / 10.0);
            if (!org.midibottleneck.player.FastFormat.fixed(v, 4).equals(String.format(java.util.Locale.US, "%.4f", v))) { check(false, "fixed4 " + v); return; }
            if (!org.midibottleneck.player.FastFormat.fixed(v, 0).equals(String.format(java.util.Locale.US, "%.0f", v))) { check(false, "fixed0 " + v); return; }
        }
        double[] odd = { Double.NaN, Double.POSITIVE_INFINITY, Double.NEGATIVE_INFINITY, -0.0, 0.0, 1e9, 2.5e12, -1.25 };
        for (double v : odd) {
            if (!org.midibottleneck.player.FastFormat.fixed(v, 1).equals(String.format(java.util.Locale.US, "%.1f", v))) { check(false, "fixed odd " + v); return; }
        }
        check(org.midibottleneck.player.FastFormat.num(1234567).equals("1,234,567")
                && org.midibottleneck.player.FastFormat.fixed(0.05, 1).equals("0.1")
                && org.midibottleneck.player.FastFormat.fixed(12.0, 1).equals("12.0")
                && org.midibottleneck.player.FastFormat.fixed(100, 1).equals("100.0"), "FastFormat spot checks");
    }

    // ---- the whole cost of an update (interface thread up to the end of the frame's drawing + the drawing thread)

    /**
     * A small model of the shared rule as a phone with 3 or more processors has it (half-second windows, budget 50 %, four
     * windows over in a row step one tier down), only to show that what the shell feeds moves the tier. The real rule and
     * its numbers are tested in v2/tests/ui_tests.cpp (test_display_pacing_shell, "whole cost").
     */
    static final class ModelRule implements PlayerBridge.RefreshPacing.Rule {
        int tier, over, windows, updates;
        long windowStart = -1, cost, drawingSum, drawingMax, lastMovingNs, lastStatisticsNs, lastWindowCost;
        long pack() { return tier | (60L << 16) | (500L << 32); }
        @Override public long state() { return pack(); }
        @Override public long beginRun(long nowNs) { windowStart = nowNs; cost = 0; over = 0; tier = 0; return pack(); }
        @Override public long frame(long nowNs, long overrunNs, int screenHz) {
            if (windowStart < 0) windowStart = nowNs;
            cost += overrunNs;
            return pack() | PlayerBridge.RefreshPacing.STATE_RUN | (nowNs - windowStart >= SECOND / 2 ? PlayerBridge.RefreshPacing.STATE_WINDOW : 0);
        }
        @Override public long endUpdate(long nowNs, long movingNs, long statisticsNs, long lagUs, long drawingThreadNs) {
            updates++;
            lastMovingNs = movingNs; lastStatisticsNs = statisticsNs;
            drawingSum += drawingThreadNs;
            if (drawingThreadNs > drawingMax) drawingMax = drawingThreadNs;
            cost += movingNs + statisticsNs + drawingThreadNs;
            if (nowNs - windowStart >= SECOND / 2) {
                windows++;
                lastWindowCost = cost;
                if (cost * 2 > nowNs - windowStart) { if (++over >= 4) { tier++; over = 0; } } else over = 0;
                cost = 0;
                windowStart = nowNs;
            }
            return pack();
        }
    }

    /** Made-up thread times: the test moves them forward as the made-up threads "work". */
    static final class FakeTimes implements PlayerBridge.RefreshPacing.ThreadTimes {
        long interfaceNs = 123456789L, drawingNs = 987654321L;
        boolean interfaceKnown = true, drawingKnown = true;
        int drawingReads;
        @Override public long interfaceThreadNs() { return interfaceKnown ? interfaceNs : -1; }
        @Override public long drawingThreadNs() { drawingReads++; return drawingKnown ? drawingNs : -1; }
    }

    static long wholeNow;

    /**
     * `seconds` of 60 Hz frames. Each update: the callback's own code takes callbackNs, the frame's measure/layout/draw
     * another traversalNs of the interface thread (both processor time), the interface thread then waits waitNs for the
     * drawing thread (clock time only), and the drawing thread works drawingNs.
     */
    static void wholeRun(PlayerBridge.RefreshPacing p, FakeTimes t, double seconds, long callbackNs, long traversalNs, long waitNs, long drawingNs) {
        final long end = wholeNow + (long) (seconds * SECOND);
        for (; wholeNow < end; wholeNow += SECOND / 60) {
            if (!p.onFrame(wholeNow)) continue;
            p.updateStarted(wholeNow);
            t.interfaceNs += callbackNs;
            p.callbackDone(wholeNow + callbackNs, 500000L, wholeNow, 0);
            t.interfaceNs += traversalNs;
            t.drawingNs += drawingNs;
            p.frameDrawn(wholeNow + callbackNs + traversalNs + waitNs);
        }
    }

    /** late-frame overrun is added to the rule's cost only when the last update was timed by the clock; and the fallback path reads the drawing thread. */
    static void testOverrunOnlyForClockTimed() {
        final long frame = SECOND / 60;
        // CPU-timed updates (thread times available), each followed by a 3-frame gap: the 20 ms draw is already counted, so no overrun to the rule
        {
            FakeRule rule = new FakeRule();
            FakeTimes t = new FakeTimes();
            PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
            p.setThreadTimes(t);
            p.restart();
            long now = SECOND;
            for (int i = 0; i < 10; i++) {
                p.onFrame(now);
                p.updateStarted(now);
                t.interfaceNs += 15000000L;
                p.callbackDone(now + 10000000L, 500000L, now, 0);
                t.interfaceNs += 5000000L;
                p.frameDrawn(now + 20000000L);
                now += 3 * frame;
            }
            check(rule.overrunSumNs == 0, "R10FIX: a CPU-timed update's late frame adds no overrun to the rule's cost, got " + rule.overrunSumNs);
            check(p.summary().contains("overrun 300 ms") || p.summary().contains("overrun 30"), "R10FIX: the summary still totals the overrun: " + p.summary());
        }
        // clock-timed updates (no thread times): the overrun still stands in for the unmeasured draw
        {
            FakeRule rule = new FakeRule();
            PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
            p.restart();
            long now = SECOND;
            for (int i = 0; i < 10; i++) {
                p.onFrame(now);
                p.updateStarted(now);
                p.callbackDone(now + 10000000L, 500000L, now, 0);
                p.frameDrawn(now + 20000000L);
                now += 3 * frame;
            }
            check(Math.abs(rule.overrunSumNs - 9 * 2 * frame) < 1000, "R10FIX: a clock-timed update's overrun is still handed over, got " + rule.overrunSumNs);
        }
        // an end marker that never ran in a window-closing update: its drawing-thread time is read, not left for the next window
        {
            ModelRule rule = new ModelRule();
            FakeTimes t = new FakeTimes();
            PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
            p.setThreadTimes(t);
            p.restart();
            long now = SECOND;
            for (int i = 0; i < 80; i++) {
                p.onFrame(now);
                p.updateStarted(now);
                t.interfaceNs += 1000000L;
                t.drawingNs += 2000000L;
                p.callbackDone(now + 1000000L, 100000L, now, 0);   // frameDrawn never runs
                now += frame;
            }
            check(rule.windows >= 1 && rule.drawingSum > 0, "R10FIX: the fallback path hands the drawing thread's time to the rule (windows " + rule.windows + ", sum " + rule.drawingSum + ")");
            check(rule.drawingMax < 300000000L, "R10FIX: and a window holds only its own part, not two windows: " + rule.drawingMax);
        }
    }

    static void testWholeCost() {
        // The Sony's figures of 12-07 at 60 Hz: the callback alone 3.7 ms (22 %); the interface thread 7 ms an update with
        // the frame's drawing (42 %); the drawing thread 7 ms an update (42 %). Together 84 %, over the 50 % budget.
        {
            ModelRule rule = new ModelRule();
            FakeTimes t = new FakeTimes();
            PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
            p.setThreadTimes(t);
            p.restart();
            wholeNow = SECOND;
            t.drawingNs += 5 * SECOND;   // what the drawing thread did before the run is not the run's
            wholeRun(p, t, 1.9, 3700000L, 3300000L, 0, 7000000L);
            check(rule.lastMovingNs == 6500000L && rule.lastStatisticsNs == 500000L,
                    "the rule gets the interface thread's whole 7 ms (6.5 + 0.5 statistics), not the callback's 3.7: " + rule.lastMovingNs);
            check(rule.windows == 3 && p.tier() == 0, "three windows over the budget: no step yet (windows " + rule.windows + ")");
            check(rule.drawingMax > 200000000L && rule.drawingMax < 230000000L,
                    "a window gets its own half second of the drawing thread (about 30 updates of 7 ms), nothing from before the run: " + rule.drawingMax);
            check(rule.lastWindowCost > 400000000L && rule.lastWindowCost < 440000000L, "a window's whole cost is about 84 %: " + rule.lastWindowCost);
            wholeRun(p, t, 0.4, 3700000L, 3300000L, 0, 7000000L);
            check(rule.windows == 4 && p.tier() == 1, "over-budget whole cost steps the tier down after the rule's four windows: tier " + p.tier());
            check(t.drawingReads == 1 + rule.windows, "the drawing thread is read once at the run's start and once per window: " + t.drawingReads);
            final String s = p.summary();
            check(s.contains("update cost mean 3.70 ms, max 3.70 ms"), "the older update cost field is still the callback's time: " + s);
            check(s.contains("interface thread 7.00 ms per update including drawing (max 7.00 ms, 42 % of a processor)"), "the interface thread in plain words: " + s);
            check(s.contains("drawing thread 4") && s.contains("% of a processor (") && s.contains("4 of 4 readings)"), "the drawing thread's share in plain words: " + s);
            check(s.contains(", whole cost 8"), "the two together: " + s);
        }
        // Under the budget: interface thread 42 %, drawing thread 3 %: stays at the top
        {
            ModelRule rule = new ModelRule();
            FakeTimes t = new FakeTimes();
            PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
            p.setThreadTimes(t);
            p.restart();
            wholeNow = SECOND;
            wholeRun(p, t, 30, 3700000L, 3300000L, 0, 500000L);
            check(rule.windows >= 55 && p.tier() == 0 && rule.over == 0, "under-budget whole cost (45 %) stays at the top for 30 seconds");
            check(rule.drawingSum > 850000000L && rule.drawingSum < 910000000L, "all of the drawing thread's 0.9 s reached the rule: " + rule.drawingSum);
        }
        // A missing drawing-thread reading counts 0: the same 84 % phone is then seen at 42 % and stays at the top
        {
            ModelRule rule = new ModelRule();
            FakeTimes t = new FakeTimes();
            t.drawingKnown = false;
            PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
            p.setThreadTimes(t);
            p.restart();
            wholeNow = SECOND;
            wholeRun(p, t, 10, 3700000L, 3300000L, 0, 7000000L);
            check(rule.drawingSum == 0 && p.tier() == 0, "a missing drawing-thread reading counts 0 (sum " + rule.drawingSum + ", tier " + p.tier() + ")");
            check(p.summary().contains("drawing thread not readable (counted 0)"), "and the line says so: " + p.summary());
            // the reading appears mid-run (the thread was found): the first one only sets the starting point
            t.drawingKnown = true;
            wholeRun(p, t, 0.6, 3700000L, 3300000L, 0, 7000000L);
            check(rule.drawingSum == 0, "the first reading after none counts 0 (no starting point): " + rule.drawingSum);
            wholeRun(p, t, 0.6, 3700000L, 3300000L, 0, 7000000L);
            check(rule.drawingSum > 150000000L && rule.drawingSum < 260000000L, "the next one counts its window: " + rule.drawingSum);
            // and it goes away again (the thread ended): 0, never a negative or a huge figure
            final long before = rule.drawingSum;
            t.drawingKnown = false;
            wholeRun(p, t, 1.2, 3700000L, 3300000L, 0, 7000000L);
            check(rule.drawingSum == before, "a reading that goes missing counts 0");
            t.drawingKnown = true;
            t.drawingNs = 5;   // a new thread starts from nothing: its total is below the last one
            wholeRun(p, t, 0.6, 3700000L, 3300000L, 0, 0);
            check(rule.drawingSum == before && rule.drawingMax < 230000000L, "a total that went backwards counts 0");
        }
        // Waiting is not work: the interface thread waits 12 ms an update for the drawing thread; its processor time is 3 ms
        {
            ModelRule rule = new ModelRule();
            FakeTimes t = new FakeTimes();
            PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
            p.setThreadTimes(t);
            p.restart();
            wholeNow = SECOND;
            wholeRun(p, t, 5, 2000000L, 1000000L, 12000000L, 1000000L);
            check(rule.lastMovingNs + rule.lastStatisticsNs == 3000000L && p.tier() == 0, "the interface thread's processor time is counted, not its wait: " + rule.lastMovingNs);
            check(!p.summary().contains("timed by the clock"), "no clock timing with thread times: " + p.summary());
            // a phone that gives no thread time: the clock, start of the update to the end marker
            t.interfaceKnown = false;
            wholeRun(p, t, 0.1, 2000000L, 1000000L, 12000000L, 1000000L);
            check(rule.lastMovingNs + rule.lastStatisticsNs == 15000000L, "without thread times the clock is used: " + rule.lastMovingNs);
            check(p.summary().contains("timed by the clock"), "and the line says so: " + p.summary());
        }
        // No source of thread times at all (the other screens' use of the pacer): clock time, drawing thread 0, no crash
        {
            ModelRule rule = new ModelRule();
            PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(rule, 60);
            p.restart();
            p.onFrame(SECOND);
            p.updateStarted(SECOND);
            p.callbackDone(SECOND + 2000000L, 300000L, SECOND, 0);
            p.frameDrawn(SECOND + 6000000L);
            check(rule.lastMovingNs == 5700000L && rule.lastStatisticsNs == 300000L && rule.drawingSum == 0, "no source: the clock's 6 ms, drawing thread 0");
            // the end marker never ran before the next frame: the update is counted with the callback's time, once
            p.onFrame(SECOND + SECOND / 60);
            p.updateStarted(SECOND + SECOND / 60);
            p.callbackDone(SECOND + SECOND / 60 + 2500000L, 300000L, SECOND + SECOND / 60, 0);
            p.onFrame(SECOND + 2 * SECOND / 60);
            check(rule.updates == 2 && rule.lastMovingNs == 2200000L, "a lost end marker: the callback's time is counted: " + rule.lastMovingNs);
            p.frameDrawn(SECOND + 3 * SECOND / 60);
            check(rule.updates == 2, "an end marker without an open update does nothing");
            // the older single call still feeds the rule as before
            p.onUpdateDone(1000000L, 200000L, SECOND + 2 * SECOND / 60, 0);
            check(rule.updates == 3 && rule.lastMovingNs == 1000000L && rule.lastStatisticsNs == 200000L, "onUpdateDone feeds what it is given");
            // the statistics part can never be more than the whole
            FakeTimes t = new FakeTimes();
            p.setThreadTimes(t);
            p.onFrame(SECOND + 3 * SECOND / 60);
            p.updateStarted(SECOND + 3 * SECOND / 60);
            t.interfaceNs += 100000L;
            p.callbackDone(SECOND + 3 * SECOND / 60 + 900000L, 500000L, SECOND + 3 * SECOND / 60, 0);
            p.frameDrawn(SECOND + 3 * SECOND / 60 + 900000L);
            check(rule.lastMovingNs == 0 && rule.lastStatisticsNs == 100000L, "statistics are capped at the whole: " + rule.lastStatisticsNs);
        }
    }

    static void write(java.io.File f, String text) throws java.io.IOException {
        f.getParentFile().mkdirs();
        java.io.FileOutputStream out = new java.io.FileOutputStream(f);
        try { out.write(text.getBytes("ISO-8859-1")); } finally { out.close(); }
    }

    /** The reader of a thread's processor time, against a made-up folder of thread files. */
    static void testThreadCpu() {
        final org.midibottleneck.core.ThreadCpu none = new org.midibottleneck.core.ThreadCpu(new java.io.File("no-such-folder-p21-and5"), "RenderThread", 100, false);
        check(none.cpuNs() == -1 && none.cpuNs() == -1 && none.tid() == 0, "a folder that is not there: -1, no exception");
        final String line = "4242 (RenderThread) S 601 601 0 0 -1 1077936192 5120 0 12 0 150 50 0 0 16 -4 71 0 123456 15000000000 40000 18446744073709551615 1 1 0 0 0 0 4612 1 1073775864 0 0 0 -1 5 0 0 0 0 0";
        check(org.midibottleneck.core.ThreadCpu.parseStatTicks(line) == 200, "user 150 + system 50 ticks: " + org.midibottleneck.core.ThreadCpu.parseStatTicks(line));
        check(org.midibottleneck.core.ThreadCpu.parseStatTicks("7 (a) b (c)) R 1 1 0 0 -1 0 0 0 0 0 3 4 0 0") == 7, "a name with spaces and brackets");
        check(org.midibottleneck.core.ThreadCpu.parseStatTicks(null) == -1 && org.midibottleneck.core.ThreadCpu.parseStatTicks("") == -1
                && org.midibottleneck.core.ThreadCpu.parseStatTicks("7 (x) R 1 2 3") == -1 && org.midibottleneck.core.ThreadCpu.parseStatTicks("garbage") == -1
                && org.midibottleneck.core.ThreadCpu.parseStatTicks("7 (x) R 1 1 0 0 -1 0 0 0 0 0 x 4 0 0") == -1, "lines that do not parse give -1");
        java.io.File dir = null;
        try {
            dir = java.nio.file.Files.createTempDirectory("p21-and5-task").toFile();
            write(new java.io.File(dir, "4201/comm"), "main\n");
            write(new java.io.File(dir, "4201/stat"), "4201 (main) S 601 601 0 0 -1 0 0 0 0 0 900 900 0 0\n");
            write(new java.io.File(dir, "4250/comm"), "RenderThread-not\n");
            org.midibottleneck.core.ThreadCpu cpu = new org.midibottleneck.core.ThreadCpu(dir, "RenderThread", 100, false);
            check(cpu.cpuNs() == -1 && cpu.tid() == 0, "no thread of that name yet: -1");
            write(new java.io.File(dir, "4242/comm"), "RenderThread\n");
            write(new java.io.File(dir, "4242/stat"), line + "\n");
            long got = -1;
            int asked = 1;
            for (; asked < 12 && got < 0; asked++) got = cpu.cpuNs();
            check(got == 2 * SECOND && cpu.tid() == 4242, "found by name on a later reading; 200 ticks of 10 ms = 2 s: " + got + " tid " + cpu.tid());
            check(asked > 2 && asked <= 6, "the search is repeated only on one reading in four: found at reading " + asked);
            write(new java.io.File(dir, "4242/stat"), line.replace(" 150 50 ", " 175 50 ") + "\n");
            check(cpu.cpuNs() == 2 * SECOND + 250000000L, "the next reading follows the file");
            check(new org.midibottleneck.core.ThreadCpu(dir, "RenderThread", 250, false).cpuNs() == 225 * 4000000L, "another tick length (250 a second)");
            check(new org.midibottleneck.core.ThreadCpu(dir, "RenderThread", 0, false).cpuNs() == 225 * 10000000L, "an unknown tick length is read as 100 a second");
            new java.io.File(dir, "4242/stat").delete();
            check(cpu.cpuNs() == -1 && cpu.tid() == 0, "the thread ended: -1, and it is looked for again");
            // a phone that never shows the thread is not searched for ever
            org.midibottleneck.core.ThreadCpu never = new org.midibottleneck.core.ThreadCpu(new java.io.File(dir, "4201"), "RenderThread", 100, false);
            for (int i = 0; i < 100; i++) never.cpuNs();
            check(never.cpuNs() == -1, "never found: still -1 after a hundred readings");
            // the background search (as in the app) finds it too
            write(new java.io.File(dir, "4242/stat"), line + "\n");
            org.midibottleneck.core.ThreadCpu bg = new org.midibottleneck.core.ThreadCpu(dir, "RenderThread", 100, true);
            long v = bg.cpuNs();
            for (int i = 0; i < 1500 && v < 0; i++) { try { Thread.sleep(10);   /* up to 15 s: a busy PC stops the program for seconds */ } catch (InterruptedException e) { break; } v = bg.cpuNs(); }
            check(v == 2 * SECOND, "the background search finds the thread: " + v);
        } catch (java.io.IOException e) {
            check(false, "temporary folder: " + e);
        } finally {
            if (dir != null) {
                for (String id : new String[] { "4201", "4250", "4242" }) {
                    new java.io.File(dir, id + "/comm").delete();
                    new java.io.File(dir, id + "/stat").delete();
                    new java.io.File(dir, id).delete();
                }
                dir.delete();
            }
        }
    }

    /** 50 frames at one screen rate, then 50 at another; the late frames counted after the change. */
    private static String afterRateChange(double from, double to, boolean told) {
        PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(new FakeRule(), from);
        long t = 1000000000L;
        for (int i = 0; i < 50; i++) { p.onFrame(t); t += Math.round(1e9 / from); }
        if (told) p.displayHz(to);
        for (int i = 0; i < 50; i++) { p.onFrame(t); t += Math.round(1e9 / to); }
        final java.util.regex.Matcher m = java.util.regex.Pattern.compile("late frames ([0-9]+)").matcher(p.summary());
        return p.nativeHz() + " Hz, late " + (m.find() ? m.group(1) : "?");
    }

    static void testScreenRateChanges() {
        check(afterRateChange(120, 60, false).equals("120 Hz, late 49"), "the fault: 120 to 60 Hz, not told: " + afterRateChange(120, 60, false));
        check(afterRateChange(60, 120, false).startsWith("60 Hz"), "the fault: 60 to 120 Hz, not told: " + afterRateChange(60, 120, false));
        check(afterRateChange(120, 60, true).equals("60 Hz, late 0"), "120 to 60 Hz, told: " + afterRateChange(120, 60, true));
        check(afterRateChange(60, 120, true).equals("120 Hz, late 0"), "60 to 120 Hz, told: " + afterRateChange(60, 120, true));
        PlayerBridge.RefreshPacing p = new PlayerBridge.RefreshPacing(new FakeRule(), 60);
        p.displayHz(0); p.displayHz(Double.NaN);
        check(p.nativeHz() == 60, "a rate that cannot be is not taken");
    }

    static void run() {
        checks = 0;
        failures = 0;
        testUpdateParts();
        testFastFormat();
        testCallSequence();
        testShowsTheRulesAnswer();
        testLateFramesAndScreenRate();
        testSummaryFormat();
        testWholeCost();
        testOverrunOnlyForClockTimed();
        testThreadCpu();
        testScreenRateChanges();
    }
}
