package org.midibottleneck.player;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.Random;

/**
 * Plain-Java test of the player side of the BASSMIDI Synth companion's status channel: the parser (good message,
 * bad checksum, truncated, unknown version, other people's System Exclusive), messages cut into pieces, the counters and the
 * 2 s silence rule ({@link CompanionStatusState}), the tiles ({@link CompanionStatsText}: no invented numbers, one sentence
 * instead of tiles when nothing is fresh) and the BUSY hold ({@link BusyHold}) with a fake clock and a fake native gate.
 * The messages are made by the companion's REAL encoder (compiled from v2/android/companion-bass), so the copy of the parser
 * in the player cannot drift from it unnoticed.
 *
 * Arguments: routed_output.h, route_jni.cpp, RouteNative.java, the player source folder.
 */
public final class CompanionStatusHostTest {
    private static int failures, checks;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    private static org.midibottleneck.bassynth.CompanionStatus sample() {
        org.midibottleneck.bassynth.CompanionStatus s = new org.midibottleneck.bassynth.CompanionStatus();
        s.seq = 17; s.policy = CompanionStatus.POLICY_DROP_OLDEST_NOTES; s.flags = 1 | 2 | 8;
        s.queueDepth = 1234; s.queueLimit = 4096; s.queueAgeMs = 87; s.queuePeak = 2001;
        s.accepted = 3_600_016L; s.dropped = 12_345; s.blockedMs = 4_567; s.refused = 8; s.lostNoteOffs = 3;
        s.delayTenthMs = 415; s.late = 99; s.maxLateTenthMs = 1234;
        s.cpuTenthPct = 321; s.renderTenthPct = 206; s.voices = 321; s.voiceLimit = 1000; s.asyncBacklog = 5; s.outputGaps = 2;
        return s;
    }

    private static byte[] sampleBytes() { return sample().encode(false); }   // the version-1 message (75 bytes)

    /** A version-1 message with the given byte changed and the checksum recomputed (so only the change matters). */
    private static byte[] withChecksum(byte[] m) {
        int sum = 0;
        for (int i = 7; i < m.length - 2; i++) sum += m[i];
        m[m.length - 2] = (byte) (sum & 0x7F);
        return m;
    }

    // ------------------------------------------------------------------------------------------------ the parser

    private static void parser() {
        byte[] m = sampleBytes();
        check(m.length == 75 && CompanionStatus.LENGTH == 75, "a version-1 message is 75 bytes");
        check(CompanionStatus.check(m, 0, m.length) == CompanionStatus.OK, "a good message passes the check");
        CompanionStatus s = CompanionStatus.parse(m, 0, m.length);
        check(s != null, "a good message parses");
        if (s != null) {
            org.midibottleneck.bassynth.CompanionStatus e = sample();
            check(s.seq == e.seq && s.policy == e.policy && s.flags == e.flags, "seq, policy, flags");
            check(s.queueDepth == e.queueDepth && s.queueLimit == e.queueLimit && s.queueAgeMs == e.queueAgeMs && s.queuePeak == e.queuePeak, "queue fields");
            check(s.accepted == e.accepted && s.dropped == e.dropped && s.blockedMs == e.blockedMs && s.refused == e.refused && s.lostNoteOffs == e.lostNoteOffs, "counters");
            check(s.delayTenthMs == e.delayTenthMs && s.late == e.late && s.maxLateTenthMs == e.maxLateTenthMs, "timing fields");
            check(s.cpuTenthPct == e.cpuTenthPct && s.renderTenthPct == e.renderTenthPct && s.voices == e.voices && s.voiceLimit == e.voiceLimit
                    && s.asyncBacklog == e.asyncBacklog && s.outputGaps == e.outputGaps, "load, voices, backlog, gaps");
            check(s.busy() && s.version == 1, "BUSY flag and version 1");
        }
        // inside a bigger buffer (offset)
        byte[] big = new byte[200];
        System.arraycopy(m, 0, big, 31, m.length);
        check(CompanionStatus.parse(big, 31, m.length) != null, "parses at an offset in a bigger buffer");
        // all values at their limits (saturated) still round trip
        org.midibottleneck.bassynth.CompanionStatus max = new org.midibottleneck.bassynth.CompanionStatus();
        max.accepted = Long.MAX_VALUE; max.outputGaps = Long.MAX_VALUE; max.queueDepth = -5;
        byte[] mm = max.encode(false);
        CompanionStatus ms = CompanionStatus.parse(mm, 0, mm.length);
        check(ms != null && ms.accepted == (1L << 35) - 1 && ms.outputGaps == (1L << 28) - 1 && ms.queueDepth == 0, "saturated values come back as sent");

        // bad checksum
        byte[] bad = sampleBytes();
        bad[20] = (byte) ((bad[20] + 1) & 0x7F);
        check(CompanionStatus.check(bad, 0, bad.length) == CompanionStatus.BAD_CHECKSUM && CompanionStatus.parse(bad, 0, bad.length) == null, "a changed payload byte: bad checksum, refused");
        byte[] bad2 = sampleBytes();
        bad2[bad2.length - 2] = (byte) ((bad2[bad2.length - 2] + 1) & 0x7F);
        check(CompanionStatus.parse(bad2, 0, bad2.length) == null, "a changed checksum byte: refused");
        // a byte with the high bit in the payload is a framing error
        byte[] hi = sampleBytes();
        hi[30] = (byte) 0x90;
        check(CompanionStatus.check(hi, 0, hi.length) == CompanionStatus.BAD_FRAMING, "a payload byte with the high bit: framing error");

        // truncated
        check(CompanionStatus.check(m, 0, 74) == CompanionStatus.TRUNCATED && CompanionStatus.parse(m, 0, 74) == null, "74 bytes: truncated");
        check(CompanionStatus.check(m, 0, 10) == CompanionStatus.TRUNCATED, "10 bytes with our signature: truncated");
        check(CompanionStatus.check(m, 0, 6) == CompanionStatus.TRUNCATED, "signature only: truncated");
        byte[] noEnd = sampleBytes();
        noEnd[74] = 0x00;
        check(CompanionStatus.parse(noEnd, 0, noEnd.length) == null, "no F7 at the end: refused");
        check(CompanionStatus.parse(m, 0, 0) == null && CompanionStatus.parse(null, 0, 75) == null, "empty and null: refused");
        check(CompanionStatus.parse(m, 5, 75) == null && CompanionStatus.parse(m, -1, 75) == null, "a window that leaves the buffer: refused");

        // unknown version
        byte[] v0 = sampleBytes();
        v0[6] = 0;
        check(CompanionStatus.check(v0, 0, v0.length) == CompanionStatus.BAD_VERSION && CompanionStatus.parse(v0, 0, v0.length) == null, "version 0: refused as a bad version");
        byte[] vHi = sampleBytes();
        vHi[6] = (byte) 0x85;
        check(CompanionStatus.parse(vHi, 0, vHi.length) == null, "version byte with the high bit: refused");
        // a later version only appends fields before the checksum: it is read as version 1 (documented rule)
        byte[] v2 = new byte[m.length + 3];
        System.arraycopy(m, 0, v2, 0, m.length - 2);
        v2[6] = 2;
        v2[m.length - 2] = 5; v2[m.length - 1] = 6; v2[m.length] = 7;
        v2[v2.length - 1] = (byte) 0xF7;
        withChecksum(v2);
        CompanionStatus s2 = CompanionStatus.parse(v2, 0, v2.length);
        check(s2 != null && s2.version == 2 && s2.queueDepth == sample().queueDepth && s2.outputGaps == sample().outputGaps, "version 2 with appended fields: the version-1 fields are read");

        // other people's System Exclusive messages are not ours and not damage
        byte[] other = { (byte) 0xF0, 0x43, 0x10, 0x4C, 0x00, 0x00, 0x7E, 0x00, (byte) 0xF7 };
        check(CompanionStatus.check(other, 0, other.length) == CompanionStatus.NOT_OURS && CompanionStatus.parse(other, 0, other.length) == null, "a foreign SysEx: not ours");
        check(!CompanionStatus.isStatus(other, 0, other.length) && CompanionStatus.isStatus(m, 0, m.length), "isStatus tells ours from foreign");

        // fuzz: random garbage and random single-byte damage never throws, and a damaged message is never accepted with other numbers
        Random r = new Random(14);
        int accepted = 0;
        for (int i = 0; i < 20000; i++) {
            byte[] g = sampleBytes();
            int pos = 7 + r.nextInt(66);
            int was = g[pos];
            int now;
            do { now = r.nextInt(128); } while (now == was);
            g[pos] = (byte) now;   // one payload byte changed: the checksum (sum mod 128) always catches a single change
            if (CompanionStatus.parse(g, 0, g.length) != null) accepted++;
            byte[] junk = new byte[r.nextInt(120)];
            r.nextBytes(junk);
            try { CompanionStatus.parse(junk, 0, junk.length); } catch (RuntimeException e) { check(false, "parse threw on garbage: " + e); }
        }
        check(accepted == 0, "no single-byte damage is accepted (" + accepted + " were)");
    }

