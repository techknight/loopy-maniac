#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Compare two directories of indexed PNGs by pixel, not by file bytes.
#
#   python3 tools/compare_png.py build/rooms build/rooms-c
#
# Byte comparison is useless here: the two writers produce different palette
# chunks (the Python reference stores exact 8-bit RGB, the C harness
# round-trips through the VDP's RGB555) and may compress differently. What has
# to match is the palette *indices* -- that is what the renderer actually
# decided, and what will be on the Loopy's screen.

import os
import struct
import sys
import zlib


def read_png_indices(path):
    """Return (width, height, bytearray of palette indices)."""
    with open(path, "rb") as f:
        data = f.read()

    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("%s: not a PNG" % path)

    pos = 8
    width = height = 0
    idat = bytearray()

    while pos < len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        tag = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length

        if tag == b"IHDR":
            width, height, depth, colour = struct.unpack(">IIBB", body[:10])
            if depth != 8 or colour != 3:
                raise ValueError("%s: expected 8-bit indexed" % path)
        elif tag == b"IDAT":
            idat += body
        elif tag == b"IEND":
            break

    raw = zlib.decompress(bytes(idat))

    # Undo the per-row filter. Only filter type 0 (None) is produced by either
    # writer, but check rather than assume -- a silent mis-decode here would
    # look like a renderer bug.
    out = bytearray()
    stride = width
    pos = 0
    for y in range(height):
        f = raw[pos]
        pos += 1
        if f != 0:
            raise ValueError("%s: row %d uses filter %d" % (path, y, f))
        out += raw[pos:pos + stride]
        pos += stride

    return width, height, out


def compare(a_path, b_path):
    aw, ah, a = read_png_indices(a_path)
    bw, bh, b = read_png_indices(b_path)

    if (aw, ah) != (bw, bh):
        return "size %dx%d vs %dx%d" % (aw, ah, bw, bh)

    bad = sum(1 for i in range(len(a)) if a[i] != b[i])
    if not bad:
        return None

    # Report the first differing pixel; with tile-based graphics that usually
    # identifies the tile and therefore the decode step at fault.
    for i in range(len(a)):
        if a[i] != b[i]:
            return ("%d of %d pixels differ, first at (%d,%d): %02X vs %02X"
                    % (bad, len(a), i % aw, i // aw, a[i], b[i]))
    return None


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: compare_png.py <dir-a|file-a> <dir-b|file-b>")

    a_dir, b_dir = sys.argv[1], sys.argv[2]

    # Two files compare directly -- check-gfx.sh uses this for art previews.
    if os.path.isfile(a_dir):
        result = compare(a_dir, b_dir)
        if result is not None:
            print("  DIFFERS %s vs %s: %s" % (a_dir, b_dir, result))
            return 1
        return 0
    names = sorted(n for n in os.listdir(a_dir) if n.endswith(".png"))

    same = 0
    failures = []
    missing = []

    for name in names:
        b_file = os.path.join(b_dir, name)
        if not os.path.exists(b_file):
            missing.append(name)
            continue
        result = compare(os.path.join(a_dir, name), b_file)
        if result is None:
            same += 1
        else:
            failures.append((name, result))

    for name, why in failures:
        print("  DIFFERS %s: %s" % (name, why))
    for name in missing:
        print("  MISSING %s" % name)

    print("identical: %d   differing: %d   missing: %d"
          % (same, len(failures), len(missing)))

    return 0 if not failures and not missing else 1


if __name__ == "__main__":
    sys.exit(main())
