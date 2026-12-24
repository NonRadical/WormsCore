# Offsets the real cursor from its current position with SetCursorPos, optionally clicking.
param([int]$Dx = 0, [int]$Dy = 0, [switch]$Click)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class Abs { [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
[DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e); }
"@
[void][Abs]::SetProcessDPIAware()
$p = New-Object Abs+POINT; [void][Abs]::GetCursorPos([ref]$p)
"cursor ($($p.X),$($p.Y)) foreground 0x{0:X}" -f [Abs]::GetForegroundWindow().ToInt64()
[void][Abs]::SetCursorPos($p.X + $Dx, $p.Y + $Dy); Start-Sleep -Milliseconds 300
if ($Click) { [Abs]::mouse_event(2,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 90; [Abs]::mouse_event(4,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 300 }
