#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Export a room's art as editable PNGs, for the Photoshop round trip.
#
#   python3 tools/export_room.py build/mmres.bin 50 --out art/
#
# Writes, for room NN:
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
# export is already within the hardware's gamut. Edit the background and
# object PNGs (Photoshop may convert to RGB -- that is fine, the importer
# quantizes), drop them in art/, and `make` splices them into the build.
# tools/import_room.py documents the constraints the art must satisfy.

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from dump_rooms import (
    ArchiveSource,
    NESGfx,
    initial_object_states,
    parse_room_objects,
    write_png,
)
from nes_palette import NES_NTSC_RGB


def exportable_objects(objs):
    """Objects worth an editable PNG: a real image and a real rectangle.

    Objects sharing an obim offset (alternate appearances of the same art)
    are collapsed to one entry, keyed by the lowest object number. Objects
    whose header decodes out of the nametable's bounds are dropped -- the
    renderer's own guard (mm_gfx_decode_object) refuses to draw them, so
    there is nothing to edit.
    """
    by_obim = {}
    for od in objs:
        if not od["obim"] or not od["w"] or not od["h"]:
            continue
        if (od["y"] // 8 + od["h"] // 8 > 16 or
                od["x"] // 8 + od["w"] // 8 + 2 > 64):
            continue
        key = od["obim"]
        if key not in by_obim or od["obj_nr"] < by_obim[key]["obj_nr"]:
            by_obim[key] = od
    return sorted(by_obim.values(), key=lambda od: od["obj_nr"])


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
    for od in exportable_objects(objs):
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
        description="Export a room's art as editable PNGs.")
    ap.add_argument("archive", help="built resource archive (build/mmres.bin)")
    ap.add_argument("rooms", nargs="+", type=int, help="room number(s)")
    ap.add_argument("--out", default="art", metavar="DIR",
                    help="output directory (default: art)")
    args = ap.parse_args()

    source = ArchiveSource.from_file(args.archive)
    for num in args.rooms:
        for path, note in export_room(source, num, args.out):
            print("  %-28s %s" % (os.path.basename(path), note))


if __name__ == "__main__":
    main()
