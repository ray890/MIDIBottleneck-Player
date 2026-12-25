"""generates the ZIP fixtures that midibn-zip-tests reads (made-up MIDI data only).

Usage: python -I make-zip-fixtures.py OUTDIR [BIG_MEGABYTES]
Writes small.mid, small-dynamic.zip (deflate, dynamic Huffman blocks), small-stored.zip, small-zip64.zip, small-zip64-stored.zip,
several.zip, big.mid, big.zip (deflate), big-stored.zip. BIG_MEGABYTES defaults to 64.
"""
import os
import random
import sys
import zipfile


def track(body):
    return b"MTrk" + len(body).to_bytes(4, "big") + body + b""


def make_chunk(rng, events):
    out = bytearray()
    for _ in range(events):
        note = rng.randrange(0x30, 0x60)
        vel = rng.randrange(0x61, 0x80)
        out += bytes([rng.randrange(0, 4), 0x90 | rng.randrange(0, 16), note, vel])
    return bytes(out)


def make_midi(megabytes, seed):
    """A format 1 file of about `megabytes` MB: one tempo track and four note tracks. The note events are Note Ons on random
    channels (the track body repeats a random chunk with its note numbers permuted, so the data is varied but compressible)."""
    rng = random.Random(seed)
    target = int(megabytes * 1024 * 1024)
    chunk = make_chunk(rng, 20000)
    tables = []
    for _ in range(32):
        notes = list(range(0x30, 0x60))
        rng.shuffle(notes)
        t = bytearray(range(256))
        for a, b in zip(range(0x30, 0x60), notes):
            t[a] = b
        tables.append(bytes(t))
    tracks = [track(b"\x00\xff\x51\x03\x07\xa1\x20\x00\xff\x2f\x00")]
    per_track = max(len(chunk), target // 4)
    for index in range(4):
        body = bytearray()
        i = 0
        while len(body) < per_track:
            body += chunk.translate(tables[(i * 7 + index) % 32])
            i += 1
        body += b"\x00\xff\x2f\x00"
        tracks.append(track(bytes(body)))
    header = b"MThd" + (6).to_bytes(4, "big") + (1).to_bytes(2, "big") + len(tracks).to_bytes(2, "big") + (480).to_bytes(2, "big")
    return header + b"".join(tracks)


def write_zip(path, members, method, zip64=False, level=9):
    with zipfile.ZipFile(path, "w", compression=method, compresslevel=level if method == zipfile.ZIP_DEFLATED else None) as z:
        for name, data in members:
            info = zipfile.ZipInfo(name, date_time=(2026, 12, 13, 12, 0, 0))
            info.compress_type = method
            with z.open(info, "w", force_zip64=zip64) as f:
                f.write(data)


def main():
    out = sys.argv[1]
    big_mb = float(sys.argv[2]) if len(sys.argv) > 2 else 64
    os.makedirs(out, exist_ok=True)
    small = make_midi(0.25, 1)
    with open(os.path.join(out, "small.mid"), "wb") as f:
        f.write(small)
    write_zip(os.path.join(out, "small-dynamic.zip"), [("small.mid", small)], zipfile.ZIP_DEFLATED)
    write_zip(os.path.join(out, "small-stored.zip"), [("folder/small.mid", small)], zipfile.ZIP_STORED)
    write_zip(os.path.join(out, "small-zip64.zip"), [("small.mid", small)], zipfile.ZIP_DEFLATED, zip64=True)
    write_zip(os.path.join(out, "small-zip64-stored.zip"), [("small.mid", small)], zipfile.ZIP_STORED, zip64=True)
    other = make_midi(0.05, 2)
    write_zip(os.path.join(out, "several.zip"),
              [("readme.txt", b"not midi"), ("b/second.MID", other), ("a/first.mid", small), ("__MACOSX/a/._first.mid", b"junk"), ("c.kar", other)],
              zipfile.ZIP_DEFLATED)
    big = make_midi(big_mb, 3)
    with open(os.path.join(out, "big.mid"), "wb") as f:
        f.write(big)
    write_zip(os.path.join(out, "big.zip"), [("big.mid", big)], zipfile.ZIP_DEFLATED, level=6)
    write_zip(os.path.join(out, "big-stored.zip"), [("big.mid", big)], zipfile.ZIP_STORED)
    print("fixtures written to", out, "big.mid", len(big), "bytes")


main()
