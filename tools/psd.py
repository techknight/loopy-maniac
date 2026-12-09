#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# A minimal layered-PSD reader and writer, standard library only.
#
# Enough of Adobe's format to hand Photoshop a layered document and read back
# what it saved: 8-bit RGB, one raster layer per room element, guides on the
# 16-pixel attribute grid. Everything is big-endian, which is the one thing
# PSD and the SH-1 agree on.
#
# The reader is deliberately tolerant in one direction and strict in the
# other. Tolerant: it accepts every channel compression Photoshop emits (raw,
# PackBits, and both ZIP variants), skips layer masks and additional layer
# info without needing to understand them, and reads names from the legacy
# Pascal string that every writer keeps in sync. Strict: anything whose pixels
# would not survive the trip -- 16-bit, indexed or CMYK modes, PSB -- is
# refused by name with the menu command that fixes it, because silently
# misreading art is worse than not reading it.
#
# The one thing a PSD cannot tell us is what a layer *effect* would look like:
# a drop shadow lives in the file as parameters, not pixels, and rendering it
# is Photoshop's job. Those are detected and warned about rather than guessed
# at; see scan_unrendered().

import struct
import zlib


class PSDError(Exception):
    pass


# Channel ids. Masks are negative too, and are skipped by byte length rather
# than parsed -- a mask carries its own rectangle, so decoding one with the
# layer's rectangle is how a reader desynchronises.
CHAN_ALPHA = -1
CHAN_R = 0
CHAN_G = 1
CHAN_B = 2

# Layer record flags: bit 1 set means hidden.
FLAG_HIDDEN = 0x02

# Additional layer info keys whose content never reaches the pixels we read.
# Found by scanning for the byte pattern rather than by walking the block
# chain: a substring search cannot desynchronise, and being approximately
# right in a warning costs nothing.
_EFFECT_KEYS = (b"lfx2", b"lrFX")
_ADJUSTMENT_KEYS = (
    b"levl", b"curv", b"brit", b"blnc", b"hue2", b"mixr", b"vibA", b"expA",
    b"phfl", b"grdm", b"selc", b"thrs", b"nvrt", b"post", b"clrL",
)


class Layer:
    """One raster layer: a name, a rectangle, and RGBA bytes for that rect."""

    def __init__(self, name, top, left, bottom, right, rgba, visible=True):
        self.name = name
        self.top = top
        self.left = left
        self.bottom = bottom
        self.right = right
        self.rgba = rgba
        self.visible = visible

    @property
    def width(self):
        return self.right - self.left

    @property
    def height(self):
        return self.bottom - self.top

    def __repr__(self):
        return "<Layer %r %dx%d at (%d,%d)%s>" % (
            self.name, self.width, self.height, self.left, self.top,
            "" if self.visible else " hidden")


# ---------------------------------------------------------------------------
# PackBits
# ---------------------------------------------------------------------------


def packbits(src):
    out = bytearray()
    i = 0
    n = len(src)
    while i < n:
        run = 1
        while i + run < n and src[i + run] == src[i] and run < 128:
            run += 1
        if run >= 3:
            out.append(257 - run)
            out.append(src[i])
            i += run
            continue
        start = i
        lit = 0
        while i < n and lit < 128:
            # Stop the literal where a run of three begins -- encoding that
            # run is always at least as short.
            if (i + 2 < n and src[i] == src[i + 1] == src[i + 2]):
                break
            i += 1
            lit += 1
        out.append(lit - 1)
        out += src[start:start + lit]
    return bytes(out)


def unpackbits(src, expected):
    out = bytearray()
    i = 0
    n = len(src)
    while len(out) < expected and i < n:
        b = src[i]
        i += 1
        if b < 128:
            count = b + 1
            out += src[i:i + count]
            i += count
        elif b > 128:
            count = 257 - b
            out += bytes((src[i],)) * count
            i += 1
        # 128 is a no-op byte.
    if len(out) < expected:
        raise PSDError("truncated PackBits data")
    return bytes(out[:expected])


# ---------------------------------------------------------------------------
# Writing
# ---------------------------------------------------------------------------


def _pascal(text, pad):
    raw = text.encode("latin-1", "replace")[:255]
    out = bytearray((len(raw),))
    out += raw
    while len(out) % pad:
        out.append(0)
    return bytes(out)


def _resource(res_id, data):
    body = bytearray(b"8BIM")
    body += struct.pack(">H", res_id)
    body += b"\x00\x00"                 # empty Pascal name, padded to even
    body += struct.pack(">I", len(data))
    body += data
    if len(data) & 1:
        body.append(0)
    return bytes(body)


