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
# Three passes over every room in the archive:
#
#   1. Identity: export the room's background and object PNGs, feed them
#      straight back through the importer, and require that nothing changes --
#      byte-identical room blobs and pattern tables, not merely identical
#      pixels. This is what guarantees an untouched art/ directory cannot
#      perturb the build.
#
#   2. The same for the layered PSD, which reaches the same encoders through
#      an entirely different reader: a written-then-read document, composited
#      back down from its layers, must still come out byte-identical.
#
#   3. Forced re-encode: make the importer re-encode every block (nametable,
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
from export_room import export_room, export_room_psd, exportable_objects
from import_room import ImportError_, ListSource, RoomImport, apply_overrides
from psd import Layer, read_psd, write_psd


def render_all(source, num, editable):
    """(background rows, {obj_nr: rect rows}, composed rows) for one room.

    The object list is passed in rather than derived, so that before and
    after are always the same set: rewritten images are appended past the
    original ones, and re-deriving the list would be comparing two different
    questions and calling the difference a failure.
    """
    gfx = NESGfx(source)
    room = source.room(num)
    gfx.decode_room(room)
    bg = gfx.pixel_rows()
    objs = {}
    for od in editable:
        gfx.reset_objects()
        gfx.decode_object(room, od["obim"], od["x"] // 8, od["y"],
                          od["w"], od["h"])
        objs[od["obj_nr"]] = gfx.pixel_rect(od["x"], od["y"], od["w"], od["h"])
    gfx.compose_initial(room, [b >> 4 for b in source.globdata()])
    composed = gfx.pixel_rows(composed=True)
    return bg, objs, composed


def editable_of(source, num):
    gfx = NESGfx(source)
    room = source.room(num)
    gfx.decode_room(room)
    return exportable_objects(parse_room_objects(room), room, gfx.has_mask)


