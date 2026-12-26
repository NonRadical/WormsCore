# gen_track.py [--review name ...]: finds the worm's head in every frame of WA's worm sprites and writes track/head.wktrack.
# The worm art is drawn frame by frame, so a head or hat can only follow it with a table of where the head is in each frame.
# --review also writes track/review/<name>.png (frames enlarged, head circle and "up" line drawn in) for the named sheets, or "all".
# Circle colours: yellow = found by the eyes, orange = by body shape, red = filled in from neighbouring frames, green = set by hand.
# track/overrides.txt fixes sheets the tracker gets wrong: a line "sheet other" gives sheet the heads of other (same pose, other weapon).
# track/proposals.json holds a vision model's answers (ask_codex.py): where there is one it replaces the tracker's centre and tilt.
# track/corrections.json holds the values set by hand in the editor (editor.py); they replace both.
#
# File: "WKT3", sheet count (u32), then per sheet: name (16 bytes, zero padded), canvas w, h, frame count (u16 each),
# how WA plays the sheet (u16, from the sheet's own header: 1 loops, 2 plays forward then backward within one cycle),
# then per frame 16 bytes: flags (u8: 1 head found, 2 eyes seen, 4 eyes closed, 8 filled in from neighbouring frames, 16 set by hand,
# 32 clipped, 64 no head to draw, 128 centre and tilt from the vision model), head radius (u8, pixels), head centre x, y (i16, 1/16 pixel, canvas coordinates),
# tilt (i16, 1/100 degree, clockwise on screen, 0 = the standing pose), eye box left, top, right, bottom (u8 each, canvas pixels,
# right and bottom exclusive), clip angle (i16, 1/100 degree) and clip distance (i16, 1/16 pixel).
# After the sheets: a count (u32) and that many pairs (u16 each) of a WA sprite id and the index of the sheet it draws,
# from the engine's list of stock sprite ids; a sheet WA never draws by itself (the put-away sheets) has none.
# track/weapons.json holds the model's outlines of what the worm holds, per sheet and frame (ask_codex.py weapons); from them
# track/held.wkover is written: the pixels of held things, which the game draws again over a hat or head.
# track/held_fixes.json holds pixels set by hand in the editor's held mode, per sheet and frame: "on" and "off" lists of [x, y] over the outlines' answer.
# File: "WKO1", sheet count (u32), then per sheet: name (16 bytes), canvas w, h, frame count, unused (u16 each), 256 colours (r, g, b),
# then per frame: left, top, right, bottom (u8 each, right and bottom exclusive) and (right - left) * (bottom - top) colour numbers, 0 = nothing.
# Clip: with n = (-sin angle, cos angle), a canvas point p is hidden when p.n > distance (angle 0 = everything below a level line).
import json, math, os, re, struct, sys, time
import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "tools"))
import config

REFERENCE = ("wbrth1", 0)  # the standing worm: its colours are "skin", its head direction is tilt 0
SKIN_TOLERANCE = 40        # how far (RGB distance) a colour may be from the reference skin colours and still be skin
EYE_REACH = 9              # the head centre is looked for this close to the eyes, in pixels
NEAR_BEST = 0.04           # head placings this close to the best fit count as equally good; the steadiest one wins
EYE_SURROUND = 0.5         # share of the pixels around a white blob that must be skin for it to be an eye and not a weapon part
NOT_WORMS = {"wcrate0", "wcrate1", "wcrate2", "wcratev", "woman", "wexhaust", "wjetflmb", "wjetflmd"}  # w* sheets of other things
OUTLIER = 6                # pixels a head may sit from the middle of its neighbours' heads before the frame is thrown out
FOUND, EYES, CLOSED, FILLED, HAND, CLIPPED, NO_HEAD, MODEL = 1, 2, 4, 8, 16, 32, 64, 128
TRACK = os.path.join(HERE, "track")


def read_dir(path):
    data = open(path, "rb").read()
    assert data[:4] == b"DIR\x1a", "not a .dir archive"
    table = struct.unpack_from("<I", data, 8)[0]
    files = {}
    for bucket in range(1024):
        entry = struct.unpack_from("<I", data, table + 4 + bucket * 4)[0]
        while entry:
            following, offset, length = struct.unpack_from("<III", data, table + entry)
            name = data[table + entry + 12:data.index(b"\0", table + entry + 12)].decode("latin1").lower()
            files[name] = data[offset:offset + length]
            entry = following
    return files