    // ------------------------------------------------------------------------------------------------ the stream

    private static final class Collector implements CompanionStatusStream.Sink {
        final List<byte[]> got = new ArrayList<byte[]>();
        @Override public void message(byte[] data, int length) { got.add(java.util.Arrays.copyOf(data, length)); }
    }

    private static void stream() {
        byte[] m = sampleBytes();
        // whole
        Collector c = new Collector();
        CompanionStatusStream st = new CompanionStatusStream(c);
        st.feed(m, 0, m.length);
        check(c.got.size() == 1 && java.util.Arrays.equals(c.got.get(0), m), "a whole message comes out once, unchanged");
        // cut at every position in two pieces
        boolean allOk = true;
        for (int cut = 1; cut < m.length; cut++) {
            Collector k = new Collector();
            CompanionStatusStream s = new CompanionStatusStream(k);
            s.feed(m, 0, cut);
            s.feed(m, cut, m.length - cut);
            if (k.got.size() != 1 || !java.util.Arrays.equals(k.got.get(0), m)) allOk = false;
        }
        check(allOk, "cut in two anywhere: still one whole message");
        // one byte at a time, with real-time bytes in between, junk before, two messages
        Collector k = new Collector();
        CompanionStatusStream s = new CompanionStatusStream(k);
        byte[] junk = { 0x20, 0x30, (byte) 0x90, 0x3C, 0x40, (byte) 0xF8 };
        s.feed(junk, 0, junk.length);
        for (int rep = 0; rep < 2; rep++)
            for (byte b : m) { s.feed(new byte[] { b }, 0, 1); s.feed(new byte[] { (byte) 0xFE }, 0, 1); }
        check(k.got.size() == 2 && java.util.Arrays.equals(k.got.get(0), m) && java.util.Arrays.equals(k.got.get(1), m) && s.discarded() == 0,
            "byte by byte with real-time bytes and junk: two messages, nothing discarded");
        // a message cut short by a note-on, then a good one
        Collector k2 = new Collector();
        CompanionStatusStream s2 = new CompanionStatusStream(k2);
        s2.feed(m, 0, 40);
        s2.feed(new byte[] { (byte) 0x90, 0x3C, 0x40 }, 0, 3);
        s2.feed(m, 0, m.length);
        check(k2.got.size() == 1 && s2.discarded() == 1, "a message cut by another status byte is thrown away and counted; the next is fine");
        // a new F0 before the F7
        Collector k3 = new Collector();
        CompanionStatusStream s3 = new CompanionStatusStream(k3);
        s3.feed(m, 0, 30);
        s3.feed(m, 0, m.length);
        check(k3.got.size() == 1 && s3.discarded() == 1, "a new F0 inside a message: the old part is discarded");
        // too long
        Collector k4 = new Collector();
        CompanionStatusStream s4 = new CompanionStatusStream(k4);
        byte[] long1 = new byte[CompanionStatusStream.MAX + 50];
        long1[0] = (byte) 0xF0;
        s4.feed(long1, 0, long1.length);
        check(k4.got.isEmpty() && s4.discarded() >= 1, "a runaway message is discarded, not buffered without end");
        s4.feed(m, 0, m.length);
        check(k4.got.size() == 1, "and the next good message still comes out");
        // reset forgets half a message
        Collector k5 = new Collector();
        CompanionStatusStream s5 = new CompanionStatusStream(k5);
        s5.feed(m, 0, 50);
        s5.reset();
        s5.feed(m, 50, m.length - 50);
        check(k5.got.isEmpty(), "after reset the rest of a message is not taken for a message");
    }

    // ------------------------------------------------------------------------------------------------ state and the 2 s rule

    private static void state() {
        CompanionStatusState st = new CompanionStatusState();
        byte[] m = sampleBytes();
        check(st.fresh(0) == null && !st.snapshot(0).fresh && st.snapshot(0).status == null, "nothing yet: nothing fresh");
        check(st.offer(m, m.length, 1000) == CompanionStatus.OK, "a good message is taken");
        check(st.fresh(1000) != null && st.fresh(3000) != null, "fresh up to 2000 ms after it arrived");
        check(st.fresh(3001) == null && !st.snapshot(3001).fresh, "after 2000 ms: not fresh");
        check(st.snapshot(3001).status != null && st.snapshot(3001).ageMs == 2001, "the old message is still known (for the sentence), with its age");

        byte[] bad = sampleBytes(); bad[25] = (byte) ((bad[25] + 3) & 0x7F);
        byte[] v0 = sampleBytes(); v0[6] = 0;
        byte[] cut = java.util.Arrays.copyOf(sampleBytes(), 60);
        byte[] foreign = { (byte) 0xF0, 0x43, 0x10, (byte) 0xF7 };
        st.offer(bad, bad.length, 1100);
        st.offer(v0, v0.length, 1200);
        st.offer(cut, cut.length, 1300);
        st.offer(foreign, foreign.length, 1400);
        CompanionStatusState.Snapshot sn = st.snapshot(1500);
        check(sn.good == 1 && sn.badChecksum == 1 && sn.badVersion == 1 && sn.truncated == 1 && sn.damaged() == 3, "good 1, bad checksum 1, bad version 1, truncated 1; the foreign one is not counted");
        check(st.fresh(1500) != null && st.snapshot(1500).ageMs == 500, "damaged messages do not refresh the status");

        // the change stamp moves with every message that counts, and with going stale, and with nothing else
        CompanionStatusState stampSt = new CompanionStatusState();
        byte[] stampMsg = sampleBytes();
        long stampA = stampSt.stamp(100);
        check(stampSt.stamp(150) == stampA, "REFRESH4: no message, no change of the stamp");
        stampSt.offer(foreign, foreign.length, 200);
        check(stampSt.stamp(200) == stampA, "REFRESH4: another maker's message does not change the stamp");
        stampSt.offer(stampMsg, stampMsg.length, 300);
        long stampB = stampSt.stamp(300);
        check(stampB != stampA && stampSt.stamp(900) == stampB, "REFRESH4: a good message changes the stamp, time passing while fresh does not");
        stampSt.offer(bad, bad.length, 1000);
        long stampC = stampSt.stamp(1000);
        check(stampC != stampB, "REFRESH4: a refused message changes the stamp (the damaged count is shown)");
        check(stampSt.stamp(2400) != stampC, "REFRESH4: the stamp changes when the status goes stale");
        stampSt.setLink(CompanionStatusState.LINK_OPEN);
        long stampD = stampSt.stamp(2400);
        stampSt.setLink(CompanionStatusState.LINK_OPEN);
        check(stampSt.stamp(2400) == stampD, "REFRESH4: the same link state again does not change the stamp");

        // sequence gaps, worst lateness, most waiting
        CompanionStatusState s2 = new CompanionStatusState();
        org.midibottleneck.bassynth.CompanionStatus e = sample();
        e.seq = 126; e.maxLateTenthMs = 50; e.queuePeak = 10; e.queueDepth = 4;
        s2.offer(e.encode(false), 75, 0);
        e.seq = 127; e.maxLateTenthMs = 900; e.queuePeak = 700;
        s2.offer(e.encode(false), 75, 250);
        e.seq = 0; e.maxLateTenthMs = 20; e.queuePeak = 5;       // wraps 127 -> 0: no gap
        s2.offer(e.encode(false), 75, 500);
        check(s2.snapshot(500).seqGaps == 0, "127 -> 0 is not a gap");
        e.seq = 3;
        s2.offer(e.encode(false), 75, 750);
        check(s2.snapshot(750).seqGaps == 1, "0 -> 3: a gap (lost status messages)");
        check(s2.snapshot(750).worstLateTenthMs == 900 && s2.snapshot(750).mostWaiting == 700, "worst lateness and most waiting are kept over the session");
        s2.clear();
        check(s2.snapshot(800).status == null && s2.snapshot(800).good == 0 && s2.snapshot(800).worstLateTenthMs == 0, "clear forgets everything");
    }

