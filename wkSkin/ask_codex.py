# ask_codex.py eval [n] | run [n] | sheet <name ...>: asks a vision model, through the codex command line tool, where the worm's head is.
# eval asks about sheets already reviewed in the editor and prints how far the answers are from them, against the tracker's own error.
# run asks about sheets not reviewed yet and keeps the answers in track/proposals.json (nothing else is changed).
# weapons [n] | weapon <name ...>: a second pass that asks for outlines of what the worm holds, kept in track/weapons.json (see gen_track.py).
# The editor's held mode calls reask() for one sheet: frames set right by hand go along as examples, notes (rings with a text) say what was wrong, and the other frames are answered again.
# again [n]: the weapons pass over every sheet afresh, into track/weapons.again.json.
# Each sheet is sent as pictures of its frames enlarged, with a pixel grid and rulers so positions can be read off.
import json, math, os, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor, as_completed
import numpy as np
from PIL import Image, ImageDraw
import gen_track
import editor

MODEL = "gpt-6.3-astra"
SCALE = 10            # screen pixels per sprite pixel in the pictures
PER_PICTURE = 6       # frames in one picture
COLUMNS = 3
MARGIN = 26           # room for the rulers round each frame
PARALLEL = 4
PROPOSALS = os.path.join(gen_track.TRACK, "proposals.json")
SCHEMA = {"type": "object", "additionalProperties": False, "required": ["frames"], "properties": {"frames": {"type": "array", "items": {
    "type": "object", "additionalProperties": False, "required": ["frame", "head_visible", "x", "y", "tilt"], "properties": {
        "frame": {"type": "integer"}, "head_visible": {"type": "boolean"}, "x": {"type": "number"}, "y": {"type": "number"}, "tilt": {"type": "number"}}}}}}
PROMPT = """The attached pictures show the frames of one animation of a small cartoon worm (pixel art, %d by %d pixel canvas, %d frames, numbered from 0).
Each frame is enlarged %d times, has its number above it, a light grid line every 10 canvas pixels and rulers along its top and left edge giving canvas pixel coordinates (x grows to the right, y grows downward).
The worm has a round head about 14 pixels across with two white eyes with dark pupils on it, on top of a tube-shaped body. It may hold a weapon or tool, which is not part of the head.
For every frame give:
- x, y: the centre of the round head in canvas pixels (the middle of the whole head ball, not of the eyes), to half a pixel.
- tilt: how far the head is turned, in degrees clockwise as seen on screen, from the upright pose. 0 means the top of the head points straight up, 90 means the top of the head points to the right, -90 to the left, 180 upside down. Judge it from where the top of the head is against the eyes and the neck.
- head_visible: false only when no head can be made out at all (the frame is empty, or the worm is a puff of smoke, or the head is fully hidden); then give your best guess for the rest.
The animation is continuous, so the head moves smoothly from frame to frame. Look at the pictures only: do not run commands or read files. Answer with one entry per frame, all %d frames, in order."""


def draw_frame(picture, draw, ox, oy, sheet, rgb, label):
    picture.paste(Image.fromarray(rgb).resize((sheet.w * SCALE, sheet.h * SCALE), Image.NEAREST), (ox, oy))
    draw.text((ox, oy - MARGIN - 18), label, fill=(0, 0, 0))
    for v in range(0, sheet.w + 1, 10):
        draw.line((ox + v * SCALE, oy, ox + v * SCALE, oy + sheet.h * SCALE), fill=(170, 185, 205))
        draw.text((ox + v * SCALE - 6, oy - 14), str(v), fill=(0, 0, 0))
    for v in range(0, sheet.h + 1, 10):
        draw.line((ox, oy + v * SCALE, ox + sheet.w * SCALE, oy + v * SCALE), fill=(170, 185, 205))
        draw.text((ox - MARGIN + 2, oy + v * SCALE - 6), str(v), fill=(0, 0, 0))


RING = (255, 120, 0)


