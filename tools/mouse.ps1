# Moves the real cursor to a 640x480 menu coordinate inside the scaled window, optionally clicking.
param([int]$X, [int]$Y, [switch]$Click, [string]$Class = "wkMenuScaleWindow", [int]$Base = 640)

Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class Mouse {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Ansi)] public static extern int GetClassNameA(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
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
[void][Mouse]::SetProcessDPIAware()
$wa = Get-Process WA -ErrorAction Stop | Select-Object -First 1
$h = [Mouse]::Find([uint32]$wa.Id, $Class)
if ($h -eq [IntPtr]::Zero) { throw "no visible window of class $Class" }
$rc = New-Object Mouse+RECT; [void][Mouse]::GetClientRect($h, [ref]$rc)
$o = New-Object Mouse+POINT; [void][Mouse]::ClientToScreen($h, [ref]$o)
# The picture keeps 4:3 and is centred in the window.
$scale = [Math]::Min($rc.R / $Base, $rc.B / ($Base * 0.75))
$ox = ($rc.R - $Base * $scale) / 2; $oy = ($rc.B - $Base * 0.75 * $scale) / 2
$px = [int]($o.X + $ox + ($X + 0.5) * $scale); $py = [int]($o.Y + $oy + ($Y + 0.5) * $scale)
[void][Mouse]::SetCursorPos($px, $py)
Start-Sleep -Milliseconds 80
[Mouse]::mouse_event(1, 1, 0, 0, [UIntPtr]::Zero)
[Mouse]::mouse_event(1, -1, 0, 0, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 250
if ($Click) {
    [Mouse]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 90
    [Mouse]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 250
}
"cursor at ($px,$py) scale $scale click=$Click"
