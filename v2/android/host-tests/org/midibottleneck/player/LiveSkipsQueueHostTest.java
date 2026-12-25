package org.midibottleneck.player;

/** the saved "Live notes skip the song's queue" value reaches the synth (both values), defaults to on, and is remembered. */
public final class LiveSkipsQueueHostTest {
    private static int failures;
    private static void check(boolean ok, String what) { if (!ok) { failures++; System.out.println("FAIL: " + what); } }

    static final class Mem implements LiveSkipsQueue.Store {
        Boolean saved;
        @Override public boolean read(boolean fallback) { return saved == null ? fallback : saved; }
        @Override public void write(boolean v) { saved = v; }
    }
    static final class Fake implements LiveSkipsQueue.Synth, LiveSkipsQueue.Engine {
        Boolean last; int calls;
        @Override public void setLiveSkipsQueue(boolean s) { last = s; calls++; }
    }

    public static void main(String[] args) {
        Mem m = new Mem(); Fake f = new Fake();
        Fake e = new Fake();
        LiveSkipsQueue q = new LiveSkipsQueue(m, f, e);
        check(q.on(), "default is on");
        q.apply();
        check(f.last != null && f.last, "start with nothing saved: the synth gets on");
        check(e.last != null && e.last, "start: the engine core gets on");
        q.set(false);
        check(!q.on() && Boolean.FALSE.equals(m.saved) && Boolean.FALSE.equals(f.last), "turned off: shown off, saved off, synth gets off");
        check(Boolean.FALSE.equals(e.last), "turned off: the engine core gets off (MIDI In shares the song's engine)");
        // a new start (new object, same store) restores and applies the saved off
        Fake f2 = new Fake();
        Fake e2 = new Fake();
        LiveSkipsQueue q2 = new LiveSkipsQueue(m, f2, e2);
        q2.apply();
        check(!q2.on() && Boolean.FALSE.equals(f2.last), "restart: saved off is applied to the synth");
        check(Boolean.FALSE.equals(e2.last), "restart: saved off is applied to the engine core");
        q2.set(true);
        check(q2.on() && Boolean.TRUE.equals(m.saved) && Boolean.TRUE.equals(f2.last), "turned on: saved on, synth gets on");
        check(Boolean.TRUE.equals(e2.last), "turned on: the engine core gets on");
        check(LiveSkipsQueue.note(false, false).startsWith("On: this output has only one queue"), "one-queue line for other outputs");
        check(LiveSkipsQueue.note(true, false).startsWith("On: keys skip the built-in synth"), "built-in line");
        check(LiveSkipsQueue.note(false, true).contains("live port"), "companion line");
        System.out.println("LiveSkipsQueueHostTest: " + failures + " failures");
        if (failures > 0) System.exit(1);
    }
}
