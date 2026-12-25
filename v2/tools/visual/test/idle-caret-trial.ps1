# Trial of the idle test (VisualDriver.ShotStable) after an earlier change: a blinking text cursor alone must count as idle, any other
# change must still time out. Run on the hidden desktop from the repository root:
#   .\v2\tools\visual\run-hidden.ps1 -File .\v2\tools\visual\test\idle-caret-trial.ps1
# Cases: (1) a still form: stable; (2) a form with a focused edit box (caret blinking): stable, caret named; (3) a form whose panel
# changes colour at every tick (150 ms): TIMEOUT; (4) the same with a focused edit box too: TIMEOUT (a caret must not hide other changes).
# Ends TRIAL: PASS / TRIAL: FAIL / TRIAL: ERROR.
$ErrorActionPreference = 'Stop'
try {
    $here = Join-Path (Get-Location) 'v2\tools\visual'
    if (-not (Test-Path -LiteralPath (Join-Path $here 'VisualDriver.cs'))) { throw "not run from the repository root" }
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing
    Add-Type -Path (Join-Path $here 'VisualCapture.cs'), (Join-Path $here 'VisualDriver.cs'), (Join-Path $here 'PixelCheck.cs'), (Join-Path $here 'ContactSheet.cs') -ReferencedAssemblies System.Drawing
    $png = Join-Path $env:TEMP 'idle-caret-trial.png'
    Add-Type -ReferencedAssemblies System.Windows.Forms, System.Drawing -TypeDefinition @"
using System; using System.Drawing; using System.Threading; using System.Windows.Forms;
public class TrialForm {
    public IntPtr Handle; Form f; Thread t; ManualResetEvent ready = new ManualResetEvent(false);
    public TrialForm(bool edit, bool animate) {
        t = new Thread(() => {
            f = new Form(); f.Text = "trial"; f.StartPosition = FormStartPosition.Manual; f.Location = new Point(50, 50); f.ClientSize = new Size(300, 200);
            var pn = new Panel(); pn.SetBounds(10, 50, 200, 100); f.Controls.Add(pn);
            var tb = new TextBox(); tb.SetBounds(10, 10, 150, 24); tb.Text = "16"; if (edit) f.Controls.Add(tb);
            var tm = new System.Windows.Forms.Timer(); tm.Interval = 150; int n = 0;
            tm.Tick += (o, e) => { n++; Ticks = n; pn.BackColor = Color.FromArgb(255, (n * 37) % 256, 40); };
            if (animate) tm.Start();
            f.Shown += (o, e) => { if (edit) { tb.Focus(); tb.SelectionStart = 2; } Handle = f.Handle; ready.Set(); };
            Application.Run(f);
        });
        t.SetApartmentState(ApartmentState.STA); t.Start();
        if (!ready.WaitOne(10000)) throw new Exception("trial form did not appear");
    }
    public int Ticks;
    public void Close() { f.Invoke(new Action(() => f.Close())); t.Join(5000); }
}
"@
    function Run-Case([string]$name, [bool]$edit, [bool]$animate, [string]$want) {
        $tf = New-Object TrialForm $edit, $animate
        try { $st = [VisualDriver]::ShotStable($tf.Handle, $png, 3000, $true, 0) } finally { $tk = $tf.Ticks; $tf.Close() }
        $got = if ($st -like "stable*") { "stable" } else { "timeout" }
        $ok = ($got -eq $want)
        [void]$script:Lines.Add(("{0} {1}: {2} (wanted {3})" -f $(if ($ok) { "ok   " } else { "WRONG" }), $name, "$st ticks=$tk", $want))
        return $ok
    }
    $script:Lines = New-Object System.Collections.ArrayList
    $res = @(
        (Run-Case 'still form' $false $false 'stable'),
        (Run-Case 'focused edit box, caret blinking' $true $false 'stable'),
        (Run-Case 'colour changing every 150 ms' $false $true 'timeout'),
        (Run-Case 'colour changing and a caret' $true $true 'timeout'))
    $script:Lines | ForEach-Object { Write-Output $_ }
    $bad = @($res | Where-Object { -not $_ }).Count
    if ($bad -eq 0) { Write-Output 'TRIAL: PASS (4 cases)'; exit 0 } else { Write-Output "TRIAL: FAIL ($bad wrong)"; exit 1 }
} catch { Write-Output "TRIAL: ERROR $($_.Exception.Message)"; exit 1 }
