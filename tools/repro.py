# repro.py: the failure records wkAI keeps in <game>\wkAI\repro (repro.jsonl and the land files).
#   repro.py list [kind] [--all]         the records of the last run of the game (--all: every run), one line each
#   repro.py show <n> [out.png] [--all]  one record in full, and a picture of the land round its positions
#       --at x,y[,r] shows only the land within r pixels (default 80) of that point, at 6x
#   repro.py grid <n>                    the path of the record's land file, as navtest reads it
#   repro.py clear                       deletes the records and land files
# In the picture land is brown, water blue, hazard zones dark red; stamped obstacles are outlined (oil drum red, worm light blue); a shot's flight is a line of dots (the model's yellow, the real one light blue); each position is a coloured cross, named in the legend that is printed.
import json, os, struct, sys, zlib
sys.path.append(os.path.dirname(os.path.abspath(__file__)))
import config

FOLDER = os.path.join(config.GAME_DIR, "wkAI", "repro")
SCALE, MARGIN = 3, 60
COLOURS = [(255, 255, 255), (255, 80, 80), (80, 255, 80), (90, 160, 255), (255, 255, 80), (255, 120, 255), (80, 255, 255), (255, 170, 60), (190, 190, 190), (160, 110, 255)]


def records(every):
    path = os.path.join(FOLDER, "repro.jsonl")
    if not os.path.exists(path): return []
    rows = [json.loads(line) for line in open(path, encoding="cp1252") if line.strip()]
    return rows if every or not rows else [r for r in rows if r["session"] == rows[-1]["session"]]


def points(value, name, out):
    # Every position in the data: {x, y} objects and [x, y] pairs, named by the path to them.
    if isinstance(value, dict):
        if isinstance(value.get("x"), (int, float)) and isinstance(value.get("y"), (int, float)): out.append((name, int(value["x"]), int(value["y"])))
        for key, child in value.items():
            if isinstance(child, (dict, list)): points(child, name + "." + key if name else key, out)
    elif isinstance(value, list):
        if len(value) == 2 and all(isinstance(v, (int, float)) for v in value): out.append((name, int(value[0]), int(value[1])))
        else:
            for i, child in enumerate(value):
                if isinstance(child, (dict, list)): points(child, "%s[%d]" % (name, i), out)


def summary(row):
    d = row["data"] or {}
    if row["kind"].startswith("move"):
        step = d["steps"][d["step"]] if d["step"] < len(d["steps"]) else None
        return "%s at %s, target %s, step %d of %d%s" % (d["why"], d["at"], d["target"], d["step"], len(d["steps"]), " (%s %s -> %s)" % (step["kind"], step["from"], step["to"]) if step else "")
    if row["kind"] == "shot_off": return "%s from %s planned %s went off %s (%d px)" % (d["weapon"], d["from"], d["planned"], d["last"], d["off"])
    return "turn %s worm %s %s: %s" % (d.get("turn"), (d.get("worm") or {}).get("id"), d.get("action") or "-", d.get("result"))


