package org.midibottleneck.player;

/**
 * The small time rules of the screens that follow the display (LiveFrames), in plain Java so the host test can run them
 * (LiveRulesHostTest)..
 *
 * Source: project decision of 12-07. A screen is now refreshed up to once per display frame, so every figure whose meaning
 * depends on how often it is read is gathered here and published at its old interval (the brief of an earlier change: "a value
 * defined 'since the last reading' must not change meaning by being read more often"). The same rules as the Windows
 * pages' (v2/frontends/win32/live_pages.cpp LivePages::recent, fm_settings_page.inc refresh_meter).
 */
final class LiveRules {
    private LiveRules() { }

    /**
     * "The page shows movement": true while something changed within the last second, the moment of the change included
     * (the Windows review: a page whose figure had changed that very moment was taken as quiet).
     */
    static final class Recent {
        static final long RECENT_MS = 1000;
        private boolean seen;
        private long lastMs;

        boolean recent(boolean changedNow, long nowMs) {
            if (changedNow) { seen = true; lastMs = nowMs; }
            return seen && nowMs - lastMs < RECENT_MS && nowMs - lastMs >= -RECENT_MS;
        }

        void reset() { seen = false; }
    }

    /**
     * The settling after a run of live updates (the main screen): the screen is still refreshed for
     * at least {@code minMs}, then until a step of {@code stepMs} passes in which no figure changed, at most {@code maxMs}.
     * The change is judged once per step by the clock (the old timer's quarter second), however often the screen is
     * refreshed: judged from one frame to the next, a figure that changes a few times a second would end the settling early.
     */
    static final class Settle {
        private final long minMs, maxMs, stepMs;
        private boolean on;
        private long startMs, stepAtMs, changes;

        Settle(long minMs, long maxMs, long stepMs) { this.minMs = minMs; this.maxMs = maxMs; this.stepMs = stepMs; }

        /** A run just ended; {@code changesNow}: the count of figure changes so far. */
        void start(long nowMs, long changesNow) { on = true; startMs = stepAtMs = nowMs; changes = changesNow; }

        void end() { on = false; }

        boolean on() { return on; }

        /** One look after a refresh; true while the screen is to be refreshed further. */
        boolean keep(long nowMs, long changesNow) {
            if (!on) return false;
            final long elapsed = nowMs - startMs;
            if (elapsed < 0 || elapsed >= maxMs) { on = false; return false; }
            if (nowMs - stepAtMs < stepMs) return true;   // inside a step
            final boolean changed = changesNow != changes;
            changes = changesNow;
            stepAtMs = nowMs - stepAtMs < 2 * stepMs ? stepAtMs + stepMs : nowMs;   // the steps stay on the clock's quarter seconds
            if (elapsed >= minMs && !changed) { on = false; return false; }
            return true;
        }
    }

    /** True at most once per {@code intervalMs} (the first call is true): for work that keeps its old interval. */
    static final class Every {
        private final long intervalMs;
        private boolean started;
        private long lastMs;

        Every(long intervalMs) { this.intervalMs = intervalMs; }

        boolean due(long nowMs) {
            if (started && nowMs - lastMs < intervalMs && nowMs >= lastMs) return false;
            started = true;
            lastMs = nowMs;
            return true;
        }

        void reset() { started = false; }
    }

    /**
     * The FM synth's load figure at the screen's rate: the latest reading is shown at each
     * look; a look where the engine timed no new block ({@code fresh} false) keeps the last figure instead of dropping to 0.
     */
    static final class LatestReading {
        private int shown;

        int take(int reading, boolean fresh) {
            if (fresh) shown = reading;
            return shown;
        }

        void reset() { shown = 0; }
    }
}
