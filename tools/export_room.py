#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Export a room's art for editing, as a layered PSD or as flat PNGs.
#
#   python3 tools/export_room.py build/mmres.bin 50 --psd --out art/
#   python3 tools/export_room.py build/mmres.bin 50 --out art/
#
# The PSD is the one to reach for. It is the whole room in one document: the
# background on the bottom layer, each object image on its own named layer at
# the position the game draws it, and guides on the 16-pixel grid that the
# hardware's four-colours-per-block rule follows. Toggling an object layer off
# is how you get at the background underneath it, and it also means "leave
# that object's art alone" when the file is imported.
#
#   roomNN.psd          every layer, editable in place
#
# The PNG form writes the same pixels as separate files:
#
#   roomNN.png          the background, one indexed PNG, width*8 x 128
#   roomNN-objNNN.png   one per object image, at its natural size, rendered
#                       as it appears patched over the room (so colours are
#                       true); objects sharing an image export once, under
#                       the lowest object number
#   roomNN-composed.png the screen as the game first shows it -- reference
#                       only, the importer ignores it
#
# Every PNG is 8-bit indexed with the full 64-colour NES palette, so a fresh
# export is already within the hardware's gamut. Either way, drop the edited
# file in art/ and `make` splices it into the build. tools/import_room.py
# documents the constraints the art must satisfy.

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import psd as psdlib
from dump_rooms import (
    ArchiveSource,
    NESGfx,
    drawn_objects,
    initial_object_states,
    obim_extent,
    object_code_offsets,
    parse_room_objects,
    write_png,
)
from nes_palette import NES_NTSC_RGB

# The attribute grid: one sub-palette per 16x16 pixel block. Guides on this
# spacing are the single most useful thing to see while editing, because it
# is the boundary the four-colour limit is counted across.
BLOCK = 16


