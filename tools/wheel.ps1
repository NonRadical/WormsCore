# Turns the mouse wheel by whole notches (positive is away from the user).
param([int]$Notches = 1, [int]$PauseMs = 150)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class Wheel { [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, int d, UIntPtr e); }
"@
$step = if ($Notches -lt 0) { -120 } else { 120 }
for ($i = 0; $i -lt [Math]::Abs($Notches); $i++) { [Wheel]::mouse_event(0x0800, 0, 0, $step, [UIntPtr]::Zero); Start-Sleep -Milliseconds $PauseMs }