    // ------------------------------------------------------------------------------------------------ tiles

    private static String find(SynthStatsText.Model m, String caption) {
        for (SynthStatsText.Group g : m.groups) for (SynthStatsText.Tile t : g.tiles) if (t.caption.equals(caption)) return t.value;
        return null;
    }

    private static boolean problem(SynthStatsText.Model m, String caption) {
        for (SynthStatsText.Group g : m.groups) for (SynthStatsText.Tile t : g.tiles) if (t.caption.equals(caption)) return t.problem;
        return false;
    }

    private static String flat(SynthStatsText.Model m) {
        StringBuilder b = new StringBuilder();
        if (m.message != null) b.append(m.message).append('\n');
        for (SynthStatsText.Group g : m.groups) { b.append(g.title).append('\n'); for (SynthStatsText.Tile t : g.tiles) b.append(t.caption).append('=').append(t.value).append('\n'); }
        return b.toString();
    }

    private static void tiles() {
        CompanionStatusState st = new CompanionStatusState();
        st.setLink(CompanionStatusState.LINK_OPEN);
        byte[] m = sampleBytes();
        st.offer(m, m.length, 10_000);
        SynthStatsText.Model model = CompanionStatsText.model(st.snapshot(10_500), false, 1500);
        check(model.message == null && model.groups.size() == 3, "a fresh status: three groups of tiles, no message");
        int n = 0;
        for (SynthStatsText.Group g : model.groups) n += g.tiles.size();
        check(n == 12, "twelve tiles (Held by send limit is left out without a counter): " + n);
        check("1,234\nof 4,096 (busy)".equals(find(model, "In the synth")) && problem(model, "In the synth"), "queue: depth of limit, busy marked as a problem");
        check("41.5 ms".equals(find(model, "Delay")), "delay 41.5 ms: " + find(model, "Delay"));
        check("99\nworst 123.4 ms".equals(find(model, "Late messages")) && problem(model, "Late messages"), "late 99, worst 123.4 ms: " + find(model, "Late messages"));
        check("20.6 %".equals(find(model, "Render time")), "render load 20.6 %");
        check("321\nof 1,000".equals(find(model, "Voices")), "voices 321 of 1,000");
        check("4,567 ms".equals(find(model, "Blocked by the synth")), "blocked by the synth 4,567 ms (the companion's own count; P19-W9 name, as on the synth tab)");
        check(find(model, "Held by send limit") == null, "without the player's held figures there is no send-limit tile");
        check("1,500 ms".equals(find(model, "Held by busy synth")) && !problem(model, "Held by busy synth"), "held by busy synth 1,500 ms (a response, not a problem)");
        check("12,345".equals(find(model, "Not played")) && problem(model, "Not played"), "dropped 12,345, highlighted");
        check("8".equals(find(model, "Refused")) && "3".equals(find(model, "Lost note-offs")) && "2".equals(find(model, "Sound gaps")), "refused, lost note-offs, audio gaps");
        check("1".equals(find(model, "Status messages")) && !problem(model, "Status messages"), "one good status message, none damaged");
        check(find(model, "Held by busy synth") != null && CompanionStatsText.model(st.snapshot(10_500), true, 0).groups.get(1).tiles.get(0).value.equals("holding now"), "holding now is said while a hold runs");
        check(find(CompanionStatsText.model(st.snapshot(10_500), true, -1), "Held by busy synth") == null && "4,567 ms".equals(find(CompanionStatsText.model(st.snapshot(10_500), false, -1), "Blocked by the synth")), "a hold counter that is not available has no tile; the others stay");
        final SynthStatsText.Model heldModel = CompanionStatsText.model(st.snapshot(10_500), false, 0, HeldFigures.from(new long[] { 0, 0, 0, 0, 0, 0, 500, 0 }, new long[] { 0, 0, 0 }, null, null, false));
        check("never".equals(find(heldModel, "Held by send limit")) && "never".equals(find(heldModel, "Held by busy synth")), "with counters both tiles are shown, never at first");
        String text = flat(model);
        check(!text.contains("NaN") && !text.contains("Infinity") && !java.util.regex.Pattern.compile("\\d+\\.\\d{2,}\\s?%").matcher(text).find(), "no NaN, no more than one decimal in a percentage");

        // a quiet synth: zeros are shown quietly, nothing is flagged
        org.midibottleneck.bassynth.CompanionStatus q = new org.midibottleneck.bassynth.CompanionStatus();
        q.flags = 8; q.queueLimit = 4096; q.voiceLimit = 1000;
        CompanionStatusState quiet = new CompanionStatusState();
        quiet.offer(q.encode(false), 75, 0);
        SynthStatsText.Model qm = CompanionStatsText.model(quiet.snapshot(100), false, 0);
        boolean anyProblem = false;
        for (SynthStatsText.Group g : qm.groups) for (SynthStatsText.Tile t : g.tiles) anyProblem |= t.problem;
        check(!anyProblem && "none yet".equals(find(qm, "Delay")) && "0\nof 4,096".equals(find(qm, "In the synth")) && "0".equals(find(qm, "Late messages")),
            "a quiet synth: no problems, delay 'none yet' (nothing measured), late 0");

        // damaged status messages are shown
        byte[] bad = sampleBytes(); bad[22] = (byte) ((bad[22] + 1) & 0x7F);
        st.offer(bad, bad.length, 10_600);
        SynthStatsText.Model dm = CompanionStatsText.model(st.snapshot(10_700), false, 0);
        check("1, 1 damaged".equals(find(dm, "Status messages")) && problem(dm, "Status messages"), "a damaged message is counted on the screen: " + find(dm, "Status messages"));

        // nothing fresh: one sentence, no tiles, no numbers
        SynthStatsText.Model stale = CompanionStatsText.model(st.snapshot(13_000), false, 0);
        check(stale.message != null && stale.groups.isEmpty() && stale.message.startsWith("No status from the synth."), "after 2 s of silence: the sentence only, no tiles: " + stale.message);
        check(stale.message.contains("3 s ago"), "the sentence says how long ago the last one arrived: " + stale.message);
        check(!stale.message.matches(".*\\d{3,}.*"), "and shows none of the old numbers");
        SynthStatsText.Model never = CompanionStatsText.model(new CompanionStatusState().snapshot(0), false, 0);
        check(never.message != null && never.groups.isEmpty(), "never any: the sentence only");
        CompanionStatusState link = new CompanionStatusState();
        link.setLink(CompanionStatusState.LINK_NO_PORT);
        check(CompanionStatsText.model(link.snapshot(0), false, 0).message.contains("no status port"), "an older synth build without the port: said plainly");
        link.setLink(CompanionStatusState.LINK_OPENING);
        check(CompanionStatsText.model(link.snapshot(0), false, 0).message.contains("Opening"), "while opening: said");
        link.setLink(CompanionStatusState.LINK_FAILED);
        check(CompanionStatsText.model(link.snapshot(0), false, 0).message.contains("could not be opened"), "a failed open: said");
        check(CompanionStatsText.model(null, false, 0).message != null, "no state at all: the sentence");
    }

    // ------------------------------------------------------------------------------------------------ BUSY hold with a fake clock

    /** A stand-in for the native gate: remembers the deadline against the fake clock, like busy_hold.h. */
    private static final class FakeGate implements BusyHold.Gate {
        long now;
        long until;                       // 0 = no hold
        final List<Long> calls = new ArrayList<Long>();
        @Override public void holdFor(long ms) { calls.add(ms); until = ms <= 0 ? 0 : now + ms; }
        /** True when the native output may send at the fake time. */
        boolean mayEvaluate() { return until <= 0 || now >= until; }
    }

