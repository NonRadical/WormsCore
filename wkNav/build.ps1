# Builds wkNav.dll (32-bit) and optionally copies it next to WA.exe.
param(
    [string]$GameDir = "F:\Steam\steamapps\common\Worms Armageddon",
    [switch]$Deploy,
    [switch]$Test   # also build test\navtest.exe (offline check on a grid saved by navigation\dumpgrid.py)
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$out = Join-Path $root "build"
New-Item -ItemType Directory -Force $out | Out-Null

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "Visual Studio C++ tools not found" }
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvarsall.bat"

$cl = "cl /nologo /DWKNAV_BUILD /LD /O2 /MT /EHsc /W4 /Fo`"$out\\`" /Fe`"$out\wkNav.dll`" `"$root\src\wknav.cpp`" `"$root\src\nav.cpp`" `"$root\src\air.cpp`" `"$root\src\sight.cpp`" /link /NOLOGO /NOIMPLIB /NOEXP user32.lib advapi32.lib"
cmd /c "`"$vcvars`" x86 >nul && $cl"
if ($LASTEXITCODE -ne 0) { throw "build failed" }
Write-Host "Built $out\wkNav.dll"

if ($Test) {
    $cl = "cl /nologo /O2 /MT /EHsc /W4 /Fo`"$out\\`" /Fe`"$out\navtest.exe`" `"$root\test\navtest.cpp`" `"$root\src\nav.cpp`" `"$root\src\air.cpp`" `"$root\src\sight.cpp`" /link /NOLOGO"
    cmd /c "`"$vcvars`" x86 >nul && $cl"
    if ($LASTEXITCODE -ne 0) { throw "test build failed" }
    Write-Host "Built $out\navtest.exe"
}

if ($Deploy) {
    if (Get-Process WA -ErrorAction SilentlyContinue) { throw "WA.exe is running, close it first" }
    Copy-Item (Join-Path $out "wkNav.dll") (Join-Path $GameDir "wkNav.dll") -Force
    Write-Host "Installed wkNav.dll"
}
