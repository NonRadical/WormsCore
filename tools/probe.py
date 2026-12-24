# probe.py <label> <site>...: hide only those wkHud sites, screenshot the match, save a montage of the UI areas.
import os, subprocess, sys, time
from PIL import Image
here = os.path.dirname(os.path.abspath(__file__))
label, keys = sys.argv[1], sys.argv[2:]
subprocess.check_call([sys.executable, "-I", os.path.join(here, "hud.py"), "show"])
if keys: subprocess.check_call([sys.executable, "-I", os.path.join(here, "hud.py"), "hide"] + keys)
time.sleep(0.4)
full = os.path.join(here, "out", "_full.png")
subprocess.check_call(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", os.path.join(here, "shot.ps1"), "-Class", "Afx", "-Out", full], stdout=subprocess.DEVNULL)
subprocess.check_call([sys.executable, "-I", os.path.join(here, "hud.py"), "show"])
im = Image.open(full); W, H = im.size
world = im.crop((0, 30, W, H - 80)).resize((W // 2, (H - 110) // 2), Image.BILINEAR)
strip = im.crop((0, H - 80, W, H))
left, mid, right = strip.crop((0, 0, 320, 80)), strip.crop((W // 2 - 160, 0, W // 2 + 160, 80)), strip.crop((W - 320, 0, W, 80))
out = Image.new("RGB", (W // 2, world.size[1] + 84), (255, 0, 255))
out.paste(world, (0, 0)); out.paste(left, (0, world.size[1] + 4)); out.paste(mid, (322, world.size[1] + 4)); out.paste(right, (644, world.size[1] + 4))
out.save(os.path.join(here, "out", label + ".png"))
