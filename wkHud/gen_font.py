# gen_font.py [ttf] [out]: exports a font to the atlas file wkHud draws HUD text with (default: Outfit Medium).
# Format: "WKF1", atlas w, h (u32), em, ascent, descent, cap height (f32), glyph count (u32),
# then per glyph: code (u32), x, y, w, h in the atlas (u16), left, top from the baseline, advance (f32), then w*h coverage bytes.
import os, struct, sys
from PIL import Image, ImageDraw, ImageFont

EM = 64        # glyph size in the atlas; text is scaled down from this
MARGIN = 6     # empty pixels kept around each glyph inside its rectangle, so scaled-down copies do not cut or bleed
ATLAS_W = 1024

here = os.path.dirname(os.path.abspath(__file__))
# Fonts installed for one user live under the local application data folder, the rest under Windows.
FOLDERS = [os.path.join(os.environ.get("LOCALAPPDATA", ""), "Microsoft", "Windows", "Fonts"), os.path.join(os.environ.get("WINDIR", r"C:\Windows"), "Fonts")]
ttf = sys.argv[1] if len(sys.argv) > 1 else "Outfit-Medium.ttf"
if not os.path.exists(ttf): ttf = next((os.path.join(d, ttf) for d in FOLDERS if os.path.exists(os.path.join(d, ttf))), ttf)
out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(here, "font", "hud.wkfont")
font = ImageFont.truetype(ttf, EM)
ascent, descent = font.getmetrics()
cap = -font.getbbox("H", anchor="ls")[1]

glyphs, x, y, row_h = [], 0, 0, 0
images = []
for code in range(0x20, 0x100):
    try: ch = bytes([code]).decode("cp1252")
    except UnicodeDecodeError: continue
    l, t, r, b = font.getbbox(ch, anchor="ls")
    w, h = max(r - l, 0) + 2 * MARGIN, max(b - t, 0) + 2 * MARGIN
    if x + w > ATLAS_W: x, y, row_h = 0, y + row_h, 0
    im = Image.new("L", (w, h), 0)
    ImageDraw.Draw(im).text((MARGIN - l, MARGIN - t), ch, font=font, fill=255, anchor="ls")
    images.append((im, x, y))
    glyphs.append((code, x, y, w, h, l - MARGIN, t - MARGIN, font.getlength(ch)))
    x += w
    row_h = max(row_h, h)
atlas_h = 1
while atlas_h < y + row_h: atlas_h *= 2
atlas = Image.new("L", (ATLAS_W, atlas_h), 0)
for im, gx, gy in images: atlas.paste(im, (gx, gy))
with open(out, "wb") as f:
    f.write(b"WKF1" + struct.pack("<II4fI", ATLAS_W, atlas_h, EM, ascent, descent, cap, len(glyphs)))
    for g in glyphs: f.write(struct.pack("<I4H3f", *g))
    f.write(atlas.tobytes())
atlas.save(os.path.splitext(out)[0] + ".png")
print("%s: %d glyphs, atlas %dx%d, cap height %d of %d" % (out, len(glyphs), ATLAS_W, atlas_h, cap, EM))
