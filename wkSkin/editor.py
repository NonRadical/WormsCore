# editor.py [--port n] [--no-browser] [--fresh]: a local web page for checking and correcting the head tracker, sheet by sheet.
# It serves editor.html on 127.0.0.1, saves what is set by hand to track/corrections.json and rewrites track/head.wktrack on each save.
# Held mode: pixels of what the worm holds set by hand go to track/held_fixes.json, and one sheet can be sent to the vision model again (ask_codex.reask).
# The tracker's own results are kept in track/auto.json so later starts are quick; --fresh runs the tracker again.
import io, json, os, sys, threading, time, webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import numpy as np
from PIL import Image
import gen_track
from gen_track import config

HERE = os.path.dirname(os.path.abspath(__file__))
CACHE = os.path.join(gen_track.TRACK, "auto.json")
CORRECTIONS = os.path.join(gen_track.TRACK, "corrections.json")
HELD_FIXES = os.path.join(gen_track.TRACK, "held_fixes.json")
WEAPONS = os.path.join(gen_track.TRACK, "weapons.json")
SAVING = threading.Lock()
# Sheet name to "running: ...", "done" or the problem, for the sheets sent to the model again.
# Raised when the meaning of held_fixes.json changes, so a page loaded before cannot save over it.
HELD_VERSION = 3
ASKING = {}
# Sheet name to when its request started and ended (None while it runs).
ASK_TIMES = {}
HELD_STALE = threading.Event()


def source_stamp():
    # The cache is only good for the same sprites, tracker and overrides.
    files = [os.path.join(config.GAME_DIR, "DATA", "Gfx", "Gfx.dir"), os.path.join(HERE, "gen_track.py"), os.path.join(gen_track.TRACK, "overrides.txt")]
    return [[os.path.getsize(f), int(os.path.getmtime(f))] if os.path.exists(f) else None for f in files]


def load():
    stamp = source_stamp()
    if "--fresh" not in sys.argv and os.path.exists(CACHE):
        cache = json.load(open(CACHE, encoding="utf-8"))
        if cache.get("stamp") == stamp:
            files = gen_track.read_dir(os.path.join(config.GAME_DIR, "DATA", "Gfx", "Gfx.dir"))
            return {n: gen_track.Sheet(n, files[n + ".spr"]) for n in cache["tracks"]}, cache["tracks"], cache["radius"]
    print("running the tracker (about half a minute)...")
    sheets, tracks, radius = gen_track.compute()
    json.dump({"stamp": stamp, "radius": radius, "tracks": tracks}, open(CACHE, "w", encoding="utf-8"))
    return sheets, tracks, radius


def strip(sheet):
    # All frames of a sheet side by side, see-through where the sprite is.
    out = np.zeros((sheet.h, sheet.w * len(sheet.frames), 4), np.uint8)
    for i, frame in enumerate(sheet.frames):
        out[:, i * sheet.w:(i + 1) * sheet.w, :3] = sheet.palette[frame]
        out[:, i * sheet.w:(i + 1) * sheet.w, 3] = (frame > 0) * 255
    data = io.BytesIO()
    Image.fromarray(out, "RGBA").save(data, "PNG")
    return data.getvalue()


def write_json(path, value):
    with open(path + ".tmp", "w", encoding="utf-8") as out: json.dump(value, out, sort_keys=True)
    os.replace(path + ".tmp", path)


def keep_held_written():
    # held.wkover takes a few seconds to write, so it follows the saves from a thread of its own.
    while True:
        HELD_STALE.wait()
        time.sleep(2)
        HELD_STALE.clear()
        try:
            gen_track.write_held(SHEETS)
        except Exception as error:
            print("held.wkover not written: %s" % error)


def ask_again(name):
    import ask_codex
    try:
        sheet = SHEETS[name]
        known = gen_track.load_weapons().get(name)
        if not known or len(known) != len(sheet.frames): known = [[] for _ in sheet.frames]
        def progress(answered, asked): ASKING[name] = "running: %d of %d frames answered" % (answered, asked)
        entry = gen_track.load_held_fixes().get(name, {})
        outlines, problem = ask_codex.reask(sheet, known, entry.get("frames", {}), progress, entry.get("note"))
        if outlines:
            with SAVING:
                weapons = gen_track.load_weapons()
                weapons[name] = outlines
                write_json(WEAPONS, weapons)
            HELD_STALE.set()
        ASK_TIMES[name][1] = time.time()
        ASKING[name] = ("done" + (", but " + problem if problem else "")) if outlines else "failed: " + str(problem)
    except Exception as error:
        ASK_TIMES[name][1] = time.time()
        ASKING[name] = "failed: %s" % error


