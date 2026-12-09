#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# What every sound resource in the archive would actually play.
#
#   python3 tools/sound_census.py build/mmres.bin
#   python3 tools/sound_census.py build/mmres.bin -v      # every resource
#
# This exists because of the bug it would have caught. For the life of the port
# the effect player read the low nibble of an effect's first APU register as a
# volume, when on the pulse and noise channels that is only what it means if
# the constant-volume bit is set -- otherwise it is the envelope's *period*,
# and a nibble of zero is the chip's fastest decay rather than silence. Every
# effect built out of a short click was therefore dropped before it reached the
# synth: doors opening and closing, and the switch-and-lever sound, which is
# the most-used sound in the game. Seven resources made no sound at all.
#
# Every check in the suite passed throughout. check_midi.py validates the notes
# that *are* sent, and a note that is never sent breaks none of its rules; the
# replays passed, the wire matched, the goldens held. What found it was somebody
# asking why opening a door was quiet.
#
# So this asks the question from the other end: not "were the notes we sent
# well-formed" but "did each resource we shipped produce any note at all". It
# needs no emulator, no console and no replay, because an effect stream is
# static data -- four raw APU registers per event -- and the rules that turn one
# into a note are the twenty lines of sfx_write in src/sound.c, transcribed
# below. It runs in a fraction of a second over the whole archive.
#
# A resource that yields nothing is a failure. A resource that drops more than
# half its writes is only a warning: a stream legitimately silences a channel to
# end a note, and the writes that do so are indistinguishable here from writes
# that should have sounded and did not.
#
# Music resources are counted, not parsed: they are a different format entirely
# (a note table and a command stream, read by run_command rather than
# sfx_write), and check_midi.py already covers what comes out of them.

import argparse
import struct
import sys

ARCHIVE_MAGIC = b"MMN1"
SOUNDS_DIR_OFFSET = 0x1C   # header field holding the sound directory's offset
NUM_SOUNDS_OFFSET = 0x40   # and the count of entries in it

MUSIC_SLOT = 2             # src/sound.c
MUSIC_TYPE = 100


def read_sounds(path):
    """Every sound resource in an archive, as {number: bytes}."""
    with open(path, "rb") as f:
        image = f.read()

    if image[:4] != ARCHIVE_MAGIC:
        raise SystemExit("%s is not an archive (magic %r)" % (path, image[:4]))

    (dir_off,) = struct.unpack_from(">I", image, SOUNDS_DIR_OFFSET)
    (count,) = struct.unpack_from(">H", image, NUM_SOUNDS_OFFSET)

    out = {}
    for i in range(count):
        offset, length = struct.unpack_from(">II", image, dir_off + i * 8)
        if length:
            out[i] = image[offset:offset + length]
    return out


def gate_open(chan, regs):
    """Would this register write make a sound? sfx_gate_open in src/sound.c.

    The triangle's register 0 is its linear counter reload and zero there
    really is silence. The pulse and noise channels carry an envelope: bit 4
    is constant volume, and only then is the low nibble a volume that can be
    zero. With it clear the nibble is the envelope period and the note starts
    at full.
    """
    if chan == 2:
        return (regs[0] & 0x7F) != 0
    if regs[0] & 0x10:
        return (regs[0] & 0x0F) != 0
    return True


def walk_effect(data):
    """Play an effect stream the way sfx_frame and sfx_write do.

    The resource opens with its 2-byte length, then the slot and priority
    bytes; the stream itself starts at offset 2 of what the driver calls the
    data pointer, which is 4 bytes into the resource. A byte under 16 is an
    APU channel (>> 2) followed by its four registers, 0xFE rewinds to the
    start of the stream, 0xFF ends it, and anything else is a wait followed by
    a frame count.
    """
    notes = writes = silenced = 0
    off = 4
    seen_rewind = False

    while off < len(data):
        a = data[off]
        off += 1

        if a < 16:
            regs = data[off:off + 4]
            off += 4
            if len(regs) < 4:
                break
            chan = a >> 2
            writes += 1
            period = ((regs[3] & 0x07) << 8) | regs[2]
            if not gate_open(chan, regs) or (chan != 3 and period == 0):
                silenced += 1
            else:
                notes += 1
        elif a == 0xFE:
            # A rewind loops forever; one pass has already counted everything
            # the stream can play.
            seen_rewind = True
            break
        elif a == 0xFF:
            break
        else:
            off += 1

    return notes, writes, silenced, seen_rewind


def census(path):
    rows = []
    for nr, data in sorted(read_sounds(path).items()):
        if len(data) < 5:
            continue
        slot, prio = data[2], data[3]
        if slot == MUSIC_SLOT and prio == MUSIC_TYPE:
            rows.append((nr, slot, prio, "music", None, None, None, False))
            continue
        notes, writes, silenced, looped = walk_effect(data)
        rows.append((nr, slot, prio, "effect", notes, writes, silenced, looped))
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("archive", nargs="?", default="build/mmres.bin")
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="list every resource, not just the ones with a problem")
    args = ap.parse_args()

    rows = census(args.archive)
    music = [r for r in rows if r[3] == "music"]
    effects = [r for r in rows if r[3] == "effect"]
    silent = [r for r in effects if r[4] == 0]
    thin = [r for r in effects
            if r[4] and r[6] > r[5] / 2]

    if args.verbose:
        print("  nr slot pri  writes notes silenced")
        for nr, slot, prio, kind, notes, writes, silenced, looped in rows:
            if kind == "music":
                print("%4d %4d %3d   music" % (nr, slot, prio))
            else:
                print("%4d %4d %3d   %6d %5d %8d%s"
                      % (nr, slot, prio, writes, notes, silenced,
                         "  (loops)" if looped else ""))

    for nr, slot, prio, _, notes, writes, silenced, _ in silent:
        print("FAIL: sound %d has %d register write(s) and makes no sound"
              % (nr, writes))

    if silent:
        print("%d of %d effect resources are silent"
              % (len(silent), len(effects)))
        return 1

    print("%d effect resources, all of them audible; %d music resources"
          % (len(effects), len(music)))

    if thin:
        print("%d resource(s) spend over half their writes silencing a "
              "channel, which is usually a stream ending a note: %s"
              % (len(thin), ", ".join(str(r[0]) for r in thin)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