def exportable_objects(objs, room, has_mask=False):
    """Objects worth offering for editing: ones with a real image.

    Three things disqualify an object. A rectangle the renderer's own guard
    (mm_gfx_decode_object) would refuse, an image stream that is not one --
    see obim_extent() -- and being a second object on an image another has
    already claimed.

    That last case is the alternate-appearance pattern: room 50's 545 and
    546 are the same button in two states and share one image, so it is
    exported once under the lower number and both are repointed together
    when it changes. Objects that share a *starting* offset but read
    different amounts of it (a smaller object reading a prefix of a larger
    one's stream) are not that, and are kept apart -- see the group key.
    """
    code_offsets = object_code_offsets(room)
    by_image = {}
    for od in objs:
        if not od["w"] or not od["h"]:
            continue
        if (od["y"] // 8 + od["h"] // 8 > 16 or
                od["x"] // 8 + od["w"] // 8 + 2 > 64):
            continue
        if obim_extent(room, od["obim"], od["w"], od["h"], has_mask,
                       code_offsets) is None:
            continue
        # Same bytes read the same way, or it is a different image.
        key = (od["obim"], od["w"], od["h"])
        if key not in by_image or od["obj_nr"] < by_image[key]["obj_nr"]:
            by_image[key] = od
    return sorted(by_image.values(), key=lambda od: od["obj_nr"])


def canvas_width(width_px, objects):
    """How wide the editing canvas has to be to hold everything.

    Normally the room, but a handful of objects sit past the room's right
    edge -- room 12's object 389 starts at x=288 in a 224-pixel room. The
    engine patches them into nametable columns the room never renders, so
    they are invisible in play and still real data; the canvas is widened
    rather than dropping them, and a guide marks where the room ends.
    """
    return max([width_px] + [od["x"] + od["w"] for od in objects])


def rgba_from_indices(rows):
    """NES colour indices -> interleaved opaque RGBA."""
    out = bytearray()
    for row in rows:
        for index in row:
            out += bytes(NES_NTSC_RGB[index])
            out.append(255)
    return bytes(out)


def export_room_psd(source, num, outdir):
    """One layered document: background, then a layer per object image."""
    room = source.room(num)
    if room is None:
        raise SystemExit("room %d has no graphics" % num)

    gfx = NESGfx(source)
    gfx.decode_room(room)
    states = initial_object_states(source)
    os.makedirs(outdir, exist_ok=True)

    objs = parse_room_objects(room)
    editable = exportable_objects(objs, room, gfx.has_mask)
    width_px = gfx.width * 8
    canvas_w = canvas_width(width_px, editable)

    # The background layer is the room with no objects patched in -- which is
    # what has to stand on its own, since an object being switched off
    # reveals exactly this.
    layers = [psdlib.Layer(
        "background", 0, 0, 128, canvas_w,
        rgba_from_indices(gfx.pixel_rect(0, 0, canvas_w, 128, composed=False)),
    )]

    # A layer starts switched on only if the game paints that object on
    # entry, so opening the document shows the screen and not a pile of
    # every state at once. In the save screen that means all of them start
    # off: nothing there is an object, and 541-546 are the highlighted
    # buttons the game swaps in under the cursor. Turning them all on would
    # blank the New Game button under its own alternate appearance and light
    # up two buttons as selected -- a picture the game never draws.
    #
    # It reads correctly as an editing rule too, because hidden already
    # means "leave this alone": the layers that start off are exactly the
    # ones you have to switch on before they are yours to change.
    visible = {od["obj_nr"] for od in drawn_objects(room, states)}

    for od in editable:
        gfx.reset_objects()
        gfx.decode_object(room, od["obim"], od["x"] // 8, od["y"],
                          od["w"], od["h"])
        rows = gfx.pixel_rect(od["x"], od["y"], od["w"], od["h"],
                              composed=True)
        layers.append(psdlib.Layer(
            "obj%03d" % od["obj_nr"], od["y"], od["x"],
            od["y"] + od["h"], od["x"] + od["w"], rgba_from_indices(rows),
            visible=od["obj_nr"] in visible))

    positions = set(range(BLOCK, canvas_w, BLOCK))
    positions.add(width_px)
    guides = [(x, True) for x in sorted(positions) if 0 < x < canvas_w]
    guides += [(y, False) for y in range(BLOCK, 128, BLOCK)]

    path = os.path.join(outdir, "room%02d.psd" % num)
    psdlib.write_psd(path, canvas_w, 128, layers, guides)
    note = "%d layers, %d x 128" % (len(layers), canvas_w)
    if canvas_w != width_px:
        note += " (room ends at x=%d)" % width_px
    return [(path, note)]


def export_room(source, num, outdir):
    room = source.room(num)
    if room is None:
        raise SystemExit("room %d has no graphics" % num)

    gfx = NESGfx(source)
    gfx.decode_room(room)
    os.makedirs(outdir, exist_ok=True)

    written = []

    path = os.path.join(outdir, "room%02d.png" % num)
    write_png(path, gfx.pixel_rows(), NES_NTSC_RGB)
    written.append((path, "background, %d x %d" % (gfx.width * 8, 128)))

    objs = parse_room_objects(room)
    for od in exportable_objects(objs, room, gfx.has_mask):
        gfx.reset_objects()
        gfx.decode_object(room, od["obim"], od["x"] // 8, od["y"],
                          od["w"], od["h"])
        rows = gfx.pixel_rect(od["x"], od["y"], od["w"], od["h"],
                              composed=True)
        path = os.path.join(outdir, "room%02d-obj%03d.png" % (num, od["obj_nr"]))
        write_png(path, rows, NES_NTSC_RGB)
        shared = [o["obj_nr"] for o in objs
                  if o["obim"] == od["obim"] and o["obj_nr"] != od["obj_nr"]]
        note = "object at (%d,%d), %d x %d" % (od["x"], od["y"], od["w"], od["h"])
        if shared:
            note += ", also object %s" % ", ".join(str(n) for n in shared)
        written.append((path, note))

    gfx.compose_initial(room, initial_object_states(source))
    path = os.path.join(outdir, "room%02d-composed.png" % num)
    write_png(path, gfx.pixel_rows(composed=True), NES_NTSC_RGB)
    written.append((path, "composed reference (not imported)"))

    return written


def main():
    ap = argparse.ArgumentParser(
        description="Export a room's art for editing, as a layered PSD or "
                    "as flat PNGs.")
    ap.add_argument("archive", help="built resource archive (build/mmres.bin)")
    ap.add_argument("rooms", nargs="+", type=int, help="room number(s)")
    ap.add_argument("--out", default="art", metavar="DIR",
                    help="output directory (default: art)")
    ap.add_argument("--psd", action="store_true",
                    help="write one layered roomNN.psd instead of PNGs")
    args = ap.parse_args()

    source = ArchiveSource.from_file(args.archive)
    export = export_room_psd if args.psd else export_room
    for num in args.rooms:
        for path, note in export(source, num, args.out):
            print("  %-28s %s" % (os.path.basename(path), note))


if __name__ == "__main__":
    main()
