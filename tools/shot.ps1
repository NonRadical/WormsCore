# Saves a screenshot of the first visible top-level window of WA.exe with the given class name.
param([string]$Class = "wkMenuScaleWindow", [string]$Out = "H:\Worms\tools\out\shot.png", [int]$MaxWidth = 0)

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class Shot {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Ansi)] public static extern int GetClassNameA(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    public static IntPtr Find(uint pid, string cls) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            var c = new StringBuilder(128); GetClassNameA(h, c, 128);
            if (p == pid && IsWindowVisible(h) && c.ToString().StartsWith(cls)) { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
"@
[void][Shot]::SetProcessDPIAware()
$wa = Get-Process WA -ErrorAction Stop | Select-Object -First 1
$h = [Shot]::Find([uint32]$wa.Id, $Class)
if ($h -eq [IntPtr]::Zero) { throw "no visible window of class $Class" }
$r = New-Object Shot+RECT
[void][Shot]::GetWindowRect($h, [ref]$r)
$w = $r.R - $r.L; $ht = $r.B - $r.T
$bmp = New-Object System.Drawing.Bitmap $w, $ht
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($r.L, $r.T, 0, 0, $bmp.Size)
$g.Dispose()
if ($MaxWidth -gt 0 -and $w -gt $MaxWidth) {
    $nh = [int]($ht * $MaxWidth / $w)
    $small = New-Object System.Drawing.Bitmap $MaxWidth, $nh
    $g2 = [System.Drawing.Graphics]::FromImage($small)
    $g2.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
    $g2.DrawImage($bmp, 0, 0, $MaxWidth, $nh)
    $g2.Dispose(); $bmp.Dispose(); $bmp = $small
}
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
"window ($($r.L),$($r.T)) ${w}x${ht} -> $Out"
