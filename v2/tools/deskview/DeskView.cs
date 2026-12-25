// DeskView: read-only viewer for windows on hidden desktops of this window station.
// Never sends input, never switches desktops, never moves or closes anything.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Forms;

class WinInfo { public IntPtr H; public string Title; public string Proc; public uint Pid; public string Desk; }

static class Native
{
    public delegate bool EnumProc(IntPtr s, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern bool EnumDesktopsW(IntPtr ws, EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr GetProcessWindowStation();
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr OpenDesktopW(string n, uint f, bool inh, uint acc);
    [DllImport("user32.dll")] public static extern bool CloseDesktop(IntPtr d);
    [DllImport("user32.dll")] public static extern bool EnumDesktopWindows(IntPtr d, EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetThreadDesktop(IntPtr d);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}

class MainForm : Form
{
    TreeView tree = new TreeView();
    PictureBox pic = new PictureBox();
    Panel view = new Panel();
    Label status = new Label();
    CheckBox oneToOne = new CheckBox();
    Timer listTimer = new Timer(), picTimer = new Timer();
    Dictionary<IntPtr, WinInfo> byHandle = new Dictionary<IntPtr, WinInfo>();
    WinInfo selected; string selectedDesk;
    bool busy;

    public MainForm()
    {
        Text = "DeskView - read-only viewer for hidden desktops";
        ClientSize = new Size(1000, 640);
        var left = new Panel { Dock = DockStyle.Left, Width = 320 };
        var help = new Label { Dock = DockStyle.Top, Height = 62, Padding = new Padding(4),
            Text = "Hidden desktops and their windows. Click a window to watch it. This viewer only looks: it never clicks, types, moves, closes or switches desktops." };
        tree.Dock = DockStyle.Fill; tree.HideSelection = false; tree.ShowRootLines = true;
        tree.AfterSelect += (s, e) => OnSelect();
        left.Controls.Add(tree); left.Controls.Add(help);
        var bottom = new Panel { Dock = DockStyle.Bottom, Height = 28 };
        status.Dock = DockStyle.Fill; status.TextAlign = ContentAlignment.MiddleLeft; status.Padding = new Padding(4, 0, 0, 0);
        oneToOne.Text = "Show at 1:1 size"; oneToOne.Dock = DockStyle.Right; oneToOne.Width = 130;
        oneToOne.CheckedChanged += (s, e) => ApplyMode();
        bottom.Controls.Add(status); bottom.Controls.Add(oneToOne);
        view.Dock = DockStyle.Fill; view.AutoScroll = true; view.BackColor = Color.FromArgb(40, 40, 40);
        pic.SizeMode = PictureBoxSizeMode.Zoom; pic.Dock = DockStyle.Fill;
        view.Controls.Add(pic);
        Controls.Add(view); Controls.Add(new Splitter { Dock = DockStyle.Left }); Controls.Add(left); Controls.Add(bottom);
        listTimer.Interval = 3000; listTimer.Tick += (s, e) => RefreshList();
        picTimer.Interval = 250; picTimer.Tick += (s, e) => RefreshPicture();
        Load += (s, e) => { RefreshList(); listTimer.Start(); picTimer.Start(); };
        SetStatus("Starting...");
    }

    void SetStatus(string t) { status.Text = t; }

    void ApplyMode()
    {
        if (oneToOne.Checked) { pic.Dock = DockStyle.None; pic.SizeMode = PictureBoxSizeMode.AutoSize; }
        else { pic.SizeMode = PictureBoxSizeMode.Zoom; pic.Dock = DockStyle.Fill; }
    }

    static List<string> Desktops()
    {
        var l = new List<string>();
        Native.EnumDesktopsW(Native.GetProcessWindowStation(), (n, p) => { l.Add(Marshal.PtrToStringUni(n)); return true; }, IntPtr.Zero);
        return l;
    }

    static List<WinInfo> Windows(string desk)
    {
        var res = new List<WinInfo>();
        IntPtr d = Native.OpenDesktopW(desk, 0, false, 0x41); // READOBJECTS | ENUMERATE
        if (d == IntPtr.Zero) return null;
        Native.EnumDesktopWindows(d, (h, p) =>
        {
            if (!Native.IsWindowVisible(h)) return true;
            var sb = new StringBuilder(256); Native.GetWindowTextW(h, sb, 256);
            uint pid; Native.GetWindowThreadProcessId(h, out pid);
            string pn = "?";
            try { pn = Process.GetProcessById((int)pid).ProcessName; } catch { }
            Native.RECT r; Native.GetWindowRect(h, out r);
            if (r.R - r.L < 2 || r.B - r.T < 2) return true;
            res.Add(new WinInfo { H = h, Title = sb.ToString(), Proc = pn, Pid = pid, Desk = desk });
            return true;
        }, IntPtr.Zero);
        Native.CloseDesktop(d);
        return res;
    }

    void RefreshList()
    {
        string selDesk = selectedDesk; IntPtr selH = selected != null ? selected.H : IntPtr.Zero;
        var desks = Desktops(); desks.RemoveAll(n => n == "Default" || n == "Winlogon");
        tree.BeginUpdate(); tree.Nodes.Clear(); byHandle.Clear();
        TreeNode keep = null;
        foreach (var d in desks)
        {
            var dn = new TreeNode("Desktop: " + d) { Tag = d };
            var ws = Windows(d);
            if (ws == null) dn.Text += "  (cannot be read)";
            else foreach (var w in ws)
            {
                byHandle[w.H] = w;
                var wn = new TreeNode((w.Title.Length > 0 ? w.Title : "(no title)") + "  [" + w.Proc + " " + w.Pid + "]") { Tag = w };
                dn.Nodes.Add(wn);
                if (w.H == selH) keep = wn;
            }
            tree.Nodes.Add(dn); dn.Expand();
        }
        if (desks.Count == 0) tree.Nodes.Add(new TreeNode("No hidden desktops right now."));
        if (keep != null) tree.SelectedNode = keep;
        tree.EndUpdate();
        // if the selected window is gone, tell clearly (kept in selected)
        if (selected != null && keep == null)
        {
            bool deskGone = !desks.Contains(selected.Desk);
            SetStatus(deskGone ? "The desktop \"" + selected.Desk + "\" is gone." : "That window is gone (" + selected.Title + ").");
        }
    }

    void OnSelect()
    {
        var w = tree.SelectedNode != null ? tree.SelectedNode.Tag as WinInfo : null;
        if (w != null) { selected = w; selectedDesk = w.Desk; SetStatus("Watching: " + w.Title); }
    }

    void RefreshPicture()
    {
        if (busy || selected == null) return;
        if (!byHandle.ContainsKey(selected.H)) { ShowGone("not in list"); return; }
        busy = true;
        var win = selected;
        Bitmap bmp = null; string err = null; int w = 0, h = 0; bool gone = false;
        // Windows of another desktop can only be used from a thread attached to that desktop
        // (SetThreadDesktop only attaches this short-lived worker thread; it never switches what is shown).
        var th = new System.Threading.Thread(() =>
        {
            IntPtr d = Native.OpenDesktopW(win.Desk, 0, false, 0xC1); // READOBJECTS|ENUMERATE|WRITEOBJECTS, no SWITCHDESKTOP
            if (d == IntPtr.Zero) { gone = true; return; }
            try
            {
                if (!Native.SetThreadDesktop(d)) { err = "Cannot attach to the desktop."; return; }
                Native.RECT r; if (!Native.GetWindowRect(win.H, out r)) { gone = true; return; }
                w = r.R - r.L; h = r.B - r.T;
                if (w < 1 || h < 1 || w > 8000 || h > 8000) { err = "Window has an unusual size."; return; }
                bmp = new Bitmap(w, h);
                using (var g = Graphics.FromImage(bmp))
                {
                    g.Clear(Color.Black);
                    IntPtr hdc = g.GetHdc();
                    bool ok = Native.PrintWindow(win.H, hdc, 2);
                    if (!ok) ok = Native.PrintWindow(win.H, hdc, 0);
                    g.ReleaseHdc(hdc);
                    if (!ok) { err = "Could not take a picture of this window."; bmp.Dispose(); bmp = null; }
                }
            }
            catch (Exception ex) { err = "Picture error: " + ex.Message; }
            finally { Native.CloseDesktop(d); }
        });
        th.IsBackground = true; th.Start(); th.Join(3000);
        busy = false;
        if (gone) { ShowGone("window or desktop closed"); return; }
        if (err != null) { SetStatus(err); return; }
        if (bmp == null) return;
        var old = pic.Image; pic.Image = bmp; if (old != null) old.Dispose();
        SetStatus("Watching: " + win.Title + "  (" + w + "x" + h + ", " + win.Proc + " " + win.Pid + ", desktop " + win.Desk + ")");
    }

    void ShowGone(string why)
    {
        var old = pic.Image; pic.Image = null; if (old != null) old.Dispose();
        SetStatus("That window or its desktop is gone. Pick another one on the left. [" + why + "]");
        selected = null;
    }

    // Test hook: --shot <file> saves a picture of this viewer after a moment, then exits.
    [STAThread]
    static void Main(string[] a)
    {
        Application.EnableVisualStyles();
        var f = new MainForm();
        string shot = null, pick = null;
        for (int i = 0; i + 1 < a.Length; i++) { if (a[i] == "--shot") shot = a[i + 1]; if (a[i] == "--select") pick = a[i + 1]; }
        if (shot != null)
        {
            var t = new Timer { Interval = 2500 };
            t.Tick += (s, e) =>
            {
                t.Stop();
                if (pick != null) foreach (TreeNode d in f.tree.Nodes) foreach (TreeNode n in d.Nodes)
                    if (n.Text.IndexOf(pick, StringComparison.OrdinalIgnoreCase) >= 0) f.tree.SelectedNode = n;
                var t2 = new Timer { Interval = 1500 };
                t2.Tick += (s2, e2) =>
                {
                    t2.Stop();
                    var b = new Bitmap(f.Width, f.Height);
                    IntPtr hdc; using (var g = Graphics.FromImage(b)) { hdc = g.GetHdc(); Native.PrintWindow(f.Handle, hdc, 2); g.ReleaseHdc(hdc); }
                    b.Save(shot, System.Drawing.Imaging.ImageFormat.Png); f.Close();
                };
                t2.Start();
            };
            t.Start();
        }
        Application.Run(f);
    }
}
