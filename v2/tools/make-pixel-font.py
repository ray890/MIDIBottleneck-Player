#!/usr/bin/env python3
"""make-pixel-font.py - build the Windows raster font midibn-pixel.fon from the FM1 pixel font table.

Usage: python v2/tools/make-pixel-font.py [--out FILE] [--preview FILE]
Standard library only. Reads v2/assets/pixel-font/ui_font6x8.c (the FM1 project's table, see ORIGIN.md there),
adds the Windows-1252 characters below, and writes a .FON file (a 16-bit "NE" font library, the format every
Windows from 3.1 to 11 loads) holding four FNT 3.0 raster fonts in two faces:
  * "MIDIBottleneck Pixel": proportional (each character as wide as its ink plus one blank column; digits keep the
    whole 6-pixel cell so numbers line up), for labels and buttons;
  * "MIDIBottleneck Pixel Mono": the FM1 original's fixed 6 x 8 cell, for times and statistics values;
each 8 pixels high (ascent 7: the 1:1 font for 50 % Application scale at 96 dpi) and 16 pixels high (every font pixel
doubled, for 100 %, or 50 % at 192 dpi).
Characters 0x20..0xFF, character set ANSI (Windows-1252). Characters without a glyph show '?'.
--preview writes the extra glyphs as ASCII art for checking.
"""
import argparse
import os
import re
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
TABLE = os.path.join(HERE, "..", "assets", "pixel-font", "ui_font6x8.c")
DEFAULT_OUT = os.path.join(HERE, "..", "assets", "pixel-font", "midibn-pixel.fon")
FACE = "MIDIBottleneck Pixel"

# Extra Windows-1252 characters, drawn for MIDIBottleneck (not part of the FM1 table). Same format as the FM1 table:
# 8 rows, bits 4..0 = the five columns (bit 4 leftmost); bit 5 set = the cell's sixth column (joins the next cell).
EXTRA = {
    0x85: [0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x15, 0x00],  # ... horizontal ellipsis
    0x95: [0x00, 0x00, 0x00, 0x0E, 0x0E, 0x0E, 0x00, 0x00],  # bullet
    0x96: [0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x00],  # en dash (as wide as the hyphen)
    0x97: [0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x00],  # em dash (whole cell: joins up)
    0xA0: [0x00] * 8,                                          # no-break space
    0xA7: [0x0E, 0x10, 0x0E, 0x11, 0x0E, 0x01, 0x0E, 0x00],  # section sign
    0xB0: [0x0E, 0x0A, 0x0E, 0x00, 0x00, 0x00, 0x00, 0x00],  # degree
    0xB1: [0x04, 0x04, 0x1F, 0x04, 0x04, 0x00, 0x1F, 0x00],  # plus-minus
    0xB5: [0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x1D, 0x10],  # micro sign
    0xB7: [0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00],  # middle dot
    0xD7: [0x00, 0x00, 0x0A, 0x04, 0x0A, 0x00, 0x00, 0x00],  # multiplication sign
}
FIRST, LAST = 0x20, 0xFF
DEFAULT = ord("?")


def load_table(path):
    pat = re.compile(r"\{((?:0x[0-9A-Fa-f]{2},?){8})\}")
    glyphs = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = pat.search(line)
            if m:
                glyphs.append([int(h, 16) for h in m.group(1).split(",") if h])
    if len(glyphs) != 95:
        raise SystemExit("expected 95 glyphs in %s, found %d" % (path, len(glyphs)))
    table = {0x20 + i: g for i, g in enumerate(glyphs)}
    table.update(EXTRA)
    return table


def glyph_rows(table, code, scale):
    """Rows of one character cell as integers, bit (6*scale - 1 - x) = column x, scaled by an integer factor."""
    rows = table.get(code, table[DEFAULT])
    out = []
    for r in rows:
        bits = ((r & 0x1F) << 1) | (1 if r & 0x20 else 0)  # 6 columns, column 0 = bit 5
        wide = 0
        for x in range(6):
            if bits & (1 << (5 - x)):
                for k in range(scale):
                    wide |= 1 << (6 * scale - 1 - (x * scale + k))
        out.extend([wide] * scale)
    return out


