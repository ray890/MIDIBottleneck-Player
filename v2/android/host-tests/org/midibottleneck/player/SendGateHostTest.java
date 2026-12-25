package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.List;

/**
 * Host test of the tight-backpressure rule (SendGateControl) and of the places that wire it. Plain Java.
 * Arguments: PlayerHost.java CompanionStatusReader.java SynthMidiRoute.java sonivox_synth.cpp route_output.cpp route_jni.cpp
 */
public final class SendGateHostTest {
    private static int checks, failures;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static final class Fake implements SendGateControl.Gate {
        final List<String> calls = new ArrayList<String>();
        /** A model of the native gate's counting: backlog = sent - applied - offset (never negative). */
        long sent, appliedFig, offset;
        long backlog() { return Math.max(0, sent - appliedFig - offset); }
        @Override public void arm(long limit, long base, long applied) {
            calls.add("arm " + limit + " " + applied + (base == applied ? "" : " base " + base));
            appliedFig = applied; offset = sent - Math.max(base, applied);
        }
        @Override public void applied(long applied) { calls.add("applied " + applied); appliedFig = applied; }
        @Override public void disarm() { calls.add("disarm"); }
        @Override public void release() { calls.add("release"); }
        @Override public void maxWait(long ms) { calls.add("maxWait " + ms); }
        String last() { return calls.isEmpty() ? "" : calls.get(calls.size() - 1); }
    }

    private static void rule() {
        Fake g = new Fake();
        SendGateControl c = new SendGateControl(g);
        long margin = SendGateControl.MARGIN;
        check(SendGateControl.limitFor(2) == 2 + margin, "limit is the buffer size plus the margin");

        // An older companion: nothing happens.
        c.onStatus(false, false, 0, 0, 7, 500);
        check(g.calls.isEmpty() && !c.armed(), "older companion: not armed, no call");

        // Drop mode: armed for counting only (limit 0).
        c.onStatus(true, false, 4096, 1000, 7, 500);
        check(g.last().equals("arm 0 1000") && c.armed() && c.limit() == 0, "Drop mode: counting only (limit 0)");
        c.onStatus(true, false, 4096, 1200, 7, 500);
        check(g.last().equals("applied 1200"), "Drop mode: the applied number is passed on");

        // Wait mode: the limit follows the companion's size.
        c.onStatus(true, true, 2, 1300, 7, 500);
        check(g.last().equals("arm " + (2 + margin) + " 1300") && c.limit() == 2 + margin, "Wait, size 2: limit = 2 + margin");
        c.onStatus(true, true, 2, 1400, 7, 500);
        check(g.last().equals("applied 1400"), "Wait: later statuses pass the applied number");
        int n = g.calls.size();
        c.onStatus(true, true, 2, 1400, 7, 500);
        check(g.calls.size() == n + 1 && g.last().equals("applied 1400"), "the same number again is harmless");

        // A new buffer size re-arms; a restart (the number goes back) re-arms.
        c.onStatus(true, true, 4096, 1500, 7, 500);
        check(g.last().equals("arm " + (4096 + margin) + " 1500"), "a changed size re-arms");
        c.onStatus(true, true, 4096, 20, 7, 500);
        check(g.last().equals("arm " + (4096 + margin) + " 20"), "a companion restart re-arms");

        // Back to Drop: no holding any more.
        c.onStatus(true, false, 4096, 30, 7, 500);
        check(g.last().equals("arm 0 30") && c.limit() == 0, "Wait to Drop: limit 0");

        // Release (Stop, Pause) and stop (output changed).
        c.release();
        check(g.last().equals("release") && c.armed(), "release ends a wait, stays armed");
        c.stop();
        check(g.last().equals("disarm") && !c.armed(), "stop disarms");
        n = g.calls.size();
        c.stop();
        check(g.calls.size() == n + 1 && g.last().equals("release"), "stop when not armed only releases");

        // Version 3 status that goes away (an older companion replaces it).
        c.onStatus(true, true, 2, 5, 7, 500);
        c.onStatus(false, false, 0, 0, 7, 500);
        check(g.last().equals("disarm"), "an older companion switches the gate off");
        restartAndLimit();
        reArmWithLate();
    }

    /**
     * (the stall after a sound restart during a Wait slowdown) and "the Wait limit consistent with Sonivox's":
     * a restart of the companion's sound (readyCount) or of the companion (bootId) re-arms even though the handled figure did not go
     * back, and the companion's Wait limit (0 = no limit) is passed to the native gate before it is armed and whenever it changes.
     */
    /**
     * (review P2-2): a re-arm while late messages still wait in the companion. The companion reports finished 1000
     * and handled 900 (100 late). The gate must start with a backlog of 100 (never 0), and while the late messages then play
     * (handled rises to 1000) the backlog never goes below the true in-flight count: the player gets no unchecked extra room.
     */
    private static void reArmWithLate() {
        Fake g = new Fake();
        SendGateControl c = new SendGateControl(g);
        long m = SendGateControl.MARGIN;
        g.sent = 5000;
        c.onStatus(true, true, 100, 900, 900, 7, 2000);
        check(g.backlog() == 0, "first arm without late messages: backlog 0");
        // sound restart (epoch 8): 100 late messages wait, finished 1000, handled 900
        c.onStatus(true, true, 100, 900, 1000, 8, 2000);
        check(g.last().equals("arm " + (100 + m) + " 900 base 1000"), "re-arm passes the finished figure as the base (" + g.last() + ")");
        check(g.backlog() == 100, "right after the re-arm the late messages count as in flight (" + g.backlog() + ")");
        // the player writes 30 more; the companion plays 60 of the late ones (handled 960, finished 1000 + 0 new yet)
        g.sent += 30;
        c.onStatus(true, true, 100, 960, 1000, 8, 2000);
        check(g.backlog() == 70, "backlog = 40 late left + 30 new (" + g.backlog() + ")");
        // the rest of the pile plays; the 30 new ones are not yet reported
        c.onStatus(true, true, 100, 1000, 1000, 8, 2000);
        check(g.backlog() == 30, "pile played: only the 30 new messages count (" + g.backlog() + ")");
        c.onStatus(true, true, 100, 1030, 1030, 8, 2000);
        check(g.backlog() == 0, "everything played: backlog 0");
        check(!g.last().startsWith("arm"), "no further re-arm while following");
        // an older status version (no finished figure): armBase = applied, as before
        Fake g2 = new Fake();
        SendGateControl c2 = new SendGateControl(g2);
        g2.sent = 300;
        c2.onStatus(true, true, 100, 900, 7, 2000);
        check(g2.last().equals("arm " + (100 + m) + " 900") && g2.backlog() == 0, "an older companion: the 6-argument form arms as before");
        // a base below applied is never used (no negative backlog)
        c2.onStatus(true, true, 100, 950, 940, 8, 2000);
        check(g2.backlog() == 0 && g2.last().equals("arm " + (100 + m) + " 950"), "a finished figure below the handled figure is ignored");
    }

