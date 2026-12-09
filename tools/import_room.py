#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Import edited room art (from tools/export_room.py, round-tripped through
# Photoshop or any other editor) back into room resources.
#
#   python3 tools/import_room.py build/mmres.bin --art-dir art
#
# validates art/roomNN.png and art/roomNN-objNNN.png, renders what the console
# will actually show into build/art-preview/, and prints a change report. The
# build itself splices the same overrides into build/mmres.bin: extract_nes.py
# calls apply_overrides() when given --art-dir, which the Makefile does.
#
# What the hardware allows, and what this tool does about art that exceeds it:
#
#   - Colours come from the NES's fixed 64-colour palette. Anything else is
#     snapped to the nearest entry (reported).
#   - Each 16x16-pixel block is drawn with one of four 4-colour sub-palettes.
#     Sub-palettes are solved automatically, seeded from the room's originals;
#     where more than four distinct 4-colour sets are needed, the nearest
#     colours are merged and the damage reported per block.
#   - The room is built from 8x8 tiles, at most 256 per room including the 98
#     shared base tiles (which carry the text glyphs and are never evicted).
#     Art too busy to fit is a hard error with the counts.
#   - Object images keep their original position and size; only their pixels
#     are editable. One-tile-row objects cannot carry their own sub-palette
#     (the format has nowhere to put it), so their colours must fit the
#     background's palette for those blocks.
#
# Everything untouched round-trips byte-identically: unchanged blocks keep
# their original bytes and unchanged rooms are not rewritten at all, which is
# what scripts/check-art.sh verifies across all 54 rooms.

import argparse
import os
import re
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from dump_rooms import (
    ArchiveSource,
    NAMETABLE_GAP,
    NESGfx,
    PATTERN_TABLE_SIZE,
    ROOM_ATTR_PTR,
    ROOM_GFX_PTR,
    ROOM_MASK_PTR,
    ROOM_OBJECT_TABLE,
    ROOM_TILE_ROWS,
    le16,
    parse_room_objects,
    write_png,
)
from export_room import canvas_width, exportable_objects
from nes_palette import NES_BLACK, NES_NTSC_RGB
from psd import PSDError, read_psd

MAX_TILES = 256
# Glyph escape tiles: charset codes 0x85/0x88 map into the room-tile region,
# so these two slots are never reclaimed even when the room's art stops using
# them -- a transient message must not decay into garbage tiles.
RESERVED_TILES = (126, 127)


class ImportError_(Exception):
    pass


def image_key(od):
    """What makes two objects the same picture: the same bytes, read the
    same way. Matches the grouping in export_room.exportable_objects."""
    return (od["obim"], od["w"], od["h"])


# ---------------------------------------------------------------------------
# PNG reading
#
# Unlike compare_png.py's reader this one takes anything an editor is likely
# to save: colour types 0/2/3/6, bit depths 1/2/4/8, all five filters
# (Photoshop uses adaptive filtering). Interlaced and 16-bit files are
# rejected with instructions rather than misread.
# ---------------------------------------------------------------------------


