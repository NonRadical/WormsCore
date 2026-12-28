# Builds wkAI.dll (32-bit) and optionally copies it next to WA.exe.
# It needs the WormForge build of wkLua.dll that exports the Lua C API (the native bridge): build that first.
param(
    [string]$GameDir = (& "$PSScriptRoot\..\tools\gamedir.ps1"),
    [string]$WkLua = "",      # the wkLua.dll to link against; default: the engine's release build beside this folder
    [switch]$Deploy
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$out = Join-Path $root "build"
New-Item -ItemType Directory -Force $out | Out-Null
if (-not $WkLua) { $WkLua = Join-Path $root "..\WormForge-engine\target\i686-pc-windows-msvc\release\wkLua.dll" }
if (-not (Test-Path $WkLua)) { throw "wkLua.dll not found at $WkLua" }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "Visual Studio C++ tools not found" }
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvarsall.bat"

# An import library for the Lua functions wkLua.dll exports.
$exports = cmd /c "`"$vcvars`" x86 >nul && dumpbin /nologo /exports `"$WkLua`"" |
    ForEach-Object { if ($_ -match '^\s+\d+\s+[0-9A-F]+\s+[0-9A-F]+\s+(lua\w+|wkLua_\w+)') { $Matches[1] } }
if (-not ($exports -contains "wkLua_RegisterNative")) { throw "this wkLua.dll has no native bridge (wkLua_RegisterNative is not exported)" }
$def = Join-Path $out "wkLua.def"
Set-Content $def (@("LIBRARY wkLua", "EXPORTS") + ($exports | ForEach-Object { "    $_" })) -Encoding ascii
cmd /c "`"$vcvars`" x86 >nul && lib /nologo /def:`"$def`" /machine:x86 /out:`"$out\wkLua.lib`" >nul"
if ($LASTEXITCODE -ne 0) { throw "import library failed" }

# /EHa: the Lua inside wkLua.dll raises its errors with longjmp, which unwinds C++ objects only when every call is taken as able to raise.
$nav = Join-Path $root "..\wkNav\src"
$cl = "cl /nologo /LD /O2 /MT /EHa /W4 /Fo`"$out\\`" /Fe`"$out\wkAI.dll`" `"$root\src\ai.cpp`" `"$root\src\bind_nav.cpp`" `"$root\src\move.cpp`" `"$root\src\weapons.cpp`" `"$root\src\shot.cpp`" `"$root\src\torch.cpp`" `"$root\src\repro.cpp`" `"$root\src\stats.cpp`" `"$root\..\wkSkin\src\teams.cpp`" `"$nav\nav.cpp`" `"$nav\air.cpp`" `"$nav\sight.cpp`" /link /NOLOGO /NOIMPLIB /NOEXP user32.lib `"$out\wkLua.lib`""
cmd /c "`"$vcvars`" x86 >nul && $cl"
if ($LASTEXITCODE -ne 0) { throw "build failed" }
Write-Host "Built $out\wkAI.dll"

if ($Deploy) {
    if (Get-Process WA -ErrorAction SilentlyContinue) { throw "WA.exe is running, close it first" }
    Copy-Item (Join-Path $out "wkAI.dll") (Join-Path $GameDir "wkAI.dll") -Force
    Write-Host "Installed wkAI.dll"
}