def _guides_resource(width, height, guides):
    """Image resource 1032, 'Grid and guides information'.

    Guide positions are stored as 32nds of a pixel. That factor is the one
    constant here taken from the format documentation rather than from
    something this project can verify on its own, so a wrong grid shows up as
    guides in the wrong place and nothing worse -- View > Clear Guides
    removes them and the art is unaffected.
    """
    data = bytearray()
    data += struct.pack(">I", 1)                    # version
    data += struct.pack(">II", 576, 576)            # grid cycle, h and v
    data += struct.pack(">I", len(guides))
    for position, vertical in guides:
        data += struct.pack(">I", position * 32)
        data.append(0 if vertical else 1)
    return _resource(1032, bytes(data))


def _planes(rgba, count):
    """Split interleaved RGBA into PSD's planar channel order."""
    return [bytes(rgba[c::4]) for c in range(count)]


def _channel_blob(plane):
    packed = packbits(plane)
    if len(packed) < len(plane):
        return struct.pack(">H", 1) + packed, True
    return struct.pack(">H", 0) + plane, False


def _layer_channel_data(layer):
    """(channel ids, per-channel blobs) for one layer, alpha first."""
    width, height = layer.width, layer.height
    if width <= 0 or height <= 0:
        return [], []

    r, g, b, a = _planes(layer.rgba, 4)
    blobs = []
    for plane in (a, r, g, b):
        rows = [plane[y * width:(y + 1) * width] for y in range(height)]
        packed_rows = [packbits(row) for row in rows]
        rle = struct.pack(">H", 1)
        rle += b"".join(struct.pack(">H", len(pr)) for pr in packed_rows)
        rle += b"".join(packed_rows)
        raw = struct.pack(">H", 0) + plane
        blobs.append(rle if len(rle) < len(raw) else raw)
    return [CHAN_ALPHA, CHAN_R, CHAN_G, CHAN_B], blobs


def _layer_record(layer, ids, blobs):
    out = bytearray()
    out += struct.pack(">iiii", layer.top, layer.left, layer.bottom,
                       layer.right)
    out += struct.pack(">H", len(ids))
    for cid, blob in zip(ids, blobs):
        out += struct.pack(">hI", cid, len(blob))
    out += b"8BIM" + b"norm"
    out.append(255)                                  # opacity
    out.append(0)                                    # clipping
    out.append(0 if layer.visible else FLAG_HIDDEN)
    out.append(0)                                    # filler

    extra = bytearray()
    extra += struct.pack(">I", 0)                    # no layer mask
    extra += struct.pack(">I", 0)                    # no blending ranges
    extra += _pascal(layer.name, 4)
    out += struct.pack(">I", len(extra))
    out += extra
    return bytes(out)


def _composite(width, height, layers):
    """Flatten visible layers over opaque black, for the merged preview.

    Photoshop rebuilds this itself, but every other tool -- and the file
    thumbnail -- reads it, so a document whose composite disagrees with its
    layers is a document that looks wrong everywhere except Photoshop.
    """
    canvas = bytearray(width * height * 3)
    for layer in layers:
        if not layer.visible or layer.width <= 0 or layer.height <= 0:
            continue
        for y in range(layer.height):
            dy = layer.top + y
            if dy < 0 or dy >= height:
                continue
            for x in range(layer.width):
                dx = layer.left + x
                if dx < 0 or dx >= width:
                    continue
                s = (y * layer.width + x) * 4
                alpha = layer.rgba[s + 3]
                if not alpha:
                    continue
                d = (dy * width + dx) * 3
                if alpha == 255:
                    canvas[d:d + 3] = layer.rgba[s:s + 3]
                else:
                    for c in range(3):
                        canvas[d + c] = (
                            layer.rgba[s + c] * alpha
                            + canvas[d + c] * (255 - alpha) + 127) // 255
    return bytes(canvas)