def unpack(src, size):
    # WA's sprite compression: a byte under 0x80 is a pixel, otherwise a copy from earlier output.
    out = bytearray()
    at = 0
    while at < len(src) and len(out) < size:
        b = src[at]
        if b < 0x80:
            out.append(b)
            at += 1
            continue
        if at + 1 >= len(src): break
        distance = ((b << 8) | src[at + 1]) & 0x7FF
        count = (b >> 3) & 0xF
        if count:
            distance += 1
            count += 2
            at += 2
        else:
            if distance == 0 or at + 2 >= len(src): break
            count = src[at + 2] + 18
            at += 3
        for _ in range(count):
            out.append(out[-distance] if distance <= len(out) else 0)
    return bytes(out)


class Sheet:
    def __init__(self, name, data):
        self.name = name
        flags, colours = struct.unpack_from("<HH", data, 8)
        self.palette = np.zeros((256, 3), int)
        for i in range(colours):
            self.palette[i + 1] = tuple(data[12 + i * 3:15 + i * 3])
        at = 12 + colours * 3
        packed = []
        if flags & 0x4000:
            count = struct.unpack_from("<H", data, at)[0]
            at = (at + 2 + 3) & ~3
            for _ in range(count):
                offset, _, size = struct.unpack_from("<III", data, at)
                packed.append((offset, size))
                at += 12
        _, _, self.play, self.w, self.h, count = struct.unpack_from("<HHHHHH", data, at)
        self.play &= 3
        at = (at + 12 + 3) & ~3
        if count & 0x8000: count = 1
        pixels = data[at + count * 12:]
        unpacked = {}
        self.frames = []
        for i in range(count):
            offset, x0, y0, x1, y1 = struct.unpack_from("<IHHHH", data, at + i * 12)
            canvas = np.zeros((self.h, self.w), np.uint8)
            w, h = x1 - x0, y1 - y0
            if w > 0 and h > 0:
                if packed:
                    block = offset >> 24
                    if block not in unpacked: unpacked[block] = unpack(pixels[packed[block][0]:], packed[block][1])
                    source, offset = unpacked[block], offset & 0xFFFFFF
                else:
                    source = pixels
                part = source[offset:offset + w * h]
                if len(part) == w * h and y1 <= self.h and x1 <= self.w:
                    canvas[y0:y1, x0:x1] = np.frombuffer(part, np.uint8).reshape(h, w)
            self.frames.append(canvas)


def grow(mask, diagonal=False):
    p = np.pad(mask, 1)
    out = p[1:-1, 1:-1] | p[:-2, 1:-1] | p[2:, 1:-1] | p[1:-1, :-2] | p[1:-1, 2:]
    if diagonal: out = out | p[:-2, :-2] | p[:-2, 2:] | p[2:, :-2] | p[2:, 2:]
    return out


def shrink(mask, diagonal=False):
    return ~grow(~mask, diagonal)


def depth(mask):
    # How many layers deep each pixel sits inside the mask, alternating neighbourhoods so the layers are roundish.
    out = np.zeros(mask.shape, int)
    step = 0
    while mask.any():
        out += mask
        mask = shrink(mask, step % 2 == 1)
        step += 1
    return out


def blobs(mask):
    seen = np.zeros(mask.shape, bool)
    for y, x in zip(*np.nonzero(mask)):
        if seen[y, x]: continue
        stack, blob = [(y, x)], []
        seen[y, x] = True
        while stack:
            cy, cx = stack.pop()
            blob.append((cy, cx))
            for ny in (cy - 1, cy, cy + 1):
                for nx in (cx - 1, cx, cx + 1):
                    if 0 <= ny < mask.shape[0] and 0 <= nx < mask.shape[1] and mask[ny, nx] and not seen[ny, nx]:
                        seen[ny, nx] = True
                        stack.append((ny, nx))
        yield blob


def skin_colours(sheet, reference):
    distance = np.abs(sheet.palette[:, None, :] - reference[None, :, :]).sum(axis=2).min(axis=1)
    out = distance <= SKIN_TOLERANCE
    out[0] = False
    return out


def turn_between(a, b):
    return abs((a - b + 180) % 360 - 180)


