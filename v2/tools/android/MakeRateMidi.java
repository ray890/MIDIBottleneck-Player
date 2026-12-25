// Makes a MIDI file with a FIXED event rate for the BASSMIDI companion overflow tests (our own generated data,
// never made from user files).  Run with the Android kit's JDK (no compile step needed):
//   D:\Android\jdk-17\bin\java.exe MakeRateMidi.java <out.mid> <events_per_second> <seconds> [hold_ms=100] [channels=15]
// Every event is a note-on or the matching note-off, spread over the channels (the drum channel 10 is skipped), keys
// 36..96, velocities 40..120 (fixed pseudo-random sequence, so every run has identical content). Tempo 120 bpm with
// 30000 ticks per quarter note = 60000 ticks per second, so rates up to 300,000 events/s are placed with 16.7 us
// resolution (several events may share a tick; the order is kept). Each note is released after hold_ms; an extra
// all-notes-off on every channel ends the file so nothing stays stuck.
import java.io.ByteArrayOutputStream;
import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Random;

public class MakeRateMidi {
    static final int PPQN = 30000, TICKS_PER_SEC = 60000;

    public static void main(String[] a) throws Exception {
        if (a.length < 3) { System.err.println("usage: MakeRateMidi out.mid events_per_second seconds [hold_ms] [channels]"); System.exit(2); }
        int rate = Integer.parseInt(a[1]);
        int seconds = Integer.parseInt(a[2]);
        int holdMs = a.length > 3 ? Integer.parseInt(a[3]) : 100;
        int chans = a.length > 4 ? Integer.parseInt(a[4]) : 15;
        long total = (long) rate * seconds;
        long pairs = total / 2;                         // one note-on and one note-off each
        long holdTicks = (long) holdMs * TICKS_PER_SEC / 1000;
        Random rnd = new Random(14);
        // Collect (tick, order, bytes) then sort by tick (stable on insertion order).
        List<long[]> ev = new ArrayList<long[]>();      // {tick, seq, status, d1, d2}
        long seq = 0;
        for (long i = 0; i < pairs; i++) {
            long tick = i * 2L * TICKS_PER_SEC / rate;   // note-ons at half the rate: pairs of events per 2/rate seconds
            int ch = (int) (i % chans); if (ch >= 9) ch++;
            int key = 36 + rnd.nextInt(61), vel = 40 + rnd.nextInt(81);
            ev.add(new long[] { tick, seq++, 0x90 | ch, key, vel });
            ev.add(new long[] { tick + holdTicks, seq++, 0x80 | ch, key, 0 });
        }
        long end = (long) seconds * TICKS_PER_SEC + holdTicks + TICKS_PER_SEC / 10;
        for (int c = 0; c < 16; c++) ev.add(new long[] { end, seq++, 0xB0 | c, 123, 0 });
        Collections.sort(ev, (x, y) -> x[0] != y[0] ? Long.compare(x[0], y[0]) : Long.compare(x[1], y[1]));
        ByteArrayOutputStream tr = new ByteArrayOutputStream();
        tr.write(new byte[] { 0, (byte) 0xFF, 0x51, 3, 0x07, (byte) 0xA1, 0x20 });   // tempo 500000 us per quarter
        long last = 0;
        for (long[] e : ev) {
            vlq(tr, e[0] - last); last = e[0];
            tr.write((int) e[2]); tr.write((int) e[3]); if ((e[2] & 0xF0) != 0xC0 && (e[2] & 0xF0) != 0xD0) tr.write((int) e[4]);
        }
        vlq(tr, 0); tr.write(new byte[] { (byte) 0xFF, 0x2F, 0 });
        byte[] t = tr.toByteArray();
        try (FileOutputStream o = new FileOutputStream(a[0])) {
            o.write(new byte[] { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, (byte) (PPQN >> 8), (byte) PPQN, 'M', 'T', 'r', 'k' });
            o.write(new byte[] { (byte) (t.length >>> 24), (byte) (t.length >>> 16), (byte) (t.length >>> 8), (byte) t.length });
            o.write(t);
        }
        System.out.println(a[0] + ": " + ev.size() + " events, " + rate + "/s for " + seconds + " s, " + t.length + " bytes");
    }

    static void vlq(ByteArrayOutputStream o, long v) {
        int[] b = new int[5]; int n = 0;
        b[n++] = (int) (v & 0x7F);
        while ((v >>= 7) > 0) b[n++] = (int) ((v & 0x7F) | 0x80);
        while (n > 0) o.write(b[--n]);
    }
}