    private static void busy() {
        // a BUSY flag the companion has not cleared (it re-checks only on the next message, and a holding player sends none)
        // with nothing waiting must not hold the player
        {
            CompanionStatus st = new CompanionStatus();
            st.flags = CompanionStatus.FLAG_BUSY; st.queueLimit = 4096; st.queueDepth = 3000;
            check(st.busy() && st.busyFlag() && !st.drained(), "busy with the queue at 73 %: busy");
            st.queueDepth = 1024;
            check(!st.busy() && st.busyFlag() && st.drained(), "BUSY flag with the queue at a quarter: not busy (stale flag)");
            st.queueDepth = 0; st.hasV3 = true; st.evSize = 4096; st.evFill = 3000;
            check(st.busy(), "the event buffer still more than a quarter full: busy");
            st.evFill = 100;
            check(!st.busy(), "queue and event buffer both low: not busy, so BusyHold releases at once");
        }
        FakeGate g = new FakeGate();
        BusyHold h = new BusyHold(g);
        // quiet synth: nothing is held
        for (long t = 0; t <= 1000; t += 250) { g.now = t; h.onStatus(false, t); }
        check(g.calls.isEmpty() && !h.holding(1000), "no BUSY: no hold, the gate is never touched");

        // BUSY begins an episode: one hold of 2000 ms
        g.now = 1250; h.onStatus(true, 1250);
        check(g.calls.size() == 1 && g.calls.get(0) == 2000L && h.holding(1250) && !g.mayEvaluate(), "BUSY: hold for 2000 ms from now, sending is held");
        for (long t = 1500; t < 3250; t += 250) { g.now = t; h.onStatus(true, t); h.tick(t); }
        check(g.calls.size() == 1, "BUSY again and again: the deadline is not moved (one hold only)");
        check(h.holding(3249) && !h.holding(3250), "the hold lasts exactly 2000 ms from the first BUSY");
        g.now = 3250; h.tick(3250);
        check(g.mayEvaluate() && h.timeouts() == 1, "after 2000 ms sending goes on although BUSY is still reported; counted as a timeout");
        for (long t = 3500; t < 6000; t += 250) { g.now = t; h.onStatus(true, t); h.tick(t); }
        check(g.calls.size() == 1 && g.mayEvaluate() && h.episodes() == 1, "a synth that stays BUSY holds the player once, not again");
        // BUSY clears: the next BUSY holds again
        g.now = 6000; h.onStatus(false, 6000);
        check(g.calls.size() == 2 && g.calls.get(1) == 0L && g.mayEvaluate(), "BUSY cleared: release (0) sent");
        g.now = 6250; h.onStatus(true, 6250);
        check(g.calls.size() == 3 && g.calls.get(2) == 2000L && h.episodes() == 2 && !g.mayEvaluate(), "a new BUSY after it cleared holds again");

        // BUSY clears early: hold ends at once
        FakeGate g2 = new FakeGate();
        BusyHold h2 = new BusyHold(g2);
        g2.now = 0; h2.onStatus(true, 0);
        g2.now = 400; h2.onStatus(false, 400);
        check(g2.mayEvaluate() && !h2.holding(400) && g2.calls.size() == 2 && g2.calls.get(1) == 0L, "BUSY cleared after 400 ms: the hold ends at once");

        // silence: BUSY seen once, then no message at all
        FakeGate g3 = new FakeGate();
        BusyHold h3 = new BusyHold(g3);
        g3.now = 0; h3.onStatus(true, 0);
        g3.now = 1900; h3.tick(1900);
        check(!g3.mayEvaluate() || g3.until == 2000, "1.9 s without a message: the deadline still stands (it is 2 s anyway)");
        check(!h3.holding(2001), "holding() is false after 2 s of silence");
        g3.now = 2001; h3.tick(2001);
        check(g3.calls.get(g3.calls.size() - 1) == 0L && g3.mayEvaluate(), "2 s of silence: a BUSY flag that is not refreshed is treated as cleared");
        g3.now = 2100; h3.onStatus(true, 2100);
        check(h3.holding(2100) && !g3.mayEvaluate(), "a message that arrives later with BUSY starts a new episode");
        // silence earlier than the 2 s hold: statuses at 0 and 300, then none
        FakeGate g4 = new FakeGate();
        BusyHold h4 = new BusyHold(g4);
        g4.now = 0; h4.onStatus(true, 0);
        g4.now = 300; h4.onStatus(true, 300);
        g4.now = 2301; h4.tick(2301);
        check(g4.mayEvaluate(), "status stopped at 300 ms: released by 2301 ms");

        // release (Stop, Pause, output changed)
        FakeGate g5 = new FakeGate();
        BusyHold h5 = new BusyHold(g5);
        g5.now = 0; h5.onStatus(true, 0);
        g5.now = 100; h5.release();
        check(g5.mayEvaluate() && !h5.holding(100), "release ends the hold at once");
        g5.now = 200; h5.onStatus(true, 200);
        check(h5.holding(200), "BUSY after a release starts a new episode");

        // a sender simulated against the fake gate: an event is due every 10 ms for 20 s, the synth says BUSY half of the time
        FakeGate g6 = new FakeGate();
        BusyHold h6 = new BusyHold(g6);
        long sent = 0, held = 0;
        for (long t = 0; t < 20_000; t += 10) {
            g6.now = t;
            if (t % 250 == 0) {
                boolean busyNow = (t / 4000) % 2 == 0;      // BUSY for 4 s, clear for 4 s
                h6.onStatus(busyNow, t);
            }
            h6.tick(t);
            if (g6.mayEvaluate()) sent++; else held++;
        }
        check(held <= 3 * 200 + 3 && held >= 3 * 190 && sent + held == 2000, "3 BUSY periods of 4 s: each holds 2 s at most, never more (held " + held * 10 + " ms)");
        // BUSY for ever: at most one 2 s hold in the whole run
        FakeGate g7 = new FakeGate();
        BusyHold h7 = new BusyHold(g7);
        long heldForever = 0;
        for (long t = 0; t < 60_000; t += 10) {
            g7.now = t;
            if (t % 250 == 0) h7.onStatus(true, t);
            h7.tick(t);
            if (!g7.mayEvaluate()) heldForever += 10;
        }
        check(heldForever <= 2000 && heldForever >= 1900, "BUSY for a whole minute: the player is held for 2 s once (" + heldForever + " ms)");
    }

    // ------------------------------------------------------------------------------------------------ wiring (source checks)

    private static String read(String path) throws Exception { return new String(Files.readAllBytes(new File(path).toPath()), StandardCharsets.UTF_8); }

    private static void wiring(String routed, String jni, String routeNative, String playerDir) throws Exception {
        String r = read(routed);
        check(r.contains("BusyHold::get().wait()") && r.indexOf("BusyHold::get().wait()") < r.indexOf("o->begin_send_batch()"),
            "the native output waits for the hold BEFORE it takes its own guard (begin_send_batch)");
        String j = read(jni), n = read(routeNative);
        for (String name : new String[] { "nativeHoldSends", "nativeHoldStats" }) {
            check(j.contains("Java_org_midibottleneck_core_route_RouteNative_" + name) && n.contains("native") && n.contains(name), name + " exists on the Java and the native side");
        }
        String reader = read(playerDir + File.separator + "CompanionStatusReader.java");
        check(reader.contains("MidiInPrep") && reader.contains("prep.prepare") && reader.contains("prep.take"), "the status port is opened through MidiInPrep (off the UI thread, 3 s limit)");
        check(reader.contains("SERVICE_INFO_KEY") && reader.contains("PACKAGE.equals(service.packageName)") && reader.contains("TYPE_VIRTUAL"), "the device is found by identity (the service package, else the declared manufacturer and product of a virtual device), not by position");
        check(!reader.contains("getDevices()[") && !reader.contains("getDevices().get(0)"), "no device is taken by list position");
        // the GPL player never links BASS
        File[] files = new File(playerDir).listFiles();
        boolean bass = false;
        if (files != null) for (File f : files) if (f.getName().endsWith(".java") && read(f.getPath()).toLowerCase().contains("com.un4seen")) bass = true;
        check(!bass, "no player class imports BASS (com.un4seen)");
        String host = read(playerDir + File.separator + "PlayerHost.java");
        check(host.contains("releaseHold()") && host.indexOf("releaseHold()", host.indexOf("void stop()")) > 0, "Stop ends a hold before it asks the core to stop");
    }

    // ------------------------------------------------------------------------------------------------ version 2

