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
#   python3 tools/dump_rooms.py ../nes build/rooms     # the ROM, or its directory
#   python3 tools/dump_rooms.py --archive build/mmres.bin build/rooms
#
# The two modes render from different stores of the same data: the ROM mode
# decodes tilesets itself, the archive mode reads the pre-decoded pattern
# tables out of build/mmres.bin exactly as the cartridge does. With no art
# overrides applied they are pixel-identical; with overrides only the archive
# knows the truth, which is why check-gfx.sh renders from it.
#
# The C port in src/gfx_nes.c must produce identical output; test/golden holds
# the PNGs it is checked against.
#
# This file doubles as the shared room-graphics library for export_room.py and
# import_room.py: RomSource/ArchiveSource, NESGfx (including the object-image
# decoder), parse_room_objects and write_png are all importable.

import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from nes_palette import NES_NTSC_RGB

# Costume resource numbers, mirroring ScummVM's overloaded costume space.
COSTUME_ROOMGFX_BASE = 37

# The mansion is 16 tile rows tall; the room virtual screen is 256x128.
ROOM_TILE_ROWS = 16
NAMETABLE_COLS = 64
# Every room leaves a two-tile gap at each edge of the nametable.
NAMETABLE_GAP = 2

PATTERN_TABLE_SIZE = 4096

# Room header offsets (see src/object.c and src/gfx_nes.c).
ROOM_WIDTH_OFFS = 0x04
ROOM_GFX_PTR = 0x0A
ROOM_ATTR_PTR = 0x0C
ROOM_MASK_PTR = 0x0E
ROOM_NUM_OBJECTS = 0x14
ROOM_OBJECT_TABLE = 28
OBCD_HEADER_BIAS = 2

# Intrinsic state bit, from src/vm/vars.h -- an object is drawn when set.
OBJ_STATE_INTRINSIC = 8
OWNER_MASK = 0x0F
STATE_SHL = 4


def le16(data, offset):
    return data[offset] | (data[offset + 1] << 8)


def be16(data, offset):
    return (data[offset] << 8) | data[offset + 1]


def be32(data, offset):
    return ((data[offset] << 24) | (data[offset + 1] << 16)
            | (data[offset + 2] << 8) | data[offset + 3])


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


# ---------------------------------------------------------------------------
# Resource sources
#
# The renderer only needs three things: a room resource, the pre-merged
# pattern table for a tileset, and the global object-state blob. The ROM
# source decodes tilesets itself; the archive source reads what
# extract_nes.py already baked, which is what the cartridge sees.
# ---------------------------------------------------------------------------


class RomSource:
    """Rooms and tilesets straight from the NES PRG image."""

    def __init__(self, rom):
        from extract_nes import decode_nes_tile_data, extract

        self._extract = extract
        self._decode_tiles = decode_nes_tile_data
        self.rom = rom

        base_res = extract(rom, "res_roomgfx", 0)  # costume resource 37
        self.base_tiles = base_res[2]
        self._base_table = bytearray(PATTERN_TABLE_SIZE)
        decode_nes_tile_data(base_res, self._base_table, 0)
        self._tables = {}

    def num_rooms(self):
        return 55

    def room(self, num):
        data = self._extract(self.rom, "res_rooms", num)
        return data if len(data) >= 0x10 else None

    def pattern_table(self, tileset):
        if tileset not in self._tables:
            table = bytearray(self._base_table)
            self._decode_tiles(
                self._extract(self.rom, "res_roomgfx", tileset),
                table, self.base_tiles * 16,
            )
            self._tables[tileset] = bytes(table)
        return self._tables[tileset]

    def num_pattern_tables(self):
        return 40

    def globdata(self):
        return self._extract(self.rom, "res_globdata", 0)


class ArchiveSource:
    """Rooms and tilesets from a built mmres.bin cartridge archive.

    Parses the MMN1 header exactly as platform/lp_res.c does; offsets are
    relative to the archive base and everything in the header is big-endian.
    """

    def __init__(self, data):
        if data[0:4] != b"MMN1":
            raise ValueError("not an MMN1 archive")
        if be32(data, 0x04) != 3:
            raise ValueError("archive version %d, expected 3" % be32(data, 0x04))
        self.data = data
        self._rooms = (be32(data, 0x14), be16(data, 0x3C))
        self._bgpat = (be32(data, 0x24), be16(data, 0x44))
        self._globdata = (be32(data, 0x2C), be32(data, 0x30))
        self.base_tiles = be16(data, 0x48)

    @classmethod
    def from_file(cls, path):
        with open(path, "rb") as f:
            return cls(f.read())

    def _lookup(self, dir_ref, index):
        table, count = dir_ref
        if index < 0 or index >= count:
            return None
        offset = be32(self.data, table + index * 8)
        length = be32(self.data, table + index * 8 + 4)
        if not length:
            return None
        return self.data[offset:offset + length]

    def num_rooms(self):
        return self._rooms[1]

    def room(self, num):
        data = self._lookup(self._rooms, num)
        return data if data is not None and len(data) >= 0x10 else None

    def pattern_table(self, tileset):
        return self._lookup(self._bgpat, tileset)

    def num_pattern_tables(self):
        return self._bgpat[1]

    def globdata(self):
        offset, length = self._globdata
        return self.data[offset:offset + length] if length else b""