    private static void restartAndLimit() {
        Fake g = new Fake();
        SendGateControl c = new SendGateControl(g);
        long m = SendGateControl.MARGIN;
        c.onStatus(true, true, 100, 1000, 7, 2000);
        check(g.calls.size() == 2 && g.calls.get(0).equals("maxWait 2000") && g.calls.get(1).equals("arm " + (100 + m) + " 1000"),
            "the companion's Wait limit goes to the gate before it is armed (" + g.calls + ")");
        c.onStatus(true, true, 100, 1100, 7, 2000);
        check(g.last().equals("applied 1100") && g.calls.size() == 3, "same limit, same sound: only the figure is passed on");
        c.onStatus(true, true, 100, 1200, 8, 2000);
        check(g.last().equals("arm " + (100 + m) + " 1200"), "a sound restart (the epoch changed) re-arms although the figure did not go back");
        c.onStatus(true, true, 100, 1300, 8, 2000);
        check(g.last().equals("applied 1300"), "after the re-arm the figure is followed again");
        c.onStatus(true, true, 100, 1400, (5L << 14) | 8, 2000);
        check(g.last().equals("arm " + (100 + m) + " 1400"), "a companion restart (new boot) re-arms");
        int n = g.calls.size();
        c.onStatus(true, true, 100, 1500, (5L << 14) | 8, 0);
        check(g.calls.size() == n + 2 && g.calls.get(n).equals("maxWait 0") && g.last().equals("applied 1500"), "'Limit the wait' switched off: no limit (0) is passed on, no re-arm");
        c.onStatus(true, true, 100, 1600, (5L << 14) | 8, 500);
        check(g.calls.get(n + 2).equals("maxWait 500"), "an older companion's fixed 0.5 s is passed on");
        c.onStatus(true, true, 100, 1700, (5L << 14) | 8, -3);
        check(g.calls.get(n + 4).equals("maxWait 0"), "a negative limit counts as no limit");
    }

    private static String read(String path) throws Exception {
        return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8);
    }

    private static void wiring(String host, String reader, String route, String synth, String output, String jni) throws Exception {
        String h = read(host), r = read(reader), sr = read(route), sy = read(synth), o = read(output), j = read(jni);
        check(h.indexOf("SynthMidiRoute.releaseWaitingSenders()") >= 0, "Stop releases a sender waiting in the built-in event buffer");
        check(h.split("SynthMidiRoute.releaseWaitingSenders\\(\\)", -1).length - 1 == 2, "both Stop paths (button, notification) release it");
        check(sr.contains("nativeReleaseWaitingSenders"), "the Java side of the release call");
        check(sy.contains("release_waiting_senders") && sy.contains("stage_.release_waiting_sender()") && sy.contains("resume_waiting_senders") && sy.contains("stage_.resume_waiting()"), "the synth aborts the waits, and resumes them later");
        check(r.contains("gateControl.onStatus(s.hasV3"), "every status message goes to the gate rule");
        check(r.contains("gateControl.release()") && r.contains("gateControl.stop()"), "Stop and leaving the synth end a gate wait");
        check(o.contains("SendGate::get().before_write"), "the output asks the gate before each write");
        check(j.contains("nativeArmSendGate") && j.contains("jlong limit, jlong base, jlong applied") && j.contains("nativeReleaseSendGate"), "the gate's JNI calls exist, the arm with the base figure");
        //
        check(r.contains("s.gateArmFigure(), s.soundEpoch(), s.gateMaxWaitMs()"), "the gate rule gets the arm figure, the sound epoch and the companion's Wait limit");
        check(r.contains("RouteNative.setSendGateMaxWait(ms)") && j.contains("nativeSetSendGateMaxWait") && j.contains("set_max_wait_ms"), "the Wait limit reaches the native gate");
        check(o.contains("SendGate::get().release_until_resume()") && o.contains("SendGate::get().resume()"),
            "the engine's Stop, Pause, seek and close release the gate until playback resumes");
    }

    public static void main(String[] args) throws Exception {
        rule();
        if (args.length >= 6) wiring(args[0], args[1], args[2], args[3], args[4], args[5]);
        else check(false, "arguments: PlayerHost.java CompanionStatusReader.java SynthMidiRoute.java sonivox_synth.cpp route_output.cpp route_jni.cpp");
        System.out.println("SendGateHostTest: " + checks + " checks, " + failures + " failed");
        if (failures > 0) System.exit(1);
        System.out.println("PASS");
    }
}