def png(path, w, h, rgb):
    def chunk(tag, body): return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    raw = b"".join(b"\0" + bytes(rgb[y * w * 3:(y + 1) * w * 3]) for y in range(h))
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def show(row, at, out):
    print(json.dumps(row, indent=1))
    # A shot's flights are drawn as lines of dots, not as positions: the model's in yellow, the real one in light blue.
    data = dict(row["data"] or {})
    flights = [(data.pop("path", None), (255, 230, 60)), (data.pop("real", None), (90, 220, 255))]
    found = []
    points(data, "", found)
    if not found or not row["grid"]: return
    blob = open(os.path.join(FOLDER, row["grid"]), "rb").read()
    gw, gh, stride, bpp, water = struct.unpack("<5i", blob[:20])
    bits = blob[20:]
    solid = lambda x, y: 0 <= x < gw and 0 <= y < gh and (bits[y * stride + (x >> 3)] >> (x & 7)) & 1
    scale = SCALE
    if at:
        r = at[2] if len(at) > 2 else 80
        found = [p for p in found if abs(p[1] - at[0]) <= r and abs(p[2] - at[1]) <= r] + [("at", at[0], at[1])]
        scale = 6
    x0, x1 = max(0, min(p[1] for p in found) - MARGIN), min(gw, max(p[1] for p in found) + MARGIN)
    y0, y1 = max(0, min(p[2] for p in found) - MARGIN), min(gh, max(p[2] for p in found) + MARGIN)
    w, h = (x1 - x0) * scale, (y1 - y0) * scale
    rgb = bytearray(w * h * 3)
    for y in range(y0, y1):
        line = bytearray()
        for x in range(x0, x1):
            colour = (120, 85, 50) if solid(x, y) else (30, 60, 140) if y >= water else (16, 16, 24)
            for hx, hy, rx, ry, diamond in row["hazards"]:
                if (abs(x - hx) + abs(y - hy) <= rx) if diamond else (abs(x - hx) <= rx and abs(y - hy) <= ry): colour = (colour[0] // 2 + 90, colour[1] // 2, colour[2] // 2)
            line += bytes(colour) * scale
        for sy in range(scale): rgb[((y - y0) * scale + sy) * w * 3:((y - y0) * scale + sy + 1) * w * 3] = line
    def dot(px, py, colour):
        if 0 <= px < w and 0 <= py < h: rgb[(py * w + px) * 3:(py * w + px) * 3 + 3] = bytes(colour)
    # Stamped obstacles get an outline: red for an oil drum, light blue for a worm, grey for anything else.
    for kind, ox, oy, worm, left, top, right, bottom in row.get("obstacles", []):
        colour = (255, 60, 60) if kind == 30 else (120, 200, 255) if kind == 18 else (150, 150, 150)
        for px in range((left - x0) * scale, (right + 1 - x0) * scale):
            dot(px, (top - y0) * scale, colour)
            dot(px, (bottom + 1 - y0) * scale - 1, colour)
        for py in range((top - y0) * scale, (bottom + 1 - y0) * scale):
            dot((left - x0) * scale, py, colour)
            dot((right + 1 - x0) * scale - 1, py, colour)
        if x0 <= ox < x1 and y0 <= oy < y1: print("obstacle: %s at %d,%d%s" % ("oil drum" if kind == 30 else "worm" if kind == 18 else "kind %d" % kind, ox, oy, " (worm %d)" % worm if worm else ""))
    for flight, colour in flights:
        for p in flight or []:
            fx, fy = (p["x"], p["y"]) if isinstance(p, dict) else p
            cx, cy = (int(fx) - x0) * scale + scale // 2, (int(fy) - y0) * scale + scale // 2
            for k in (-1, 0, 1):
                dot(cx + k, cy, colour)
                dot(cx, cy + k, colour)
    # Positions that are the same point share one cross.
    seen = {}
    for name, x, y in found: seen.setdefault((x, y), []).append(name)
    for i, ((x, y), names) in enumerate(seen.items()):
        colour = COLOURS[i % len(COLOURS)]
        cx, cy = (x - x0) * scale + scale // 2, (y - y0) * scale + scale // 2
        for k in range(-7, 8):
            dot(cx + k, cy, colour)
            dot(cx, cy + k, colour)
        label = ", ".join(names)
        print("%-16s %4d,%-4d %s" % (colour, x, y, label if len(label) < 150 else label[:150] + " ..."))
    png(out, w, h, rgb)
    print("picture: %s (land %d,%d to %d,%d at %dx)" % (out, x0, y0, x1, y1, scale))


def main():
    args = [a for a in sys.argv[1:] if a != "--all"]
    at = None
    if "--at" in args:
        i = args.index("--at")
        at = [int(v) for v in args[i + 1].split(",")]
        del args[i:i + 2]
    every = "--all" in sys.argv
    command = args[0] if args else "list"
    if command == "clear":
        for name in os.listdir(FOLDER) if os.path.isdir(FOLDER) else []: os.remove(os.path.join(FOLDER, name))
        return
    rows = records(every)
    if command == "list":
        for row in rows:
            if len(args) < 2 or row["kind"] == args[1]: print("%s %3d frame %6d %-12s %s" % (row["session"], row["n"], row["frame"], row["kind"], summary(row)))
        print("%d records in %s" % (len(rows), FOLDER))
        return
    row = next((r for r in reversed(rows) if r["n"] == int(args[1])), None)
    if not row: sys.exit("no record %s" % args[1])
    if command == "grid": print(os.path.join(FOLDER, row["grid"]))
    else: show(row, at, args[2] if len(args) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "out", "repro-%d.png" % row["n"]))


main()