def cell_extent(table, code):
    """(left column, width) of a character in the proportional face: the ink plus one blank column; digits keep the
    whole 6-column cell (so numbers line up), the space is 3 columns, a glyph reaching column 6 joins its neighbour."""
    if ord("0") <= code <= ord("9"):
        return 0, 6
    rows = glyph_rows(table, code, 1)
    ink = 0
    for r in rows:
        ink |= r
    cols = [x for x in range(6) if ink & (1 << (5 - x))]
    if not cols:
        return 0, 3
    if cols[-1] == 5:
        return cols[0], 6 - cols[0]
    return cols[0], cols[-1] - cols[0] + 2


def build_fnt(table, scale, proportional):
    face = FACE if proportional else FACE + " Mono"
    height = 8 * scale
    nchars = LAST - FIRST + 1
    header_size = 148
    ctable_size = (nchars + 1) * 6  # FNT 3.0: WORD width, DWORD offset; one extra entry (the absolute space)
    face_bytes = face.encode("ascii") + b"\0"
    bits_offset = header_size + ctable_size
    bitmaps = bytearray()
    ctable = bytearray()
    width_bytes = 0
    for i in range(nchars + 1):
        code = FIRST + i if i < nchars else ord(" ")
        left, w1 = cell_extent(table, code) if proportional else (0, 6)
        width = w1 * scale
        bytes_per_row = (width + 7) // 8
        if i < nchars:
            width_bytes += bytes_per_row
        ctable += struct.pack("<HI", width, bits_offset + len(bitmaps))
        # this character's rows, shifted left past its blank columns and cut to its width
        rows = [((r << (left * scale)) & ((1 << (6 * scale)) - 1)) >> (6 * scale - width) for r in glyph_rows(table, code, scale)]
        # FNT bitmaps are stored column strip by column strip (8 pixels wide), each strip top to bottom.
        for strip in range(bytes_per_row):
            for row in rows:
                shift = bytes_per_row * 8 - 8 * (strip + 1)
                bitmaps.append(((row << (bytes_per_row * 8 - width)) >> shift) & 0xFF)
    face_offset = bits_offset + len(bitmaps)
    total = face_offset + len(face_bytes)
    copyright_text = b"MIDIBottleneck Pixel: FM1 project's original 5x7 font, reuse granted"[:60]
    avg = (cell_extent(table, ord("x"))[1] if proportional else 6) * scale
    h = bytearray(header_size)
    struct.pack_into("<HI60sHHHHHHHBBBHBHHBHHBBBBHIIIIB", h, 0,
                     0x0300, total, copyright_text, 0,  # version, size, copyright, type (raster)
                     6 * scale, 96, 96,                 # points (8 px at 96 dpi = 6 pt), vertical/horizontal resolution
                     7 * scale, 0, 0,                   # ascent, internal and external leading
                     0, 0, 0, 400, 0,                   # italic, underline, strikeout, weight, charset ANSI
                     0 if proportional else 6 * scale, height,
                     0x21 if proportional else 0x30,   # variable pitch | FF_SWISS, or fixed pitch | FF_MODERN
                     avg, 6 * scale,                    # average, maximum width
                     FIRST, LAST, DEFAULT - FIRST, 0,   # first, last, default (relative), break (space, relative)
                     width_bytes,
                     0, face_offset, 0, bits_offset, 0)  # device, face, bits pointer, bits offset, reserved
    struct.pack_into("<I", h, 118, 0x0002 if proportional else 0x0001)  # dfFlags: DFF_PROPORTIONAL or DFF_FIXED
    return bytes(h) + bytes(ctable) + bytes(bitmaps) + face_bytes