def fit_head(whole, ex, ey, model, previous):
    # The head is a disc of known size with the eyes a known distance from its middle.
    # Try the disc all the way round the eyes and keep the placing that lies most inside the worm.
    radius, reach, zero = model
    yy, xx = np.mgrid[-radius:radius + 0.01:0.5, -radius:radius + 0.01:0.5]
    inside = xx ** 2 + yy ** 2 <= radius ** 2
    dx, dy = xx[inside], yy[inside]
    scores = []
    for angle in range(0, 360, 3):
        cx, cy = ex - math.cos(math.radians(angle)) * reach, ey - math.sin(math.radians(angle)) * reach
        px, py = np.floor(cx + dx).astype(int), np.floor(cy + dy).astype(int)
        ok = (px >= 0) & (py >= 0) & (px < whole.shape[1]) & (py < whole.shape[0])
        scores.append((whole[py[ok], px[ok]].sum() / len(dx), angle, cx, cy))
    best = max(scores)[0]
    target = zero if previous is None else previous
    _, angle, cx, cy = min((s for s in scores if s[0] >= best - NEAR_BEST), key=lambda s: turn_between(s[1], target))
    return cx, cy, angle


def eye_pixels(sheet, frame, skin_index):
    # The frame's opaque pixels, body, eye whites and pupils.
    rgb = sheet.palette[frame]
    opaque = frame > 0
    white = opaque & (rgb.min(axis=2) > 215)
    dark = opaque & (rgb.max(axis=2) < 70)
    skin = opaque & skin_index[frame]
    # With no skin colours at all (frozen, poisoned) every pixel that is not an eye counts as body.
    body = skin if skin.sum() >= 30 else opaque & ~white
    near_body = grow(grow(body))
    near_dark = grow(dark, True)
    eyes = np.zeros(frame.shape, bool)
    for blob in blobs(white):
        ys, xs = zip(*blob)
        if not (2 <= len(blob) <= 45 and near_body[ys, xs].any() and near_dark[ys, xs].any()): continue
        own = np.zeros(frame.shape, bool)
        own[ys, xs] = True
        around = grow(grow(own, True), True) & ~white & ~dark
        if around.sum() and body[around].sum() >= EYE_SURROUND * around.sum(): eyes[ys, xs] = True
    return opaque, body, eyes, dark & grow(eyes, True)


def track_frame(sheet, frame, skin_index, model=None, previous=None):
    opaque, body, eyes, pupils = eye_pixels(sheet, frame, skin_index)
    whole = body | eyes | pupils
    whole = whole | (opaque & shrink(grow(whole, True), True))
    if whole.sum() < 20: return None
    deep = depth(whole)
    ys, xs = np.nonzero(eyes | pupils)
    flags = FOUND
    box = (0, 0, 0, 0)
    if len(ys):
        flags |= EYES
        ex, ey = xs.mean() + 0.5, ys.mean() + 0.5
        box = (xs.min(), ys.min(), xs.max() + 1, ys.max() + 1)
        yy, xx = np.mgrid[0:frame.shape[0], 0:frame.shape[1]]
        near = (xx + 0.5 - ex) ** 2 + (yy + 0.5 - ey) ** 2 <= EYE_REACH ** 2
        deep = np.where(near, deep, 0)
    if deep.max() < 2: return None
    cy, cx = np.nonzero(deep >= deep.max())
    if not flags & EYES:
        # Without eyes take the highest of the thick parts: an upright worm's head is on top.
        cy, cx = np.nonzero(deep >= max(2, deep.max() - 1))
        top = cy <= cy.min() + 1
        cy, cx = cy[top], cx[top]
    x, y = cx.mean() + 0.5, cy.mean() + 0.5
    if flags & EYES and model:
        x, y, angle = fit_head(whole, ex, ey, model, previous)
        return [flags, model[0], x, y, angle, box]
    if flags & EYES:
        angle = math.degrees(math.atan2(ey - y, ex - x))
    else:
        # No eyes to go by: the head points away from the rest of the body.
        by, bx = np.nonzero(whole)
        # That is the head's "up", a quarter turn from where the standing worm's eyes are.
        angle = math.degrees(math.atan2(y - (by.mean() + 0.5), x - (bx.mean() + 0.5))) + 90 + (model[2] if model else 0)
        flags |= CLOSED
    return [flags, model[0] if model else int(deep.max()), x, y, angle, box]