def write_psd(path, width, height, layers, guides=()):
    """Write an 8-bit RGB layered PSD. `layers` is bottom-to-top."""
    out = bytearray()
    out += b"8BPS"
    out += struct.pack(">H", 1)                      # version 1 (PSD, not PSB)
    out += b"\x00" * 6
    out += struct.pack(">H", 3)                      # channels in the composite
    out += struct.pack(">II", height, width)
    out += struct.pack(">H", 8)                      # bits per channel
    out += struct.pack(">H", 3)                      # colour mode: RGB

    out += struct.pack(">I", 0)                      # no colour mode data

    resources = bytearray()
    if guides:
        resources += _guides_resource(width, height, guides)
    out += struct.pack(">I", len(resources))
    out += resources

    records = bytearray()
    channels = bytearray()
    for layer in layers:
        ids, blobs = _layer_channel_data(layer)
        records += _layer_record(layer, ids, blobs)
        for blob in blobs:
            channels += blob

    layer_info = bytearray()
    layer_info += struct.pack(">h", len(layers))
    layer_info += records
    layer_info += channels
    if len(layer_info) & 1:
        layer_info.append(0)

    mask_section = bytearray()
    mask_section += struct.pack(">I", len(layer_info))
    mask_section += layer_info
    mask_section += struct.pack(">I", 0)             # no global layer mask
    out += struct.pack(">I", len(mask_section))
    out += mask_section

    # Merged image, uncompressed. The RLE form of this section interleaves
    # one row-count table across all three channels rather than one per
    # channel, which is a different layout from the per-layer case above and
    # not worth the asymmetry for a preview.
    out += struct.pack(">H", 0)
    merged = _composite(width, height, layers)
    for c in range(3):
        out += merged[c::3]

    with open(path, "wb") as f:
        f.write(bytes(out))


# ---------------------------------------------------------------------------
# Reading
# ---------------------------------------------------------------------------


class _Cursor:
    def __init__(self, data, pos=0):
        self.data = data
        self.pos = pos

    def take(self, n):
        if self.pos + n > len(self.data):
            raise PSDError("unexpected end of file")
        chunk = self.data[self.pos:self.pos + n]
        self.pos += n
        return chunk

    def u8(self):
        return self.take(1)[0]

    def u16(self):
        return struct.unpack(">H", self.take(2))[0]

    def i16(self):
        return struct.unpack(">h", self.take(2))[0]

    def u32(self):
        return struct.unpack(">I", self.take(4))[0]

    def i32(self):
        return struct.unpack(">i", self.take(4))[0]


def _unzip_prediction(data, width, height):
    """ZIP-with-prediction, 8-bit: each row is a byte-wise delta chain."""
    out = bytearray(data)
    for y in range(height):
        base = y * width
        for x in range(1, width):
            out[base + x] = (out[base + x] + out[base + x - 1]) & 0xFF
    return bytes(out)


def _decode_channel(blob, width, height):
    """One channel's bytes -> width*height raw samples."""
    if width <= 0 or height <= 0:
        return b""
    expected = width * height
    compression = struct.unpack(">H", blob[:2])[0]
    body = blob[2:]

    if compression == 0:
        if len(body) < expected:
            raise PSDError("truncated raw channel")
        return body[:expected]
    if compression == 1:
        counts = struct.unpack(">%dH" % height, body[:height * 2])
        packed = body[height * 2:]
        out = bytearray()
        pos = 0
        for count in counts:
            out += unpackbits(packed[pos:pos + count], width)
            pos += count
        return bytes(out)
    if compression in (2, 3):
        raw = zlib.decompress(body)
        if len(raw) < expected:
            raise PSDError("truncated ZIP channel")
        raw = raw[:expected]
        return _unzip_prediction(raw, width, height) if compression == 3 else raw
    raise PSDError("unsupported channel compression %d" % compression)


def _luni_name(blob):
    """The Unicode layer name, if the layer carries one.

    Found by looking for the block signature rather than by walking the
    additional-info chain, for the same reason scan_unrendered() does: the
    chain's padding is the one part of the format writers disagree about,
    and a search that fails simply falls back to the legacy Pascal name --
    which every writer keeps in sync anyway.
    """
    at = blob.find(b"8BIMluni")
    if at < 0:
        return None
    pos = at + 8
    if pos + 8 > len(blob):
        return None
    length, count = struct.unpack(">II", blob[pos:pos + 8])
    end = pos + 8 + count * 2
    if length < 4 or end > len(blob):
        return None
    try:
        return blob[pos + 8:end].decode("utf-16-be").rstrip("\x00").strip()
    except UnicodeDecodeError:
        return None


def scan_unrendered(blob):
    """Warnings about content that exists in the file but not in its pixels."""
    warnings = []
    if any(key in blob for key in _EFFECT_KEYS):
        warnings.append(
            "the file uses layer effects (drop shadow, stroke, glow ...). "
            "Photoshop draws those at display time and does not write them "
            "into the layer's pixels, so they will not reach the game -- "
            "right-click the layer and Rasterize Layer Style first")
    if any(key in blob for key in _ADJUSTMENT_KEYS):
        warnings.append(
            "the file contains adjustment layers, whose effect is likewise "
            "not in any layer's pixels -- merge them down before saving")
    return warnings