    private static org.midibottleneck.bassynth.CompanionStatus v2Sample() {
        org.midibottleneck.bassynth.CompanionStatus s = sample();
        s.flags = 1 | 2 | 8 | 32;   // busy, async, running, fonts ready
        s.flags2 = 1 | 4 | 16 | 32;
        s.fontsEnabled = 2; s.fontsLoaded = 2; s.fontsFailed = 0; s.fontLoadMs = 8123; s.readyCount = 5; s.bootId = 4242;
        s.sampleRate = 22050; s.bufferMs = 40; s.blockFrames = 128; s.deviceLatencyMs = 31; s.fixedDelayTenthMs = 733;
        s.renderAvgTenthPct = 84; s.renderPeakTenthPct = 412; s.slowBlocks = 3; s.renderAheadTenthMs = 480; s.renderTargetTenthMs = 640;
        s.samplesLoading = 12; s.levelRmsTenthPct = 100; s.peakTenthPct = 2000; s.peakOutTenthPct = 1000; s.clippedBlocks = 6;
        s.limiterTenthDb = 62; s.stateRestored = 33; s.volumePct = 150; s.errorCode = 0; s.bassError = 0;
        return s;
    }

    /** The message an older (version 2) companion sends. */
    private static byte[] v2Bytes(org.midibottleneck.bassynth.CompanionStatus s) { return s.encode(2); }

    private static void version2(String playerDir) throws Exception {
        org.midibottleneck.bassynth.CompanionStatus e = v2Sample();
        byte[] m = v2Bytes(e);
        check(m.length == 75 + CompanionStatus.V2_FIXED && CompanionStatus.check(m, 0, m.length) == CompanionStatus.OK, "a version-2 message is 75 + 59 bytes and passes the check");
        CompanionStatus s = CompanionStatus.parse(m, 0, m.length);
        check(s != null && s.hasV2 && s.version == 2, "parsed as version 2");
        if (s == null) return;
        check(s.flags2 == e.flags2 && s.fontsEnabled == 2 && s.fontsLoaded == 2 && s.fontLoadMs == 8123 && s.readyCount == 5 && s.bootId == 4242, "fonts, ready counter, boot number");
        check(s.sampleRate == 22050 && s.bufferMs == 40 && s.blockFrames == 128 && s.deviceLatencyMs == 31 && s.fixedDelayTenthMs == 733, "rate, buffer, block, latency, fixed delay");
        check(s.renderAvgTenthPct == 84 && s.renderPeakTenthPct == 412 && s.slowBlocks == 3 && s.renderAheadTenthMs == 480 && s.renderTargetTenthMs == 640 && s.samplesLoading == 12, "render time, buffer fill, samples");
        check(s.levelRmsTenthPct == 100 && s.peakTenthPct == 2000 && s.peakOutTenthPct == 1000 && s.clippedBlocks == 6 && s.limiterTenthDb == 62, "level, peak, clipped, limiter");
        check(s.stateRestored == 33 && s.volumePct == 150 && s.errorCode == 0, "state restored, volume, no error");
        check(s.queueDepth == e.queueDepth && s.voices == e.voices && s.outputGaps == e.outputGaps, "the version-1 part is intact");
        byte[] bad = m.clone(); bad[90] ^= 1;
        check(CompanionStatus.parse(bad, 0, bad.length) == null && CompanionStatus.check(bad, 0, bad.length) == CompanionStatus.BAD_CHECKSUM, "damage in the version-2 block: bad checksum");
        CompanionStatus old = CompanionStatus.parse(sampleBytes(), 0, 75);
        check(old != null && !old.hasV2 && old.fontsEnabled == 0 && old.errorText.isEmpty(), "an older companion (version 1): version-2 fields stay empty, hasV2 false");

        // the ready event
        CompanionStatusState st = new CompanionStatusState();
        final int[] heard = { 0 };
        st.setListener(new CompanionStatusState.Listener() { @Override public void ready() { heard[0]++; } });
        st.setLink(CompanionStatusState.LINK_OPEN);
        st.offer(m, m.length, 0);
        check(st.snapshot(10).readyEvents == 1 && heard[0] == 1, "the first message of a synth that is already ready is a ready event (the player has just connected)");
        e.seq++;
        st.offer(v2Bytes(e), v2Bytes(e).length, 250);
        check(st.snapshot(260).readyEvents == 1 && heard[0] == 1, "the same ready counter again: no new event");
        e.seq++; e.readyCount = 6;
        st.offer(v2Bytes(e), v2Bytes(e).length, 500);
        check(st.snapshot(510).readyEvents == 2 && heard[0] == 2, "a changed ready counter (a soundfont load finished): event");
        e.seq++; e.flags = 1 | 2 | 8 | 16; e.fontsLoaded = 1;   // loading again
        st.offer(v2Bytes(e), v2Bytes(e).length, 750);
        check(st.snapshot(760).readyEvents == 2 && CompanionSynthModel.from(st.snapshot(760), false, 0).fontsLoading, "loading is not a ready event, and the model says loading");
        e.seq++; e.bootId = 777;
        st.offer(v2Bytes(e), v2Bytes(e).length, 1000);
        check(st.snapshot(1010).readyEvents == 3 && heard[0] == 3, "a different boot number (the synth restarted): event");
        st.linkReset();
        e.seq = 0; e.flags = 1 | 2 | 8 | 32;
        st.offer(v2Bytes(e), v2Bytes(e).length, 1250);
        check(heard[0] == 4, "after the link was opened again, a ready synth gives an event");
        CompanionStatusState fresh = new CompanionStatusState();
        org.midibottleneck.bassynth.CompanionStatus starting = v2Sample();
        starting.flags = 1 | 4 | 16; starting.readyCount = 0;   // starting, loading, not ready
        fresh.offer(v2Bytes(starting), v2Bytes(starting).length, 0);
        check(fresh.snapshot(10).readyEvents == 0, "a synth that is still loading gives no event yet");
        starting.seq++; starting.flags = 1 | 2 | 8 | 32; starting.readyCount = 1;
        fresh.offer(v2Bytes(starting), v2Bytes(starting).length, 250);
        check(fresh.snapshot(260).readyEvents == 1, "...and one when its load finishes");
        CompanionStatusState oldSynth = new CompanionStatusState();
        oldSynth.offer(sampleBytes(), 75, 0);
        check(oldSynth.snapshot(10).readyEvents == 0, "an older companion never gives a ready event");

        // the model
        CompanionSynthModel md = CompanionSynthModel.from(st.snapshot(1260), false, 700);
        check(md.available && md.extended && md.fontsReady, "model: available, extended, soundfonts ready");
        check(Math.abs(md.renderAvgPercent - 8.4) < 1e-9 && Math.abs(md.renderPeakPercent - 41.2) < 1e-9, "model: render time as a share of the buffer block (8.4 % average, 41.2 % worst)");
        check(md.sampleRate == 22050 && md.bufferMs == 40 && md.blockFrames == 128 && Math.abs(md.fixedDelayMs - 73.3) < 1e-9, "model: output");
        check(Math.abs(md.bufferFillPercent - 75.0) < 1e-9 && Math.abs(md.bufferAheadMs - 48.0) < 1e-9 && Math.abs(md.bufferTargetMs - 64.0) < 1e-9, "model: buffer fill 75 %");
        check(Math.abs(md.peakDb - 6.02) < 0.01 && Math.abs(md.peakOutDb) < 1e-9 && Math.abs(md.levelDb + 20.0) < 1e-9, "model: peak +6.0 dB before the limiter, 0 dB out, level -20 dB");
        check(md.clippedBlocks == 6 && md.limiterOn && !md.limiting && Math.abs(md.limiterReductionDb - 6.2) < 1e-9, "model: clipped blocks and limiter");
        check(md.voices == e.voices && md.queueDepth == e.queueDepth && md.dropped == e.dropped && md.late == e.late && md.outputGaps == 2, "model: voices, queue, dropped, late, gaps");
        check(md.heldMs == 700 && !md.holding && md.stateRestored == 33 && md.volumePercent == 150 && md.volumeBoost && md.foreground && md.effectsOn, "model: player counters and settings");
        check(!md.hasError() && md.errorSentence.isEmpty(), "model: no error");
        org.midibottleneck.bassynth.CompanionStatus bad2 = v2Sample();
        bad2.errorCode = 4; bad2.bassError = 41; bad2.errorText = "The soundfont big.sf2 could not be loaded. Details: BASSMIDI error 41";
        CompanionStatusState es = new CompanionStatusState(); es.offer(v2Bytes(bad2), v2Bytes(bad2).length, 0);
        CompanionSynthModel me = CompanionSynthModel.from(es.snapshot(10), false, 0);
        check(me.hasError() && me.errorSentence.equals("The soundfont big.sf2 could not be loaded.") && me.errorDetails.equals("BASSMIDI error 41") && me.bassError == 41, "model: error sentence first, detail below");
        bad2.errorText = ""; bad2.errorCode = 5;
        CompanionStatusState es2 = new CompanionStatusState(); es2.offer(v2Bytes(bad2), v2Bytes(bad2).length, 0);
        check(CompanionSynthModel.from(es2.snapshot(10), false, 0).errorSentence.contains("no soundfont"), "model: a plain default sentence when the synth sent no text");
        CompanionSynthModel old1 = CompanionSynthModel.from(oldSynth.snapshot(10), false, 0);
        check(old1.available && !old1.extended && old1.renderAvgPercent == 0 && old1.voices == e.voices && !old1.hasError(), "model: an older companion: version-1 figures only, extended false");
        CompanionSynthModel stale = CompanionSynthModel.from(st.snapshot(1250 + 5000), false, 0);
        check(!stale.available && stale.message.startsWith("No status from the synth.") && stale.voices == 0, "model: a stale status shows nothing but one sentence");
        check(!CompanionSynthModel.from(null, false, 0).available && CompanionSynthModel.from(new CompanionStatusState().snapshot(0), false, 0).message.startsWith("No status"), "model: no snapshot at all");

        // the reader offers the model and the ready listener
        String reader = new String(Files.readAllBytes(new File(playerDir, "CompanionStatusReader.java").toPath()), StandardCharsets.UTF_8);
        String host = new String(Files.readAllBytes(new File(playerDir, "PlayerHost.java").toPath()), StandardCharsets.UTF_8);
        check(host.contains("companion.setReadyListener(") && host.contains("bridge.outputReady()"), "PlayerHost answers the ready event with PlayerBridge.outputReady()");
        check(reader.contains("CompanionSynthModel synthModel()") && reader.contains("void setReadyListener(") && reader.contains("state.linkReset()"), "the reader offers synthModel(), setReadyListener() and re-arms the ready rule when the link is re-opened");
    }

