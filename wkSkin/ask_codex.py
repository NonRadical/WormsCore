# ask_codex.py eval [n] | run [n] | sheet <name ...>: asks a vision model, through the codex command line tool, where the worm's head is.
# eval asks about sheets already reviewed in the editor and prints how far the answers are from them, against the tracker's own error.
# run asks about sheets not reviewed yet and keeps the answers in track/proposals.json (nothing else is changed).
# Each sheet is sent as pictures of its frames enlarged, with a pixel grid and rulers so positions can be read off.
import json, math, os, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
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


def pictures(sheet, folder):
    cell = sheet.w * SCALE + MARGIN, sheet.h * SCALE + MARGIN
    out = []
    for first in range(0, len(sheet.frames), PER_PICTURE):
        count = min(PER_PICTURE, len(sheet.frames) - first)
        lines = (count + COLUMNS - 1) // COLUMNS
        picture = Image.new("RGB", (min(count, COLUMNS) * cell[0] + 6, lines * (cell[1] + 22) + 6), (255, 255, 255))
        draw = ImageDraw.Draw(picture)
        for k in range(count):
            frame = sheet.frames[first + k]
            ox, oy = 3 + (k % COLUMNS) * cell[0] + MARGIN, 3 + (k // COLUMNS) * (cell[1] + 22) + 22 + MARGIN
            rgb = np.where((frame > 0)[..., None], sheet.palette[frame], (120, 140, 170)).astype(np.uint8)
            picture.paste(Image.fromarray(rgb).resize((sheet.w * SCALE, sheet.h * SCALE), Image.NEAREST), (ox, oy))
            draw.text((ox, oy - MARGIN - 18), "frame %d" % (first + k), fill=(0, 0, 0))
            for v in range(0, sheet.w + 1, 10):
                draw.line((ox + v * SCALE, oy, ox + v * SCALE, oy + sheet.h * SCALE), fill=(170, 185, 205))
                draw.text((ox + v * SCALE - 6, oy - 14), str(v), fill=(0, 0, 0))
            for v in range(0, sheet.h + 1, 10):
                draw.line((ox, oy + v * SCALE, ox + sheet.w * SCALE, oy + v * SCALE), fill=(170, 185, 205))
                draw.text((ox - MARGIN + 2, oy + v * SCALE - 6), str(v), fill=(0, 0, 0))
        path = os.path.join(folder, "%s_%02d.png" % (sheet.name, first // PER_PICTURE))
        picture.save(path)
        out.append(path)
    return out


def codex():
    found = shutil.which("codex") or os.path.join(os.path.expanduser("~"), ".codex", ".sandbox-bin", "codex.exe")
    assert os.path.exists(found), "the codex command line tool was not found"
    return found


def ask(sheet):
    # One codex run per sheet, in an empty folder so the model sees nothing but the pictures.
    folder = tempfile.mkdtemp(prefix="wkskin_")
    try:
        images = pictures(sheet, folder)
        json.dump(SCHEMA, open(os.path.join(folder, "schema.json"), "w"))
        answer = os.path.join(folder, "answer.json")
        command = [codex(), "exec", "-m", MODEL, "-s", "read-only", "--ephemeral", "--skip-git-repo-check", "-C", folder,
                   "--output-schema", os.path.join(folder, "schema.json"), "-o", answer]
        for image in images: command += ["-i", image]
        command += ["--", PROMPT % (sheet.w, sheet.h, len(sheet.frames), SCALE, len(sheet.frames))]
        done = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", stdin=subprocess.DEVNULL, timeout=900)
        if not os.path.exists(answer): return None, (done.stderr or done.stdout)[-600:]
        frames = {f["frame"]: f for f in json.load(open(answer, encoding="utf-8"))["frames"]}
        if sorted(frames) != list(range(len(sheet.frames))): return None, "answer covers %d of %d frames" % (len(frames), len(sheet.frames))
        return [frames[i] for i in range(len(sheet.frames))], None
    except Exception as error:
        return None, str(error)
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def turn(a, b):
    return abs((a - b + 180) % 360 - 180)


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "eval"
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
