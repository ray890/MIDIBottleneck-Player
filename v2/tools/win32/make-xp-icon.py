#!/usr/bin/env python3
# Adds classic (uncompressed BMP-format) entries to the product icon so Windows 95 to XP can read it ("In 9x, the
# icon ... is the generic windows icon"). Those systems cannot read PNG-compressed icon images (Vista and later can). The same
# artwork is used (assets/icon/icon-16/32/48.png); the existing PNG entries for 24, 64, 128 and 256 pixels are kept untouched.
# Written: 16 and 32 pixels in 32-bit (with mask), 8-bit and 4-bit; 48 pixels in 32-bit and 8-bit.
# The 4-bit and 8-bit entry writer is reused as it is from v2/tools/win9x/make-9x-icon.py (branch win9x-port).
# Usage: python3 make-xp-icon.py <repo root>   (needs Pillow; run in WSL). Rewrites assets/icon/MIDIBottleneck Player.ico;
# running it again gives the same result (BMP entries are dropped and rebuilt, PNG entries kept).
import struct, sys
from PIL import Image

VGA = [(0,0,0),(128,0,0),(0,128,0),(128,128,0),(0,0,128),(128,0,128),(0,128,128),(192,192,192),
       (128,128,128),(255,0,0),(0,255,0),(255,255,0),(0,0,255),(255,0,255),(0,255,255),(255,255,255)]

def entry(src, bpp):
    w, h = src.size
    alpha = src.getchannel("A").load()
    rgb = src.convert("RGB")
    if bpp == 4:
        pal = Image.new("P", (1, 1)); flat = [c for t in VGA for c in t]; pal.putpalette(flat + [0] * (768 - len(flat)))
        q = rgb.quantize(palette=pal, dither=0)
        colours = list(VGA); clear = 0                      # index 0 is black
    else:
        q = rgb.quantize(colors=255, method=0, dither=0)
        p = q.getpalette()
        colours = [tuple(p[i*3:i*3+3]) if i*3+2 < len(p) else (0,0,0) for i in range(255)] + [(0,0,0)]
        clear = 255                                          # an extra black slot for the transparent area
    px = q.load(); ncol = 1 << bpp
    head = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, bpp, 0, 0, 0, 0, ncol, 0)
    palette = b"".join(struct.pack("<BBBB", b, g, r, 0) for (r, g, b) in colours[:ncol])
    xor = b""; andm = b""
    for y in range(h - 1, -1, -1):                          # bottom-up rows
        row = [clear if alpha[x, y] < 128 else px[x, y] for x in range(w)]
        line = bytes(row) if bpp == 8 else bytes((row[i] << 4) | (row[i + 1] if i + 1 < w else 0) for i in range(0, w, 2))
        xor += line + b"\0" * ((4 - len(line) % 4) % 4)
        mline = bytearray((w + 7) // 8)
        for x in range(w):
            if alpha[x, y] < 128: mline[x // 8] |= 0x80 >> (x % 8)
        andm += bytes(mline) + b"\0" * ((4 - len(mline) % 4) % 4)
    return head + palette + xor + andm

def entry32(src):
    w, h = src.size
    px = src.load()
    head = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    xor = b""; andm = b""
    for y in range(h - 1, -1, -1):
        xor += b"".join(struct.pack("<BBBB", px[x, y][2], px[x, y][1], px[x, y][0], px[x, y][3]) for x in range(w))
        mline = bytearray((w + 7) // 8)
        for x in range(w):
            if px[x, y][3] < 128: mline[x // 8] |= 0x80 >> (x % 8)
        andm += bytes(mline) + b"\0" * ((4 - len(mline) % 4) % 4)
    return head + xor + andm

root = sys.argv[1]
path = f"{root}/assets/icon/MIDIBottleneck Player.ico"
d = open(path, "rb").read()
n = struct.unpack("<H", d[4:6])[0]
keep = []                                   # PNG entries kept: (w, h, bpp, blob)
for i in range(n):
    w, h, c, r, p, b, s, o = struct.unpack("<BBBBHHII", d[6 + 16 * i:22 + 16 * i])
    blob = d[o:o + s]
    if blob[:4] == b"\x89PNG" and (w == 0 or w >= 64 or w == 24):
        keep.append((w, h, b, blob))
bmps = []
for size, bpps in ((16, (32, 8, 4)), (32, (32, 8, 4)), (48, (32, 8))):
    src = Image.open(f"{root}/assets/icon/icon-{size}.png").convert("RGBA")
    if src.size != (size, size): src = src.resize((size, size), Image.LANCZOS)
    for bpp in bpps:
        bmps.append((size, size, bpp, entry32(src) if bpp == 32 else entry(src, bpp)))
images = bmps + keep
out = struct.pack("<HHH", 0, 1, len(images))
offset = 6 + 16 * len(images)
for w, h, bpp, blob in images:
    out += struct.pack("<BBBBHHII", w, h, 16 if bpp == 4 else 0, 0, 1, bpp, len(blob), offset); offset += len(blob)
out += b"".join(b for _, _, _, b in images)
open(path, "wb").write(out)
print("wrote", path, len(out), "bytes,", len(images), "entries")