def build_fon(fonts):
    """A minimal NE font library: an MZ stub, the NE header and tables, a FONTDIR and one FONT resource per font."""
    align = 4  # resources on 16-byte boundaries
    ne_off = 0x80
    mz = bytearray(ne_off)
    mz[0:2] = b"MZ"
    struct.pack_into("<H", mz, 0x18, 0x40)
    struct.pack_into("<I", mz, 0x3C, ne_off)

    # FONTDIR: count, then per font its ordinal, the first 113 bytes of its header, device name and face name.
    fontdir = bytearray(struct.pack("<H", len(fonts)))
    for i, fnt in enumerate(fonts):
        face_off = struct.unpack_from("<I", fnt, 105)[0]
        fontdir += struct.pack("<H", i + 1) + fnt[:113] + b"\0" + fnt[face_off:]

    resident = bytes([len("MIDIBNPIXEL")]) + b"MIDIBNPIXEL" + struct.pack("<H", 0) + b"\0"
    description = b"FONTRES 100,96,96 : " + FACE.encode("ascii") + b" and Mono, 8 and 16 pixels"
    nonresident = bytes([len(description)]) + description + struct.pack("<H", 0) + b"\0"

    # Resource table (offsets relative to its own start for the name strings).
    def res_table(data_offsets):
        t = bytearray(struct.pack("<H", align))
        names_start = 2 + (8 + 12) + (8 + 12 * len(fonts)) + 2
        # FONTDIR, named "FONTDIR"
        t += struct.pack("<HHI", 0x8007, 1, 0)
        off, size = data_offsets[0]
        t += struct.pack("<HHHHI", off >> align, (size + (1 << align) - 1) >> align, 0x0C50, names_start, 0)
        t += struct.pack("<HHI", 0x8008, len(fonts), 0)
        for i in range(len(fonts)):
            off, size = data_offsets[i + 1]
            t += struct.pack("<HHHHI", off >> align, (size + (1 << align) - 1) >> align, 0x1C30, 0x8001 + i, 0)
        t += struct.pack("<H", 0)
        t += bytes([7]) + b"FONTDIR" + b"\0"
        return t

    blobs = [bytes(fontdir)] + list(fonts)
    dummy = res_table([(0, len(b)) for b in blobs])
    ne_header_size = 0x40
    res_off = ne_header_size
    resident_off = res_off + len(dummy)
    modref_off = resident_off + len(resident)
    imported_off = modref_off
    entry_off = imported_off + 1  # an empty imported-names table is one zero byte
    entry = b"\0\0"
    nonres_abs = ne_off + entry_off + len(entry)
    data_start = nonres_abs + len(nonresident)
    offsets = []
    pos = (data_start + (1 << align) - 1) & ~((1 << align) - 1)
    for b in blobs:
        offsets.append((pos, len(b)))
        pos = (pos + len(b) + (1 << align) - 1) & ~((1 << align) - 1)
    rtab = res_table(offsets)
    assert len(rtab) == len(dummy)

    ne = bytearray(ne_header_size)
    ne[0:2] = b"NE"
    ne[2], ne[3] = 5, 10
    struct.pack_into("<HH", ne, 4, entry_off, len(entry))
    struct.pack_into("<H", ne, 0x0C, 0x8300)  # library module
    struct.pack_into("<H", ne, 0x20, len(nonresident))
    struct.pack_into("<HHHHH", ne, 0x22, res_off, res_off, resident_off, modref_off, imported_off)
    struct.pack_into("<I", ne, 0x2C, nonres_abs)
    struct.pack_into("<H", ne, 0x32, align)
    ne[0x36] = 2  # Windows
    struct.pack_into("<H", ne, 0x3E, 0x0300)

    out = bytearray(mz) + ne + rtab + resident + b"\0" + entry + nonresident
    for (off, size), b in zip(offsets, blobs):
        out += b"\0" * (off - len(out)) + b
    out += b"\0" * ((-len(out)) % (1 << align))
    return bytes(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=DEFAULT_OUT)
    ap.add_argument("--fnt-dir", help="also write the two raw .fnt files into this folder")
    ap.add_argument("--preview", help="write the extra glyphs as ASCII art")
    args = ap.parse_args()
    table = load_table(TABLE)
    fonts = [build_fnt(table, 1, True), build_fnt(table, 2, True), build_fnt(table, 1, False), build_fnt(table, 2, False)]
    with open(args.out, "wb") as f:
        f.write(build_fon(fonts))
    if args.fnt_dir:
        for name, fnt in zip(("8", "16", "mono-8", "mono-16"), fonts):
            with open(os.path.join(args.fnt_dir, "midibn-pixel-%s.fnt" % name), "wb") as f:
                f.write(fnt)
    if args.preview:
        with open(args.preview, "w", encoding="utf-8") as f:
            for code in sorted(EXTRA):
                f.write("0x%02X %s\n" % (code, bytes([code]).decode("cp1252", "replace")))
                for row in glyph_rows(table, code, 1):
                    f.write("".join("#" if row & (1 << (5 - x)) else "." for x in range(6)) + "\n")
    print("wrote %s (%d bytes)" % (args.out, os.path.getsize(args.out)))


if __name__ == "__main__":
    main()
