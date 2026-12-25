# editor.py [--port n] [--no-browser] [--fresh]: a local web page for checking and correcting the head tracker, sheet by sheet.
# It serves editor.html on 127.0.0.1, saves what is set by hand to track/corrections.json and rewrites track/head.wktrack on each save.
# The tracker's own results are kept in track/auto.json so later starts are quick; --fresh runs the tracker again.
import io, json, os, sys, threading, webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import numpy as np
from PIL import Image
import gen_track
from gen_track import config

HERE = os.path.dirname(os.path.abspath(__file__))
CACHE = os.path.join(gen_track.TRACK, "auto.json")
CORRECTIONS = os.path.join(gen_track.TRACK, "corrections.json")
SAVING = threading.Lock()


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
            body = {"radius": RADIUS, "sheets": listing, "corrections": gen_track.load_corrections()}
            self.reply(json.dumps(body).encode("utf-8"), "application/json")
        elif path.startswith("/sheet/") and path[7:-4] in SHEETS:
            self.reply(strip(SHEETS[path[7:-4]]), "image/png")
        else:
            self.reply(b"not found", "text/plain", 404)

    def do_POST(self):
        if self.path != "/save" or self.headers.get("Origin", "http://127.0.0.1:%d" % PORT) != "http://127.0.0.1:%d" % PORT:
            return self.reply(b"refused", "text/plain", 403)
        try:
            corrections = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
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
    server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print("head editor at http://127.0.0.1:%d/ (Ctrl+C stops it)" % PORT)
    if "--no-browser" not in sys.argv: webbrowser.open("http://127.0.0.1:%d/" % PORT)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
