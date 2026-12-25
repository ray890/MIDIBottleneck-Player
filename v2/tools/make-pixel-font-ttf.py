#!/usr/bin/env python3
"""make-pixel-font-ttf.py - build the Linux pixel fonts midibn-pixel.ttf and midibn-pixel-mono.ttf (P21-LINUXFIX).

Usage: python3 v2/tools/make-pixel-font-ttf.py [--outdir DIR] [--preview FILE]
Standard library only (the TrueType tables are written by hand: no font library is needed).
Same glyphs as the Windows font made by make-pixel-font.py (it imports its table reader and its width rule), so the
50 % look matches: the FM1 project's 5x7 pixel font (ui_font6x8.c) plus the few characters drawn for MIDIBottleneck.
Each font pixel is a 100-unit square of a 800-unit em (ascent 700, descent 100): at a font size of 8 pixels every font
pixel is exactly one screen pixel, and at 16 pixels exactly two. Two families, as on Windows:
  "MIDIBottleneck Pixel"       proportional (each character as wide as its ink plus one blank column; digits whole cell)
  "MIDIBottleneck Pixel Mono"  fixed 6-pixel cell (times and statistics values)
Characters: 0x20..0x7E and the Windows-1252 extras of make-pixel-font.py (listed by their Unicode code points).
The output files are committed in v2/assets/pixel-font/; this script is run again only when the glyph table changes.
Exit code 0 on success; any problem is reported on stderr with exit code 2 (never a partly written file).
"""
import argparse
import importlib.util
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_OUTDIR = os.path.join(HERE, "..", "assets", "pixel-font")
UNIT = 100          # font units per font pixel
UPEM = 800          # 8 pixels
ASCENT, DESCENT = 700, 100

# Windows-1252 code -> Unicode, for the extras that make-pixel-font.py draws
CP1252_TO_UNICODE = {0x85: 0x2026, 0x95: 0x2022, 0x96: 0x2013, 0x97: 0x2014}


