// LoopSender - a small test sender for the MIDI In checks (prompt 014).
//
// Sends MIDI messages to ONE Windows MIDI output, the virtual loopback port named exactly "loopMIDI Port", so the player's MIDI In
// can be tested without a keyboard. It refuses every other device name (rule 8: only that port pair is allowed for this check):
// it never opens any other output, it only reads the device names to find the loopback port.
//
//   LoopSender list                       names of the Windows MIDI outputs and inputs (names only, nothing is opened)
//   LoopSender notes COUNT [PAIRS_PER_S]  COUNT note-on / note-off pairs (default 50 pairs per second), paced
//   LoopSender flood COUNT                COUNT short messages (note on / note off alternating) as fast as possible
//   LoopSender sysex LENGTH               one System Exclusive message of LENGTH bytes (F0 ... F7) in one piece
//   LoopSender clock COUNT                COUNT clock bytes (0xF8)
//   LoopSender sensing COUNT              COUNT active-sensing bytes (0xFE)
//   LoopSender hold MS                    note on, wait MS, note off (a held note)
//   LoopSender open                       open and close the output port (proves it is free to open)
//   LoopSender openin                     open and close the INPUT of the same name (proves the player released it)
//   LoopSender mix COUNT                  COUNT messages: note on/off pairs with a clock byte between each (for the ignored count)
//
// Compile (the .NET Framework 4 compiler that ships with Windows, as the other v2 test tools do):
//   C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /nologo /platform:x64 /out:LoopSender.exe LoopSender.cs
// Prints one result line and returns 0, or prints "LOOPSENDER-ERROR: ..." and returns 1.
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class LoopSender
{
    const string PortName = "loopMIDI Port";

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct MIDIOUTCAPS
    {
        public ushort wMid, wPid;
        public uint vDriverVersion;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string szPname;
        public ushort wTechnology, wVoices, wNotes, wChannelMask;
        public uint dwSupport;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct MIDIINCAPS
    {
        public ushort wMid, wPid;
        public uint vDriverVersion;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string szPname;
        public uint dwSupport;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct MIDIHDR
    {
        public IntPtr lpData;
        public uint dwBufferLength, dwBytesRecorded;
        public IntPtr dwUser;
        public uint dwFlags;
        public IntPtr lpNext;
        public IntPtr reserved;
        public uint dwOffset;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 8)] public IntPtr[] dwReserved;
    }

    [DllImport("winmm.dll")] static extern uint midiOutGetNumDevs();
    [DllImport("winmm.dll")] static extern uint midiInGetNumDevs();
    [DllImport("winmm.dll", CharSet = CharSet.Unicode)] static extern uint midiOutGetDevCaps(UIntPtr id, ref MIDIOUTCAPS caps, uint size);
    [DllImport("winmm.dll", CharSet = CharSet.Unicode)] static extern uint midiInGetDevCaps(UIntPtr id, ref MIDIINCAPS caps, uint size);
    [DllImport("winmm.dll")] static extern uint midiOutOpen(out IntPtr handle, uint device, IntPtr callback, IntPtr instance, uint flags);
    [DllImport("winmm.dll")] static extern uint midiOutClose(IntPtr handle);
    [DllImport("winmm.dll")] static extern uint midiInOpen(out IntPtr handle, uint device, IntPtr callback, IntPtr instance, uint flags);
    [DllImport("winmm.dll")] static extern uint midiInClose(IntPtr handle);
    [DllImport("winmm.dll")] static extern uint midiOutShortMsg(IntPtr handle, uint message);
    [DllImport("winmm.dll")] static extern uint midiOutLongMsg(IntPtr handle, IntPtr header, uint size);
    [DllImport("winmm.dll")] static extern uint midiOutPrepareHeader(IntPtr handle, IntPtr header, uint size);
    [DllImport("winmm.dll")] static extern uint midiOutUnprepareHeader(IntPtr handle, IntPtr header, uint size);

    static string OutName(uint i) { var c = new MIDIOUTCAPS(); midiOutGetDevCaps((UIntPtr)i, ref c, (uint)Marshal.SizeOf(typeof(MIDIOUTCAPS))); return c.szPname; }
    static string InName(uint i) { var c = new MIDIINCAPS(); midiInGetDevCaps((UIntPtr)i, ref c, (uint)Marshal.SizeOf(typeof(MIDIINCAPS))); return c.szPname; }

    static IntPtr port = IntPtr.Zero;
    static long sent = 0;

    static IntPtr OpenPort()
    {
        uint n = midiOutGetNumDevs();
        int found = -1;
        for (uint i = 0; i < n; i++) if (OutName(i) == PortName) { found = (int)i; break; }   // exact name only
        if (found < 0) throw new Exception("no MIDI output named exactly \"" + PortName + "\" (is loopMIDI running?)");
        IntPtr h;
        uint r = midiOutOpen(out h, (uint)found, IntPtr.Zero, IntPtr.Zero, 0);
        if (r != 0) throw new Exception("midiOutOpen(\"" + PortName + "\") failed, code " + r + " (is another program using the port?)");
        return h;
    }

    static void Short(byte status, byte d1, byte d2)
    {
        uint r = midiOutShortMsg(port, (uint)(status | (d1 << 8) | (d2 << 16)));
        int tries = 0;
        while (r == 33 /*MIDIERR_NOTREADY*/ && tries++ < 2000) { Thread.Sleep(1); r = midiOutShortMsg(port, (uint)(status | (d1 << 8) | (d2 << 16))); }
        if (r != 0) throw new Exception("midiOutShortMsg failed, code " + r + " after " + sent + " messages");
        sent++;
    }

    static void SysEx(int length)
    {
        if (length < 2) throw new Exception("SysEx length must be at least 2");
        byte[] data = new byte[length];
        data[0] = 0xF0; data[length - 1] = 0xF7;
        for (int i = 1; i < length - 1; i++) data[i] = (byte)((i * 7 + 1) & 0x7F);
        IntPtr buf = Marshal.AllocHGlobal(length);
        Marshal.Copy(data, 0, buf, length);
        MIDIHDR hdr = new MIDIHDR(); hdr.lpData = buf; hdr.dwBufferLength = (uint)length; hdr.dwBytesRecorded = (uint)length; hdr.dwReserved = new IntPtr[8];
        int hs = Marshal.SizeOf(typeof(MIDIHDR));
        IntPtr hp = Marshal.AllocHGlobal(hs);
        Marshal.StructureToPtr(hdr, hp, false);
        try
        {
            uint r = midiOutPrepareHeader(port, hp, (uint)hs);
            if (r != 0) throw new Exception("midiOutPrepareHeader failed, code " + r);
            r = midiOutLongMsg(port, hp, (uint)hs);
            if (r != 0) throw new Exception("midiOutLongMsg failed, code " + r);
            Stopwatch w = Stopwatch.StartNew();
            while (true)
            {
                MIDIHDR back = (MIDIHDR)Marshal.PtrToStructure(hp, typeof(MIDIHDR));
                if ((back.dwFlags & 1) != 0 /*MHDR_DONE*/) break;
                if (w.ElapsedMilliseconds > 5000) throw new Exception("the SysEx message was not finished within 5 s");
                Thread.Sleep(1);
            }
            midiOutUnprepareHeader(port, hp, (uint)hs);
            sent++;
        }
        finally { Marshal.FreeHGlobal(hp); Marshal.FreeHGlobal(buf); }
    }

    public static int Main(string[] args)
    {
        try
        {
            if (args.Length == 0) throw new Exception("usage: LoopSender list | notes N [rate] | flood N | sysex LEN | clock N | sensing N | hold MS | open | mix N");
            string cmd = args[0].ToLowerInvariant();
            if (cmd == "list")
            {
                for (uint i = 0; i < midiOutGetNumDevs(); i++) Console.WriteLine("out " + i + ": " + OutName(i));
                for (uint i = 0; i < midiInGetNumDevs(); i++) Console.WriteLine("in  " + i + ": " + InName(i));
                return 0;
            }
            if (cmd == "openin")
            {
                int found = -1;
                for (uint i = 0; i < midiInGetNumDevs(); i++) if (InName(i) == PortName) { found = (int)i; break; }   // exact name only
                if (found < 0) throw new Exception("no MIDI input named exactly \"" + PortName + "\"");
                IntPtr hin;
                uint ri = midiInOpen(out hin, (uint)found, IntPtr.Zero, IntPtr.Zero, 0);
                if (ri != 0) throw new Exception("midiInOpen(\"" + PortName + "\") failed, code " + ri + " (4 = already in use by another program)");
                midiInClose(hin);
                Console.WriteLine("LOOPSENDER-OK openin (the input was free and is closed again)");
                return 0;
            }
            int count = args.Length > 1 ? int.Parse(args[1]) : 0;
            port = OpenPort();
            Stopwatch sw = Stopwatch.StartNew();
            try
            {
                switch (cmd)
                {
                    case "open": break;
                    case "notes":
                    {
                        double rate = args.Length > 2 ? double.Parse(args[2]) : 50.0;
                        long gap = (long)(Stopwatch.Frequency / rate);
                        long next = sw.ElapsedTicks;
                        for (int i = 0; i < count; i++)
                        {
                            byte note = (byte)(36 + (i % 60));
                            Short(0x90, note, 100);
                            long half = gap / 2;
                            next += half; while (sw.ElapsedTicks < next) Thread.Sleep(0);
                            Short(0x80, note, 0);
                            next += gap - half; while (sw.ElapsedTicks < next) Thread.Sleep(0);
                        }
                        break;
                    }
                    case "flood":
                        for (int i = 0; i < count; i++)
                        {
                            byte note = (byte)(36 + ((i / 2) % 60));
                            if ((i & 1) == 0) Short(0x90, note, 100); else Short(0x80, note, 0);
                        }
                        break;
                    case "sysex": SysEx(count); break;
                    case "clock": for (int i = 0; i < count; i++) { midiOutShortMsg(port, 0xF8); sent++; Thread.Sleep(0); } break;
                    case "sensing": for (int i = 0; i < count; i++) { midiOutShortMsg(port, 0xFE); sent++; Thread.Sleep(0); } break;
                    case "hold": Short(0x90, 60, 100); Thread.Sleep(count); Short(0x80, 60, 0); break;
                    case "mix":
                        for (int i = 0; i < count; i++)
                        {
                            byte note = (byte)(40 + (i % 40));
                            Short(0x90, note, 90); midiOutShortMsg(port, 0xF8); sent++;
                            Thread.Sleep(5);
                            Short(0x80, note, 0); midiOutShortMsg(port, 0xFE); sent++;
                            Thread.Sleep(5);
                        }
                        break;
                    default: throw new Exception("unknown command " + cmd);
                }
            }
            finally { midiOutClose(port); port = IntPtr.Zero; }
            Console.WriteLine("LOOPSENDER-OK " + cmd + " sent=" + sent + " ms=" + sw.ElapsedMilliseconds);
            return 0;
        }
        catch (Exception e)
        {
            Console.WriteLine("LOOPSENDER-ERROR: " + e.Message);
            return 1;
        }
    }
}
