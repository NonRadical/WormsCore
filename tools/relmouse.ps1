# Moves the mouse by a relative amount and optionally clicks (for the in-game cursor).
param([int]$Dx = 0, [int]$Dy = 0, [switch]$Click)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class Rel { [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e); }
"@
[Rel]::mouse_event(1, $Dx, $Dy, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 300
if ($Click) { [Rel]::mouse_event(2,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 90; [Rel]::mouse_event(4,0,0,0,[UIntPtr]::Zero); Start-Sleep -Milliseconds 300 }
