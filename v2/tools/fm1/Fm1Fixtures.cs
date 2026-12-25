// Generated MIDI test files for the FM-1 scripts in this folder (panic-under-load.ps1, fm1-baseline.ps1).
// Loaded with Add-Type by those scripts (C# 5, Windows PowerShell 5.1). Writes only the file it is given; opens no device.
//
// Every file is format 0 (one track, so the order of messages at the same instant is the file's order), 480 ticks per
// quarter note at 120 beats per minute: one tick = 1/960 s (about 1.04 ms). No running status.
// Next to each file a ".expected.txt" lists the number of channel messages and an order-dependent check value (the same
// 64-bit FNV-1a fold as the "count" output of midibn-device-measure: per message hash = (hash ^ packed) * prime, packed =
// status | data1 << 8 | data2 << 16), so a run into the "count" output proves that every message was sent, in order.
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

public static class Fm1Fixtures
{
    public const int TicksPerSecond = 960;

    sealed class Track
    {
        readonly MemoryStream body = new MemoryStream();
        long lastTick;
        public long Messages, LastMessageTick;
        public ulong Hash = 1469598103934665603UL;
        public List<string> Marks = new List<string>();

        void Delta(long tick)
        {
            if (tick < lastTick) throw new InvalidOperationException("events out of time order");
            long d = tick - lastTick; lastTick = tick;
            var tmp = new Stack<byte>();
            tmp.Push((byte)(d & 0x7F)); d >>= 7;
            while (d > 0) { tmp.Push((byte)(0x80 | (d & 0x7F))); d >>= 7; }
            while (tmp.Count > 0) body.WriteByte(tmp.Pop());
        }
        public void Msg(long tick, int status, int d1, int d2)
        {
            Delta(tick);
            body.WriteByte((byte)status); body.WriteByte((byte)d1);
            int kind = status & 0xF0;
            bool two = kind != 0xC0 && kind != 0xD0;
            if (two) body.WriteByte((byte)d2);
            uint packed = (uint)status | ((uint)d1 << 8) | (two ? ((uint)d2 << 16) : 0u);
            Hash = (Hash ^ packed) * 1099511628211UL;
            Messages++;
            LastMessageTick = tick;
        }
        public void Meta(long tick, int type, byte[] data)
        {
            Delta(tick);
            body.WriteByte(0xFF); body.WriteByte((byte)type); body.WriteByte((byte)data.Length);
            body.Write(data, 0, data.Length);
        }
        public void Save(string path, string what, double seconds)
        {
            Meta(lastTick, 0x2F, new byte[0]);
            byte[] trk = body.ToArray();
            using (var f = new FileStream(path, FileMode.Create, FileAccess.Write))
            {
                byte[] head = { (byte)'M', (byte)'T', (byte)'h', (byte)'d', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0 };   // format 0, 1 track, 480 ticks per quarter
                f.Write(head, 0, head.Length);
                byte[] t = { (byte)'M', (byte)'T', (byte)'r', (byte)'k',
                             (byte)(trk.Length >> 24), (byte)(trk.Length >> 16), (byte)(trk.Length >> 8), (byte)trk.Length };
                f.Write(t, 0, t.Length);
                f.Write(trk, 0, trk.Length);
            }
            var sb = new StringBuilder();
            sb.AppendLine("file=" + Path.GetFileName(path));
            sb.AppendLine("what=" + what);
            sb.AppendLine("channel_messages=" + Messages);
            sb.AppendLine("order_hash=" + Hash.ToString("x16"));
            sb.AppendLine("length_s=" + S(seconds));
            sb.AppendLine("last_message_s=" + S(LastMessageTick / (double)TicksPerSecond));
            foreach (string m in Marks) sb.AppendLine(m);
            File.WriteAllText(path + ".expected.txt", sb.ToString());
        }
        public void Begin(string name)
        {
            Meta(0, 0x03, Encoding.ASCII.GetBytes(name));
            Meta(0, 0x51, new byte[] { 0x07, 0xA1, 0x20 });   // 500,000 microseconds per quarter = 120 BPM
        }
    }

