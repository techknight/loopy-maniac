#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# The art pipeline's round-trip gate, run by scripts/check-art.sh.
#
#   python3 tools/check_art.py build/mmres.bin
#
# Two passes over every room in the archive:
#
#   1. Identity: export the room's background and object PNGs, feed them
#      straight back through the importer, and require that nothing changes --
#      byte-identical room blobs and pattern tables, not merely identical
#      pixels. This is what guarantees an untouched art/ directory cannot
#      perturb the build.
#
#   2. Forced re-encode: make the importer re-encode every block (nametable,
#      attributes, every object image) and require the result to *render*
#      pixel-identically -- background, each object patched over the room, and
#      the composed screen. This proves the RLE/attribute/obim encoders on all
#      the shipped data, including the 28-wide attribute layout, masked rooms
#      and odd-aligned objects, rather than only on rooms someone edits.

import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from dump_rooms import ArchiveSource, NESGfx, parse_room_objects
from export_room import export_room, exportable_objects
from import_room import ImportError_, ListSource, RoomImport, apply_overrides


def render_all(source, num):
    """(background rows, {obj_nr: rect rows}, composed rows) for one room."""
    gfx = NESGfx(source)
    room = source.room(num)
    gfx.decode_room(room)
    bg = gfx.pixel_rows()
    objs = {}
    for od in exportable_objects(parse_room_objects(room)):
        gfx.reset_objects()
        gfx.decode_object(room, od["obim"], od["x"] // 8, od["y"],
                          od["w"], od["h"])
        objs[od["obj_nr"]] = gfx.pixel_rect(od["x"], od["y"], od["w"], od["h"])
    gfx.compose_initial(room, [b >> 4 for b in source.globdata()])
    composed = gfx.pixel_rows(composed=True)
    return bg, objs, composed


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: check_art.py <mmres.bin>")

    source = ArchiveSource.from_file(sys.argv[1])
    rooms = [source.room(n) for n in range(source.num_rooms())]
    tables = [source.pattern_table(t)
              for t in range(source.num_pattern_tables())]
    room_nums = [n for n in range(source.num_rooms()) if rooms[n] is not None]

    tmp = tempfile.mkdtemp(prefix="check-art-")
    failures = []
    try:
        print("== identity: export -> import must change nothing ==")
        for num in room_nums:
            export_room(source, num, tmp)
        new_rooms, new_tables, changed = apply_overrides(
            tmp, rooms, tables, source.base_tiles,
            globdata=source.globdata(), log=lambda *a: None)
        if changed:
            failures.append("identity: rooms changed: %s" % changed)
        for num in room_nums:
            if new_rooms[num] != rooms[num]:
                failures.append("identity: room %d blob differs" % num)
        for t in range(len(tables)):
            if new_tables[t] != tables[t]:
                failures.append("identity: pattern table %d differs" % t)
        if len(new_tables) != len(tables):
            failures.append("identity: pattern tables appended")
        print("  %d rooms round-tripped, %d failures"
              % (len(room_nums), len(failures)))

        print("== forced re-encode: must render identically ==")
        bad = 0
        for num in room_nums:
            want = render_all(source, num)
            ri = RoomImport(source, num, None, {})
            ri.run()
            if ri.changed:
                failures.append("room %d: import of pristine art reports "
                                "changes: %s" % (num, ri.report))
                bad += 1
                continue
            blob = ri.splice(force=True)
            patched = list(rooms)
            patched[num] = blob
            ptables = list(tables)
            if ri.pat_changed:
                failures.append("room %d: pattern table changed" % num)
            psource = ListSource(patched, ptables, source.base_tiles,
                                 source.globdata())
            got = render_all(psource, num)
            if got[0] != want[0]:
                failures.append("room %d: background differs after re-encode"
                                % num)
                bad += 1
            for nr in want[1]:
                if got[1].get(nr) != want[1][nr]:
                    failures.append("room %d: object %d differs after "
                                    "re-encode" % (num, nr))
                    bad += 1
            if got[2] != want[2]:
                failures.append("room %d: composed screen differs after "
                                "re-encode" % num)
                bad += 1
        print("  %d rooms re-encoded, %d failures" % (len(room_nums), bad))
    except ImportError_ as e:
        failures.append("import error: %s" % e)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    for f in failures:
        print("  FAIL %s" % f)
    print("check-art: %s" % ("OK" if not failures else
                             "%d failures" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
