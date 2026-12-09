#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Tolerance tests for the PSD reader in tools/psd.py.
#
#   python3 tools/check_psd.py
#
# The round trip in tools/check_art.py only ever reads files this project
# wrote, which proves the two halves agree with each other and nothing about
# whether either agrees with Photoshop. This builds documents by hand that
# use the parts of the format Photoshop emits and our writer never does, and
# requires the reader to come back with the right pixels anyway:
#
#   - every channel compression, including both ZIP variants
#   - a layer mask channel, whose rectangle is deliberately a different size
#     from its layer's -- decoding that with the layer's dimensions is the
#     classic way a PSD reader loses its place in the file
#   - a Unicode layer name that disagrees with the legacy Pascal one
#   - partial alpha, hidden layers, and a layer hanging off the canvas edge
#   - layer effects and adjustment layers, which must be *reported* rather
#     than silently contributing nothing
#
# What it cannot prove is that a file Photoshop actually saved parses. That
# needs Photoshop, and the first file through the round trip is the test.

import os
import struct
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import psd as psdlib


def channel_blob(plane, width, height, compression):
    """One channel, encoded the way the named compression wants it."""
    if compression == 0:
        return struct.pack(">H", 0) + plane
    if compression == 1:
        rows = [plane[y * width:(y + 1) * width] for y in range(height)]
        packed = [psdlib.packbits(row) for row in rows]
        return (struct.pack(">H", 1)
                + b"".join(struct.pack(">H", len(p)) for p in packed)
                + b"".join(packed))
    if compression == 2:
        return struct.pack(">H", 2) + zlib.compress(plane)
    if compression == 3:
        delta = bytearray(plane)
        for y in range(height):
            base = y * width
            for x in range(width - 1, 0, -1):
                delta[base + x] = (delta[base + x] - delta[base + x - 1]) & 0xFF
        return struct.pack(">H", 3) + zlib.compress(bytes(delta))
    raise ValueError("compression %d" % compression)


