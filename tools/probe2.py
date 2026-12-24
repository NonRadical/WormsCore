# probe2.py <out> <region> <sites> + <sites> + ...: one crop per hide-set, stacked top to bottom (first row hides nothing).
# region: left | mid | right | bottom | top | world | x0,y0,x1,y1 (window pixels, negative counts from the far edge)
import os, subprocess, sys, time
from PIL import Image
here = os.path.dirname(os.path.abspath(__file__))
out, region = sys.argv[1], sys.argv[2]
sets = [[]]
for a in sys.argv[3:]:
    if a == "+": sets.append([])
    else: sets[-1].append(a)
sets = [[]] + [s for s in sets if s]
def hud(*a): subprocess.check_call([sys.executable, "-I", os.path.join(here, "hud.py")] + list(a))
rows = []
for s in sets:
    hud("show")
    if s: hud("hide", *s)
    time.sleep(0.35)
    full = os.path.join(here, "out", "_full.png")
    subprocess.check_call(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", os.path.join(here, "shot.ps1"), "-Class", "Afx", "-Out", full], stdout=subprocess.DEVNULL)
    im = Image.open(full); W, H = im.size
    boxes = {"left": (0, H - 80, 330, H), "mid": (W // 2 - 170, H - 60, W // 2 + 170, H), "right": (W - 330, H - 60, W, H),
             "bottom": (0, H - 80, W, H), "top": (W // 2 - 480, 30, W // 2 + 480, 130), "world": (0, 30, W, H)}
    if region in boxes: box = boxes[region]
    else:
        v = [int(x) for x in region.split(",")]
        box = tuple(c if c >= 0 else (W if i % 2 == 0 else H) + c for i, c in enumerate(v))
    c = im.crop(box)
    if c.size[0] > 1000: c = c.resize((1000, c.size[1] * 1000 // c.size[0]), Image.BILINEAR)
    rows.append(c)
hud("show")
sheet = Image.new("RGB", (max(r.size[0] for r in rows), sum(r.size[1] + 4 for r in rows)), (255, 0, 255))
y = 0
for r in rows:
    sheet.paste(r, (0, y)); y += r.size[1] + 4
sheet.save(os.path.join(here, "out", out + ".png"))
print("rows:", " | ".join(" ".join(s) or "(none)" for s in sets))
