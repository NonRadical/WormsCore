# The game folder for the Python tools: "game_dir" in config.json at the repository root, else in config.example.json.
import json, os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_file = os.path.join(ROOT, "config.json")
if not os.path.exists(_file):
    _file = os.path.join(ROOT, "config.example.json")
GAME_DIR = json.load(open(_file, encoding="utf-8-sig"))["game_dir"]
WA_EXE = os.environ.get("WA_EXE", os.path.join(GAME_DIR, "WA.exe"))
