# Moves, minimises or restores the game's windows to test the scaled window's bookkeeping.
param([string]$Op = "move")
Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public static class Op {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Ansi)] public static extern int GetClassNameA(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int ht, uint f);
    [DllImport("user32.dll")] public static extern bool PostMessageA(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    public static IntPtr Find(uint pid, string cls) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); var c = new StringBuilder(128); GetClassNameA(h, c, 128);
            if (p == pid && c.ToString().StartsWith(cls)) { found = h; return false; } return true; }, IntPtr.Zero);
        return found;
    }
}
"@
$wa = [uint32](Get-Process WA | Select-Object -First 1).Id
$s = [Op]::Find($wa, "wkMenuScaleWindow"); $r = [Op]::Find($wa, "Afx")
switch ($Op) {
    "move"     { [void][Op]::SetWindowPos($s, [IntPtr]::Zero, 900, 300, 0, 0, 0x15) }
    "minimize" { [void][Op]::PostMessageA($s, 0x112, [IntPtr]0xF020, [IntPtr]::Zero) }
    "activate" { [void][Op]::SetForegroundWindow($s) }
    "restore"  { [void][Op]::ShowWindow($r, 9); [void][Op]::SetForegroundWindow($r) }
}
