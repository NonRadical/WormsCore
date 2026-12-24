# Lists the top-level and child windows of a running WA.exe plus its graphics modules.
param([int]$ProcessId = 0, [int]$MaxChildren = 40)

Add-Type @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class WinInspect {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h, EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Ansi)] public static extern int GetClassNameA(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Ansi)] public static extern int GetWindowTextA(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern int GetWindowLongA(IntPtr h, int i);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
    public static string Describe(IntPtr h) {
        var c = new StringBuilder(128); var t = new StringBuilder(128);
        GetClassNameA(h, c, 128); GetWindowTextA(h, t, 128);
        RECT w, cl; GetWindowRect(h, out w); GetClientRect(h, out cl);
        return String.Format("hwnd=0x{0:X} class='{1}' text='{2}' vis={3} style=0x{4:X8} ex=0x{5:X8} rect=({6},{7}) {8}x{9} client={10}x{11} id={12} parent=0x{13:X}",
            h.ToInt64(), c, t, IsWindowVisible(h), GetWindowLongA(h, -16), GetWindowLongA(h, -20),
            w.L, w.T, w.R - w.L, w.B - w.T, cl.R, cl.B, GetWindowLongA(h, -12), GetParent(h).ToInt64());
    }
    public static List<IntPtr> Top(uint pid) {
        var list = new List<IntPtr>();
        EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid) list.Add(h); return true; }, IntPtr.Zero);
        return list;
    }
    public static List<IntPtr> Children(IntPtr parent) {
        var list = new List<IntPtr>();
        EnumChildWindows(parent, (h, l) => { list.Add(h); return true; }, IntPtr.Zero);
        return list;
    }
}
"@

if ($ProcessId -eq 0) { $ProcessId = (Get-Process WA -ErrorAction Stop | Select-Object -First 1).Id }
$proc = Get-Process -Id $ProcessId
"pid $ProcessId"
"modules: " + (($proc.Modules | Where-Object { $_.ModuleName -match 'ddraw|d3d|opengl|dxgi|wk|dwm|gdi' } | ForEach-Object { $_.ModuleName }) -join ', ')
foreach ($h in [WinInspect]::Top([uint32]$ProcessId)) {
    "TOP " + [WinInspect]::Describe($h) + " dpi=" + [WinInspect]::GetDpiForWindow($h)
    $kids = [WinInspect]::Children($h)
    "  children: $($kids.Count)"
    $kids | Select-Object -First $MaxChildren | ForEach-Object { "  " + [WinInspect]::Describe($_) }
}