def load_windows_font_module():
    spec = importlib.util.spec_from_file_location("make_pixel_font", os.path.join(HERE, "make-pixel-font.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def glyph_rectangles(rows6, left, width_cols):
    """Rectangles (x0, y0, x1, y1) in font units for one character: runs of ink pixels in each row, shifted left by `left`
    columns. rows6: 8 integers of 6 columns (column 0 = bit 5)."""
    rects = []
    for r, bits in enumerate(rows6):
        y1 = ASCENT - r * UNIT
        y0 = y1 - UNIT
        x = 0
        while x < 6:
            if bits & (1 << (5 - x)):
                start = x
                while x < 6 and bits & (1 << (5 - x)):
                    x += 1
                rects.append(((start - left) * UNIT, y0, (x - left) * UNIT, y1))
            else:
                x += 1
    return rects


def glyph_bytes(rects):
    if not rects:
        return b""
    xs = [v for r in rects for v in (r[0], r[2])]
    ys = [v for r in rects for v in (r[1], r[3])]
    ends = b""
    flags = b""
    xcoords = b""
    ycoords = b""
    n = 0
    px = py = 0
    for (x0, y0, x1, y1) in rects:
        pts = [(x0, y0), (x0, y1), (x1, y1), (x1, y0)]   # clockwise = outer contour in TrueType
        for (x, y) in pts:
            flags += b"\x01"                           # on the curve, 16-bit x and y deltas
            xcoords += struct.pack(">h", x - px)
            ycoords += struct.pack(">h", y - py)
            px, py = x, y
            n += 1
        ends += struct.pack(">H", n - 1)
    data = struct.pack(">hhhhh", len(rects), min(xs), min(ys), max(xs), max(ys))
    data += ends + struct.pack(">H", 0) + flags + xcoords + ycoords
    return data + b"\0" * (-len(data) % 4)


def checksum(data):
    data = data + b"\0" * (-len(data) % 4)
    return sum(struct.unpack(">%dI" % (len(data) // 4), data)) & 0xFFFFFFFF


def name_table(strings):
    records = []
    storage = b""
    for name_id in sorted(strings):
        enc = strings[name_id].encode("utf-16-be")
        records.append((3, 1, 0x409, name_id, len(enc), len(storage)))
        storage += enc
    out = struct.pack(">HHH", 0, len(records), 6 + 12 * len(records))
    for rec in records:
        out += struct.pack(">HHHHHH", *rec)
    return out + storage


def build_font(table, mod, proportional):
    family = "MIDIBottleneck Pixel" + ("" if proportional else " Mono")
    # characters: (unicode, windows-1252 code used for the glyph table)
    chars = []
    for code in range(0x20, 0x7F):
        chars.append((code, code))
    for code in sorted(mod.EXTRA):
        if code >= 0x80 and code != 0xA0:
            chars.append((CP1252_TO_UNICODE.get(code, code), code))
    chars.append((0xA0, 0xA0))
    chars = sorted(set(chars))
    glyphs = []     # (bytes, advance, lsb) ; glyph 0 = .notdef (the '?' shape, framed advance of the '?')
    order = [("?", ord("?"))] + [(None, c[1]) for c in chars]
    for _, wcode in order:
        left, width = mod.cell_extent(table, wcode) if proportional else (0, 6)
        rows = mod.glyph_rows(table, wcode, 1)
        rects = glyph_rectangles(rows, left, width)
        advance = width * UNIT
        lsb = min((r[0] for r in rects), default=0)
        glyphs.append((glyph_bytes(rects), advance, lsb, rects))
    n = len(glyphs)
    glyf = b""
    loca = b""
    for g in glyphs:
        loca += struct.pack(">I", len(glyf))
        glyf += g[0]
    loca += struct.pack(">I", len(glyf))
    hmtx = b"".join(struct.pack(">Hh", g[1], g[2]) for g in glyphs)
    all_rects = [r for g in glyphs for r in g[3]]
    xmin = min(r[0] for r in all_rects); ymin = min(r[1] for r in all_rects)
    xmax = max(r[2] for r in all_rects); ymax = max(r[3] for r in all_rects)
    adv_max = max(g[1] for g in glyphs)
    # cmap format 4, one segment per character (simple, 100 segments at most) plus the final 0xFFFF
    segs = [(c[0], c[0], i + 1) for i, c in enumerate(chars)]
    seg_count = len(segs) + 1
    sr = 2 * (1 << (seg_count.bit_length() - 1))
    cm = struct.pack(">HHHHHHH", 4, 16 + 8 * seg_count, 0, seg_count * 2, sr, (sr // 2).bit_length() - 1, seg_count * 2 - sr)
    cm += b"".join(struct.pack(">H", s[1]) for s in segs) + struct.pack(">H", 0xFFFF)
    cm += struct.pack(">H", 0)
    cm += b"".join(struct.pack(">H", s[0]) for s in segs) + struct.pack(">H", 0xFFFF)
    cm += b"".join(struct.pack(">h", s[2] - s[0]) for s in segs) + struct.pack(">h", 1)
    cm += b"\0\0" * seg_count
    cmap = struct.pack(">HH", 0, 1) + struct.pack(">HHI", 3, 1, 12) + cm
    avg = adv_max if not proportional else sum(g[1] for g in glyphs[1:96]) // 95
    panose = bytes([2, 0, 5 if proportional else 9, 0, 0, 0, 0, 0, 0, 0])
    os2 = struct.pack(">HhHHHhhhhhhhhhh", 4, avg, 400, 5, 0, 500, 500, 0, 100, 500, 500, 0, 300, 50, 250)
    os2 += struct.pack(">h", 0) + panose + struct.pack(">IIII", 3, 0, 0, 0) + b"MBPX"
    os2 += struct.pack(">HHHhhhHHIIhhHHH", 0x40, 0x20, 0xFFFF, ASCENT, -DESCENT, 0, ASCENT, DESCENT, 1, 0, 500, 700, 0, 0x20, 1)
    hhea = struct.pack(">IhhhHhhhhhhhhhhhH", 0x00010000, ASCENT, -DESCENT, 0, adv_max, 0, 0, xmax, 1, 0, 0, 0, 0, 0, 0, 0, n)
    max_contours = max(len(g[3]) for g in glyphs)
    max_points = 4 * max_contours
    maxp = struct.pack(">IHHHHHHHHHHHHHH", 0x00010000, n, max_points, max_contours, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0)
    head = struct.pack(">IIIIHHqqhhhhHHhhh", 0x00010000, 0x00010000, 0, 0x5F0F3CF5, 0x0001, UPEM, 0, 0,
                       xmin, ymin, xmax, ymax, 0, 8, 2, 1, 0)
    post = struct.pack(">IIhhIIIII", 0x00030000, 0, -100, 50, 0 if proportional else 1, 0, 0, 0, 0)
    nm = name_table({1: family, 2: "Regular", 3: family + " 1.0", 4: family, 5: "Version 1.0",
                     6: family.replace(" ", "") + "-Regular"})
    tables = {b"OS/2": os2, b"cmap": cmap, b"glyf": glyf, b"head": head, b"hhea": hhea, b"hmtx": hmtx,
              b"loca": loca, b"maxp": maxp, b"name": nm, b"post": post}
    tags = sorted(tables)
    num = len(tags)
    sr2 = 16 * (1 << (num.bit_length() - 1))
    out = struct.pack(">IHHHH", 0x00010000, num, sr2, (num.bit_length() - 1), num * 16 - sr2)
    offset = 12 + 16 * num
    body = b""
    for t in tags:
        d = tables[t]
        out += t + struct.pack(">III", checksum(d), offset + len(body), len(d))
        body += d + b"\0" * (-len(d) % 4)
    font = bytearray(out + body)
    # head.checkSumAdjustment
    head_off = offset + sum(len(tables[t]) + (-len(tables[t]) % 4) for t in tags[:tags.index(b"head")])
    struct.pack_into(">I", font, head_off + 8, (0xB1B0AFBA - checksum(bytes(font))) & 0xFFFFFFFF)
    return bytes(font), chars, glyphs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--outdir", default=DEFAULT_OUTDIR)
    ap.add_argument("--preview", help="write the proportional face's glyphs as ASCII art to this file")
    args = ap.parse_args()
    mod = load_windows_font_module()
    table = mod.load_table(mod.TABLE)
    try:
        os.makedirs(args.outdir, exist_ok=True)
        for proportional, name in ((True, "midibn-pixel.ttf"), (False, "midibn-pixel-mono.ttf")):
            data, chars, glyphs = build_font(table, mod, proportional)
            tmp = os.path.join(args.outdir, name + ".tmp")
            with open(tmp, "wb") as f:
                f.write(data)
            os.replace(tmp, os.path.join(args.outdir, name))
            print("%s: %d bytes, %d characters" % (name, len(data), len(chars)))
            if args.preview and proportional:
                with open(args.preview, "w", encoding="utf-8") as f:
                    for (u, w), g in zip(chars, glyphs[1:]):
                        f.write("U+%04X\n" % u)
                        for r in range(8):
                            y = ASCENT - r * UNIT
                            line = "".join("#" if any(x0 <= x * UNIT < x1 and y0 < y <= y1 for (x0, y0, x1, y1) in g[3]) else "."
                                           for x in range(g[1] // UNIT))
                            f.write(line + "\n")
    except Exception as e:   # never a partly written file
        print("make-pixel-font-ttf.py: ERROR %s" % e, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