    // ------------------------------------------------------------------------------------------------ version 3

    private static void version3() {
        org.midibottleneck.bassynth.CompanionStatus e = v2Sample();
        e.evSize = 4096; e.evFill = 4096; e.evPeak = 4096; e.evFlags = org.midibottleneck.bassynth.CompanionStatus.EV_WAIT | org.midibottleneck.bassynth.CompanionStatus.EV_AUDIO_THREAD;
        e.evQueued = 5_000_000L; e.evDropped = 17; e.evWaited = 9; e.evWaitTotalMs = 2345; e.evWaitMaxMs = 2000; e.evTimedOut = 1; e.evAborted = 2;
        e.appliedMessages = 5_000_000_000L;
        // the newest message is version 4 (12 bytes after the version-3 block); the player reads it, an older player ignores them
        e.streamCpuTenthPct = 217; e.cpuLimitPct = 60; e.latQueueTenthMs = 90; e.latOutTenthMs = 350; e.latTotalTenthMs = 440; e.liveMarginTenthMs = 80;
        byte[] m4 = e.encode(4);
        CompanionStatus s4 = CompanionStatus.parse(m4, 0, m4.length);
        check(m4.length == 75 + CompanionStatus.V2_FIXED + CompanionStatus.V3_FIXED + CompanionStatus.V4_FIXED && s4 != null && s4.version == 4 && s4.hasV3 && s4.hasV4
            && s4.streamCpuTenthPct == 217 && s4.cpuLimitPct == 60 && s4.latQueueTenthMs == 90 && s4.latOutTenthMs == 350 && s4.latTotalTenthMs == 440
            && s4.liveMarginTenthMs == 80 && s4.appliedMessages == e.appliedMessages, "a version-4 message from the companion's real encoder is read in full");
        // version 5 appends the handled figure; the player reads it, a version-4 message leaves it empty
        e.handledMessages = 7_000_000_000L;
        byte[] m5 = e.encode(5);
        CompanionStatus s5 = CompanionStatus.parse(m5, 0, m5.length);
        check(s5 != null && s5.version == 5 && s5.hasV4 && s5.hasV5 && s5.handledMessages == 7_000_000_000L && s5.appliedMessages == e.appliedMessages && s5.liveMarginTenthMs == 80, "a version-5 message: handled figure read, the rest unchanged");
        check(s4 != null && !s4.hasV5 && s4.handledMessages == 0, "a version-4 message: no handled figure");
        check(s5 != null && s5.gateFigure() == 7_000_000_000L && s4.gateFigure() == s4.appliedMessages, "the send gate follows the handled figure, or applied for an older companion");
        // version 6 appends flags6 and the Wait limit; a version-5 message means the old 500 ms rule
        e.flags6 = 1; e.waitLimitMs = 2500; e.bootId = 7; e.readyCount = 3;
        byte[] m6 = e.encode(6);
        CompanionStatus s6 = CompanionStatus.parse(m6, 0, m6.length);
        check(s6 != null && s6.version == 6 && s6.hasV6 && s6.flags6 == 1 && s6.waitLimitMs == 2500 && s6.gateMaxWaitMs() == 2500 && s6.handledMessages == 7_000_000_000L, "a version-6 message: flags6 and the Wait limit read, handled figure intact");
        check(s6.soundEpoch() == ((7L << 14) | 3), "the sound epoch combines bootId and readyCount");
        // flags6 bits 1 and 2: Keep each audio block on time, and whether the companion reported it
        check(CompanionStatus.F6_KEEP_BLOCK == 2 && CompanionStatus.F6_KEEP_BLOCK_REPORTED == 4 && (s6.flags6 & (CompanionStatus.F6_KEEP_BLOCK | CompanionStatus.F6_KEEP_BLOCK_REPORTED)) == 0, "BASSKEEP: an older flags6 value carries neither keep bit");
        e.flags6 = 1 | 2 | 4;
        byte[] m6k = e.encode(6);
        CompanionStatus s6k = CompanionStatus.parse(m6k, 0, m6k.length);
        check(s6k != null && s6k.flags6 == 7 && (s6k.flags6 & CompanionStatus.F6_KEEP_BLOCK_REPORTED) != 0 && (s6k.flags6 & CompanionStatus.F6_KEEP_BLOCK) != 0, "BASSKEEP: keep-block bits round trip through the status message");
        e.flags6 = 1;
        e.waitLimitMs = 0;
        byte[] m6z = e.encode();
        CompanionStatus s6z = CompanionStatus.parse(m6z, 0, m6z.length);
        check(s6z != null && s6z.hasV6 && s6z.gateMaxWaitMs() == 0, "Wait limit 0 means no limit");
        check(s5 != null && !s5.hasV6 && s5.gateMaxWaitMs() == 500, "a version-5 message: no Wait limit, the gate keeps 500 ms");
        // version 7 appends the finished figure (late messages not subtracted): the gate re-arms against it
        e.finishedMessages = 7_000_000_300L;
        byte[] m7 = e.encode(7);
        CompanionStatus s7 = CompanionStatus.parse(m7, 0, m7.length);
        check(s7 != null && s7.version == 7 && s7.hasV7 && s7.finishedMessages == 7_000_000_300L && s7.gateFigure() == 7_000_000_000L
            && s7.gateArmFigure() == 7_000_000_300L && s7.gateMaxWaitMs() == 0, "a version-7 message: the finished figure is the re-arm base, the gate figure is unchanged");
        check(s6 != null && !s6.hasV7 && s6.gateArmFigure() == s6.gateFigure() && s5.gateArmFigure() == s5.gateFigure() && s4.gateArmFigure() == s4.appliedMessages,
            "an older message (version 4 to 6): the gate re-arms against its gate figure, as before");
        // version 8 appends the gap reasons; an older message reads "not reported"
        e.gapsSlow = 3; e.gapsLittle = 2; e.gapsDry = 1; e.lastGapReason = 2;
        byte[] m8 = e.encode(8);
        e.voiceLimitNow = 33;   // the companion's newest message is version 9; the limit lowered by the automatic voice limit
        byte[] m9 = e.encode();
        CompanionStatus s9 = CompanionStatus.parse(m9, 0, m9.length);
        check(s9 != null && s9.version == 9 && s9.hasV8 && s9.gapsSlow == 3 && s9.lastGapReason == 2 && s9.finishedMessages == 7_000_000_300L,
            "a version-9 message (automatic voice limit figure appended): everything up to version 8 is read as before");
        check(s9 != null && s9.hasV9 && s9.voiceLimitNow == 33, "a version-9 message: the lowered voice limit is read");
        CompanionStatus s8 = CompanionStatus.parse(m8, 0, m8.length);
        check(s8 != null && s8.version == 8 && s8.hasV8 && s8.gapsSlow == 3 && s8.gapsLittle == 2 && s8.gapsDry == 1 && s8.lastGapReason == 2 && s8.finishedMessages == 7_000_000_300L,
            "a version-8 message: the gap reasons are read");
        check(s8 != null && !s8.hasV9 && s8.voiceLimitNow == 0, "a version-8 message: no lowered voice limit");
        check(s7 != null && !s7.hasV8 && s7.gapsSlow == 0 && CompanionStatus.check(m8, 0, m8.length) == CompanionStatus.OK, "a version-7 message: no gap reasons; the version-8 message passes the check");
        check(s4 != null && s4.soundEpoch() == ((s4.bootId << 14) | (s4.readyCount & 0x3FFF)), "a version-4 message has a sound epoch");
        byte[] m = e.encode(3);
        CompanionStatus s3 = CompanionStatus.parse(m, 0, m.length);
        check(s3 != null && s3.hasV3 && !s3.hasV4 && s3.streamCpuTenthPct == 0, "a version-3 message: hasV4 false, the new fields stay empty");
        check(m.length == 75 + CompanionStatus.V2_FIXED + CompanionStatus.V3_FIXED && CompanionStatus.check(m, 0, m.length) == CompanionStatus.OK, "a version-3 message is 75 + 59 + 49 bytes and passes the check");
        CompanionStatus s = CompanionStatus.parse(m, 0, m.length);
        check(s != null && s.hasV2 && s.hasV3 && s.version == 3, "parsed as version 3");   // (the version-3 message made above with encode(3))
        if (s == null) return;
        check(s.evSize == 4096 && s.evFill == 4096 && s.evPeak == 4096 && s.evFlags == 3, "size, fill, peak, flags");
        check(s.evQueued == 5_000_000L && s.evDropped == 17 && s.evWaited == 9 && s.evWaitTotalMs == 2345 && s.evWaitMaxMs == 2000 && s.evTimedOut == 1 && s.evAborted == 2, "counters");
        check(s.appliedMessages == 5_000_000_000L, "appliedMessages is a 35-bit number (5 billion survives)");
        check(s.queueDepth == e.queueDepth && s.fontsLoaded == e.fontsLoaded && s.volumePct == e.volumePct, "the version-1 and version-2 parts are intact");
        // with an error text between the version-2 block and the version-3 block
        e.errorCode = 4; e.errorText = "A soundfont could not be loaded. Details: BASS 41";
        byte[] mt = e.encode(3);
        CompanionStatus st = CompanionStatus.parse(mt, 0, mt.length);
        check(st != null && st.hasV3 && st.errorText.equals(e.errorText) && st.evDropped == 17 && st.appliedMessages == 5_000_000_000L, "an error text before the version-3 block does not disturb it");
        // an older companion: version 2 and version 1 messages: not reported
        byte[] m2 = e.encode(2);
        CompanionStatus s2 = CompanionStatus.parse(m2, 0, m2.length);
        check(s2 != null && s2.hasV2 && !s2.hasV3 && s2.evSize == 0 && s2.appliedMessages == 0, "a version-2 message: hasV3 false, the new fields stay empty");
        byte[] m1 = e.encode(1);
        CompanionStatus s1 = CompanionStatus.parse(m1, 0, m1.length);
        check(s1 != null && !s1.hasV2 && !s1.hasV3, "a version-1 message: no version-2 and no version-3 block");
        // a version-3 message cut in the middle of its block is read as version 2 (nothing half-read)
        byte[] cut = new byte[m.length - 10];
        System.arraycopy(m, 0, cut, 0, cut.length - 2);
        cut[cut.length - 1] = (byte) 0xF7;
        int sum = 0;
        for (int i = 7; i < cut.length - 2; i++) sum += cut[i];
        cut[cut.length - 2] = (byte) (sum & 0x7F);
        CompanionStatus sc = CompanionStatus.parse(cut, 0, cut.length);
        check(sc != null && sc.hasV2 && !sc.hasV3 && sc.evSize == 0, "a version-3 block that is too short is ignored as a whole");
        // damage in the new block is caught
        byte[] bad = m.clone(); bad[m.length - 6] ^= 1;
        check(CompanionStatus.parse(bad, 0, bad.length) == null, "damage in the version-3 block: bad checksum");

        // the model through the state (as the reader does it)
        CompanionStatusState state = new CompanionStatusState();
        state.setLink(CompanionStatusState.LINK_OPEN);
        state.offer(m, m.length, 0);
        CompanionSynthModel md = CompanionSynthModel.from(state.snapshot(10), false, 0);
        check(md.available && md.eventBufferReported && md.evSize == 4096 && md.evFill == 4096 && md.evWait && md.evAudioThread && !md.evOmni, "model: event buffer figures and mode");
        check(md.evDropped == 17 && md.evWaited == 9 && md.evWaitTotalMs == 2345 && md.evWaitMaxMs == 2000 && md.evTimedOut == 1 && md.evAborted == 2 && md.evQueued == 5_000_000L, "model: counters");
        check(md.appliedMessages == 5_000_000_000L, "model: appliedMessages");
        CompanionSynthModel mo = CompanionSynthModel.from(oldState(e), false, 0);
        check(mo.available && mo.extended && !mo.eventBufferReported && mo.evSize == 0 && mo.appliedMessages == 0, "model: an older companion (version 2): not reported");
        check(!CompanionSynthModel.from(null, false, 0).eventBufferReported, "model: no status: not reported");

        // the screen's group: same cells as the built-in synth's group (P16: the mode is two boxes, "When full" and "Emptied by";
        // the rare refusals are in the details; an older companion has no event buffer group instead of "not reported" boxes)
        SynthTabModel tab = SynthTabText.bass(md);
        check(SynthTabText.bass(md) == tab && SynthTabText.bass(md, 77) != tab && SynthTabText.bass(md, 77) == SynthTabText.bass(md, 77),
                "REFRESH4: the same companion model and most-voices figure give the very same tab model (not built again); another figure builds a new one");
        String[] ids = { "evbuf.size", "evbuf.fill", "evbuf.peak", "evbuf.full", "evbuf.thread", "evbuf.dropped", "evbuf.wait", "evbuf.limit", "evbuf.other" };
        boolean all = true;
        for (String id : ids) all &= tab.cell(id) != null;
        check(all, "the BASSMIDI tab has the event buffer cells (" + String.join(", ", ids) + ")");
        check(tab.cell("evbuf.size").value.equals("4,096") && tab.cell("evbuf.fill").value.equals("4,096 (100.0 %)") && tab.cell("evbuf.peak").value.equals("4,096"), "size, waiting now, most waiting");
        check(tab.cell("evbuf.full").value.equals("Wait") && tab.cell("evbuf.thread").value.equals("Audio thread"), "mode: " + tab.cell("evbuf.full").value + ", " + tab.cell("evbuf.thread").value);
        check(tab.cell("evbuf.dropped").value.equals("17") && tab.cell("evbuf.dropped").problem, "dropped, buffer full: a count, shown as a problem");
        check(tab.cell("evbuf.wait").value.equals("9 x, 2345.0 ms\nlongest 2000.0 ms"), "player wait: count, total, longest: " + tab.cell("evbuf.wait").value);
        check(tab.cell("evbuf.limit").value.equals("1") && tab.cell("evbuf.limit").problem, "waits at the 2 s limit: a count, shown as a problem");
        SynthTabModel tabOld = SynthTabText.bass(mo);
        check(tabOld.cell("evbuf.size") == null && tabOld.cell("evbuf.wait") == null, "an older companion: no event buffer boxes (no box only to say not reported)");
        SynthTabModel tabNone = SynthTabText.bass(null);
        check(tabNone.cell("evbuf.size").value.equals("--") && tabNone.cell("evbuf.dropped").value.equals("--"), "no status at all: --");
        boolean titled = false;
        for (SynthTabModel.Group g : tab.groups) titled |= g.title.equals(SynthTabText.EVENT_BUFFER_TITLE);
        check(titled, "the group is titled " + SynthTabText.EVENT_BUFFER_TITLE);
    }