def held_strip(sheet):
    # Only the pixels the model's outlines give as held (gen_track.held_mask), frames side by side; the page puts the hand-set pixels over them.
    outlines = gen_track.load_weapons().get(sheet.name)
    out = np.zeros((sheet.h, sheet.w * len(sheet.frames), 4), np.uint8)
    if outlines and len(outlines) == len(sheet.frames):
        for i, frame in enumerate(sheet.frames):
            if not outlines[i]: continue
            mask = gen_track.held_pixels(sheet, i, outlines[i], None)
            out[:, i * sheet.w:(i + 1) * sheet.w, :3] = sheet.palette[frame]
            out[:, i * sheet.w:(i + 1) * sheet.w, 3] = mask * 255
    data = io.BytesIO()
    Image.fromarray(out, "RGBA").save(data, "PNG")
    return data.getvalue()


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, body, kind, status=200):
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/":
            self.reply(open(os.path.join(HERE, "editor.html"), "rb").read(), "text/html; charset=utf-8")
        elif path == "/data":
            rows, apart = gen_track.apply_proposals(SHEETS, TRACKS, RADIUS)
            listing = [{"name": n, "w": SHEETS[n].w, "h": SHEETS[n].h, "count": len(SHEETS[n].frames), "play": SHEETS[n].play, "rows": rows[n], "apart": apart.get(n, 0)} for n in sorted(SHEETS)]
            body = {"radius": RADIUS, "sheets": listing, "corrections": gen_track.load_corrections(), "held": gen_track.load_held_fixes(), "held_version": HELD_VERSION}
            self.reply(json.dumps(body).encode("utf-8"), "application/json")
        elif path.startswith("/sheet/") and path[7:-4] in SHEETS:
            self.reply(strip(SHEETS[path[7:-4]]), "image/png")
        elif path == "/held-status":
            status = {n: {"text": text, "seconds": round((ASK_TIMES[n][1] or time.time()) - ASK_TIMES[n][0])} for n, text in list(ASKING.items())}
            self.reply(json.dumps(status).encode("utf-8"), "application/json")
        elif path.startswith("/held/") and path[6:-4] in SHEETS:
            self.reply(held_strip(SHEETS[path[6:-4]]), "image/png")
        else:
            self.reply(b"not found", "text/plain", 404)

    def do_POST(self):
        if self.path not in ("/save", "/held-save", "/held-ask") or self.headers.get("Origin", "http://127.0.0.1:%d" % PORT) != "http://127.0.0.1:%d" % PORT:
            return self.reply(b"refused", "text/plain", 403)
        try:
            corrections = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            if self.path == "/held-save":
                assert isinstance(corrections.get("sheets"), dict)
                if corrections.get("version") != HELD_VERSION: return self.reply(b"this page is out of date: reload it (held pixels were not saved)", "text/plain", 409)
                with SAVING: write_json(HELD_FIXES, corrections["sheets"])
                HELD_STALE.set()
                return self.reply(b"ok", "text/plain")
            if self.path == "/held-ask":
                name = corrections.get("name")
                assert name in SHEETS, "no such sheet"
                # The full pass (ask_codex.py weapons) rewrites weapons.json from its own copy, which would undo this answer.
                if os.path.exists(WEAPONS) and time.time() - os.path.getmtime(WEAPONS) < 180 and len(gen_track.load_weapons()) < len(SHEETS) and not ASKING:
                    return self.reply(b"the pass over all sheets still seems to be running; try again when it is done", "text/plain", 409)
                if not ASKING.get(name, "").startswith("running"):
                    ASK_TIMES[name] = [time.time(), None]
                    ASKING[name] = "running: sending"
                    threading.Thread(target=ask_again, args=(name,), daemon=True).start()
                return self.reply(b"ok", "text/plain")
            assert isinstance(corrections.get("sheets"), dict)
            with SAVING:
                with open(CORRECTIONS + ".tmp", "w", encoding="utf-8") as out:
                    json.dump(corrections, out, indent=1, sort_keys=True)
                os.replace(CORRECTIONS + ".tmp", CORRECTIONS)
                gen_track.write(SHEETS, gen_track.apply_corrections(SHEETS, gen_track.apply_proposals(SHEETS, TRACKS, RADIUS)[0], corrections, RADIUS))
            self.reply(b"ok", "text/plain")
        except Exception as error:
            self.reply(str(error).encode("utf-8"), "text/plain", 500)


if __name__ == "__main__":
    PORT = int(sys.argv[sys.argv.index("--port") + 1]) if "--port" in sys.argv else 8765
    os.makedirs(gen_track.TRACK, exist_ok=True)
    SHEETS, TRACKS, RADIUS = load()
    threading.Thread(target=keep_held_written, daemon=True).start()
    server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print("head editor at http://127.0.0.1:%d/ (Ctrl+C stops it)" % PORT)
    if "--no-browser" not in sys.argv: webbrowser.open("http://127.0.0.1:%d/" % PORT)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