def check_layer_semantics(source, num, failures):
    """A hidden layer means "leave this alone", not "erase it".

    Hiding the object layers to see the background underneath them is the
    obvious way to work in a layered document, so the one thing that must
    never follow from it is overwriting four buttons with whatever was
    behind them.
    """
    tmp = tempfile.mkdtemp(prefix="check-art-psd-")
    try:
        export_room_psd(source, num, tmp)
        width, height, layers, _ = read_psd(
            os.path.join(tmp, "room%02d.psd" % num))

        def rewrite(path, chosen):
            write_psd(path, width, height, chosen)
            ri = RoomImport(source, num, None, {}, path)
            ri.run()
            return ri

        def shuffled(layer):
            """Swap the two 8-pixel halves of every 16-pixel block.

            An edit that costs nothing: the tiles are the same tiles in a
            different order, each still inside the attribute block it
            started in, so no new pattern is needed and no sub-palette
            moves. That matters because the assertions below have to
            survive being run -- an edit that exhausted room 50's fourteen
            spare tiles would fail the pass for the wrong reason and prove
            nothing about hidden layers.

            The pixels do have to actually differ. Hiding a layer nobody
            changed proves nothing, because leaving it alone and applying
            it produce the same bytes either way.
            """
            out = bytearray(layer.rgba)
            stride = layer.width * 4
            for y in range(layer.height):
                base = y * stride
                for block in range(0, layer.width - 15, 16):
                    left = base + block * 4
                    mid = left + 32
                    out[left:mid], out[mid:mid + 32] = \
                        out[mid:mid + 32], out[left:mid]
            return bytes(out)

        blind = os.path.join(tmp, "hidden.psd")
        ri = rewrite(blind, [psd_layer(layer, rgba=shuffled(layer),
                                       visible=False) for layer in layers])
        if ri.changed:
            failures.append(
                "layer semantics: a document whose layers were all edited "
                "and then hidden changed room %d: %s" % (num, ri.report))

        target = next((l for l in layers if l.name == "obj542"), None)
        spared = next((l for l in layers if l.name == "obj541"), None)
        if target is None or spared is None:
            return
        # Both are edited; only the one switched on may reach the game. This
        # is the flow the export sets up, since the save screen's objects
        # all start switched off.
        chosen = []
        for layer in layers:
            if layer.name == target.name:
                chosen.append(psd_layer(layer, rgba=shuffled(layer),
                                        visible=True))
            elif layer.name == spared.name:
                chosen.append(psd_layer(layer, rgba=shuffled(layer),
                                        visible=False))
            else:
                chosen.append(psd_layer(layer))

        ri = rewrite(os.path.join(tmp, "mixed.psd"), chosen)
        rewritten = {key[0] for key in ri.obim_new}
        if spared.name == "obj541" and any(
                od["obj_nr"] == 541 and od["obim"] in rewritten
                for od in ri.editable):
            failures.append(
                "layer semantics: hiding obj541 still rewrote its image")
        if not any(od["obj_nr"] == 542 and od["obim"] in rewritten
                   for od in ri.editable):
            failures.append(
                "layer semantics: editing obj542 did not rewrite its image")
        if ri.bg_changed:
            failures.append(
                "layer semantics: an object-only edit changed the background")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def psd_layer(layer, rgba=None, visible=None):
    return Layer(layer.name, layer.top, layer.left, layer.bottom, layer.right,
                 layer.rgba if rgba is None else rgba,
                 layer.visible if visible is None else visible)


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: check_art.py <mmres.bin>")

    source = ArchiveSource.from_file(sys.argv[1])
    rooms = [source.room(n) for n in range(source.num_rooms())]
    tables = [source.pattern_table(t)
              for t in range(source.num_pattern_tables())]
    room_nums = [n for n in range(source.num_rooms()) if rooms[n] is not None]

    def unhide_all(tmp):
        """Switch every layer on before importing.

        Object layers are exported switched off wherever the game does not
        paint that object on entry, and in a room like the save screen that
        is all of them -- which would leave the identity pass proving
        nothing about object images, since a hidden layer is meant to be
        left alone. Turning them on is both the stronger test and a state
        the user can produce with one click.
        """
        for num in room_nums:
            path = os.path.join(tmp, "room%02d.psd" % num)
            width, height, layers, _ = read_psd(path)
            write_psd(path, width, height,
                      [psd_layer(layer, visible=True) for layer in layers])

    failures = []
    try:
        for label, export, prepare in (
                ("PNG", export_room, None),
                ("PSD", export_room_psd, None),
                ("PSD, every layer switched on", export_room_psd, unhide_all)):
            print("== identity (%s): export -> import must change nothing =="
                  % label)
            tmp = tempfile.mkdtemp(prefix="check-art-")
            before = len(failures)
            try:
                for num in room_nums:
                    export(source, num, tmp)
                if prepare:
                    prepare(tmp)
                new_rooms, new_tables, changed = apply_overrides(
                    tmp, rooms, tables, source.base_tiles,
                    globdata=source.globdata(), log=lambda *a: None)
            finally:
                shutil.rmtree(tmp, ignore_errors=True)
            if changed:
                failures.append("%s identity: rooms changed: %s"
                                % (label, changed))
            for num in room_nums:
                if new_rooms[num] != rooms[num]:
                    failures.append("%s identity: room %d blob differs"
                                    % (label, num))
            for t in range(len(tables)):
                if new_tables[t] != tables[t]:
                    failures.append("%s identity: pattern table %d differs"
                                    % (label, t))
            if len(new_tables) != len(tables):
                failures.append("%s identity: pattern tables appended" % label)
            print("  %d rooms round-tripped, %d failures"
                  % (len(room_nums), len(failures) - before))

        print("== forced re-encode: must render identically ==")
        bad = 0
        for num in room_nums:
            editable = editable_of(source, num)
            want = render_all(source, num, editable)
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
            got = render_all(psource, num, ri.editable)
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

        print("== PSD layer semantics ==")
        before = len(failures)
        check_layer_semantics(source, 50, failures)
        print("  hidden layers leave their art alone, %d failures"
              % (len(failures) - before))
    except ImportError_ as e:
        failures.append("import error: %s" % e)

    for f in failures:
        print("  FAIL %s" % f)
    print("check-art: %s" % ("OK" if not failures else
                             "%d failures" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