def fill_gaps(rows):
    # A head far from where both neighbouring frames agree it is was a weapon part taken for eyes.
    for i in range(1, len(rows) - 1):
        before, here, after = rows[i - 1], rows[i], rows[i + 1]
        if not (before and here and after): continue
        if math.hypot(before[2] - after[2], before[3] - after[3]) > OUTLIER: continue
        if math.hypot(here[2] - (before[2] + after[2]) / 2, here[3] - (before[3] + after[3]) / 2) > OUTLIER: rows[i] = None
    known = [i for i, r in enumerate(rows) if r]
    if not known: return
    for i, r in enumerate(rows):
        if r: continue
        nearest = min(known, key=lambda k: abs(k - i))
        rows[i] = list(rows[nearest])
        rows[i][0] = (rows[i][0] | FILLED) & ~EYES
    # A frame with closed eyes (a blink) keeps the direction of the last frame that showed them.
    last = None
    for r in rows:
        if r[0] & EYES: last = r[4]
        elif last is not None and not r[0] & FILLED: r[4] = last


def review(sheet, rows, path, zero):
    scale, columns = 4, 16
    count = len(sheet.frames)
    lines = (count + columns - 1) // columns
    out = Image.new("RGB", (columns * sheet.w * scale, lines * sheet.h * scale), (40, 40, 70))
    draw = ImageDraw.Draw(out)
    for i, frame in enumerate(sheet.frames):
        ox, oy = (i % columns) * sheet.w * scale, (i // columns) * sheet.h * scale
        rgb = np.where((frame > 0)[..., None], sheet.palette[frame], (40, 40, 70)).astype(np.uint8)
        out.paste(Image.fromarray(rgb).resize((sheet.w * scale, sheet.h * scale), Image.NEAREST), (ox, oy))
        r = rows[i] if rows else None
        if not r: continue
        flags, radius, x, y, angle = r["flags"], r["radius"], r["x"], r["y"], r["tilt"] + zero
        colour = (0, 255, 0) if flags & HAND else (200, 120, 255) if flags & MODEL else (255, 255, 0) if flags & EYES else (255, 120, 0) if not flags & FILLED else (255, 0, 0)
        cx, cy = ox + x * scale, oy + y * scale
        draw.ellipse((cx - radius * scale, cy - radius * scale, cx + radius * scale, cy + radius * scale), outline=colour)
        up = math.radians(angle - zero - 90)
        draw.line((cx, cy, cx + math.cos(up) * (radius + 4) * scale, cy + math.sin(up) * (radius + 4) * scale), fill=(0, 255, 255))
    out.save(path)


def compute():
    # Runs the tracker over every worm sheet: returns the sheets and, per sheet, a list of rows (None when no worm was found).
    files = read_dir(os.path.join(config.GAME_DIR, "DATA", "Gfx", "Gfx.dir"))
    names = sorted(n[:-4] for n in files if n.startswith("w") and n.endswith(".spr") and n[:-4] not in NOT_WORMS)
    sheets = {n: Sheet(n, files[n + ".spr"]) for n in names}
    standing = sheets[REFERENCE[0]]
    frame = standing.frames[REFERENCE[1]]
    used = standing.palette[np.unique(frame[frame > 0])]
    reference = used[(used.min(axis=1) <= 215) & (used.max(axis=1) >= 70)]
    _, radius, x, y, zero, box = track_frame(standing, frame, skin_colours(standing, reference))
    reach = math.hypot((box[0] + box[2]) / 2 - x, (box[1] + box[3]) / 2 - y)
    model = (radius, reach, zero)
    print("head model: radius %d px, eyes %.1f px from the middle" % (radius, reach))
    tracks = {}
    for name, sheet in sheets.items():
        skin = skin_colours(sheet, reference)
        rows, previous = [], None
        for f in sheet.frames:
            row = track_frame(sheet, f, skin, model, previous)
            if row and row[0] & EYES: previous = row[4]
            rows.append(row)
        fill_gaps(rows)
        tracks[name] = rows if all(rows) else None
    overrides = os.path.join(TRACK, "overrides.txt")
    if os.path.exists(overrides):
        for line in open(overrides, encoding="utf-8"):
            parts = line.split("#")[0].split()
            if len(parts) != 2: continue
            name, other = parts
            if tracks.get(name) and tracks.get(other) and len(tracks[name]) == len(tracks[other]): tracks[name] = [list(r) for r in tracks[other]]
            else: print("override not used: " + line.strip())
    for name, rows in tracks.items():
        if not rows: continue
        tracks[name] = [{"flags": int(f), "radius": int(min(r, 255)), "x": round(float(x), 3), "y": round(float(y), 3),
                         "tilt": round((float(a) - zero + 180) % 360 - 180, 2), "box": [int(v) for v in b]} for f, r, x, y, a, b in rows]
    return sheets, tracks, radius


def apply_proposals(sheets, tracks, radius):
    # The vision model's answers over the tracker's rows; also returns per sheet how far the two are apart at worst (pixels plus degrees / 10).
    path = os.path.join(TRACK, "proposals.json")
    proposals = {}
    # The file may be half written while ask_codex.py runs: try again a few times.
    for _ in range(20):
        try:
            if os.path.exists(path): proposals = json.load(open(path, encoding="utf-8"))
            break
        except ValueError:
            time.sleep(0.1)
    out, apart = {}, {}
    for name, rows in tracks.items():
        answers = proposals.get(name)
        if not answers or len(answers) != len(sheets[name].frames):
            out[name] = rows
            continue
        sheet = sheets[name]
        rows = [dict(r) for r in rows] if rows else [{"flags": FILLED, "radius": radius, "x": sheet.w / 2, "y": sheet.h / 2, "tilt": 0, "box": [0, 0, 0, 0]} for _ in answers]
        worst = 0
        for row, answer in zip(rows, answers):
            if answer["head_visible"]: worst = max(worst, math.hypot(answer["x"] - row["x"], answer["y"] - row["y"]) + turn_between(answer["tilt"], row["tilt"]) / 10)
            row["x"], row["y"] = float(answer["x"]), float(answer["y"])
            row["tilt"] = round((float(answer["tilt"]) + 180) % 360 - 180, 2)
            row["flags"] |= MODEL | FOUND
            if not answer["head_visible"]: row["flags"] |= NO_HEAD
        out[name], apart[name] = rows, round(worst, 1)
    return out, apart


def load_corrections():
    path = os.path.join(TRACK, "corrections.json")
    if not os.path.exists(path): return {"sheets": {}}
    return json.load(open(path, encoding="utf-8"))


def apply_corrections(sheets, tracks, corrections, radius):
    out = {}
    for name, rows in tracks.items():
        frames = corrections.get("sheets", {}).get(name, {}).get("frames", {})
        if not rows:
            if not frames:
                out[name] = None
                continue
            sheet = sheets[name]
            rows = [{"flags": FILLED, "radius": radius, "x": sheet.w / 2, "y": sheet.h / 2, "tilt": 0, "box": [0, 0, 0, 0]} for _ in sheet.frames]
        rows = [dict(r, clip=None) for r in rows]
        for key, fix in frames.items():
            if not key.isdigit() or int(key) >= len(rows): continue
            row = rows[int(key)]
            row["flags"] |= HAND | FOUND
            for field in ("x", "y", "tilt"):
                if field in fix: row[field] = float(fix[field])
            if fix.get("clip"):
                row["clip"] = [float(fix["clip"][0]), float(fix["clip"][1])]
                row["flags"] |= CLIPPED
            if "hidden" in fix: row["flags"] = row["flags"] | NO_HEAD if fix["hidden"] else row["flags"] & ~NO_HEAD
        out[name] = rows
    return out


def worm_coloured(palette):
    # Skin pinks and the browns of the worm's own outline, as against the colours of things it holds.
    r, g, b = palette[:, 0], palette[:, 1], palette[:, 2]
    return (r - g >= 8) & (np.abs(g - b) <= 10)


def held_mask(sheet, frame, outlines, eyes=None):
    # The frame's pixels inside the outlines; within a pixel of an outline's edge only pixels that are not worm coloured (nor eyes, when given) count.
    fine = 8
    picture = Image.new("L", (sheet.w * fine, sheet.h * fine), 0)
    draw = ImageDraw.Draw(picture)
    for outline in outlines:
        if len(outline) >= 3: draw.polygon([(x * fine, y * fine) for x, y in outline], fill=255)
    inside = np.asarray(picture.resize((sheet.w, sheet.h), Image.BOX)) >= 128
    core = shrink(inside)
    edge = grow(inside) & ~core
    if eyes is not None: edge = edge & ~eyes
    return (frame > 0) & (core | (edge & ~worm_coloured(sheet.palette)[frame]))


BARE = ("wutllnk", "wutllnkd", "wutllnku")  # the worm taking out something that is not drawn: the same poses as the *lnk and *bak sheets, with nothing over the eyes
EYE_SHIFT = 3                               # a frame is laid over a bare one up to this many pixels off
EYE_REFS, EYES_OF, OWN_EYES, SKIN = [], {}, {}, []


def skin_reference():
    # The standing worm's skin colours, as compute() takes them.
    if not SKIN:
        files = read_dir(os.path.join(config.GAME_DIR, "DATA", "Gfx", "Gfx.dir"))
        standing = Sheet(REFERENCE[0], files[REFERENCE[0] + ".spr"])
        first = standing.frames[REFERENCE[1]]
        used = standing.palette[np.unique(first[first > 0])]
        SKIN.append(used[(used.min(axis=1) <= 215) & (used.max(axis=1) >= 70)])
        SKIN.append(files)
    return SKIN[0]


def own_eyes(sheet, i):
    # The eye whites and pupils the tracker's eye finder sees in the frame itself.
    key = sheet.name, i
    if key not in OWN_EYES:
        _, _, eyes, pupils = eye_pixels(sheet, sheet.frames[i], skin_colours(sheet, skin_reference()))
        OWN_EYES[key] = eyes | pupils
    return OWN_EYES[key]


def bare_eyes(sheet, i):
    # The frame's pixels that are the worm's eyes going by the bare sheets: the bare frame and offset with the most pixels in common is found,
    # and what is the same as its eyes (and a pixel round them) is eye. The model often takes eye pixels beside a weapon for part of it.
    key = sheet.name, i
    if key in EYES_OF: return EYES_OF[key]
    if not EYE_REFS:
        reference, files = skin_reference(), SKIN[1]
        for name in BARE:
            bare = Sheet(name, files[name + ".spr"])
            for frame in bare.frames:
                _, _, eyes, pupils = eye_pixels(bare, frame, skin_colours(bare, reference))
                EYE_REFS.append((np.where((frame > 0)[..., None], bare.palette[frame], -1), grow(eyes | pupils, True)))
    frame = sheet.frames[i]
    out = np.zeros(frame.shape, bool)
    if frame.shape == EYE_REFS[0][1].shape:
        rgb = np.where((frame > 0)[..., None], sheet.palette[frame], -2)
        most = -1
        for colours, eyes in EYE_REFS:
            for dy in range(-EYE_SHIFT, EYE_SHIFT + 1):
                for dx in range(-EYE_SHIFT, EYE_SHIFT + 1):
                    same = (rgb == np.roll(colours, (dy, dx), (0, 1))).all(axis=2)
                    if same.sum() > most: most, out = same.sum(), same & np.roll(eyes, (dy, dx), (0, 1))
    EYES_OF[key] = out
    return out


def load_weapons():
    path = os.path.join(TRACK, "weapons.json")
    for _ in range(20):
        try:
            return json.load(open(path, encoding="utf-8")) if os.path.exists(path) else {}
        except ValueError:
            time.sleep(0.1)
    return {}


def load_held_fixes():
    path = os.path.join(TRACK, "held_fixes.json")
    return json.load(open(path, encoding="utf-8")) if os.path.exists(path) else {}


def held_pixels(sheet, i, outlines, fix):
    # A frame's held pixels: the outlines' answer with the pixels set by hand over it.
    frame = sheet.frames[i]
    # Eyes are kept out two ways: the frame's own eyes at an outline's edge, and what matches a bare worm's eyes anywhere.
    mask = held_mask(sheet, frame, outlines, own_eyes(sheet, i)) & ~bare_eyes(sheet, i) if outlines else np.zeros(frame.shape, bool)
    for key, value in (("on", True), ("off", False)):
        for x, y in (fix or {}).get(key, []):
            if 0 <= x < sheet.w and 0 <= y < sheet.h: mask[y, x] = value
    return mask & (frame > 0)


def write_held(sheets):
    weapons, fixes = load_weapons(), load_held_fixes()
    empty = lambda n: [[] for _ in sheets[n].frames]
    weapons = {n: weapons[n] if len(weapons.get(n, [])) == len(sheets[n].frames) else empty(n) for n in sheets}
    kept = [n for n in sorted(sheets) if any(weapons[n]) or any(f.get("on") for f in fixes.get(n, {}).get("frames", {}).values())]
    path = os.path.join(TRACK, "held.wkover")
    with open(path + ".tmp", "wb") as out:
        out.write(b"WKO1" + struct.pack("<I", len(kept)))
        for name in kept:
            sheet = sheets[name]
            out.write(name.encode("latin1")[:15].ljust(16, b"\0") + struct.pack("<HHHH", sheet.w, sheet.h, len(sheet.frames), 0))
            out.write(bytes(int(v) for v in sheet.palette.reshape(-1)))
            for i, frame in enumerate(sheet.frames):
                mask = held_pixels(sheet, i, weapons[name][i], fixes.get(name, {}).get("frames", {}).get(str(i)))
                ys, xs = np.nonzero(mask)
                if not len(ys) or sheet.w > 255 or sheet.h > 255:
                    out.write(bytes(4))
                    continue
                box = xs.min(), ys.min(), xs.max() + 1, ys.max() + 1
                out.write(bytes(int(v) for v in box) + np.where(mask, frame, 0)[box[1]:box[3], box[0]:box[2]].astype(np.uint8).tobytes())
    os.replace(path + ".tmp", path)
    return kept


def clamp16(value):
    return max(-32768, min(32767, round(value)))


def sprite_ids():
    # WA's sprite id for each sheet name; a name ending in _2 is the same sheet loaded a second time.
    path = os.path.join(HERE, "..", "WormForge-engine", "crates", "gfx", "src", "stock_ids.rs")
    return [(re.sub(r"_\d+$", "", name), int(number)) for name, number in re.findall(r'\("(\w+)", (\d+)\)', open(path, encoding="utf-8").read())]


def write(sheets, tracks):
    kept = [n for n in sorted(tracks) if tracks[n]]
    path = os.path.join(TRACK, "head.wktrack")
    with open(path + ".tmp", "wb") as out:
        out.write(b"WKT3" + struct.pack("<I", len(kept)))
        for name in kept:
            sheet = sheets[name]
            out.write(name.encode("latin1")[:15].ljust(16, b"\0") + struct.pack("<HHHH", sheet.w, sheet.h, len(sheet.frames), sheet.play))
            for r in tracks[name]:
                tilt = (r["tilt"] + 180) % 360 - 180
                clip = r.get("clip") or [0, 0]
                out.write(struct.pack("<BBhhh4Bhh", r["flags"], r["radius"], clamp16(r["x"] * 16), clamp16(r["y"] * 16), clamp16(tilt * 100), *r["box"],
                                      clamp16(((clip[0] + 180) % 360 - 180) * 100), clamp16(clip[1] * 16)))
        pairs = [(number, kept.index(name)) for name, number in sprite_ids() if name in kept]
        out.write(struct.pack("<I", len(pairs)) + b"".join(struct.pack("<HH", *pair) for pair in sorted(pairs)))
    os.replace(path + ".tmp", path)
    return kept


def main():
    os.makedirs(TRACK, exist_ok=True)
    sheets, auto, radius = compute()
    auto, _ = apply_proposals(sheets, auto, radius)
    tracks = apply_corrections(sheets, auto, load_corrections(), radius)
    kept = write(sheets, tracks)
    print("%d sheets with something held" % len(write_held(sheets)))
    rows = [r for n in kept for r in tracks[n]]
    hand = sum(1 for r in rows if r["flags"] & HAND)
    model = sum(1 for r in rows if r["flags"] & MODEL and not r["flags"] & HAND)
    rest = [r for r in rows if not r["flags"] & (HAND | MODEL)]
    eyes = sum(1 for r in rest if r["flags"] & EYES)
    filled = sum(1 for r in rest if r["flags"] & FILLED)
    print("%d sheets, %d frames tracked: %d by the eyes, %d by body shape, %d filled in from neighbours, %d by the vision model, %d set by hand"
          % (len(kept), len(rows), eyes, len(rest) - eyes - filled, filled, model, hand))
    print("no worm found in: " + " ".join(n for n in sorted(tracks) if not tracks[n]))
    if "--review" in sys.argv:
        os.makedirs(os.path.join(TRACK, "review"), exist_ok=True)
        wanted = sys.argv[sys.argv.index("--review") + 1:]
        for name in (kept if wanted == ["all"] else wanted):
            review(sheets[name], tracks[name], os.path.join(TRACK, "review", name + ".png"), 0)


if __name__ == "__main__":
    main()
