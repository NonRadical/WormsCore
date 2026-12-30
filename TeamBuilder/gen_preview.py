# gen_preview.py: writes preview/worm.png and preview/worm.json, the standing worm the team builder shows hats on.
# The picture is frame 1 of the game's idle sheet (wbrth1), read from the installed game; the head's place comes from wkSkin's track file.
# The output is the game's art, so it is not kept in git: run this once before building, and the build copies it beside the exe.
import json, os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "wkSkin"))
import gen_track
import numpy as np
from PIL import Image

SHEET, FRAME = "wbrth1", 1


def head(path):
    data = open(path, "rb").read()
    at = 8
    for _ in range(struct.unpack_from("<I", data, 4)[0]):
        name = data[at:at + 16].split(b"\0")[0].decode("latin1")
        count = struct.unpack_from("<H", data, at + 20)[0]
        if name == SHEET:
            _, radius, x, y, tilt = struct.unpack_from("<BBhhh", data, at + 24 + FRAME * 16)
            return {"x": x / 16, "y": y / 16, "radius": radius, "tilt": tilt / 100}
        at += 24 + count * 16
    raise SystemExit(SHEET + " is not in " + path)


def main():
    files = gen_track.read_dir(os.path.join(gen_track.config.GAME_DIR, "DATA", "Gfx", "Gfx.dir"))
    sheet = gen_track.Sheet(SHEET, files[SHEET + ".spr"])
    frame = sheet.frames[FRAME]
    picture = np.zeros((sheet.h, sheet.w, 4), np.uint8)
    picture[..., :3] = sheet.palette[frame]
    picture[..., 3] = (frame > 0) * 255
    out = os.path.join(HERE, "preview")
    os.makedirs(out, exist_ok=True)
    Image.fromarray(picture, "RGBA").save(os.path.join(out, "worm.png"))
    place = head(os.path.join(HERE, "..", "wkSkin", "track", "head.wktrack"))
    json.dump(place, open(os.path.join(out, "worm.json"), "w"))
    print("wrote preview/worm.png and worm.json", place)


main()