def read_psd(path):
    """-> (width, height, [Layer] bottom-to-top, [warning strings])."""
    with open(path, "rb") as f:
        data = f.read()

    c = _Cursor(data)
    if c.take(4) != b"8BPS":
        raise PSDError("%s: not a PSD file" % path)
    version = c.u16()
    if version == 2:
        raise PSDError(
            "%s: this is a large-document PSB. Save as PSD (File > Save As, "
            "Photoshop format)." % path)
    if version != 1:
        raise PSDError("%s: unknown PSD version %d" % (path, version))
    c.take(6)
    c.u16()                                          # composite channel count
    height = c.u32()
    width = c.u32()
    depth = c.u16()
    mode = c.u16()

    if depth != 8:
        raise PSDError(
            "%s: %d bits per channel. Use Image > Mode > 8 Bits/Channel."
            % (path, depth))
    if mode != 3:
        modes = {0: "Bitmap", 1: "Grayscale", 2: "Indexed Color",
                 4: "CMYK", 7: "Multichannel", 8: "Duotone", 9: "Lab"}
        raise PSDError(
            "%s: colour mode is %s, and %s flattens or remaps the layers. "
            "Use Image > Mode > RGB Color."
            % (path, modes.get(mode, "mode %d" % mode),
               modes.get(mode, "it")))

    c.take(c.u32())                                  # colour mode data
    c.take(c.u32())                                  # image resources

    mask_len = c.u32()
    if not mask_len:
        raise PSDError("%s: the file has no layers" % path)
    mask_end = c.pos + mask_len

    layer_info_len = c.u32()
    if not layer_info_len:
        raise PSDError(
            "%s: the file has no layers -- it looks flattened. Undo the "
            "flatten, or re-export the room and edit that." % path)
    layer_info_end = c.pos + layer_info_len

    warnings = scan_unrendered(data[c.pos:layer_info_end])

    count = c.i16()
    if count < 0:
        # A negative count means the composite's first alpha channel is the
        # document's transparency. The layer records that follow are normal.
        count = -count

    records = []
    for _ in range(count):
        top, left, bottom, right = (c.i32(), c.i32(), c.i32(), c.i32())
        nchannels = c.u16()
        chans = [(c.i16(), c.u32()) for _ in range(nchannels)]
        if c.take(4) != b"8BIM":
            raise PSDError("%s: bad blend mode signature" % path)
        c.take(4)                                    # blend mode key
        c.u8()                                       # opacity
        c.u8()                                       # clipping
        flags = c.u8()
        c.u8()                                       # filler

        extra_len = c.u32()
        extra_end = c.pos + extra_len
        extra_blob = data[c.pos:extra_end]
        c.take(c.u32())                              # layer mask data
        c.take(c.u32())                              # blending ranges
        name_len = c.u8()
        name = c.take(name_len).decode("latin-1").strip()
        # The Pascal string occupies a whole number of 4-byte units.
        c.take((-(name_len + 1)) % 4)
        name = _luni_name(extra_blob) or name
        # Everything past here is additional layer info -- unicode names,
        # effects, section dividers. Skipping it wholesale by the declared
        # length is what keeps this reader immune to the padding conventions
        # of whichever application wrote the file.
        c.pos = extra_end

        records.append((name, top, left, bottom, right, chans,
                        not (flags & FLAG_HIDDEN)))

    layers = []
    for name, top, left, bottom, right, chans, visible in records:
        w, h = right - left, bottom - top
        planes = {}
        for cid, length in chans:
            blob = c.take(length)
            if cid in (CHAN_ALPHA, CHAN_R, CHAN_G, CHAN_B):
                planes[cid] = _decode_channel(blob, w, h)

        if w <= 0 or h <= 0:
            layers.append(Layer(name, top, left, bottom, right, b"", visible))
            continue

        opaque = bytes((255,)) * (w * h)
        r = planes.get(CHAN_R, opaque)
        g = planes.get(CHAN_G, opaque)
        b = planes.get(CHAN_B, opaque)
        # No alpha channel means a fully opaque layer -- which is exactly how
        # Photoshop stores a locked Background layer.
        a = planes.get(CHAN_ALPHA, opaque)
        rgba = bytearray(w * h * 4)
        rgba[0::4] = r
        rgba[1::4] = g
        rgba[2::4] = b
        rgba[3::4] = a
        layers.append(Layer(name, top, left, bottom, right, bytes(rgba),
                            visible))

    c.pos = mask_end
    return width, height, layers, warnings
