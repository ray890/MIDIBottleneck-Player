// StuckInput - a test helper for the MIDI In checks: opens the MIDI input named exactly "loopMIDI Port" and
// behaves like a program that hung or crashed while holding it (a crashed player stays alive while Windows Error Reporting
// collects its data). It never opens any other device and sends nothing.
//
//   StuckInput SECONDS [stuck|null|count]   count: an ordinary reader that prints how many short messages arrived
//     stuck (default): the callback blocks forever on the first message
//                                     null: the input is opened without a callback and never read
// After SECONDS the process ends without closing the input (as a crash would).
// Compile (the .NET Framework 4 compiler that ships with Windows):
//   C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /nologo /platform:x64 /out:StuckInput.exe StuckInput.cs
using System;
using System.Runtime.InteropServices;
using System.Threading;

public static class StuckInput
{
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct MIDIINCAPS { public ushort wMid, wPid; public uint vDriverVersion; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string szPname; public uint dwSupport; }
    delegate void MidiInProc(IntPtr h, uint msg, IntPtr inst, IntPtr p1, IntPtr p2);
    [DllImport("winmm.dll")] static extern uint midiInGetNumDevs();
    [DllImport("winmm.dll", CharSet = CharSet.Unicode)] static extern uint midiInGetDevCaps(UIntPtr id, out MIDIINCAPS caps, uint size);
    [DllImport("winmm.dll", EntryPoint = "midiInOpen")] static extern uint midiInOpenCb(out IntPtr h, uint id, MidiInProc cb, IntPtr inst, uint flags);
    [DllImport("winmm.dll", EntryPoint = "midiInOpen")] static extern uint midiInOpenNull(out IntPtr h, uint id, IntPtr cb, IntPtr inst, uint flags);
    [DllImport("winmm.dll")] static extern uint midiInStart(IntPtr h);
    static MidiInProc keep;
    static int seen;

    public static int Main(string[] args)
    {
        int seconds = args.Length > 0 ? int.Parse(args[0]) : 30;
        string mode = args.Length > 1 ? args[1] : "stuck";
        bool stuck = mode == "stuck", count = mode == "count";
        uint id = uint.MaxValue;
        for (uint i = 0; i < midiInGetNumDevs(); i++) {
            MIDIINCAPS c;
            if (midiInGetDevCaps((UIntPtr)i, out c, (uint)Marshal.SizeOf(typeof(MIDIINCAPS))) == 0 && c.szPname == "loopMIDI Port") id = i;
        }
        if (id == uint.MaxValue) { Console.WriteLine("STUCKINPUT-ERROR: no input named loopMIDI Port"); return 1; }
        IntPtr h; uint r;
        if (stuck || count) {
            keep = (hh, msg, inst, p1, p2) => { if (msg == 0x3C3 /*MIM_DATA*/) { Interlocked.Increment(ref seen); if (stuck) Thread.Sleep(Timeout.Infinite); } };
            r = midiInOpenCb(out h, id, keep, IntPtr.Zero, 0x30000 /*CALLBACK_FUNCTION*/);
        } else r = midiInOpenNull(out h, id, IntPtr.Zero, IntPtr.Zero, 0);
        if (r != 0) { Console.WriteLine("STUCKINPUT-ERROR: open " + r); return 1; }
        midiInStart(h);
        Console.WriteLine("STUCKINPUT-OK holding the loopMIDI Port input (" + (stuck ? "callback blocks forever" : count ? "counting" : "never read") + ") for " + seconds + " s");
        Console.Out.Flush();
        Thread.Sleep(seconds * 1000);
        if (count) Console.WriteLine("STUCKINPUT-COUNT " + seen + " short messages received");
        Environment.Exit(0);
        return 0;
    }
}