    private static CompanionStatusState.Snapshot oldState(org.midibottleneck.bassynth.CompanionStatus e) {
        CompanionStatusState st = new CompanionStatusState();
        st.setLink(CompanionStatusState.LINK_OPEN);
        byte[] b = e.encode(2);
        st.offer(b, b.length, 0);
        return st.snapshot(10);
    }

    /** the BASSMIDI figures restart from zero on new playback and seek (player-side baseline over the companion's running totals). */
    private static CompanionSynthModel modelWith(org.midibottleneck.bassynth.CompanionStatus e, long now) {
        byte[] m = e.encode(4);
        CompanionStatusState st = new CompanionStatusState();
        st.setLink(CompanionStatusState.LINK_OPEN);
        st.offer(m, m.length, now);
        return CompanionSynthModel.from(st.snapshot(now + 10), false, 0);
    }

    private static void baseline() {
        org.midibottleneck.bassynth.CompanionStatus e = v2Sample();
        e.accepted = 1000; e.dropped = 7; e.late = 5; e.outputGaps = 3; e.slowBlocks = 40; e.clippedBlocks = 9; e.queuePeak = 300; e.queueDepth = 10;
        e.evQueued = 900; e.evDropped = 4; e.evWaited = 6; e.evWaitTotalMs = 120; e.evWaitMaxMs = 50; e.evPeak = 800; e.evSize = 4096;
        CompanionSynthModel before = modelWith(e, 0);
        check(before.accepted == 1000 && before.dropped == 7 && before.slowBlocks == 40 && before.queuePeak == 300, "baseline: before a reset the totals are the companion's own");
        CompanionSynthModel.resetStatistics();
        CompanionSynthModel zero = modelWith(e, 100);
        check(zero.accepted == 0 && zero.dropped == 0 && zero.late == 0 && zero.outputGaps == 0 && zero.slowBlocks == 0 && zero.clippedBlocks == 0
            && zero.evQueued == 0 && zero.evDropped == 0 && zero.evWaited == 0 && zero.evWaitTotalMs == 0 && zero.evWaitMaxMs == 0 && zero.evPeak == 0
            && zero.queuePeak == 0, "baseline: after a reset every total and session maximum reads zero");
        e.accepted = 1250; e.dropped = 9; e.slowBlocks = 41; e.evQueued = 1000; e.evWaited = 8; e.evWaitTotalMs = 150;
        CompanionSynthModel grown = modelWith(e, 200);
        check(grown.accepted == 250 && grown.dropped == 2 && grown.slowBlocks == 1 && grown.evQueued == 100 && grown.evWaited == 2 && grown.evWaitTotalMs == 30
            && grown.queuePeak == 300 && grown.evPeak == 800, "baseline: later growth is counted from the reset; maxima show again once their counter grew");
        e.clippedBlocks = 0; e.slowBlocks = 0;
        CompanionSynthModel fell = modelWith(e, 300);
        check(fell.clippedBlocks == 0 && fell.slowBlocks == 0, "baseline: a counter the companion cleared reads 0, never negative");
        e.slowBlocks = 4; e.bootId += 1; e.accepted = 10;
        CompanionSynthModel reboot = modelWith(e, 400);
        check(reboot.slowBlocks == 4 && reboot.accepted == 10, "baseline: a restarted companion's totals count from its own zero");
        CompanionSynthModel.resetStatistics();
        CompanionSynthModel again = modelWith(e, 500);
        check(again.accepted == 0 && again.slowBlocks == 0, "baseline: a second reset zeroes again");
    }

