# wamap.py <map.png> <out.thm>: writes a picture map the way WA keeps a chosen map, for wkTest's -Map.
# WA's own import does three things to a PNG, done here too: the palette is cut down to the colours used (113 at most, the background
# first and black), a "waLV" chunk with the level's settings is added, and the file is prefixed with the map type (3 = picture).
import struct, sys, zlib
from PIL import Image

MAX_COLOURS = 113

def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

def main(source, out):
    image = Image.open(source)
    if image.mode != "P":
        sys.exit("%s: WA maps are 8-bit palette pictures, this one is %s" % (source, image.mode))
    width, height = image.size
    if width % 8 or height % 8 or width < 640 or height < 32:
        sys.exit("%s: %dx%d, WA wants a width and height in multiples of 8, at least 640x32" % (source, width, height))
    counts = image.histogram()
    palette = image.getpalette()
    # The background is the transparent colour, else the first black one, else index 0, and WA wants it first and black.
    clear = image.info.get("transparency")
    if isinstance(clear, bytes):
        clear = next((i for i, alpha in enumerate(clear) if alpha == 0), None)
    if clear is None:
        clear = next((i for i in range(len(palette) // 3) if palette[i * 3:i * 3 + 3] == [0, 0, 0]), 0)
    used = [clear] + [i for i in range(256) if counts[i] and i != clear]
    if len(used) > MAX_COLOURS:
        sys.exit("%s: %d colours, WA takes %d at most" % (source, len(used), MAX_COLOURS))
    table = [0] * 256
    for new, old in enumerate(used):
        table[old] = new
    colours = b"\0\0\0" + b"".join(bytes(palette[i * 3:i * 3 + 3]) for i in used[1:])
    pixels = image.point(table).tobytes()
    rows = b"".join(b"\0" + pixels[y * width:(y + 1) * width] for y in range(height))
    # The level settings as WA's import sets them for a picture with none: two seeds, then its defaults.
    seed = zlib.crc32(pixels)
    level = struct.pack("<10I", seed | 1, seed >> 1, 0, 0xFFFFFFFF, 1, 0, 0, 0, 0x10000, 0)
    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 3, 0, 0, 0)) + chunk(b"PLTE", colours)
           + chunk(b"waLV", level) + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))
    with open(out, "wb") as file:
        file.write(struct.pack("<I", 3) + png)
    print("%s: %dx%d, %d colours -> %s" % (source, width, height, len(used), out))

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
