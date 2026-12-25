// SlTimer - sender + listener for the shared MIDI In timing test (12-02; shared-live-timing.ps1).
//
// Sends marker keys to the virtual loopback port "loopMIDI Port" (the player's MIDI In) and listens on "loopMIDI Port 1"
// (the player's OUTPUT), so it sees exactly when the player sent each marker, and how far the song had got (the song made by
// make-sltime-song.js carries a song-position clock: channel 15, CC 21 = index / 128 then CC 20 = index % 128, every 100 ms).
// Only those two loopMIDI ports are ever opened; every other device name is refused (it only reads names to find them).
//
//   SlTimer list                                names of the MIDI outputs and inputs (nothing is opened)
//   SlTimer run <csv> <maxMs> <quietMs> SPEC... markers; SPEC = S<ms>:<id> (ms after this tool starts) or
//                                               T<ms>:<id> (ms after the first song clock arrives); id 1..127
//
// Marker = Note On channel 16, key 60, velocity = id; its Note Off 40 ms later. All times are the Windows performance counter in ms
// (the same clock in every process). The csv rows: kind,ms,value  with kind = start, clock (value = song position in ms),
// send (marker id), recv (marker id), other (count of other messages, written at the end), end.
// Ends at maxMs, or when every marker has been sent and nothing arrived for quietMs (after the first clock, if T markers exist).
// Compile: C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /nologo /platform:x64 /out:SlTimer.exe SlTimer.cs
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class SlTimer
{
    const string SendPort = "loopMIDI Port", ListenPort = "loopMIDI Port 1";

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct MIDIOUTCAPS { public ushort wMid, wPid; public uint vDriverVersion; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string szPname; public ushort wTechnology, wVoices, wNotes, wChannelMask; public uint dwSupport; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct MIDIINCAPS { public ushort wMid, wPid; public uint vDriverVersion; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string szPname; public uint dwSupport; }
    delegate void MidiInProc(IntPtr h, uint msg, IntPtr inst, IntPtr p1, IntPtr p2);

    [DllImport("winmm.dll")] static extern uint midiOutGetNumDevs();
    [DllImport("winmm.dll")] static extern uint midiInGetNumDevs();
    [DllImport("winmm.dll", CharSet = CharSet.Unicode)] static extern uint midiOutGetDevCaps(UIntPtr id, ref MIDIOUTCAPS caps, uint size);
    [DllImport("winmm.dll", CharSet = CharSet.Unicode)] static extern uint midiInGetDevCaps(UIntPtr id, ref MIDIINCAPS caps, uint size);
    [DllImport("winmm.dll")] static extern uint midiOutOpen(out IntPtr h, uint dev, IntPtr cb, IntPtr inst, uint flags);
    [DllImport("winmm.dll")] static extern uint midiOutClose(IntPtr h);
    [DllImport("winmm.dll")] static extern uint midiOutShortMsg(IntPtr h, uint msg);
    [DllImport("winmm.dll")] static extern uint midiInOpen(out IntPtr h, uint dev, MidiInProc cb, IntPtr inst, uint flags);
    [DllImport("winmm.dll")] static extern uint midiInStart(IntPtr h);
    [DllImport("winmm.dll")] static extern uint midiInStop(IntPtr h);
    [DllImport("winmm.dll")] static extern uint midiInReset(IntPtr h);
    [DllImport("winmm.dll")] static extern uint midiInClose(IntPtr h);

    static string OutName(uint i) { var c = new MIDIOUTCAPS(); midiOutGetDevCaps((UIntPtr)i, ref c, (uint)Marshal.SizeOf(typeof(MIDIOUTCAPS))); return c.szPname; }
    static string InName(uint i) { var c = new MIDIINCAPS(); midiInGetDevCaps((UIntPtr)i, ref c, (uint)Marshal.SizeOf(typeof(MIDIINCAPS))); return c.szPname; }
    static double Now() { return Stopwatch.GetTimestamp() * 1000.0 / Stopwatch.Frequency; }

    static readonly object Gate = new object();
    static readonly List<string> Rows = new List<string>();
    static double firstClock = -1;
    static long others, lastArrival;
    static int clockHi = -1;
    static MidiInProc keep;

    static void Row(string kind, double ms, long value) { lock (Gate) Rows.Add(string.Format("{0},{1:F3},{2}", kind, ms, value)); }

    static void OnIn(IntPtr h, uint msg, IntPtr inst, IntPtr p1, IntPtr p2)
    {
        if (msg != 0x3C3) return;   // MIM_DATA only
        double t = Now();
        uint m = (uint)p1.ToInt64();
        uint st = m & 0xFF, d1 = (m >> 8) & 0x7F, d2 = (m >> 16) & 0x7F;
        lock (Gate) {
            lastArrival = Stopwatch.GetTimestamp();
            if (st == 0x9F && d1 == 60 && d2 > 0) { Rows.Add(string.Format("recv,{0:F3},{1}", t, d2)); return; }
            if (st == 0xBE && d1 == 21) { clockHi = (int)d2; return; }
            if (st == 0xBE && d1 == 20 && clockHi >= 0) {
                long pos = (clockHi * 128 + d2) * 100L;
                if (firstClock < 0) firstClock = t;
                Rows.Add(string.Format("clock,{0:F3},{1}", t, pos)); clockHi = -1; return;
            }
            others++;
        }
    }

    public static int Main(string[] args)
    {
        try {
            if (args.Length == 0) throw new Exception("usage: SlTimer list | run <csv> <maxMs> <quietMs> SPEC...");
            uint outId = uint.MaxValue, inId = uint.MaxValue;
            uint no = midiOutGetNumDevs(), ni = midiInGetNumDevs();
            for (uint i = 0; i < no; i++) if (OutName(i) == SendPort) outId = i;
            for (uint i = 0; i < ni; i++) if (InName(i) == ListenPort) inId = i;
            if (args[0] == "list") {
                for (uint i = 0; i < no; i++) Console.WriteLine("out {0}: {1}", i, OutName(i));
                for (uint i = 0; i < ni; i++) Console.WriteLine("in  {0}: {1}", i, InName(i));
                return 0;
            }
            if (args[0] != "run" || args.Length < 4) throw new Exception("bad arguments");
            if (outId == uint.MaxValue) throw new Exception("the output \"" + SendPort + "\" does not exist");
            if (inId == uint.MaxValue) throw new Exception("the input \"" + ListenPort + "\" does not exist");
            string csv = args[1]; double maxMs = double.Parse(args[2]), quietMs = double.Parse(args[3]);
            var sends = new List<Tuple<bool, double, int>>();   // (after first clock?, ms, id)
            for (int i = 4; i < args.Length; i++) {
                string s = args[i]; int colon = s.IndexOf(':');
                sends.Add(Tuple.Create(s[0] == 'T', double.Parse(s.Substring(1, colon - 1)), int.Parse(s.Substring(colon + 1))));
            }
            bool needClock = sends.Exists(x => x.Item1);
            IntPtr hin, hout;
            keep = OnIn;
            uint r = midiInOpen(out hin, inId, keep, IntPtr.Zero, 0x30000 /*CALLBACK_FUNCTION*/);
            if (r != 0) throw new Exception("midiInOpen " + ListenPort + " failed: " + r);
            r = midiOutOpen(out hout, outId, IntPtr.Zero, IntPtr.Zero, 0);
            if (r != 0) { midiInClose(hin); throw new Exception("midiOutOpen " + SendPort + " failed: " + r); }
            midiInStart(hin);
            double t0 = Now(); Row("start", t0, 0);
            var done = new bool[sends.Count]; var offAt = new double[sends.Count]; int sent = 0, offs = 0;
            lastArrival = Stopwatch.GetTimestamp();
            while (true) {
                double now = Now(), fc; lock (Gate) fc = firstClock;
                for (int i = 0; i < sends.Count; i++) {
                    if (done[i]) { if (offAt[i] > 0 && now >= offAt[i]) { midiOutShortMsg(hout, 0x8Fu | (60u << 8)); offAt[i] = 0; offs++; } continue; }
                    double due = sends[i].Item1 ? (fc < 0 ? double.MaxValue : fc + sends[i].Item2) : t0 + sends[i].Item2;
                    if (now >= due) {
                        double ts = Now(); midiOutShortMsg(hout, 0x9Fu | (60u << 8) | ((uint)sends[i].Item3 << 16));
                        Row("send", ts, sends[i].Item3); done[i] = true; offAt[i] = ts + 40; sent++;
                    }
                }
                double quiet; lock (Gate) quiet = (Stopwatch.GetTimestamp() - lastArrival) * 1000.0 / Stopwatch.Frequency;
                if (now - t0 >= maxMs) break;
                if (sent == sends.Count && offs == sent && (!needClock || fc >= 0) && quiet >= quietMs) break;
                Thread.Sleep(1);
            }
            midiInStop(hin); midiInReset(hin); midiInClose(hin); midiOutClose(hout);
            lock (Gate) { Rows.Add("other," + Now().ToString("F3") + "," + others); Rows.Add("end," + Now().ToString("F3") + "," + sent); }
            File.WriteAllLines(csv, Rows.ToArray());
            Console.WriteLine("SLTIMER: {0} markers sent, {1} rows", sent, Rows.Count);
            return 0;
        } catch (Exception e) { Console.WriteLine("SLTIMER-ERROR: " + e.Message); return 1; }
    }
}