def _paeth(a, b, c):
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def _unfilter(raw, height, stride, bpp):
    rows = []
    prev = bytearray(stride)
    pos = 0
    for _ in range(height):
        ft = raw[pos]
        pos += 1
        line = bytearray(raw[pos:pos + stride])
        pos += stride
        if ft == 1:
            for i in range(bpp, stride):
                line[i] = (line[i] + line[i - bpp]) & 0xFF
        elif ft == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif ft == 3:
            for i in range(stride):
                left = line[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif ft == 4:
            for i in range(stride):
                left = line[i - bpp] if i >= bpp else 0
                ul = prev[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + _paeth(left, prev[i], ul)) & 0xFF
        elif ft != 0:
            raise ImportError_("unsupported PNG filter type %d" % ft)
        rows.append(line)
        prev = line
    return rows


def _unpack_bits(line, width, depth):
    if depth == 8:
        return line[:width]
    out = bytearray(width)
    per_byte = 8 // depth
    mask = (1 << depth) - 1
    for x in range(width):
        b = line[x // per_byte]
        shift = 8 - depth * (x % per_byte + 1)
        out[x] = (b >> shift) & mask
    return out


# The canonical index for each NES colour. The table has duplicates (several
# blacks, two whites); they are indistinguishable on screen, so the solver
# works entirely in canonical space -- each distinct colour is one index,
# black being 0x1D to match MM_NES_BLACK -- and only the emitted palette
# bytes preserve the original spellings.
_CANON = {}
for _i, _rgb in enumerate(NES_NTSC_RGB):
    if _rgb == (0, 0, 0):
        _CANON.setdefault(_rgb, NES_BLACK)
    else:
        _CANON.setdefault(_rgb, _i)

CANON_IDX = [_CANON[rgb] for rgb in NES_NTSC_RGB]


def canon_rows(rows):
    return [bytearray(CANON_IDX[v] for v in row) for row in rows]

_NES_PLTE = b"".join(bytes(rgb) for rgb in NES_NTSC_RGB)


def _colour_dist(a, b):
    dr = a[0] - b[0]
    dg = a[1] - b[1]
    db = a[2] - b[2]
    return 2 * dr * dr + 4 * dg * dg + 3 * db * db


def nearest_nes(rgb, _cache={}):
    if rgb in _cache:
        return _cache[rgb]
    if rgb in _CANON:
        idx = _CANON[rgb]
    else:
        idx = min(_CANON.values(), key=lambda i: _colour_dist(rgb, NES_NTSC_RGB[i]))
    _cache[rgb] = idx
    return idx


def load_art_png(path):
    """Read an art PNG and return (width, height, rows of NES indices, snapped).

    `snapped` counts pixels whose colour was not exactly a NES palette entry.
    An indexed PNG whose palette is exactly the 64-colour NES table (i.e. an
    untouched export) passes its indices through verbatim.
    """
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ImportError_("%s: not a PNG" % path)

    pos = 8
    width = height = depth = colour = interlace = 0
    plte = b""
    idat = bytearray()
    while pos < len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        tag = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if tag == b"IHDR":
            width, height, depth, colour, _, _, interlace = \
                struct.unpack(">IIBBBBB", body[:13])
        elif tag == b"PLTE":
            plte = body
        elif tag == b"IDAT":
            idat += body
        elif tag == b"IEND":
            break

    if interlace:
        raise ImportError_(
            "%s: interlaced PNG; re-save without interlacing" % path)
    if depth == 16:
        raise ImportError_("%s: 16-bit PNG; re-save as 8-bit" % path)
    if colour in (0, 3):
        if depth not in (1, 2, 4, 8):
            raise ImportError_("%s: unsupported bit depth %d" % (path, depth))
    elif colour in (2, 4, 6):
        if depth != 8:
            raise ImportError_("%s: unsupported bit depth %d" % (path, depth))
    else:
        raise ImportError_("%s: unsupported colour type %d" % (path, colour))

    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[colour]
    bpp = max(1, depth * channels // 8)
    stride = (width * depth * channels + 7) // 8
    raw = zlib.decompress(bytes(idat))
    lines = _unfilter(raw, height, stride, bpp)

    rows = []
    snapped = 0

    if colour == 3:
        if plte == _NES_PLTE:
            # An untouched export: indices are already NES indices, and the
            # duplicate blacks/whites stay distinguishable.
            return width, height, [_unpack_bits(l, width, depth) for l in lines], 0
        pal = [tuple(plte[i * 3:i * 3 + 3]) for i in range(len(plte) // 3)]
        for line in lines:
            idxs = _unpack_bits(line, width, depth)
            row = bytearray(width)
            for x in range(width):
                if idxs[x] >= len(pal):
                    raise ImportError_("%s: palette index out of range" % path)
                rgb = pal[idxs[x]]
                if rgb not in _CANON:
                    snapped += 1
                row[x] = nearest_nes(rgb)
            rows.append(row)
        return width, height, rows, snapped

    for line in lines:
        if colour == 0 and depth != 8:
            line = _unpack_bits(line, width, depth)
        row = bytearray(width)
        for x in range(width):
            if colour == 0:
                v = line[x]
                if depth != 8:
                    v = v * 255 // ((1 << depth) - 1)
                rgb = (v, v, v)
            elif colour == 2:
                rgb = (line[x * 3], line[x * 3 + 1], line[x * 3 + 2])
            elif colour == 4:
                v = line[x * 2]
                rgb = (v, v, v)
            else:  # 6
                rgb = (line[x * 4], line[x * 4 + 1], line[x * 4 + 2])
            if rgb not in _CANON:
                snapped += 1
            row[x] = nearest_nes(rgb)
        rows.append(row)
    return width, height, rows, snapped


# ---------------------------------------------------------------------------
# Layered PSD input
#
# One document holds the whole room, so which layer is which is decided by
# name: objNNN is that object's image, and everything else visible is part
# of the background. Two rules follow from the hardware rather than from
# taste. Objects are always composited last, whatever the layer order,
# because on the console an object image overwrites the background tiles
# rather than blending with them. And a hidden objNNN layer means "leave
# that object alone" rather than "erase it" -- hiding the highlights to see
# the plain menu underneath is the obvious way to work, and it must not
# quietly overwrite four buttons with whatever was behind them.
# ---------------------------------------------------------------------------

_RE_OBJ_LAYER = re.compile(r"^obj\s*0*(\d{1,3})$", re.I)


def _blit(canvas, cw, ch, layer):
    """Alpha-composite one layer onto a flat RGB canvas, clipped."""
    if layer.width <= 0 or layer.height <= 0:
        return
    for y in range(layer.height):
        dy = layer.top + y
        if dy < 0 or dy >= ch:
            continue
        x0 = max(0, -layer.left)
        x1 = min(layer.width, cw - layer.left)
        if x0 >= x1:
            continue
        src = (y * layer.width + x0) * 4
        alpha = layer.rgba[src + 3:src + (x1 - x0) * 4:4]
        dst = (dy * cw + layer.left + x0) * 3
        if alpha.count(255) == len(alpha):
            row = bytearray()
            for i in range(x0, x1):
                s = (y * layer.width + i) * 4
                row += layer.rgba[s:s + 3]
            canvas[dst:dst + len(row)] = row
            continue
        for i in range(x0, x1):
            s = (y * layer.width + i) * 4
            a = layer.rgba[s + 3]
            if not a:
                continue
            d = dst + (i - x0) * 3
            if a == 255:
                canvas[d:d + 3] = layer.rgba[s:s + 3]
            else:
                for c in range(3):
                    canvas[d + c] = (layer.rgba[s + c] * a
                                     + canvas[d + c] * (255 - a) + 127) // 255


def _canvas_rect(canvas, cw, x, y, w, h):
    """Read back a rectangle as rows of NES indices; also counts snapping."""
    rows = []
    snapped = 0
    for row_y in range(y, y + h):
        row = bytearray(w)
        base = (row_y * cw + x) * 3
        for i in range(w):
            rgb = (canvas[base + i * 3], canvas[base + i * 3 + 1],
                   canvas[base + i * 3 + 2])
            if rgb not in _CANON:
                snapped += 1
            row[i] = nearest_nes(rgb)
        rows.append(row)
    return rows, snapped


def load_psd_art(path, gfx, room, editable, width_px):
    """-> ({"bg": rows, obj_nr: rows}, pixels snapped, warnings)."""
    try:
        width, height, layers, warnings = read_psd(path)
    except PSDError as e:
        raise ImportError_(str(e))

    canvas_w = canvas_width(width_px, editable)
    if (width, height) != (canvas_w, 128):
        raise ImportError_(
            "%s: the canvas is %d x %d, expected %d x 128. Re-export the "
            "room rather than resizing -- every object's position and size "
            "is fixed by the game." % (path, width, height, canvas_w))

    # The base is the room with no objects patched in, which is what the
    # background layer was exported from and what an erased pixel reveals.
    canvas = bytearray()
    for row in gfx.pixel_rect(0, 0, canvas_w, 128, composed=False):
        for index in row:
            canvas += bytes(NES_NTSC_RGB[index])

    obj_layers = {}
    background_layers = []
    for layer in layers:
        match = _RE_OBJ_LAYER.match(layer.name.strip())
        if match:
            obj_layers[int(match.group(1))] = layer
        elif layer.visible:
            background_layers.append(layer)
            if "obj" in layer.name.lower():
                warnings.append(
                    "layer %r is not named objNNN, so it was treated as part "
                    "of the background -- rename it if it was meant to be an "
                    "object image" % layer.name)

    for layer in background_layers:
        _blit(canvas, canvas_w, 128, layer)

    art = {}
    snapped = 0
    if background_layers:
        rows, count = _canvas_rect(canvas, canvas_w, 0, 0, width_px, 128)
        art["bg"] = rows
        snapped += count

    for od in editable:
        layer = obj_layers.get(od["obj_nr"])
        if layer is None or not layer.visible:
            continue
        composed = bytearray(canvas)
        _blit(composed, canvas_w, 128, layer)
        rows, count = _canvas_rect(composed, canvas_w, od["x"], od["y"],
                                   od["w"], od["h"])
        art[od["obj_nr"]] = rows
        snapped += count

    unused = sorted(set(obj_layers) - {od["obj_nr"] for od in editable})
    if unused:
        warnings.append(
            "no editable object %s in this room; those layers were ignored"
            % ", ".join(str(n) for n in unused))

    return art, snapped, warnings


# ---------------------------------------------------------------------------
# RLE encoding (the inverse of rle_expand / decodeNESGfx)
#
# Command byte: 0x80|n = n literal bytes follow; n = one byte follows,
# repeated n times. Runs never cross the row/group boundaries the decoders
# consume by, so each row is encoded independently.
# ---------------------------------------------------------------------------


def rle_encode(values):
    out = bytearray()
    i = 0
    n = len(values)
    while i < n:
        j = i
        while j < n and values[j] == values[i] and j - i < 0x7F:
            j += 1
        if j - i >= 3 or (j - i >= 2 and j == n):
            out.append(j - i)
            out.append(values[i])
            i = j
            continue
        # Literal: run until a repeat of >= 3 starts.
        k = i
        while k < n and k - i < 0x7F:
            if k + 2 < n and values[k] == values[k + 1] == values[k + 2]:
                break
            k += 1
        out.append(0x80 | (k - i))
        out += bytes(values[i:k])
        i = k
    return bytes(out)


# ---------------------------------------------------------------------------
# Attribute-grid geometry
# ---------------------------------------------------------------------------


def attr_pos(ty, ntx):
    """(byte index, shift) of the quadrant containing tile (ty, ntx)."""
    idx = ((ty << 2) & 0x30) | ((ntx >> 2) & 0xF)
    shift = ((ty & 2) << 1) | (ntx & 2)
    return idx, shift


def quad_of(ty, ntx):
    return (ty >> 1, ntx >> 1)


def quad_pixel_rect(q, width_px):
    """Room-pixel rect (x0, y0, x1, y1) of quadrant q, clipped to the room."""
    qy, qx = q
    x0 = (qx - 1) * 16
    y0 = qy * 16
    return (max(x0, 0), y0, min(x0 + 16, width_px), min(y0 + 16, 128))


def room_quads(width_tiles):
    for qy in range(8):
        for qx in range(1, ((width_tiles + 1) >> 1) + 1):
            yield (qy, qx)


def patched_quads(oxt, oyt, owt, oht):
    """Quadrants an object's attribute patch actually writes, in stream order.

    A transcription of the patch loop in mm_gfx_decode_object: odd-aligned
    objects write into quadrants shared with the background, and an odd tile
    column at the right edge is not covered at all.
    """
    quads = []
    y = oht // 2
    ay = oyt
    while y:
        ax = oxt + 2
        for _ in range(owt >> 1):
            quads.append((ay >> 1, ax >> 1))
            ax += 2
        ay += 2
        y -= 1
    return quads


# ---------------------------------------------------------------------------
# Tiles
# ---------------------------------------------------------------------------


def tile_pattern(pat, tile):
    return bytes(pat[tile * 16:tile * 16 + 16])


def render_tile(pat, tile, palette, subpal):
    """8 rows of 8 canonical NES colour indices for one tile under one
    sub-palette. Canonical, so it compares directly against art grids."""
    rows = []
    base = tile * 16
    for i in range(8):
        c0 = pat[base + i]
        c1 = pat[base + i + 8]
        row = bytearray(8)
        for j in range(8):
            pix = ((c0 >> (7 - j)) & 1) | (((c1 >> (7 - j)) & 1) << 1)
            row[j] = CANON_IDX[palette[(subpal << 2) | pix]]
        rows.append(row)
    return rows


def encode_tile(pixels, palette, subpal):
    """Pixels (8 rows of 8 canonical colours) -> 16-byte NES 2bpp pattern."""
    slots = {}
    for v in range(4):
        slots.setdefault(CANON_IDX[palette[(subpal << 2) | v]], v)
    pattern = bytearray(16)
    for i in range(8):
        c0 = c1 = 0
        for j in range(8):
            colour = pixels[i][j]
            if colour not in slots:
                raise ImportError_(
                    "internal: colour %02X not in sub-palette %d" % (colour, subpal))
            v = slots[colour]
            c0 |= (v & 1) << (7 - j)
            c1 |= ((v >> 1) & 1) << (7 - j)
        pattern[i] = c0
        pattern[i + 8] = c1
    return bytes(pattern)


# ---------------------------------------------------------------------------
# The importer
# ---------------------------------------------------------------------------


class RoomImport:
    def __init__(self, source, num, bg_path, obj_paths, psd_path=None):
        self.source = source
        self.num = num
        self.room = source.room(num)
        if self.room is None:
            raise ImportError_("room %d has no graphics to override" % num)
        self.report = []
        self.snapped = 0

        self.gfx = NESGfx(source)
        self.gfx.decode_room(self.room)
        self.width = self.gfx.width
        self.width_px = self.width * 8
        self.orig_palette = bytes(self.gfx.palette)
        self.orig_attrs = bytes(self.gfx.attributes)
        self.orig_nametable = [bytes(r) for r in self.gfx.nametable]
        self.orig_pat = bytes(self.gfx.pat)
        self.tileset = self.gfx.tileset

        self.objs = parse_room_objects(self.room)
        self.editable = exportable_objects(self.objs, self.room,
                                           self.gfx.has_mask)
        editable_nrs = {od["obj_nr"] for od in self.editable}
        for nr in obj_paths:
            if nr not in editable_nrs:
                raise ImportError_(
                    "room %d has no editable object %d (has: %s)"
                    % (num, nr, ", ".join(str(o["obj_nr"]) for o in self.editable)))

        self.psd_art = {}
        if psd_path:
            self.psd_art, snapped, warnings = load_psd_art(
                psd_path, self.gfx, self.room, self.editable, self.width_px)
            self.snapped += snapped
            for warning in warnings:
                self.report.append(warning)
            if snapped:
                self.report.append(
                    "%d pixels snapped to the NES palette" % snapped)

        self._load_background(bg_path)
        self._load_objects(obj_paths)
        self._decode_original_objects()

    # -- input -------------------------------------------------------------

    def _load_background(self, path):
        if "bg" in self.psd_art:
            self.bg = canon_rows(self.psd_art["bg"])
        elif path:
            w, h, rows, snapped = load_art_png(path)
            if (w, h) != (self.width_px, 128):
                raise ImportError_(
                    "%s: expected %d x 128, got %d x %d"
                    % (path, self.width_px, w, h))
            self.bg = canon_rows(rows)
            self.snapped += snapped
            if snapped:
                self.report.append(
                    "background: %d pixels snapped to the NES palette" % snapped)
        else:
            self.bg = canon_rows(self.gfx.pixel_rows())

    def _load_objects(self, obj_paths):
        # Every editable object is re-encoded, from its PNG when supplied and
        # from its original pixels otherwise: a background palette change can
        # invalidate an untouched object's attribute patch, so all of them go
        # through the solver together.
        self.obj_art = {}
        for od in self.editable:
            path = obj_paths.get(od["obj_nr"])
            if od["obj_nr"] in self.psd_art:
                self.obj_art[od["obj_nr"]] = canon_rows(
                    self.psd_art[od["obj_nr"]])
                continue
            if path:
                w, h, rows, snapped = load_art_png(path)
                if (w, h) != (od["w"], od["h"]):
                    raise ImportError_(
                        "%s: object %d is %d x %d, got %d x %d"
                        % (path, od["obj_nr"], od["w"], od["h"], w, h))
                self.snapped += snapped
                if snapped:
                    self.report.append(
                        "object %d: %d pixels snapped to the NES palette"
                        % (od["obj_nr"], snapped))
            else:
                self.gfx.reset_objects()
                self.gfx.decode_object(self.room, od["obim"], od["x"] // 8,
                                       od["y"], od["w"], od["h"])
                rows = self.gfx.pixel_rect(od["x"], od["y"], od["w"], od["h"],
                                           composed=True)
            self.obj_art[od["obj_nr"]] = canon_rows(rows)

    def _decode_original_objects(self):
        """Original tile indices and patch values, the anchors for reuse."""
        self.orig_obj_tiles = {}
        self.orig_obj_patch = {}
        for od in self.editable:
            self.gfx.reset_objects()
            self.gfx.decode_object(self.room, od["obim"], od["x"] // 8,
                                   od["y"], od["w"], od["h"])
            oxt, oyt = od["x"] // 8, od["y"] // 8
            owt, oht = od["w"] // 8, od["h"] // 8
            tiles = [[self.gfx.nametable_obj[oyt + y][NAMETABLE_GAP + oxt + x]
                      for x in range(owt)] for y in range(oht)]
            self.orig_obj_tiles[od["obj_nr"]] = tiles
            patch = {}
            for q in patched_quads(oxt, oyt, owt, oht):
                idx, shift = attr_pos(q[0] * 2, q[1] * 2)
                patch[q] = (self.gfx.attributes_obj[idx] >> shift) & 3
            self.orig_obj_patch[od["obj_nr"]] = patch
        self.gfx.reset_objects()

    # -- constraint building ------------------------------------------------

    def _object_geometry(self, od):
        oxt, oyt = od["x"] // 8, od["y"] // 8
        owt, oht = od["w"] // 8, od["h"] // 8
        return oxt, oyt, owt, oht

    def _collect_vars(self):
        """One variable per (background quadrant) and per (object, patched
        quadrant), each with the pixel coordinates it constrains."""
        self.vars = {}  # key -> {"pixels": [(grid, y, x)], "orig": n}

        for q in room_quads(self.width):
            x0, y0, x1, y1 = quad_pixel_rect(q, self.width_px)
            if x0 >= x1:
                continue
            idx, shift = attr_pos(q[0] * 2, q[1] * 2)
            self.vars[("bg", q)] = {
                "pixels": [(self.bg, y, x)
                           for y in range(y0, y1) for x in range(x0, x1)],
                "orig": (self.orig_attrs[idx] >> shift) & 3,
            }

        for od in self.editable:
            nr = od["obj_nr"]
            oxt, oyt, owt, oht = self._object_geometry(od)
            grid = self.obj_art[nr]
            patched = set(patched_quads(oxt, oyt, owt, oht))
            occupied = {quad_of(oyt + y, NAMETABLE_GAP + oxt + x)
                        for y in range(oht) for x in range(owt)}
            for q in occupied | patched:
                # Clipped to the object's own rect, not the room: objects can
                # legitimately sit beyond the room's rendered width.
                x0, y0 = (q[1] - 1) * 16, q[0] * 16
                x1, y1 = x0 + 16, y0 + 16
                pixels = [(grid, y - od["y"], x - od["x"])
                          for y in range(max(y0, od["y"]), min(y1, od["y"] + od["h"]))
                          for x in range(max(x0, od["x"]), min(x1, od["x"] + od["w"]))]
                if not pixels:
                    continue
                if q in patched:
                    self.vars[(nr, q)] = {
                        "pixels": pixels,
                        "orig": self.orig_obj_patch[nr][q],
                    }
                else:
                    # No room in the format for a patch here: these pixels
                    # ride on the background's sub-palette for the quadrant.
                    if ("bg", q) not in self.vars:
                        idx, shift = attr_pos(q[0] * 2, q[1] * 2)
                        self.vars[("bg", q)] = {
                            "pixels": [],
                            "orig": (self.orig_attrs[idx] >> shift) & 3,
                        }
                    self.vars[("bg", q)]["pixels"] += pixels

    def _var_colours(self, var):
        return {grid[y][x] for grid, y, x in var["pixels"]}

    def _remap(self, var, mapping, why):
        changed = 0
        for grid, y, x in var["pixels"]:
            if grid[y][x] in mapping:
                grid[y][x] = mapping[grid[y][x]]
                changed += 1
        self.report.append("%s: %d pixels recoloured" % (why, changed))

    def _reduce_cell(self, key, var):
        """Merge the nearest colour pair until the set fits four."""
        while True:
            colours = self._var_colours(var)
            if len(colours) <= 4:
                return
            counts = {}
            for grid, y, x in var["pixels"]:
                counts[grid[y][x]] = counts.get(grid[y][x], 0) + 1
            pairs = sorted(
                ((a, b) for a in colours for b in colours if a < b),
                key=lambda p: _colour_dist(NES_NTSC_RGB[p[0]], NES_NTSC_RGB[p[1]]))
            a, b = pairs[0]
            rare, common = (a, b) if counts[a] <= counts[b] else (b, a)
            self._remap(var, {rare: common},
                        "%s: block has %d colours (max 4), %s merged into %s"
                        % (self._var_name(key), len(colours),
                           _colour_name(rare), _colour_name(common)))

    def _var_name(self, key):
        owner, q = key
        x0, y0, _, _ = quad_pixel_rect(q, self.width_px)
        where = "block at (%d,%d)" % (x0, y0)
        return ("background %s" % where if owner == "bg"
                else "object %d %s" % (owner, where))

    # -- sub-palette solve ---------------------------------------------------

    def _solve_palettes(self):
        orig = [{CANON_IDX[c] for c in self.orig_palette[a * 4:a * 4 + 4]}
                for a in range(4)]

        for key in self.vars:
            self._reduce_cell(key, self.vars[key])

        self.assign = {}
        used = [set() for _ in range(4)]

        # Anchor everything the original assignment still satisfies -- for an
        # untouched room that is every variable, which is what keeps the
        # attribute and palette bytes identical on a round trip.
        pending = []
        for key, var in self.vars.items():
            colours = self._var_colours(var)
            if colours <= orig[var["orig"]]:
                self.assign[key] = var["orig"]
                used[var["orig"]] |= colours
            else:
                pending.append(key)

        pending.sort(key=lambda k: -len(self._var_colours(self.vars[k])))
        for key in pending:
            var = self.vars[key]
            colours = self._var_colours(var)
            order = sorted(range(4), key=lambda a: (
                len(used[a] | colours), a != var["orig"]))
            a = order[0]
            if len(used[a] | colours) <= 4:
                self.assign[key] = a
                used[a] |= colours
                if a != var["orig"]:
                    self.report.append("%s: sub-palette %d -> %d"
                                       % (self._var_name(key), var["orig"], a))
                continue

            # Nothing fits: force the set into the best group by recolouring
            # its least-used excess colours to the nearest kept colour.
            best = None
            for cand in range(4):
                extra = sorted(colours - used[cand])
                room_left = 4 - len(used[cand])
                if room_left >= len(extra):
                    continue
                counts = {}
                for grid, y, x in var["pixels"]:
                    counts[grid[y][x]] = counts.get(grid[y][x], 0) + 1
                extra.sort(key=lambda c: -counts.get(c, 0))
                keep, drop = extra[:room_left], extra[room_left:]
                targets = used[cand] | set(keep)
                cost = 0
                mapping = {}
                for c in drop:
                    t = min(targets, key=lambda t: _colour_dist(
                        NES_NTSC_RGB[c], NES_NTSC_RGB[t]))
                    mapping[c] = t
                    cost += counts.get(c, 0) * _colour_dist(
                        NES_NTSC_RGB[c], NES_NTSC_RGB[t])
                if best is None or cost < best[0]:
                    best = (cost, cand, mapping)
            _, a, mapping = best
            self._remap(var, mapping,
                        "%s: no sub-palette fits; %s"
                        % (self._var_name(key),
                           ", ".join("%s -> %s" % (_colour_name(c), _colour_name(t))
                                     for c, t in sorted(mapping.items()))))
            self.assign[key] = a
            used[a] |= self._var_colours(var)

        # Final palettes: original bytes, replacing only slots whose colour is
        # no longer needed. Slot order is ours to choose (the tiles are
        # re-encoded against it), but keeping the original bytes keeps an
        # untouched room byte-identical.
        # Emit the palettes: original bytes wherever the colour class is
        # still needed (which keeps an untouched room byte-identical, down to
        # the original's choice among the duplicate blacks), new canonical
        # indices in the slots that came free.
        self.palette = bytearray(self.orig_palette)
        for a in range(4):
            slots = list(self.palette[a * 4:a * 4 + 4])
            kept = set()
            free = []
            for s, colour in enumerate(slots):
                cls = CANON_IDX[colour]
                if cls in used[a] and cls not in kept:
                    kept.add(cls)
                else:
                    free.append(s)
            for colour in sorted(used[a] - kept):
                slots[free.pop(0)] = colour
            self.palette[a * 4:a * 4 + 4] = bytes(slots)

        # Every variable must now fit; anything else is a solver bug.
        for key, var in self.vars.items():
            colours = self._var_colours(var)
            a = self.assign[key]
            have = {CANON_IDX[c] for c in self.palette[a * 4:a * 4 + 4]}
            if not colours <= have:
                raise ImportError_("internal: %s does not fit sub-palette %d"
                                   % (self._var_name(key), a))

        self.attrs = bytearray(self.orig_attrs)
        for (owner, q), a in self.assign.items():
            if owner != "bg":
                continue
            idx, shift = attr_pos(q[0] * 2, q[1] * 2)
            self.attrs[idx] = (self.attrs[idx] & ~(3 << shift)) | (a << shift)

    # -- tile packing --------------------------------------------------------

    def _pack_tiles(self):
        self.pat = bytearray(self.orig_pat)
        base = self.source.base_tiles

        used_tiles = set(RESERVED_TILES)
        # Objects that are not editable keep their original streams, so any
        # tiles they reference must survive.
        for od in self.objs:
            if od["obim"] and od not in self.editable and od["w"] and od["h"]:
                for row in self.orig_obj_tiles.get(od["obj_nr"], []):
                    used_tiles.update(row)

        placements = []   # (kind, position, tile-or-pattern)
        need = []         # (kind, position, pattern) awaiting a slot

        def want(target, cand_tile, subpal, sink):
            """Reuse the original tile when it still renders the target."""
            if render_tile(self.pat, cand_tile, self.palette, subpal) == target:
                used_tiles.add(cand_tile)
                sink.append(("tile", cand_tile))
                return
            sink.append(("pattern",
                         encode_tile(target, self.palette, subpal)))

        # Background.
        self.nametable = [bytearray(r) for r in self.orig_nametable]
        bg_sink = []
        for ty in range(ROOM_TILE_ROWS):
            for col in range(self.width):
                ntx = col + NAMETABLE_GAP
                target = [self.bg[ty * 8 + i][col * 8:col * 8 + 8]
                          for i in range(8)]
                target = [bytearray(r) for r in target]
                subpal = self.assign[("bg", quad_of(ty, ntx))]
                want(target, self.orig_nametable[ty][ntx], subpal, bg_sink)
                placements.append(("bg", (ty, ntx), len(bg_sink) - 1))

        # Objects.
        obj_sinks = {}
        for od in self.editable:
            nr = od["obj_nr"]
            oxt, oyt, owt, oht = self._object_geometry(od)
            grid = self.obj_art[nr]
            patched = set(patched_quads(oxt, oyt, owt, oht))
            sink = obj_sinks[nr] = []
            for y in range(oht):
                for x in range(owt):
                    q = quad_of(oyt + y, NAMETABLE_GAP + oxt + x)
                    subpal = (self.assign[(nr, q)] if q in patched
                              else self.assign[("bg", q)])
                    target = [bytearray(grid[y * 8 + i][x * 8:x * 8 + 8])
                              for i in range(8)]
                    want(target, self.orig_obj_tiles[nr][y][x], subpal, sink)

        # Resolve patterns: dedupe against every kept tile, then against the
        # original pattern still sitting in an unreferenced slot, then
        # allocate.
        by_pattern = {}
        for t in sorted(used_tiles | set(range(base))):
            by_pattern.setdefault(tile_pattern(self.orig_pat, t), t)

        free = [t for t in range(base, MAX_TILES)
                if t not in used_tiles]
        free_orig = {}
        for t in free:
            free_orig.setdefault(tile_pattern(self.orig_pat, t), t)

        self.new_tiles = 0

        def resolve(entry):
            kind, payload = entry
            if kind == "tile":
                return payload
            if payload in by_pattern:
                return by_pattern[payload]
            if payload in free_orig:
                t = free_orig.pop(payload)
                free.remove(t)
                by_pattern[payload] = t
                used_tiles.add(t)
                return t
            if not free:
                in_use = len(used_tiles | set(range(base)))
                raise ImportError_(
                    "room %d: out of tiles -- %d of %d in use (%d shared "
                    "base), %d allocated for this art, and more are needed. "
                    "Simplify the art." % (self.num, in_use, MAX_TILES, base,
                                           self.new_tiles))
            t = free.pop(0)
            free_orig.pop(tile_pattern(self.orig_pat, t), None)
            by_pattern[payload] = t
            used_tiles.add(t)
            self.pat[t * 16:t * 16 + 16] = payload
            self.new_tiles += 1
            return t

        for i, (kind, pos, sink_i) in enumerate(placements):
            self.nametable[pos[0]][pos[1]] = resolve(bg_sink[sink_i])

        self.obj_tiles = {}
        for od in self.editable:
            nr = od["obj_nr"]
            oxt, oyt, owt, oht = self._object_geometry(od)
            sink = obj_sinks[nr]
            self.obj_tiles[nr] = [
                [resolve(sink[y * owt + x]) for x in range(owt)]
                for y in range(oht)]

        self.pat_changed = bytes(self.pat) != self.orig_pat
        if self.new_tiles:
            self.report.append(
                "tiles: %d new, %d free slots remain (budget %d)"
                % (self.new_tiles, len(free), MAX_TILES))

    # -- encoding and splicing ----------------------------------------------

    def _encode_obim(self, od):
        nr = od["obj_nr"]
        oxt, oyt, owt, oht = self._object_geometry(od)
        out = bytearray()
        for row in self.obj_tiles[nr]:
            out += rle_encode(row)

        patched = patched_quads(oxt, oyt, owt, oht)
        values = [self.assign[(nr, q)] for q in patched]
        per_row = owt >> 1
        pos = 0
        for _ in range(oht // 2):
            row = values[pos:pos + per_row]
            pos += per_row
            for i in range(0, per_row, 4):
                b = 0
                for j, v in enumerate(row[i:i + 4]):
                    b |= v << (2 * j)
                out.append(b)

        if self.gfx.has_mask:
            mask_pos = self._skip_obim_gfx(od)
            mwidth = self.room[mask_pos + 1]
            out += self.room[mask_pos:mask_pos + 4 + oht * mwidth]
        return bytes(out)

    def _skip_obim_gfx(self, od):
        """Offset of the mask section inside an original obim stream."""
        oxt, oyt, owt, oht = self._object_geometry(od)
        pos = od["obim"]
        for _ in range(oht):
            x = 0
            while x < owt:
                length = self.room[pos]
                pos += 1
                run = length & 0x7F
                pos += run if length & 0x80 else 1
                x += run
        # One attribute byte per four patched quadrants, per quadrant row.
        pos += (oht // 2) * (-(-(owt >> 1) // 4))
        return pos

    def _encode_background(self):
        out = bytearray([self.tileset_byte])
        out += self.palette
        for ty in range(ROOM_TILE_ROWS):
            out += rle_encode(self.nametable[ty][NAMETABLE_GAP:
                                                NAMETABLE_GAP + self.width])
        return bytes(out)

    def _encode_attrs(self):
        if self.width == 0x1C:
            out = bytearray()
            for group in range(4):
                out += rle_encode(self.attrs[group * 16:group * 16 + 8])
            return bytes(out)
        return rle_encode(self.attrs)

    def _attrs_equal(self):
        if self.width != 0x1C:
            return bytes(self.attrs) == self.orig_attrs
        for group in range(4):
            if self.attrs[group * 16:group * 16 + 8] != \
                    self.orig_attrs[group * 16:group * 16 + 8]:
                return False
        return True

    def run(self):
        self._collect_vars()
        self._solve_palettes()
        self._pack_tiles()

        # Tileset byte: unchanged unless a shared table had to be copied; the
        # caller appends the new table and tells us its index via set_tileset.
        self.tileset_byte = self.tileset

        bg_changed = (bytes(self.palette) != self.orig_palette or
                      any(bytes(self.nametable[t]) != self.orig_nametable[t]
                          for t in range(ROOM_TILE_ROWS)))
        attr_changed = not self._attrs_equal()

        # Keyed by the whole image identity, not just the offset. Several
        # objects can start at the same offset and read different amounts of
        # it, and rewriting one of those must not repoint the others at a
        # stream shaped for a rectangle that is not theirs.
        obim_new = {}
        for od in self.editable:
            nr = od["obj_nr"]
            if (self.obj_tiles[nr] == self.orig_obj_tiles[nr] and
                    all(self.assign[(nr, q)] == v
                        for q, v in self.orig_obj_patch[nr].items())):
                continue
            obim_new[image_key(od)] = self._encode_obim(od)

        self.bg_changed = bg_changed
        self.attr_changed = attr_changed
        self.obim_new = obim_new
        self.changed = bg_changed or attr_changed or bool(obim_new) \
            or self.pat_changed
        return self.changed

    def set_tileset(self, index):
        self.tileset_byte = index

    def splice(self, force=False):
        """The new room blob (or the original untouched).

        `force` re-encodes every block even when nothing changed; the
        round-trip gate uses it to prove the encoders on all shipped data,
        not just on rooms someone edited.
        """
        tileset_changed = self.tileset_byte != self.tileset
        bg_changed = self.bg_changed or force
        attr_changed = self.attr_changed or force
        obim_new = dict(self.obim_new)
        if force:
            for od in self.editable:
                obim_new.setdefault(image_key(od), self._encode_obim(od))
        if not (bg_changed or attr_changed or obim_new or tileset_changed):
            return self.room

        out = bytearray(self.room)

        def put16(offset, value):
            out[offset] = value & 0xFF
            out[offset + 1] = (value >> 8) & 0xFF

        if bg_changed or tileset_changed:
            offset = len(out)
            out += self._encode_background()
            put16(ROOM_GFX_PTR, offset)
        if attr_changed:
            offset = len(out)
            out += self._encode_attrs()
            put16(ROOM_ATTR_PTR, offset)

        placed = {}
        for i, od in enumerate(self.objs):
            key = image_key(od)
            if key in obim_new:
                if key not in placed:
                    placed[key] = len(out)
                    out += obim_new[key]
                put16(ROOM_OBJECT_TABLE + 2 * i, placed[key])

        if len(out) > 0xFFFF:
            raise ImportError_("room %d: spliced resource exceeds 64 KB" % self.num)
        put16(0x00, len(out))
        return bytes(out)


def _colour_name(idx):
    r, g, b = NES_NTSC_RGB[idx]
    return "$%02X(#%02x%02x%02x)" % (idx, r, g, b)


# ---------------------------------------------------------------------------
# Art directory scan and override application
# ---------------------------------------------------------------------------

_RE_BG = re.compile(r"^room(\d{1,2})\.png$")
_RE_OBJ = re.compile(r"^room(\d{1,2})-obj(\d{1,3})\.png$")
_RE_PSD = re.compile(r"^room(\d{1,2})\.psd$", re.I)
_RE_IGNORE = re.compile(r"^room\d{1,2}-(composed|preview)\.png$|^README")


def scan_art_dir(art_dir):
    """-> ({room: {"bg": ..., "objs": {...}, "psd": ...}}, warnings)"""
    overrides = {}
    warnings = []
    if not art_dir or not os.path.isdir(art_dir):
        return overrides, warnings

    def slot(num):
        return overrides.setdefault(
            int(num), {"bg": None, "objs": {}, "psd": None})

    for name in sorted(os.listdir(art_dir)):
        path = os.path.join(art_dir, name)
        match = _RE_PSD.match(name)
        if match:
            slot(match.group(1))["psd"] = path
            continue
        match = _RE_BG.match(name)
        if match:
            slot(match.group(1))["bg"] = path
            continue
        match = _RE_OBJ.match(name)
        if match:
            slot(match.group(1))["objs"][int(match.group(2))] = path
            continue
        if not _RE_IGNORE.match(name):
            warnings.append("ignoring %s (expected roomNN.psd, roomNN.png "
                            "or roomNN-objNNN.png)" % name)

    for num, files in sorted(overrides.items()):
        if files["psd"] and (files["bg"] or files["objs"]):
            raise ImportError_(
                "room %d has both a PSD and PNG overrides. Keep one: the "
                "PSD holds the same layers the PNGs do, and there is no "
                "sane order to apply them in." % num)
    return overrides, warnings


class ListSource:
    """A Source over plain lists of blobs, for pre-archive use."""

    def __init__(self, rooms, bg_tables, base_tiles, globdata=b""):
        self._rooms = rooms
        self._tables = bg_tables
        self.base_tiles = base_tiles
        self._globdata = globdata

    def num_rooms(self):
        return len(self._rooms)

    def room(self, num):
        data = self._rooms[num]
        return data if data and len(data) >= 0x10 else None

    def pattern_table(self, tileset):
        if tileset < 0 or tileset >= len(self._tables):
            return None
        return self._tables[tileset]

    def num_pattern_tables(self):
        return len(self._tables)

    def globdata(self):
        return self._globdata


def room_tileset(room):
    return room[le16(room, ROOM_GFX_PTR)]


def apply_overrides(art_dir, rooms, bg_tables, base_tiles,
                    preview_dir=None, globdata=b"", log=print):
    """Splice art overrides into room blobs and pattern tables.

    `rooms` is a list of room blobs (None where absent), `bg_tables` a list
    of 4096-byte pattern tables. Returns (rooms, bg_tables, changed_rooms);
    the inputs are not modified. Called by extract_nes.py --art-dir and by
    this tool's own CLI.
    """
    overrides, warnings = scan_art_dir(art_dir)
    for w in warnings:
        log("  art: WARNING: %s" % w)
    if preview_dir and os.path.isdir(preview_dir):
        # Regenerated wholesale so a deleted override cannot leave a stale
        # preview behind for check-gfx.sh to trip over.
        import shutil
        shutil.rmtree(preview_dir)
    if not overrides:
        return rooms, bg_tables, []

    rooms = list(rooms)
    bg_tables = list(bg_tables)
    tileset_users = {}
    for num, room in enumerate(rooms):
        if room is not None and len(room) >= 0x10:
            tileset_users.setdefault(room_tileset(room), []).append(num)

    changed = []
    for num in sorted(overrides):
        files = overrides[num]
        source = ListSource(rooms, bg_tables, base_tiles, globdata)
        tileset = room_tileset(rooms[num])
        shared = len(tileset_users.get(tileset, [])) > 1

        ri = RoomImport(source, num, files["bg"], files["objs"],
                        files.get("psd"))
        try:
            ri.run()
        except ImportError_:
            # The report explains what led up to the failure (palette merges
            # usually precede a tile overflow); do not let it die with it.
            for line in ri.report:
                log("  art:   %s" % line)
            raise

        action = "no change"
        if ri.pat_changed:
            if shared:
                ri.set_tileset(len(bg_tables))
                bg_tables.append(bytes(ri.pat))
                action = ("tileset %d shared with rooms %s: new tileset %d "
                          "appended" % (tileset,
                                        [r for r in tileset_users[tileset]
                                         if r != num], ri.tileset_byte))
            else:
                bg_tables[tileset] = bytes(ri.pat)
                action = "tileset %d rewritten in place" % tileset
        rooms[num] = ri.splice()
        if ri.changed:
            changed.append(num)

        log("  art: room %2d: %s%s" % (
            num,
            "updated" if ri.changed else "unchanged",
            (", " + action) if action != "no change" else ""))
        for line in ri.report:
            log("  art:   %s" % line)

        if preview_dir:
            write_previews(ListSource(rooms, bg_tables, base_tiles, globdata),
                           num, files, ri, preview_dir)

    return rooms, bg_tables, changed


def write_previews(source, num, files, ri, preview_dir):
    """Render what the console will show from the spliced data itself."""
    os.makedirs(preview_dir, exist_ok=True)
    gfx = NESGfx(source)
    room = source.room(num)
    gfx.decode_room(room)

    write_png(os.path.join(preview_dir, "room-%02d.png" % num),
              gfx.pixel_rows(), NES_NTSC_RGB)

    objs = parse_room_objects(room)
    for od in exportable_objects(objs, room, gfx.has_mask):
        gfx.reset_objects()
        gfx.decode_object(room, od["obim"], od["x"] // 8, od["y"],
                          od["w"], od["h"])
        write_png(os.path.join(preview_dir,
                               "room-%02d-obj%03d.png" % (num, od["obj_nr"])),
                  gfx.pixel_rect(od["x"], od["y"], od["w"], od["h"]),
                  NES_NTSC_RGB)

    gfx.compose_initial(room, [b >> 4 for b in source.globdata()]
                        if source.globdata() else None)
    write_png(os.path.join(preview_dir, "room-%02d-composed.png" % num),
              gfx.pixel_rows(composed=True), NES_NTSC_RGB)

    with open(os.path.join(preview_dir, "room-%02d.txt" % num), "w") as f:
        f.write("room %d import report\n" % num)
        f.write("changed: %s\n" % ("yes" if ri.changed else "no"))
        f.write("pixels snapped to NES palette: %d\n" % ri.snapped)
        for line in ri.report:
            f.write("%s\n" % line)


def main():
    ap = argparse.ArgumentParser(
        description="Validate art overrides and preview what the console "
                    "will render. The build applies them via extract_nes.py "
                    "--art-dir.")
    ap.add_argument("archive", help="built resource archive (build/mmres.bin)")
    ap.add_argument("--art-dir", default="art")
    ap.add_argument("--preview", default="build/art-preview", metavar="DIR")
    ap.add_argument("--expect-unchanged", action="store_true",
                    help="fail if any room actually changes (round-trip test)")
    args = ap.parse_args()

    src = ArchiveSource.from_file(args.archive)
    rooms = [src.room(n) for n in range(src.num_rooms())]
    tables = [src.pattern_table(t) for t in range(src.num_pattern_tables())]

    try:
        _, _, changed = apply_overrides(
            args.art_dir, rooms, tables, src.base_tiles,
            preview_dir=args.preview, globdata=src.globdata())
    except ImportError_ as e:
        raise SystemExit("error: %s" % e)

    if args.expect_unchanged and changed:
        raise SystemExit("error: rooms %s changed on a round trip that "
                         "should be identity" % changed)


if __name__ == "__main__":
    main()
