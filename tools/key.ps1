# Sends one virtual key press to the foreground window.
param([int]$Vk = 0x1B)
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class Key { [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
[DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type); }
"@
$scan = [byte][Key]::MapVirtualKey([uint32]$Vk, 0)
[Key]::keybd_event([byte]$Vk, $scan, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 80
[Key]::keybd_event([byte]$Vk, $scan, 2, [UIntPtr]::Zero); Start-Sleep -Milliseconds 300
