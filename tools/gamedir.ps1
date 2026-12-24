# Prints the game folder: "game_dir" in config.json at the repository root, else in config.example.json.
$root = Split-Path $PSScriptRoot -Parent
$file = Join-Path $root "config.json"
if (-not (Test-Path $file)) { $file = Join-Path $root "config.example.json" }
(Get-Content $file -Raw | ConvertFrom-Json).game_dir
