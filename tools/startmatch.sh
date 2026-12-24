# Launches my own test copy of the game into a quick match; refuses if WA is already running.
P="powershell -NoProfile -ExecutionPolicy Bypass -File"
one() { powershell -NoProfile -Command "if ((Get-Process WA -ErrorAction SilentlyContinue | Measure-Object).Count -ne 1) { exit 1 }"; }
powershell -NoProfile -Command "if (Get-Process WA -ErrorAction SilentlyContinue) { 'RUNNING'; exit 1 }" || exit 1
GAME=$(powershell -NoProfile -ExecutionPolicy Bypass -File gamedir.ps1 | tr -d '\r')
powershell -NoProfile -Command "Start-Process '$GAME\WA.exe' -WorkingDirectory '$GAME'"
sleep 28
one && $P mouse.ps1 -X 320 -Y 30 -Click >/dev/null && sleep 5 && one && $P mouse.ps1 -X 200 -Y 190 -Click >/dev/null && sleep 3 && one && $P mouse.ps1 -X 180 -Y 100 -Click >/dev/null && sleep 24 && python -I mem.py info | tail -1
