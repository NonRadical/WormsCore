# Launches the game straight into a test scenario (needs wkTest.dll installed: build.ps1 -Deploy).
# Scenarios:
#   cpu-vs-cpu  a quick game with both teams played by the computer; the game is left running
#   flight      a worm flies its jet pack along a flight planned by wkNav.dll; waits for the outcome, prints it,
#               closes the game and exits 0 on PASS, 1 otherwise. -To "x,y" names the landing (default: wkNav picks).
#               -Runs n flies n matches in the one launch (a new quick game each time); exits 0 when all pass.
#   ai          nobody plays: the worms are left to AI packs (wkAI.dll); the game is left running.
#               -Ai name is passed on as wkai=name, which a pack reads with ai.arg("wkai").
#   players     every team is a player's; the game is left running. With -Ai ledgetest -To "x,y" the worm with the turn is put there.
#   mixed       the quick game as it is: a player's team against a computer team; the game is left running.
param(
    [string]$Scenario = "cpu-vs-cpu",
    [ValidateRange(1, 5)][int]$Level = 3,   # computer strength (cpu-vs-cpu)
    [string]$Ai = "",                       # ai: the name handed to the scripts
    [switch]$NoDrums,                       # ai: the pack takes the oil drums off the map
    [string]$To = "",                       # flight: landing position in world pixels
    [ValidateRange(0, 8)][int]$Worms = 0,   # worms on each team, 0 keeps the quick game's own number
    [ValidateRange(2, 6)][int]$TeamCount = 2, # with -Map: teams taken from the barracks list, which must hold that many
    [int]$Runs = 1,                         # flight: matches to fly in this launch
    [int]$Timeout = 240,                    # flight: seconds to wait for each outcome
    [int]$NavDebug = -1,                    # overlay mode of wkNav for this run (0 to 3), -1 to leave it
    [switch]$Keep,                          # flight: leave the game running afterwards
    [string]$Map = "",                      # a map file in User\SavedLevels to play on (picture maps), empty for the quick game's own
    [string]$Teams = "",                    # folder teams the match's teams become, in order: "British,Zeds" (names without spaces)
    [switch]$Jumps,                         # ai: record every jump a move makes, not only the ones that go wrong
    [string]$GameDir = (& "$PSScriptRoot\..\tools\gamedir.ps1")
)

$ErrorActionPreference = "Stop"
if (Get-Process WA -ErrorAction SilentlyContinue) { throw "WA.exe is already running, close it first" }
if (-not (Test-Path (Join-Path $GameDir "wkTest.dll"))) { throw "wkTest.dll is not installed: run build.ps1 -Deploy" }
$log = Join-Path $GameDir "wkTest.log"
$arguments = @("/nointro", "/wk", "/wkargs", "wktest=$Scenario", "wklevel=$Level")
if ($To) { $arguments += "wkto=$To" }
if ($Ai) { $arguments += "wkai=$Ai" }
if ($NoDrums) { $arguments += "wkdrums=0" }
if ($Runs -gt 1) { $arguments += "wkruns=$Runs" }
if ($Jumps) { $arguments += "wkjumps=1" }
if ($Map) {
    # The map goes in as WA keeps a chosen one; the module has WA load it on the game creation screen.
    $source = Join-Path $GameDir "User\SavedLevels\$Map"
    if (-not (Test-Path $source)) { throw "no map $Map in User\SavedLevels" }
    & python "$PSScriptRoot\..\tools\wamap.py" $source (Join-Path $GameDir "DATA\wktest.thm")
    if ($LASTEXITCODE -ne 0) { throw "the map could not be prepared" }
    $arguments += "wkmap=$Map"
}
if ($Worms -gt 0) { $arguments += "wkworms=$Worms" }
if ($TeamCount -gt 2) { $arguments += "wkteamcount=$TeamCount" }
if ($Teams) { $arguments += "wkteams=$Teams" }
# wkNav's overlay mode is "nav": { "debug": n } in User\settings.json.
$settingsFile = Join-Path $GameDir "User\settings.json"
$before = $null
function Set-NavDebug($value) {
    $settings = if (Test-Path $settingsFile) { Get-Content $settingsFile -Raw | ConvertFrom-Json } else { [pscustomobject]@{} }
    if (-not $settings.nav) { $settings | Add-Member -NotePropertyName nav -NotePropertyValue ([pscustomobject]@{}) }
    $old = $settings.nav.debug
    if ($null -eq $value) {
        $settings.nav.PSObject.Properties.Remove("debug")
        if (-not @($settings.nav.PSObject.Properties).Count) { $settings.PSObject.Properties.Remove("nav") }
    }
    else { $settings.nav | Add-Member -NotePropertyName debug -NotePropertyValue $value -Force }
    New-Item -ItemType Directory -Force (Split-Path $settingsFile) | Out-Null
    [IO.File]::WriteAllText($settingsFile, ($settings | ConvertTo-Json -Depth 8))
    return $old
}
if ($NavDebug -ge 0) { $before = Set-NavDebug $NavDebug }
$process = Start-Process (Join-Path $GameDir "WA.exe") -WorkingDirectory $GameDir -PassThru -ArgumentList $arguments
Write-Host "Started WA.exe (process $($process.Id)) with scenario $Scenario; log: $log"
# wkNav reads its overlay mode once, at start: put the setting back as soon as the game is up.
function Restore-NavDebug {
    if ($NavDebug -ge 0) { Set-NavDebug $before | Out-Null }
}
# The Steam build starts itself again through Steam, so the game is followed by name, not by this process.
Start-Sleep -Seconds 10
Restore-NavDebug
if ($Scenario -ne "flight") { return }

# Each outcome is printed as it arrives; the wait starts over with each one.
$outcomes = @()
$deadline = (Get-Date).AddSeconds($Timeout)
while ((Get-Date) -lt $deadline -and (Get-Process WA -ErrorAction SilentlyContinue) -and $outcomes.Count -lt $Runs) {
    Start-Sleep -Milliseconds 500
    if (-not (Test-Path $log)) { continue }
    $lines = @(Get-Content $log)
    $seen = @($lines | Where-Object { $_ -like "RESULT *" })
    for ($i = $outcomes.Count; $i -lt $seen.Count; $i++) {
        Write-Host $seen[$i]
        $deadline = (Get-Date).AddSeconds($Timeout)
    }
    $outcomes = $seen
    # The module's own end marker, in case a result line went missing.
    if ($lines -like "DONE: *") { break }
}
if ($outcomes.Count -lt $Runs) {
    $why = if (Get-Process WA -ErrorAction SilentlyContinue) { "no outcome within $Timeout s" } else { "the game closed" }
    Write-Host "RESULT FAIL: $why (run $($outcomes.Count + 1) of $Runs)"
}
if (-not $Keep) { Get-Process WA -ErrorAction SilentlyContinue | Stop-Process -Force }
$passed = @($outcomes | Where-Object { $_ -like "RESULT PASS*" }).Count
if ($Runs -gt 1) { Write-Host "$passed of $Runs passed" }
if ($passed -eq $Runs) { exit 0 } else { exit 1 }
