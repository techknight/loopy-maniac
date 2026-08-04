#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Render every Maniac Mansion (NES) room background to a PNG.
#
# This is the reference implementation of the graphics path: a direct Python
# transcription of ScummVM's GdiNES::decodeNESGfx and drawStripNES, plus
# decodeNESTileData and decodeNESBaseTiles. Getting it right here -- where a
# wrong tile is visible instead of merely wrong -- is far cheaper than getting
# it wrong on an SH-1 behind a DMA blit.
#
#   python3 tools/dump_rooms.py "nes/Maniac Mansion (USA).unh" build/rooms
#
# The C port in src/gfx_nes.c must produce identical output; test/golden holds
# the PNGs it is checked against.

import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from extract_nes import check_rom, decode_nes_tile_data, extract
from nes_palette import NES_NTSC_RGB

# Costume resource numbers, mirroring ScummVM's overloaded costume space.
COSTUME_ROOMGFX_BASE = 37

# The mansion is 16 tile rows tall; the room virtual screen is 256x128.
ROOM_TILE_ROWS = 16
NAMETABLE_COLS = 64
# Every room leaves a two-tile gap at each edge of the nametable.
NAMETABLE_GAP = 2


def le16(data, offset):
    return data[offset] | (data[offset + 1] << 8)


def rle_expand(src, pos, count, out, out_offset):
    """The generic nametable/attribute/mask RLE used throughout decodeNESGfx."""
    n = 0
    while n < count:
        data = src[pos]
        pos += 1
        run = data & 0x7F
        for _ in range(run):
            if data & 0x80:
                out[out_offset + n] = src[pos]
                pos += 1
            else:
                out[out_offset + n] = src[pos]
            n += 1
        if not (data & 0x80):
            pos += 1
    return pos


class NESGfx:
    """Holds the decoded per-room graphics state, mirroring GdiNES::_NES."""

    def __init__(self, rom):
        self.rom = rom
        self.pat_table = bytearray(4096)  # _NESPatTable[1], background/text

        base_tiles = extract(rom, "res_roomgfx", 0)  # costume resource 37
        self.base_tiles = base_tiles[2]
        decode_nes_tile_data(base_tiles, self.pat_table, 0)

        self.nametable = [bytearray(NAMETABLE_COLS) for _ in range(ROOM_TILE_ROWS)]
        self.attributes = bytearray(64)
        self.masktable = [bytearray(8) for _ in range(ROOM_TILE_ROWS)]
        self.palette = bytearray(16)
        self.has_mask = False
        self.width = 0
        self.start_strip = 0

    def decode_room(self, room):
        """Transcribed from GdiNES::decodeNESGfx()."""
        gpos = le16(room, 0x0A)
        tileset = room[gpos]
        gpos += 1
        self.width = le16(room, 0x04)

        # Narrow rooms are centred, leaving a wider gap at each edge.
        self.start_strip = (32 - self.width) >> 1 if self.width < 32 else 0

        gfx = extract(self.rom, "res_roomgfx", tileset)  # costume 37 + tileset
        decode_nes_tile_data(gfx, self.pat_table, self.base_tiles * 16)

        for i in range(16):
            self.palette[i] = room[gpos]
            gpos += 1

        for row in range(ROOM_TILE_ROWS):
            nt = self.nametable[row]
            nt[0] = nt[1] = 0
            gpos = rle_expand(room, gpos, self.width, nt, NAMETABLE_GAP)
            nt[self.width + 2] = nt[self.width + 3] = 0

        # Attributes: 64 entries, but 28-tile-wide rooms skip 8 every 8.
        apos = le16(room, 0x0C)
        n = 0
        while n < 64:
            data = room[apos]
            apos += 1
            run = data & 0x7F
            for _ in range(run):
                if data & 0x80:
                    self.attributes[n] = room[apos]
                    apos += 1
                else:
                    self.attributes[n] = room[apos]
                n += 1
            if not (n & 7) and self.width == 0x1C:
                n += 8
            if not (data & 0x80):
                apos += 1

        mpos = le16(room, 0x0E)
        mask = room[mpos]
        mpos += 1
        self.has_mask = mask != 0
        if not self.has_mask:
            for row in self.masktable:
                for i in range(8):
                    row[i] = 0
            return
        mwidth = room[mpos]
        mpos += 1
        for row in range(ROOM_TILE_ROWS):
            mpos = rle_expand(room, mpos, mwidth, self.masktable[row], 0)

    def pixel_rows(self):
        """Render the room to rows of raw NES palette indices.

        Transcribed from GdiNES::drawStripNES(), which resolves the attribute
        byte per 16x16 quadrant of a 32x32 attribute cell -- genuine NES
        semantics, not an approximation.
        """
        rows = []
        for ty in range(ROOM_TILE_ROWS):
            scanlines = [bytearray() for _ in range(8)]
            for col in range(self.width):
                x = col + NAMETABLE_GAP
                attr_index = ((ty << 2) & 0x30) | ((x >> 2) & 0xF)
                shift = ((ty & 2) << 1) | (x & 2)
                palette = (self.attributes[attr_index] >> shift) & 0x3
                tile = self.nametable[ty][x]
                for i in range(8):
                    c0 = self.pat_table[tile * 16 + i]
                    c1 = self.pat_table[tile * 16 + i + 8]
                    line = scanlines[i]
                    for j in range(8):
                        pix = ((c0 >> (7 - j)) & 1) | (((c1 >> (7 - j)) & 1) << 1)
                        line.append(self.palette[pix | (palette << 2)])
            rows.extend(scanlines)
        return rows


def write_png(path, rows, palette_rgb):
    """Minimal indexed-colour PNG writer -- avoids a Pillow dependency."""
    height = len(rows)
    width = len(rows[0]) if height else 0

    raw = bytearray()
    for row in rows:
        raw.append(0)  # filter type 0 (None)
        raw += row

    def chunk(tag, data):
        return (
            struct.pack(">I", len(data))
            + tag
            + data
            + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
        )

    plte = bytearray()
    for r, g, b in palette_rgb:
        plte += bytes((r, g, b))

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 3, 0, 0, 0))
    png += chunk(b"PLTE", bytes(plte))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")

    with open(path, "wb") as f:
        f.write(png)


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: dump_rooms.py <rom.unh> <outdir>")

    rom = check_rom(sys.argv[1])
    outdir = sys.argv[2]
    os.makedirs(outdir, exist_ok=True)

    gfx = NESGfx(rom)
    print("base tiles: %d (0x%02X)" % (gfx.base_tiles, gfx.base_tiles))

    rendered = 0
    skipped = []
    for num in range(55):
        room = extract(rom, "res_rooms", num)
        if len(room) < 0x10:
            skipped.append(num)
            continue
        try:
            gfx.decode_room(room)
            rows = gfx.pixel_rows()
        except (IndexError, ValueError) as e:
            skipped.append(num)
            print("  room %2d: FAILED (%s)" % (num, e))
            continue
        if not rows or not rows[0]:
            skipped.append(num)
            continue
        write_png(os.path.join(outdir, "room-%02d.png" % num), rows, NES_NTSC_RGB)
        rendered += 1
        print("  room %2d: %2d tiles wide (%3dx%d)%s"
              % (num, gfx.width, len(rows[0]), len(rows),
                 "  mask" if gfx.has_mask else ""))

    print("Rendered %d rooms to %s." % (rendered, outdir))
    if skipped:
        print("Skipped (no graphics): %s" % ", ".join(str(n) for n in skipped))


if __name__ == "__main__":
    main()
