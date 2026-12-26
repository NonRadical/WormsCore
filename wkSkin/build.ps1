# Builds wkSkin.dll (32-bit) and optionally installs it with the head track and the hats next to WA.exe.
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

$cl = "cl /nologo /LD /O2 /MT /EHsc /W4 /Fo`"$out\\`" /Fe`"$out\wkSkin.dll`" `"$root\src\skin.cpp`" `"$root\src\teams.cpp`" `"$root\src\voice.cpp`" /link /NOLOGO /NOIMPLIB /NOEXP user32.lib advapi32.lib ole32.lib windowscodecs.lib"
cmd /c "`"$vcvars`" x86 >nul && $cl"
if ($LASTEXITCODE -ne 0) { throw "build failed" }
Write-Host "Built $out\wkSkin.dll"

if ($Deploy) {
    if (Get-Process WA -ErrorAction SilentlyContinue) { throw "WA.exe is running, close it first" }
    Copy-Item (Join-Path $out "wkSkin.dll") (Join-Path $GameDir "wkSkin.dll") -Force
    $data = Join-Path $GameDir "wkSkin"
    New-Item -ItemType Directory -Force (Join-Path $data "hats") | Out-Null
    Copy-Item (Join-Path $root "track\head.wktrack") (Join-Path $data "head.wktrack") -Force
    $held = Join-Path $root "track\held.wkover"
    if (Test-Path $held) { Copy-Item $held (Join-Path $data "held.wkover") -Force }
    Copy-Item (Join-Path $root "hats\*.png") (Join-Path $data "hats") -Force
    Write-Host "Installed wkSkin.dll, the head track and the hats"
}
