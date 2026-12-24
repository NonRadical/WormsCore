# Builds wkMenuScale.dll (32-bit) and optionally copies it next to WA.exe.
param(
    [string]$GameDir = "F:\Steam\steamapps\common\Worms Armageddon",
    [switch]$Deploy
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$out = Join-Path $root "build"
New-Item -ItemType Directory -Force $out | Out-Null

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "Visual Studio C++ tools not found" }
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvarsall.bat"

$cl = "cl /nologo /LD /O2 /MT /EHsc /W4 /Fo`"$out\\`" /Fe`"$out\wkMenuScale.dll`" `"$root\src\menu_scale.cpp`" /link /NOLOGO /NOIMPLIB /NOEXP user32.lib gdi32.lib advapi32.lib"
cmd /c "`"$vcvars`" x86 >nul && $cl"
if ($LASTEXITCODE -ne 0) { throw "build failed" }
Write-Host "Built $out\wkMenuScale.dll"

if ($Deploy) {
    if (Get-Process WA -ErrorAction SilentlyContinue) { throw "WA.exe is running, close it first" }
    Copy-Item (Join-Path $out "wkMenuScale.dll") (Join-Path $GameDir "wkMenuScale.dll") -Force
    Write-Host "Installed wkMenuScale.dll"
}
