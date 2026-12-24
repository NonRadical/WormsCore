# Installs wkLua.dll and the packs in .\mods into the Worms Armageddon folder.
param(
    [string]$GameDir = "F:\Steam\steamapps\common\Worms Armageddon",
    [switch]$Build,
    [switch]$PacksOnly
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$engine = Join-Path $root "WormForge-engine"
$dll = Join-Path $engine "target\i686-pc-windows-msvc\release\wkLua.dll"

if (-not (Test-Path (Join-Path $GameDir "WA.exe"))) { throw "WA.exe not found in $GameDir" }
if (Get-Process WA -ErrorAction SilentlyContinue) { throw "WA.exe is running, close it first" }

if ($Build) {
    Push-Location $engine
    try {
        cargo build --release -p wk-lua --target i686-pc-windows-msvc
        if ($LASTEXITCODE -ne 0) { throw "cargo build failed" }
    } finally { Pop-Location }
}

if (-not $PacksOnly) {
    if (-not (Test-Path $dll)) { throw "wkLua.dll not built, run with -Build" }
    Copy-Item $dll (Join-Path $GameDir "wkLua.dll") -Force
    Write-Host "Installed wkLua.dll"

    # WA 3.8.1 only loads wk*.dll modules when this option is on.
    $key = "HKCU:\Software\Team17SoftwareLTD\WormsArmageddon\Options"
    if (-not (Test-Path $key)) { New-Item -Path $key -Force | Out-Null }
    Set-ItemProperty -Path $key -Name "LoadWormKitModules" -Value 1 -Type DWord
    Write-Host "Enabled LoadWormKitModules"
}

# Mirror each pack folder; other packs and wormforge.toml in Mods are left alone.
$modsOut = Join-Path $GameDir "Mods"
New-Item -ItemType Directory -Force $modsOut | Out-Null
foreach ($pack in Get-ChildItem (Join-Path $root "mods") -Directory) {
    if (-not (Test-Path (Join-Path $pack.FullName "mod.toml"))) { continue }
    robocopy $pack.FullName (Join-Path $modsOut $pack.Name) /MIR /NJH /NJS /NDL /NFL /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy failed for $($pack.Name)" }
    Write-Host "Deployed pack $($pack.Name)"
}
$global:LASTEXITCODE = 0