def build_psd(path, width, height, specs):
    """Write a document from explicit per-layer instructions.

    Each spec is a dict: name, luni, rect, rgba, visible, compression,
    mask (rect and raster), extra (raw additional layer info bytes).
    """
    out = bytearray()
    out += b"8BPS" + struct.pack(">H", 1) + b"\x00" * 6
    out += struct.pack(">H", 3)
    out += struct.pack(">II", height, width)
    out += struct.pack(">HH", 8, 3)
    out += struct.pack(">I", 0)                      # colour mode data
    out += struct.pack(">I", 0)                      # image resources

    records = bytearray()
    channels = bytearray()
    for spec in specs:
        top, left, bottom, right = spec["rect"]
        w, h = right - left, bottom - top
        compression = spec.get("compression", 1)
        rgba = spec["rgba"]

        blobs = []
        ids = []
        for cid, offset in ((psdlib.CHAN_ALPHA, 3), (psdlib.CHAN_R, 0),
                            (psdlib.CHAN_G, 1), (psdlib.CHAN_B, 2)):
            ids.append(cid)
            blobs.append(channel_blob(bytes(rgba[offset::4]), w, h,
                                      compression))

        mask = spec.get("mask")
        mask_data = b""
        if mask:
            mtop, mleft, mbottom, mright = mask["rect"]
            mw, mh = mright - mleft, mbottom - mtop
            ids.append(-2)
            blobs.append(channel_blob(mask["raster"], mw, mh, compression))
            mask_data = (struct.pack(">iiii", mtop, mleft, mbottom, mright)
                         + bytes((mask.get("default", 0), 0)) + b"\x00\x00")

        records += struct.pack(">iiii", top, left, bottom, right)
        records += struct.pack(">H", len(ids))
        for cid, blob in zip(ids, blobs):
            records += struct.pack(">hI", cid, len(blob))
        records += b"8BIM" + b"norm"
        records += bytes((255, 0,
                          0 if spec.get("visible", True)
                          else psdlib.FLAG_HIDDEN, 0))

        extra = bytearray()
        extra += struct.pack(">I", len(mask_data)) + mask_data
        extra += struct.pack(">I", 0)                # blending ranges
        raw = spec["name"].encode("latin-1")
        extra += bytes((len(raw),)) + raw
        while len(extra) % 4:
            extra.append(0)
        if spec.get("luni"):
            text = spec["luni"].encode("utf-16-be")
            body = struct.pack(">I", len(text) // 2) + text
            extra += b"8BIM" + b"luni" + struct.pack(">I", len(body)) + body
            if len(body) & 1:
                extra.append(0)
        extra += spec.get("extra", b"")
        records += struct.pack(">I", len(extra)) + extra

        for blob in blobs:
            channels += blob

    layer_info = bytearray(struct.pack(">h", len(specs)))
    layer_info += records
    layer_info += channels
    if len(layer_info) & 1:
        layer_info.append(0)

    section = struct.pack(">I", len(layer_info)) + bytes(layer_info) \
        + struct.pack(">I", 0)
    out += struct.pack(">I", len(section)) + section
    out += struct.pack(">H", 0) + bytes(width * height * 3)

    with open(path, "wb") as f:
        f.write(bytes(out))


def gradient(w, h, seed):
    """Pixels with runs, ramps and repeats, so every compressor is exercised."""
    out = bytearray()
    for y in range(h):
        for x in range(w):
            out += bytes(((x * 7 + seed) % 256, (y * 13) % 256,
                          0 if x % 5 else 255))
            out.append(255 if (x + y) % 9 else 128)
    return bytes(out)


def main():
    failures = []

    def check(condition, message):
        if not condition:
            failures.append(message)

    tmp = tempfile.mkdtemp(prefix="check-psd-")
    try:
        W, H = 37, 21          # deliberately not a multiple of anything

        for compression in (0, 1, 2, 3):
            path = os.path.join(tmp, "c%d.psd" % compression)
            bg = gradient(W, H, compression)
            ov = gradient(9, 5, 3)
            build_psd(path, W, H, [
                {"name": "background", "rect": (0, 0, H, W), "rgba": bg,
                 "compression": compression},
                {"name": "obj541", "rect": (4, 6, 9, 15), "rgba": ov,
                 "compression": compression},
            ])
            _, _, layers, _ = psdlib.read_psd(path)
            check(layers[0].rgba == bg,
                  "compression %d: background pixels differ" % compression)
            check(layers[1].rgba == ov,
                  "compression %d: object pixels differ" % compression)

        # A mask channel sized differently from its layer, plus a Unicode
        # name that disagrees with the legacy one, plus a hidden layer and
        # one hanging off the left edge.
        path = os.path.join(tmp, "awkward.psd")
        bg = gradient(W, H, 1)
        ov = gradient(9, 5, 2)
        edge = gradient(8, 4, 5)
        build_psd(path, W, H, [
            {"name": "background", "rect": (0, 0, H, W), "rgba": bg,
             "compression": 1,
             "mask": {"rect": (2, 3, 17, 30),
                      "raster": bytes((i * 7) % 256 for i in range(15 * 27))}},
            {"name": "stale name", "luni": "obj542", "rect": (4, 6, 9, 15),
             "rgba": ov, "compression": 2},
            {"name": "obj541", "rect": (1, 1, 5, 9), "rgba": edge,
             "visible": False, "compression": 3},
            {"name": "offcanvas", "rect": (0, -4, 4, 4), "rgba": edge,
             "compression": 0},
        ])
        _, _, layers, warnings = psdlib.read_psd(path)
        names = [layer.name for layer in layers]
        check(names == ["background", "obj542", "obj541", "offcanvas"],
              "names came back as %s" % names)
        check(layers[0].rgba == bg, "masked layer's own pixels differ")
        check(layers[1].rgba == ov, "layer after a mask differs (desynced)")
        check(layers[2].rgba == edge, "hidden layer's pixels differ")
        check(not layers[2].visible, "hidden layer read as visible")
        check(layers[3].left == -4, "off-canvas layer lost its position")
        check(not warnings, "unexpected warnings: %s" % warnings)

        # Effects and adjustments must be reported, not passed over.
        path = os.path.join(tmp, "effects.psd")
        build_psd(path, W, H, [
            {"name": "background", "rect": (0, 0, H, W), "rgba": bg,
             "extra": b"8BIM" + b"lfx2" + struct.pack(">I", 4) + b"\x00" * 4},
            {"name": "obj541", "rect": (4, 6, 9, 15), "rgba": ov,
             "extra": b"8BIM" + b"levl" + struct.pack(">I", 4) + b"\x00" * 4},
        ])
        _, _, layers, warnings = psdlib.read_psd(path)
        check(len(warnings) == 2,
              "expected an effects and an adjustment warning, got %s"
              % warnings)
        check(layers[0].rgba == bg, "pixels differ alongside an effect")

        # Documents that cannot round-trip must say so by name.
        for name, patch, expect in (
                ("psb", lambda d: d[:4] + struct.pack(">H", 2) + d[6:],
                 "PSB"),
                ("depth", lambda d: d[:22] + struct.pack(">H", 16) + d[24:],
                 "8 Bits/Channel"),
                ("mode", lambda d: d[:24] + struct.pack(">H", 2) + d[26:],
                 "RGB Color")):
            good = os.path.join(tmp, "c1.psd")
            with open(good, "rb") as f:
                data = f.read()
            bad = os.path.join(tmp, "%s.psd" % name)
            with open(bad, "wb") as f:
                f.write(patch(data))
            try:
                psdlib.read_psd(bad)
                failures.append("%s: accepted a file it cannot read" % name)
            except psdlib.PSDError as e:
                check(expect in str(e),
                      "%s: message does not mention %r: %s"
                      % (name, expect, e))
    finally:
        import shutil

        shutil.rmtree(tmp, ignore_errors=True)

    for failure in failures:
        print("  FAIL %s" % failure)
    print("check-psd: %s"
          % ("OK" if not failures else "%d failures" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