def draw_rings(draw, ox, oy, notes):
    # A person's notes about a frame: a ring with a letter, the text goes in the prompt.
    for k, note in enumerate(notes):
        x, y, r = ox + note["x"] * SCALE, oy + note["y"] * SCALE, max(note["r"], 1) * SCALE
        draw.ellipse((x - r, y - r, x + r, y + r), outline=RING, width=3)
        draw.text((x + r * 0.72 + 4, y - r * 0.72 - 14), chr(65 + k), fill=RING)


def example_pictures(sheet, folder, examples, title="EXAMPLE frame %d", marked_title="EXAMPLE frame %d, held pixels in magenta", stem="example", notes=None):
    # Each example frame twice: as it is, and with the pixels a person marked as held in magenta.
    cell = sheet.w * SCALE + MARGIN, sheet.h * SCALE + MARGIN
    out = []
    for first in range(0, len(examples), 3):
        part = examples[first:first + 3]
        picture = Image.new("RGB", (2 * cell[0] + 6, len(part) * (cell[1] + 22) + 6), (255, 255, 255))
        draw = ImageDraw.Draw(picture)
        for k, (i, mask) in enumerate(part):
            frame = sheet.frames[i]
            rgb = np.where((frame > 0)[..., None], sheet.palette[frame], (120, 140, 170)).astype(np.uint8)
            marked = rgb.copy()
            marked[mask] = (255, 0, 255)
            oy = 3 + k * (cell[1] + 22) + 22 + MARGIN
            draw_frame(picture, draw, 3 + MARGIN, oy, sheet, rgb, title % i)
            draw_frame(picture, draw, 3 + cell[0] + MARGIN, oy, sheet, marked, marked_title % i)
            if notes: draw_rings(draw, 3 + cell[0] + MARGIN, oy, notes.get(i, []))
        path = os.path.join(folder, "%s_%s_%02d.png" % (sheet.name, stem, first // 3))
        picture.save(path)
        out.append(path)
    return out


def pictures(sheet, folder, only=None, notes=None):
    cell = sheet.w * SCALE + MARGIN, sheet.h * SCALE + MARGIN
    out = []
    shown = list(range(len(sheet.frames))) if only is None else only
    for first in range(0, len(shown), PER_PICTURE):
        count = min(PER_PICTURE, len(shown) - first)
        lines = (count + COLUMNS - 1) // COLUMNS
        picture = Image.new("RGB", (min(count, COLUMNS) * cell[0] + 6, lines * (cell[1] + 22) + 6), (255, 255, 255))
        draw = ImageDraw.Draw(picture)
        for k in range(count):
            frame = sheet.frames[shown[first + k]]
            ox, oy = 3 + (k % COLUMNS) * cell[0] + MARGIN, 3 + (k // COLUMNS) * (cell[1] + 22) + 22 + MARGIN
            rgb = np.where((frame > 0)[..., None], sheet.palette[frame], (120, 140, 170)).astype(np.uint8)
            draw_frame(picture, draw, ox, oy, sheet, rgb, "frame %d" % shown[first + k])
            if notes: draw_rings(draw, ox, oy, notes.get(shown[first + k], []))
        path = os.path.join(folder, "%s_%02d.png" % (sheet.name, first // PER_PICTURE))
        picture.save(path)
        out.append(path)
    return out


WEAPONS = os.path.join(gen_track.TRACK, "weapons.json")
WEAPONS_AGAIN = os.path.join(gen_track.TRACK, "weapons.again.json")
WEAPON_SCHEMA = {"type": "object", "additionalProperties": False, "required": ["frames"], "properties": {"frames": {"type": "array", "items": {
    "type": "object", "additionalProperties": False, "required": ["frame", "outlines"], "properties": {
        "frame": {"type": "integer"}, "outlines": {"type": "array", "items": {"type": "array", "items": {
            "type": "object", "additionalProperties": False, "required": ["x", "y"], "properties": {"x": {"type": "number"}, "y": {"type": "number"}}}}}}}}}}
WEAPON_PROMPT = """The attached pictures show the frames of one animation of a small cartoon worm (pixel art, %d by %d pixel canvas, %d frames, numbered from 0).
Each frame is enlarged %d times, has its number above it, a light grid line every 10 canvas pixels and rulers along its top and left edge giving canvas pixel coordinates (x grows to the right, y grows downward).
The worm is a pink tube with a round head and two white eyes. In some animations it holds or uses an object: a weapon, tool or other item (a bazooka, gun, grenade, bat, axe, bow, blow torch, dynamite, a remote control, a sheep and so on), often in front of its face or body.
For every frame give outlines: a list of polygons, each a list of points in canvas pixels (to half a pixel, 4 to 16 points, in order round the shape), that together tightly trace every such object, following its own edge where it lies over the worm.
The eyes (white with dark pupils and a rim of grey shading) are never part of the object, even where it touches or partly covers them: keep the outline off them.
Leave out the worm itself (body, head, eyes, eyebrows, mouth), and leave out anything worn on the head or body: hats, helmets, bandanas, headbands, hair, masks, glasses, clothes.
The one exception is the worm's hands: a hand that grips, carries or touches the object counts as part of it in every frame, so the outline must go round the whole hand (fingers and the short stub of arm up to where it joins the body) as well as the object. Do this the same way in every frame and in every variant of the animation.
Also leave out smoke, flames, flashes, sparks and motion streaks. A frame with no such object gets an empty list, and many animations have none at all.
Look at the pictures only: do not run commands or read files. Answer with one entry per frame, all %d frames, in order."""


def codex():
    found = shutil.which("codex") or os.path.join(os.path.expanduser("~"), ".codex", ".sandbox-bin", "codex.exe")
    assert os.path.exists(found), "the codex command line tool was not found"
    return found


def ask(sheet, prompt=PROMPT, schema=SCHEMA, examples=None, only=None, more="", notes=None, earlier=None):
    # One codex run per sheet, in an empty folder so the model sees nothing but the pictures.
    folder = tempfile.mkdtemp(prefix="wkskin_")
    try:
        images = (example_pictures(sheet, folder, examples) if examples else []) + pictures(sheet, folder, only, notes)
        # Frames with notes also go out with the answer the notes are about, so "this is missing" can be seen.
        if earlier: images += example_pictures(sheet, folder, earlier, "frame %d again", "frame %d, the EARLIER answer in magenta, with the rings", "earlier", notes)
        json.dump(schema, open(os.path.join(folder, "schema.json"), "w"))
        answer = os.path.join(folder, "answer.json")
        command = [codex(), "exec", "-m", MODEL, "-s", "read-only", "--ephemeral", "--skip-git-repo-check", "-C", folder,
                   "--output-schema", os.path.join(folder, "schema.json"), "-o", answer]
        for image in images: command += ["-i", image]
        text = prompt % (sheet.w, sheet.h, len(sheet.frames), SCALE, len(sheet.frames))
        wanted = list(range(len(sheet.frames))) if only is None else only
        if only is not None:
            whole = "Answer with one entry per frame, all %d frames, in order." % len(sheet.frames)
            assert whole in text
            text = text.replace(whole, "This time only frames %s are shown for answering. Answer with one entry for each of those frames, under the number on its label." % ", ".join(map(str, only)))
        command += ["--", text + more]
        done = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", stdin=subprocess.DEVNULL, timeout=900)
        if not os.path.exists(answer): return None, (done.stderr or done.stdout)[-600:]
        frames = {f["frame"]: f for f in json.load(open(answer, encoding="utf-8"))["frames"]}
        if sorted(frames) != wanted: return None, "answer covers %d of %d frames" % (len(frames), len(wanted))
        return [frames[i] for i in wanted], None
    except Exception as error:
        return None, str(error)
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def turn(a, b):
    return abs((a - b + 180) % 360 - 180)


EXAMPLES_PROMPT = """
The first pictures show EXAMPLE frames of this same animation, each twice: as it is, and with the pixels a person has marked as held painted magenta. Those marks are right.
Work out from them what counts as held here and what does not (which object, where its edge runs against the worm, what is left out), and judge every frame the same way."""
NOTES_PROMPT = """
A person checked an earlier answer for this animation and left notes about what was wrong with it. Follow them: they outrank your own judgement, and what a note says about one frame usually holds for the frames beside it too.
Where a note belongs to a place, an orange ring with a letter is drawn on that frame; the ring is not part of the sprite, it only points at the place (centre and radius are given in canvas pixels). The last pictures show such frames again with the earlier answer's held pixels in magenta, so you can see what the note is about.
"""
MAX_EXAMPLES = 9


def notes_text(note, notes):
    lines = ["About the whole animation: %s" % note] if note else []
    for i in sorted(notes):
        for k, n in enumerate(notes[i]):
            lines.append("Frame %d, ring %s (centre %g, %g, radius %g): %s" % (i, chr(65 + k), n["x"], n["y"], n["r"], n["text"]))
    return NOTES_PROMPT + "\n".join(lines) if lines else ""


def reask(sheet, outlines, fixes, progress=None, note=None):
    # Asks again about one sheet; returns the outlines per frame (examples keep theirs) or None and the problem.
    # Frames set by hand or marked right are examples; a frame with notes is asked again with its rings, unless it is marked right.
    # The other frames go out a few at a time, several requests at once, and progress(frames answered, frames asked) is called as answers come in.
    fixes = {int(k): f for k, f in fixes.items() if k.isdigit() and int(k) < len(sheet.frames)}
    notes = {i: f["notes"] for i, f in fixes.items() if f.get("notes") and not f.get("ok")}
    marked = sorted(i for i, f in fixes.items() if i not in notes and (f.get("on") or f.get("off") or f.get("ok")))
    if not marked and not notes and not note: return None, "no frame of this sheet is set by hand, marked as right or has a note yet"
    shown = marked if len(marked) <= MAX_EXAMPLES else [marked[round(k * (len(marked) - 1) / (MAX_EXAMPLES - 1))] for k in range(MAX_EXAMPLES)]
    examples = [(i, gen_track.held_pixels(sheet, i, outlines[i], fixes.get(i))) for i in shown]
    more = (EXAMPLES_PROMPT if examples else "") + notes_text(note, notes)
    todo = [i for i in range(len(sheet.frames)) if i not in marked]
    parts = [todo[k:k + PER_PICTURE] for k in range(0, len(todo), PER_PICTURE)]
    out, answered, problems = list(outlines), 0, []
    if progress: progress(0, len(todo))
    def one(part):
        earlier = [(i, gen_track.held_pixels(sheet, i, outlines[i], None)) for i in part if i in notes]
        return ask(sheet, WEAPON_PROMPT, WEAPON_SCHEMA, examples, part, more, notes, earlier)
    with ThreadPoolExecutor(PARALLEL) as pool:
        asked = {pool.submit(one, part): part for part in parts}
        for done in as_completed(asked):
            part, (rows, problem) = asked[done], done.result()
            if rows:
                for i, row in zip(part, rows): out[i] = [[[p["x"], p["y"]] for p in outline] for outline in row["outlines"] if len(outline) >= 3]
            else:
                problems.append("frames %d to %d: %s" % (part[0], part[-1], problem))
            answered += len(part)
            if progress: progress(answered, len(todo))
    if len(problems) == len(parts) and parts: return None, problems[0]
    return out, "; ".join(problems) or None


def weapons(mode):
    # Outlines per sheet and frame: { sheet: [ [ [[x, y], ...], ... ], ... ] }.
    sheets, _, _ = editor.load()
    # "again" asks about every sheet afresh into a file of its own, so the answers in use stay as they are until it is merged in.
    path = WEAPONS_AGAIN if mode == "again" else WEAPONS
    known = json.load(open(path, encoding="utf-8")) if os.path.exists(path) else {}
    names = sys.argv[2:] if mode == "weapon" else [n for n in sorted(sheets) if n not in known]
    if mode != "weapon" and len(sys.argv) > 2: names = names[:int(sys.argv[2])]
    print("asking %s about what the worm holds in %d sheets" % (MODEL, len(names)), flush=True)
    with ThreadPoolExecutor(PARALLEL) as pool:
        for name, (rows, problem) in zip(names, pool.map(lambda n: ask(sheets[n], WEAPON_PROMPT, WEAPON_SCHEMA), names)):
            if not rows:
                print("%-10s no answer: %s" % (name, problem), flush=True)
                continue
            known[name] = [[[[p["x"], p["y"]] for p in outline] for outline in row["outlines"] if len(outline) >= 3] for row in rows]
            with open(path + ".tmp", "w", encoding="utf-8") as out: json.dump(known, out, sort_keys=True)
            os.replace(path + ".tmp", path)
            print("%-10s %2d frames, %d with something held" % (name, len(rows), sum(1 for f in known[name] if f)), flush=True)


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "eval"
    if mode in ("weapons", "weapon", "again"): return weapons(mode)
    sheets, auto, radius = editor.load()
    corrections = gen_track.load_corrections()
    truth = gen_track.apply_corrections(sheets, auto, corrections, radius)
    reviewed = sorted(n for n, e in corrections["sheets"].items() if e.get("reviewed"))
    proposals = json.load(open(PROPOSALS, encoding="utf-8")) if os.path.exists(PROPOSALS) else {}
    if mode == "sheet": names = sys.argv[2:]
    elif mode == "eval": names = reviewed
    else: names = [n for n in sorted(sheets) if n not in reviewed and n not in proposals]
    if mode != "sheet" and len(sys.argv) > 2: names = names[:int(sys.argv[2])]
    print("asking %s about %d sheets" % (MODEL, len(names)))
    totals = []
    with ThreadPoolExecutor(PARALLEL) as pool:
        for name, (rows, problem) in zip(names, pool.map(lambda n: ask(sheets[n]), names)):
            if not rows:
                print("%-10s no answer: %s" % (name, problem))
                continue
            if mode != "eval":
                proposals[name] = rows
                with open(PROPOSALS + ".tmp", "w", encoding="utf-8") as out: json.dump(proposals, out, indent=1, sort_keys=True)
                os.replace(PROPOSALS + ".tmp", PROPOSALS)
            # Against the reviewed values when there are any, else against the tracker, to show how far the two disagree.
            known = [(a, b, t) for a, b, t in zip(rows, auto[name] or truth[name], truth[name]) if not t["flags"] & gen_track.NO_HEAD]
            if not known: continue
            far = [math.hypot(a["x"] - t["x"], a["y"] - t["y"]) for a, b, t in known]
            off = [turn(a["tilt"], t["tilt"]) for a, b, t in known]
            tracker_far = [math.hypot(b["x"] - t["x"], b["y"] - t["y"]) for a, b, t in known]
            tracker_off = [turn(b["tilt"], t["tilt"]) for a, b, t in known]
            hidden = sum(1 for a, t in zip(rows, truth[name]) if (not a["head_visible"]) == bool(t["flags"] & gen_track.NO_HEAD))
            print("%-10s %2d frames  model: %.1f px (worst %.1f), %.0f deg (worst %.0f)   tracker: %.1f px, %.0f deg   no-head agrees %d/%d"
                  % (name, len(known), np.mean(far), max(far), np.mean(off), max(off), np.mean(tracker_far), np.mean(tracker_off), hidden, len(rows)))
            totals.append((np.mean(far), np.mean(off), np.mean(tracker_far), np.mean(tracker_off)))
    if totals:
        print("mean over sheets  model: %.1f px, %.0f deg   tracker: %.1f px, %.0f deg" % tuple(np.mean(totals, axis=0)))


if __name__ == "__main__":
    main()
