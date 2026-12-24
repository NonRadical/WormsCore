# gen_hats.py: draws the placeholder hats in hats/ that wkSkin.dll puts on worms until teams bring their own.
# A hat picture is square with the head's middle at its middle; the head takes 0.4 of the width (HeadShare in src/skin.cpp).
# The worm faces left in the picture.
import os
from PIL import Image, ImageDraw

SIZE, OVER = 256, 4   # final size, and how many times larger it is drawn before shrinking for smooth edges
HERE = os.path.dirname(os.path.abspath(__file__))
OUTLINE = (30, 20, 30, 255)


def canvas():
    image = Image.new("RGBA", (SIZE * OVER, SIZE * OVER), (0, 0, 0, 0))
    return image, ImageDraw.Draw(image)


def at(*points):
    return [(x * OVER, y * OVER) for x, y in points]


def save(image, name):
    image.resize((SIZE, SIZE), Image.LANCZOS).save(os.path.join(HERE, "hats", name + ".png"))


def top_hat():
    image, draw = canvas()
    draw.rectangle(at((84, 14), (172, 92)), fill=(40, 40, 52, 255), outline=OUTLINE, width=3 * OVER)
    draw.rectangle(at((84, 70), (172, 88)), fill=(200, 40, 50, 255))
    draw.rounded_rectangle(at((58, 88), (198, 104)), radius=8 * OVER, fill=(40, 40, 52, 255), outline=OUTLINE, width=3 * OVER)
    save(image, "tophat")


def party():
    image, draw = canvas()
    draw.polygon(at((128, 4), (86, 100), (170, 100)), fill=(250, 210, 60, 255), outline=OUTLINE)
    for y in (38, 66):
        left, right = 128 - (y - 4) * 42 / 96, 128 + (y - 4) * 42 / 96
        wide = 14 * 42 / 96
        draw.polygon(at((left, y), (right, y), (right + wide, y + 14), (left - wide, y + 14)), fill=(230, 70, 150, 255))
    draw.line(at((128, 4), (86, 100), (170, 100), (128, 4)), fill=OUTLINE, width=3 * OVER)
    draw.ellipse(at((116, -2), (140, 22)), fill=(90, 200, 250, 255), outline=OUTLINE, width=3 * OVER)
    save(image, "party")


def crown():
    image, draw = canvas()
    draw.polygon(at((80, 100), (72, 40), (100, 68), (128, 28), (156, 68), (184, 40), (176, 100)), fill=(250, 200, 50, 255), outline=OUTLINE)
    draw.line(at((80, 100), (72, 40), (100, 68), (128, 28), (156, 68), (184, 40), (176, 100), (80, 100)), fill=OUTLINE, width=3 * OVER)
    for x, colour in ((100, (220, 50, 60, 255)), (128, (60, 120, 240, 255)), (156, (60, 200, 110, 255))):
        draw.ellipse(at((x - 7, 80), (x + 7, 94)), fill=colour, outline=OUTLINE, width=2 * OVER)
    save(image, "crown")


def cap():
    image, draw = canvas()
    draw.pieslice(at((78, 52), (180, 150)), 180, 360, fill=(50, 110, 220, 255), outline=OUTLINE, width=3 * OVER)
    draw.rounded_rectangle(at((40, 94), (132, 106)), radius=6 * OVER, fill=(30, 70, 160, 255), outline=OUTLINE, width=3 * OVER)
    draw.ellipse(at((122, 46), (136, 60)), fill=(240, 240, 240, 255), outline=OUTLINE, width=2 * OVER)
    save(image, "cap")


if __name__ == "__main__":
    os.makedirs(os.path.join(HERE, "hats"), exist_ok=True)
    for hat in (top_hat, party, crown, cap): hat()