    static long T(double seconds) { return (long)Math.Round(seconds * TicksPerSecond); }
    static string S(double v) { return v.ToString("0.000", System.Globalization.CultureInfo.InvariantCulture); }

    // One note per channel 1..16, one after another (0.2 s apart, 0.15 s long), so a listener hears each channel's sound.
    static void Probe(Track tr, double start)
    {
        for (int c = 0; c < 16; c++)
        {
            long on = T(start + 0.2 * c);
            tr.Msg(on, 0x90 | c, 60, 100);
            tr.Msg(on + T(0.15), 0x80 | c, 60, 0);
        }
    }

    // The player's own panic (48 messages): sustain off, all sound off, all notes off on every channel.
    static readonly string[] BurstNames = { "full panic (sustain off, all sound off, all notes off; 48 messages)",
                                            "all notes off only (16 messages)", "all sound off only (16 messages)",
                                            "sustain off only (16 messages)", "full panic twice in a row (96 messages)" };

    static void Burst(Track tr, long tick, int kind)
    {
        int rounds = kind == 4 ? 2 : 1;
        for (int r = 0; r < rounds; r++)
            for (int c = 0; c < 16; c++)
            {
                if (kind == 0 || kind == 3 || kind == 4) tr.Msg(tick, 0xB0 | c, 64, 0);
                if (kind == 0 || kind == 2 || kind == 4) tr.Msg(tick, 0xB0 | c, 120, 0);
                if (kind == 0 || kind == 1 || kind == 4) tr.Msg(tick, 0xB0 | c, 123, 0);
            }
    }

    // "Panic under load": real notes on 16 channels at notesPerSecond (each 40 ticks long, about 42 ms), a modulation
    // sweep, the sustain pedal pressed on all channels 0.6 s before every burst, and every burstEvery seconds a burst of
    // all-notes-off / all-sound-off / sustain-off messages in the middle of the load (five kinds, in turn). Before and
    // after the load the same 16-note probe is played, so a changed sound (for example a program change the device made
    // by itself) or a note still sounding at the end can be heard.
    public static string PanicUnderLoad(string path, double notesPerSecond, double loadSeconds, double burstEvery)
    {
        if (notesPerSecond < 0 || notesPerSecond > 16 * TicksPerSecond) throw new ArgumentException("notesPerSecond must be 0..15360");
        if (loadSeconds < 2 || burstEvery < 1) throw new ArgumentException("loadSeconds >= 2 and burstEvery >= 1 required");
        var tr = new Track();
        tr.Begin("MIDIBottleneck panic-under-load test (generated)");
        for (int c = 0; c < 16; c++)
        {
            tr.Msg(0, 0xC0 | c, c, 0);          // program c on channel c+1 (a different sound per channel, where the device has parts)
            tr.Msg(0, 0xB0 | c, 7, 100);
            tr.Msg(0, 0xB0 | c, 11, 127);
            tr.Msg(0, 0xB0 | c, 64, 0);
        }
        Probe(tr, 0.5);
        double loadStart = 4.0, loadEnd = loadStart + loadSeconds;
        long t0 = T(loadStart), t1 = T(loadEnd);
        // scheduled controls: tick -> list of actions (encoded) in insertion order
        var bursts = new SortedDictionary<long, int>();
        var pedalDown = new HashSet<long>();
        var pedalUp = new HashSet<long>();
        int k = 0;
        for (double b = loadStart + burstEvery; b < loadEnd - 0.5; b += burstEvery, k++)
        {
            int kind = k % 5;
            bursts[T(b)] = kind;
            pedalDown.Add(T(b - 0.6));
            if (kind == 1 || kind == 2) pedalUp.Add(T(b + 0.25));   // the kinds without sustain off lift the pedal shortly after
            tr.Marks.Add("burst_" + (k + 1) + "_at_s=" + S(b) + " kind=" + BurstNames[kind]);
        }
        var offs = new Dictionary<long, List<int>>();   // tick -> packed note-offs due
        double rate = notesPerSecond / TicksPerSecond;
        const int noteLen = 40;
        for (long t = t0; t <= t1 + noteLen; t++)
        {
            List<int> due;
            if (offs.TryGetValue(t, out due)) { foreach (int p in due) tr.Msg(t, p & 0xFF, (p >> 8) & 0x7F, 0); offs.Remove(t); }
            if (pedalDown.Contains(t)) for (int c = 0; c < 16; c++) tr.Msg(t, 0xB0 | c, 64, 127);
            int kind;
            if (bursts.TryGetValue(t, out kind)) Burst(tr, t, kind);
            if (pedalUp.Contains(t)) for (int c = 0; c < 16; c++) tr.Msg(t, 0xB0 | c, 64, 0);
            if (t >= t1) continue;
            long rel = t - t0;
            int count = (int)(Math.Floor((rel + 1) * rate) - Math.Floor(rel * rate));
            for (int j = 0; j < count; j++)
            {
                int c = (int)((j + t) % 16);
                int note = 36 + (int)((t + 7 * c) % 48);          // the same channel and note come back only after 48 ticks (> note length)
                int vel = 40 + (int)((t * 13 + j * 29) % 60);
                tr.Msg(t, 0x90 | c, note, vel);
                List<int> l;
                if (!offs.TryGetValue(t + noteLen, out l)) { l = new List<int>(); offs[t + noteLen] = l; }
                l.Add((0x80 | c) | (note << 8));
            }
            if (rel % 8 == 0)
            {
                int c = (int)((rel / 8) % 16);
                long v = (rel / 8) % 254; tr.Msg(t, 0xB0 | c, 1, (int)(v < 127 ? v : 253 - v));
            }
        }
        long finalPanic = t1 + noteLen + T(0.1);
        Burst(tr, finalPanic, 0);
        tr.Marks.Add("load_s=" + S(loadStart) + ".." + S(loadEnd) + " notes_per_s=" + S(notesPerSecond));
        tr.Marks.Add("final_panic_at_s=" + S(finalPanic / (double)TicksPerSecond));
        double probe2 = finalPanic / (double)TicksPerSecond + 1.5;
        Probe(tr, probe2);
        tr.Marks.Add("probes_at_s=0.500," + S(probe2));
        double end = probe2 + 3.2 + 1.0;
        tr.Meta(T(end), 0x01, Encoding.ASCII.GetBytes("end"));
        tr.Save(path, "panic under load", end);
        return path + ".expected.txt";
    }