# ---------------------------------------------------------------------------
# Room objects
# ---------------------------------------------------------------------------


def parse_room_objects(room):
    """Decode every object header in a room resource.

    Mirrors reset_room_objects()/reset_room_object() in src/object.c: the
    object table at offset 28 is numObjects LE16 image offsets followed by
    numObjects LE16 code offsets, and the code header sits two bytes before
    the recorded offset. Positions and sizes are returned in pixels.
    """
    count = room[ROOM_NUM_OBJECTS]
    objs = []
    for i in range(count):
        obim = le16(room, ROOM_OBJECT_TABLE + 2 * i)
        obcd = le16(room, ROOM_OBJECT_TABLE + 2 * count + 2 * i)
        p = obcd - OBCD_HEADER_BIAS
        objs.append({
            "index": i + 1,
            "obj_nr": le16(room, p + 6),
            "x": room[p + 9] * 8,
            "y": (room[p + 10] & 0x7F) * 8,
            "parentstate": 8 if room[p + 10] & 0x80 else 0,
            "w": room[p + 11] * 8,
            "parent": room[p + 12],
            "h": room[p + 15] & 0xF8,
            "obim": obim,
            "obcd": obcd,
        })
    return objs


def object_code_offsets(room):
    """The set of offsets at which object code blocks begin."""
    count = room[ROOM_NUM_OBJECTS]
    return {le16(room, ROOM_OBJECT_TABLE + 2 * count + 2 * i)
            for i in range(count)}


