# Builds wkHud.dll (32-bit) and optionally copies it next to WA.exe.
param(
    [string]$GameDir = (& "$PSScriptRoot\..\tools\gamedir.ps1"),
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

$cl = "cl /nologo /DWKHUD_BUILD /LD /O2 /MT /EHsc /W4 /Fo`"$out\\`" /Fe`"$out\wkHud.dll`" `"$root\src\hud.cpp`" `"$root\src\fixed.cpp`" `"$root\src\font.cpp`" `"$root\src\feed.cpp`" `"$root\src\turn.cpp`" /link /NOLOGO /NOIMPLIB /NOEXP user32.lib gdi32.lib advapi32.lib"
cmd /c "`"$vcvars`" x86 >nul && $cl"
if ($LASTEXITCODE -ne 0) { throw "build failed" }
Write-Host "Built $out\wkHud.dll"

if ($Deploy) {
    if (Get-Process WA -ErrorAction SilentlyContinue) { throw "WA.exe is running, close it first" }
    Copy-Item (Join-Path $out "wkHud.dll") (Join-Path $GameDir "wkHud.dll") -Force
    $font = Join-Path $root "font\hud.wkfont"
    if (Test-Path $font) { Copy-Item $font (Join-Path $GameDir "wkHud.font") -Force }
    Write-Host "Installed wkHud.dll"
}
