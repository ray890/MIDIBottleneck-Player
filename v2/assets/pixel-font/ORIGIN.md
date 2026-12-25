# Pixel font (prototype): origin

`ui_font6x8.c` in this folder is copied unchanged (2026-11-27) from the FM1 Firmware project,
`firmware/src/ui/ui_font6x8.c`. The FM1 project drew the font by hand for itself, "without copying from any other
font, so there's no outside licence attached. It's yours to reuse in MIDIBottleneck" (the FM1 project, relayed by the
user on 2026-11-27).

- 95 printable ASCII characters (0x20..0x7E); each glyph is 5 pixels wide and 7 tall inside a 6 x 8 cell; the 8th row
  holds descenders (`, ; _ | g j p q y`).
- Format: 8 bytes per glyph, one per row, top to bottom; bits 4..0 are the five columns, bit 4 leftmost.
- The file is not compiled: `v2/tools/make-pixel-font.py` reads it, adds a few Windows-1252 characters our labels use
  (drawn for MIDIBottleneck, listed in the script), and writes `midibn-pixel.fon` (a Windows raster font, 1:1 at
  8 pixels and doubled at 16 pixels), which the Windows player embeds as a resource.