    // ------------------------------------------------------------------------------------------------ the link rules run from a timer

    private static void linkRules() {
        long R = CompanionLinkRules.REOPEN_AFTER_MS, T = CompanionLinkRules.RETRY_MS;
        check(R == 6000 && T == 5000 && CompanionLinkRules.TICK_MS <= 1000, "link rules: 6 s of silence, 5 s retry, evaluated at least once a second");
        check(!CompanionLinkRules.shouldClose(true, true, R, 0) && CompanionLinkRules.shouldClose(true, true, R + 1, 0), "an open link with a status closes only after more than 6 s of silence");
        check(!CompanionLinkRules.shouldClose(true, false, 99999, R) && CompanionLinkRules.shouldClose(true, false, 0, R + 1), "an open link that never sent a status counts from when it opened");
        check(!CompanionLinkRules.shouldClose(false, true, 99999, 99999), "a closed link is not closed again");
        check(!CompanionLinkRules.shouldTryOpen(false, false, 4999, 0) && CompanionLinkRules.shouldTryOpen(false, false, 5000, 0), "a failed open is tried again after 5 s");
        check(!CompanionLinkRules.shouldTryOpen(false, true, 99999, 0) && !CompanionLinkRules.shouldTryOpen(true, false, 99999, 0), "no second open while one is running or the link is open");
        check(CompanionLinkRules.shouldTryOpen(false, false, 0, Long.MIN_VALUE / 4), "right after a close or a start the first try is immediate");
        // simulated background: only a timer ticking every TICK_MS (no screen callback) closes a silent link, then retries every 5 s
        boolean connected = true; long lastTry = 0, openedAt = 0; int closes = 0, tries = 0;
        for (long now = 0; now <= 20000; now += CompanionLinkRules.TICK_MS) {
            if (connected) { if (CompanionLinkRules.shouldClose(true, false, 0, now - openedAt)) { connected = false; lastTry = Long.MIN_VALUE / 4; closes++; } }
            else if (CompanionLinkRules.shouldTryOpen(false, false, now, lastTry)) { lastTry = now; tries++; }
        }
        // closed at 6.5 s; tries at 7 s, 12 s, 17 s
        check(closes == 1 && tries == 3, "timer only: the silent link is closed once and the failed opens repeat every 5 s (" + closes + " close, " + tries + " tries)");
    }

    private static void linkTimerWiring(String playerDir) throws Exception {
        String reader = new String(Files.readAllBytes(new File(playerDir, "CompanionStatusReader.java").toPath()), StandardCharsets.UTF_8);
        int u = reader.indexOf("void update(boolean on)"), uEnd = reader.indexOf("private final Object linkLock");
        String update = u > 0 && uEnd > u ? reader.substring(u, uEnd) : "";
        check(update.length() > 0 && !update.contains("logGate(") && !update.contains("closeLink(") && !update.contains("prep.prepare"), "the screen callback no longer runs the gate log line, the reopen rule or the retry rule");
        check(reader.contains("handler.postDelayed(this, CompanionLinkRules.TICK_MS)") && reader.contains("handler.removeCallbacks(linkTimer)") && reader.contains("linkTick(SystemClock.elapsedRealtime())"), "the worker thread runs the link rules from a timer that stop() cancels");
        int t = reader.indexOf("private void linkTick("), tEnd = reader.indexOf("private void linkPrepared()");
        String tick = t > 0 && tEnd > t ? reader.substring(t, tEnd) : "";
        check(tick.contains("logGate(now)") && tick.contains("CompanionLinkRules.shouldClose(") && tick.contains("CompanionLinkRules.shouldTryOpen("), "the timer carries the gate log line, the reopen rule and the retry rule");
    }

    public static void main(String[] args) throws Exception {
        parser();
        stream();
        state();
        tiles();
        busy();
        if (args.length >= 4) version2(args[3]);
        version3();
        baseline();
        linkRules();
        if (args.length >= 4) linkTimerWiring(args[3]);
        if (args.length >= 4) wiring(args[0], args[1], args[2], args[3]);
        else check(false, "arguments: routed_output.h route_jni.cpp RouteNative.java player-source-folder");
        System.out.println("CompanionStatusHostTest: " + checks + " checks, " + failures + " failed");
        if (failures > 0) System.exit(1);
        System.out.println("PASS");
    }
}