    // "Loss probe": silent filler (controllers 20..31, undefined by the MIDI standard, so no sound) at fillerPerSecond on
    // channels 1..16, plus an audible pulse on channel 1 (note 72, every 0.25 s, 0.1 s long) and 2 s of silence at the end.
    // On a device that loses messages: missing pulses (lost note-ons) or a note that keeps sounding at the end (a lost
    // note-off). On a device that makes the computer wait: the pulse only slows down; nothing is missing.
    public static string LossProbe(string path, double fillerPerSecond, double seconds)
    {
        var tr = new Track();
        tr.Begin("MIDIBottleneck FM-1 loss probe (generated)");
        tr.Msg(0, 0xB0, 7, 100); tr.Msg(0, 0xB0, 11, 127); tr.Msg(0, 0xB0, 64, 0);
        long t1 = T(1.0 + seconds);
        double rate = fillerPerSecond / TicksPerSecond;
        long pulses = 0;
        for (long t = T(1.0); t <= t1 + T(0.1); t++)
        {
            long rel = t - T(1.0);
            if (rel % T(0.25) == 0 && t < t1) { tr.Msg(t, 0x90, 72, 100); pulses++; }
            if (rel % T(0.25) == T(0.1)) tr.Msg(t, 0x80, 72, 0);
            if (t >= t1) continue;
            int count = (int)(Math.Floor((rel + 1) * rate) - Math.Floor(rel * rate));
            for (int j = 0; j < count; j++)
            {
                long n = (long)Math.Floor(rel * rate) + j;
                tr.Msg(t, 0xB0 | (int)(n % 16), 20 + (int)((n / 16) % 12), (int)((n * 7) % 128));
            }
        }
        tr.Marks.Add("pulses=" + pulses);
        tr.Meta(t1 + T(2.0), 0x01, Encoding.ASCII.GetBytes("end"));
        tr.Save(path, "loss probe", 1.0 + seconds + 2.0);
        return path + ".expected.txt";
    }
}