def obim_extent(room, obim, width, height, has_mask, code_offsets=None):
    """End offset of an object's image stream, or None if it is not one.

    Many objects carry an obim offset that is not an image at all. Some point
    straight at an object code block -- room 19 has ten of them, all reading
    0x02E5, which is exactly where its first code block begins -- and others
    point into the image area but at a stream whose shape does not match the
    object's own rectangle, so decoding it walks off into the scripts. Room
    12's object 389 is the clearest: 56x64 asks for eight rows of seven
    tiles, and satisfying that consumes 0x02DA through 0x03E2, well past the
    0x0325 where that room's code starts. It does not crash. It renders
    script bytes as tile indices.

    The engine has the same exposure and ScummVM before it -- both draw
    whatever the offset points at -- but a *tool* must not offer those bytes
    for editing. The picture would be nonsense, and worse, feeding it to the
    palette solver would spend the room's four sub-palettes on colours no
    real art uses.

    So a stream counts as an image only if every run is non-empty, it ends
    inside the resource, and it neither starts on nor runs across an object
    code block. That last test is what makes this a statement about overlap
    rather than about position, which matters because import_room.py appends
    rewritten images to the end of the resource, past all the code -- a rule
    phrased as "images live below the code" would call every edited object
    invalid the moment it was read back.
    """
    if not obim:
        return None
    if code_offsets is None:
        code_offsets = object_code_offsets(room)
    if obim in code_offsets:
        return None

    tiles_w, tiles_h = width // 8, height // 8
    if tiles_w <= 0 or tiles_h <= 0:
        return None

    pos = obim
    for _ in range(tiles_h):
        x = 0
        while x < tiles_w:
            if pos >= len(room):
                return None
            data = room[pos]
            pos += 1
            run = data & 0x7F
            if run == 0:
                return None
            pos += run if data & 0x80 else 1
            x += run

    # One attribute byte per four patched quadrants, per quadrant row.
    pos += (tiles_h // 2) * (-(-(tiles_w >> 1) // 4))
    if has_mask:
        if pos + 2 > len(room):
            return None
        pos += 4 + tiles_h * room[pos + 1]
    if pos > len(room):
        return None
    if any(obim < offset < pos for offset in code_offsets):
        return None
    return pos


def initial_object_states(source):
    """Per-global-object state nibble from the global data blob."""
    data = source.globdata()
    return [b >> STATE_SHL for b in data]


def drawn_objects(room, states=None):
    """The objects the game paints on entry, in the order it paints them.

    Mirrors mm_draw_room_objects(): an object is drawn when its intrinsic
    state bit is set and every ancestor is in the state its child expects,
    swept from the last object backwards so lower numbers land on top. With
    no state blob, everything is drawn.

    Worth knowing before assuming a room's objects are its furniture: in the
    save screen every one of them is switched off. All four buttons, their
    labels and their plates are background art, and objects 541-546 are the
    highlighted versions the game swaps in while the cursor is over one.
    """
    objs = parse_room_objects(room)

    def state(nr):
        if states is None:
            return OBJ_STATE_INTRINSIC
        return states[nr] if nr < len(states) else 0

    drawn = []
    for i in range(len(objs), 0, -1):
        od = objs[i - 1]
        if od["obj_nr"] < 1:
            continue
        if not (state(od["obj_nr"]) & OBJ_STATE_INTRINSIC):
            continue
        b = i
        while True:
            parentstate = objs[b - 1]["parentstate"]
            b = objs[b - 1]["parent"]
            if b == 0:
                drawn.append(od)
                break
            if b > len(objs):
                break
            if (state(objs[b - 1]["obj_nr"]) & OBJ_STATE_INTRINSIC) \
                    != parentstate:
                break
    return drawn


class NESGfx:
    """Holds the decoded per-room graphics state, mirroring GdiNES::_NES."""

    def __init__(self, source):
        self.source = source
        self.base_tiles = source.base_tiles
        self.pat = None
        self.tileset = -1

        self.nametable = [bytearray(NAMETABLE_COLS) for _ in range(ROOM_TILE_ROWS)]
        self.attributes = bytearray(64)
        self.nametable_obj = [bytearray(NAMETABLE_COLS) for _ in range(ROOM_TILE_ROWS)]
        self.attributes_obj = bytearray(64)
        self.masktable = [bytearray(8) for _ in range(ROOM_TILE_ROWS)]
        self.palette = bytearray(16)
        self.has_mask = False
        self.width = 0
        self.start_strip = 0

    def decode_room(self, room):
        """Transcribed from GdiNES::decodeNESGfx()."""
        gpos = le16(room, ROOM_GFX_PTR)
        tileset = room[gpos]
        gpos += 1
        self.width = le16(room, ROOM_WIDTH_OFFS)
        self.tileset = tileset

        # Narrow rooms are centred, leaving a wider gap at each edge.
        self.start_strip = (32 - self.width) >> 1 if self.width < 32 else 0

        self.pat = self.source.pattern_table(tileset)
        if self.pat is None:
            raise ValueError("missing background tileset %d" % tileset)

        for i in range(16):
            self.palette[i] = room[gpos]
            gpos += 1

        for row in range(ROOM_TILE_ROWS):
            nt = self.nametable[row]
            nt[0] = nt[1] = 0
            gpos = rle_expand(room, gpos, self.width, nt, NAMETABLE_GAP)
            nt[self.width + 2] = nt[self.width + 3] = 0

        # Attributes: 64 entries, but 28-tile-wide rooms skip 8 every 8.
        apos = le16(room, ROOM_ATTR_PTR)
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

        mpos = le16(room, ROOM_MASK_PTR)
        mask = room[mpos]
        mpos += 1
        self.has_mask = mask != 0
        if self.has_mask:
            mwidth = room[mpos]
            mpos += 1
            for row in range(ROOM_TILE_ROWS):
                mpos = rle_expand(room, mpos, mwidth, self.masktable[row], 0)
        else:
            for row in self.masktable:
                for i in range(8):
                    row[i] = 0

        self.reset_objects()

    def reset_objects(self):
        """Restore the composed tables to the pristine room."""
        for row in range(ROOM_TILE_ROWS):
            self.nametable_obj[row][:] = self.nametable[row]
        self.attributes_obj[:] = self.attributes

    def decode_object(self, room, obim, xpos, ypos, width, height):
        """Patch one object image into the composed tables.

        A transcription of mm_gfx_decode_object() in src/gfx_nes.c: xpos is
        in tiles, ypos/width/height in pixels. The trailing mask section (in
        masked rooms) is not consumed -- each obim is addressed by its own
        offset, so nothing here depends on stopping at the stream's end.
        """
        pos = obim
        width //= 8
        ypos //= 8
        height //= 8

        if (ypos < 0 or height < 0 or ypos + height > 16 or
                xpos < 0 or width < 0 or xpos + width + NAMETABLE_GAP > 64):
            raise ValueError("object out of bounds: x %d y %d w %d h %d"
                             % (xpos, ypos, width, height))

        for y in range(ypos, ypos + height):
            x = xpos
            while x < xpos + width:
                length = room[pos]
                pos += 1
                for _ in range(length & 0x7F):
                    if NAMETABLE_GAP + x < 64:
                        self.nametable_obj[y][NAMETABLE_GAP + x] = room[pos]
                    x += 1
                    if length & 0x80:
                        pos += 1
                if not (length & 0x80):
                    pos += 1

        # Attributes are packed two bits per 16x16 quadrant, four to a byte.
        y = height // 2
        ay = ypos
        while y:
            adata = 0
            ax = xpos + 2
            x = 0
            while x < (width >> 1):
                if not (x & 3):
                    adata = room[pos]
                    pos += 1
                dest = ((ay << 2) & 0x30) | ((ax >> 2) & 0xF)
                aand = 3
                aor = adata & 3
                if ay & 0x02:
                    aand <<= 4
                    aor <<= 4
                if ax & 0x02:
                    aand <<= 2
                    aor <<= 2
                self.attributes_obj[dest] = ((~aand & self.attributes_obj[dest])
                                             | aor) & 0xFF
                adata >>= 2
                ax += 2
                x += 1
            ay += 2
            y -= 1

        return pos

    def compose_initial(self, room, states=None):
        """Patch in every object the game would draw on room entry."""
        self.reset_objects()
        for od in drawn_objects(room, states):
            if od["obim"]:
                self.decode_object(room, od["obim"], od["x"] // 8, od["y"],
                                   od["w"], od["h"])

    def pixel_rows(self, composed=False):
        """Render the room to rows of raw NES palette indices.

        Transcribed from GdiNES::drawStripNES(), which resolves the attribute
        byte per 16x16 quadrant of a 32x32 attribute cell -- genuine NES
        semantics, not an approximation.
        """
        nametable = self.nametable_obj if composed else self.nametable
        attributes = self.attributes_obj if composed else self.attributes
        rows = []
        for ty in range(ROOM_TILE_ROWS):
            scanlines = [bytearray() for _ in range(8)]
            for col in range(self.width):
                x = col + NAMETABLE_GAP
                attr_index = ((ty << 2) & 0x30) | ((x >> 2) & 0xF)
                shift = ((ty & 2) << 1) | (x & 2)
                palette = (attributes[attr_index] >> shift) & 0x3
                tile = nametable[ty][x]
                for i in range(8):
                    c0 = self.pat[tile * 16 + i]
                    c1 = self.pat[tile * 16 + i + 8]
                    line = scanlines[i]
                    for j in range(8):
                        pix = ((c0 >> (7 - j)) & 1) | (((c1 >> (7 - j)) & 1) << 1)
                        line.append(self.palette[pix | (palette << 2)])
            rows.extend(scanlines)
        return rows

    def pixel_rect(self, x_pix, y_pix, w_pix, h_pix, composed=True):
        """Render a tile-aligned sub-rectangle (room pixel coordinates).

        Rendered from the nametable directly rather than cropped out of
        pixel_rows(): an object can sit beyond the room's rendered width
        (drawn via the renderer's object mode) yet still be real art.
        """
        nametable = self.nametable_obj if composed else self.nametable
        attributes = self.attributes_obj if composed else self.attributes
        rows = []
        for ty in range(y_pix // 8, (y_pix + h_pix) // 8):
            scanlines = [bytearray() for _ in range(8)]
            for tx in range(x_pix // 8, (x_pix + w_pix) // 8):
                x = tx + NAMETABLE_GAP
                attr_index = ((ty << 2) & 0x30) | ((x >> 2) & 0xF)
                shift = ((ty & 2) << 1) | (x & 2)
                palette = (attributes[attr_index] >> shift) & 0x3
                tile = nametable[ty][x]
                for i in range(8):
                    c0 = self.pat[tile * 16 + i]
                    c1 = self.pat[tile * 16 + i + 8]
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


def open_source(path, archive_mode):
    if archive_mode:
        return ArchiveSource.from_file(path)
    from extract_nes import check_rom

    return RomSource(check_rom(path))


def main():
    args = list(sys.argv[1:])
    archive_mode = "--archive" in args
    if archive_mode:
        args.remove("--archive")
    if len(args) != 2:
        raise SystemExit(
            "usage: dump_rooms.py [--archive] <rom or its directory | mmres.bin> <outdir>")

    source = open_source(args[0], archive_mode)
    outdir = args[1]
    os.makedirs(outdir, exist_ok=True)

    gfx = NESGfx(source)
    print("base tiles: %d (0x%02X)" % (gfx.base_tiles, gfx.base_tiles))

    rendered = 0
    skipped = []
    for num in range(source.num_rooms()):
        room = source.room(num)
        if room is None:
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
