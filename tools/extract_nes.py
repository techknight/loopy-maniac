#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Extract Maniac Mansion (NES, USA) resources from a headerless PRG image.
#
# This is a Python port of the extraction half of ScummVM Tools'
# engines/scumm/extract_mm_nes.cpp (GPL v2+), restricted to the USA romset.
# The offset tables live in tools/nesrom_tables.py, machine-generated from the
# original C by tools/gen_tables.py.
#
#   python3 tools/extract_nes.py "nes/Maniac Mansion (USA).unh" --lfl build/lfl
#   python3 tools/extract_nes.py "nes/Maniac Mansion (USA).unh" --dump build/dmp
#
# Note on validation: ScummVM cannot consume these LFL files. Its NES path
# (scumm.cpp, the `_game.platform == kPlatformNES` branch) unconditionally
# installs ScummNESFile and re-derives everything from the .prg, so LFLs on
# disk are never read for this platform. Correctness is instead established by
# the invariants upstream itself relies on -- every RLE graphics resource must
# consume exactly its tabled length, every room and script must carry an
# embedded length matching its table entry, and every sound stream must
# terminate exactly at its end offset. All 391 resources are checked on every
# run; see check_all().

import argparse
import hashlib
import os
import re
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from nesrom_tables import LFL_LAYOUT, RESOURCES, ROM_CRC32, ROM_MD5, ROM_SIZE


class ExtractError(Exception):
    pass


class Reader:
    """Sequential byte reader over the ROM image, mirroring Common::File."""

    def __init__(self, data, pos=0):
        self.data = data
        self.pos = pos

    def byte(self):
        if self.pos >= len(self.data):
            raise ExtractError("read past end of ROM at 0x%X" % self.pos)
        value = self.data[self.pos]
        self.pos += 1
        return value

    def le16(self):
        return self.byte() | (self.byte() << 8)

    def take(self, n):
        if self.pos + n > len(self.data):
            raise ExtractError("read past end of ROM at 0x%X" % self.pos)
        chunk = self.data[self.pos : self.pos + n]
        self.pos += n
        return chunk


def _le16(value):
    return struct.pack("<H", value & 0xFFFF)


def extract_resource(rom, offset, length, res_type):
    """Unpack one resource into its SCUMM on-disk form.

    Byte-for-byte equivalent to ExtractMMNes::extract_resource(). Returns b""
    for the eight zero-length scripts, which upstream skips entirely.
    """
    if offset == 0 and length == 0:
        return b""

    r = Reader(rom, offset)
    out = bytearray()

    if res_type == "NES_GLOBDATA":
        out += r.take(length)

    elif res_type in ("NES_ROOMGFX", "NES_COSTUMEGFX"):
        out += _le16(length + 2)
        count = r.byte()
        out.append(count)
        if count == 0:
            count = 256
        total = count << 4
        i = 0
        while i < total:
            cnt = r.byte()
            out.append(cnt)
            run = cnt & 0x7F
            for j in range(run):
                # A literal run copies every byte; a repeat run stores one.
                if (cnt & 0x80) or j == 0:
                    out.append(r.byte())
                i += 1
        if r.pos - offset != length:
            raise ExtractError(
                "graphics length mismatch: consumed 0x%04X, expected 0x%04X"
                % (r.pos - offset, length)
            )

    elif res_type in ("NES_ROOM", "NES_SCRIPT"):
        embedded = r.le16()
        if embedded != length:
            raise ExtractError(
                "room/script length mismatch: embedded 0x%04X, table 0x%04X"
                % (embedded, length)
            )
        r.pos -= 2
        out += r.take(length)

    elif res_type == "NES_SOUND":
        val = r.byte()
        cnt = r.byte()
        if val == 2 and cnt == 100:
            out += _le16(length + 2)
            out.append(val)
            out.append(cnt)
            n = r.byte()
            out.append(n)
            out += r.take(n)
            out += r.take(n)
            while True:
                val = r.byte()
                out.append(val)
                if val >= 0xFE:
                    break
        elif val in (0, 1, 4) and cnt == 10:
            out += _le16(length + 2)
            out.append(val)
            out.append(cnt)
            while True:
                val = r.byte()
                out.append(val)
                if val >= 0xFE:
                    break
                out += r.take(1 if val >= 0x10 else 4)
        else:
            raise ExtractError("unknown sound type %d/%d" % (val, cnt))
        if r.pos - offset != length:
            raise ExtractError(
                "sound length mismatch: consumed 0x%04X, expected 0x%04X"
                % (r.pos - offset, length)
            )

    elif res_type in (
        "NES_COSTUME",
        "NES_SPRPALS",
        "NES_SPRDESC",
        "NES_SPRLENS",
        "NES_SPROFFS",
        "NES_SPRDATA",
        "NES_CHARSET",
    ):
        out += _le16(length + 2)
        out += r.take(length)

    elif res_type == "NES_PREPLIST":
        # A fixed 0x2A-byte table: an empty slot, then four NUL-terminated
        # prepositions from the ROM, each padded out to eight bytes.
        out += _le16(0x002A)
        out.append(ord(" "))
        out += b"\x00" * 7
        for _ in range(4):
            out.append(ord(" "))
            i = 1
            while True:
                val = r.byte()
                if val == 0:
                    break
                out.append(val)
                i += 1
            out += b"\x00" * (8 - i)

    else:
        raise ExtractError("unknown resource type %s" % res_type)

    return bytes(out)


def decode_nes_tile_data(src, dest, dest_offset):
    """RLE-expand a packed tile resource into a pattern table.

    Transcribed from decodeNESTileData() in engines/scumm/gfx.cpp. Upstream
    computes its end pointer *after* stepping past the 2-byte header, so it
    overshoots the resource by two bytes and relies on ScummVM's zero-filled
    safety area: a zero command byte has a run length of 0 and is not a
    literal, so it consumes one byte and emits nothing. Two such no-ops are
    indistinguishable from stopping at the real end, so clamp instead.
    """
    length = src[0] | (src[1] << 8)
    pos = 2
    end = min(pos + length, len(src))
    pos += 1  # tile-count byte; assumed correct, as upstream does
    out = dest_offset
    while pos < end:
        data = src[pos]
        pos += 1
        for _ in range(data & 0x7F):
            dest[out] = src[pos]
            if data & 0x80:
                pos += 1
            out += 1
        if not (data & 0x80):
            pos += 1
    return out


def resource(group, index):
    """Return (offset, length, res_type) for one resource."""
    info = RESOURCES[group]
    offset, length = info["entries"][index]
    return offset, length, info["type"]


def extract(rom, group, index):
    offset, length, res_type = resource(group, index)
    try:
        data = extract_resource(rom, offset, length, res_type)
    except ExtractError as e:
        raise ExtractError("%s[%d] @0x%05X: %s" % (group, index, offset, e))
    if res_type == "NES_SCRIPT":
        data = patch_script(index, data)
    return data


# The two places the game's own data is altered on the way in, and both are the
# same defect.
#
# The NES draws Maniac Mansion's rooms into 28 of the screen's 32 tile columns,
# leaving a two-column border on each side. Both this engine and ScummVM render
# all 32, so the camera can travel two columns less far than the original's
# could -- and a script that waits for VAR_CAMERA_POS_X to reach a value only
# the original's wider travel could produce waits forever. The camera stops two
# columns short, and the wait loop is a `breakHere` and a jump back to it with
# nothing else in the body, so nothing else in the game runs either.
#
# Script 120 is the title-sequence logo scroll, and it is the one ScummVM knows
# about: applyWorkaroundIfNeeded() rewrites the same byte in memory after
# loading. Script 42 is the Meteor Police answering the radio, and ScummVM does
# *not* patch it -- so the shortest of the game's five endings hangs there
# upstream as well. Both are the same eleven-byte shape: pan, breakHere, compare
# VAR[2] against a column the view cannot reach, jump back.
#
# ScummVM did once have the general fix -- publish VAR_CAMERA_POS_X two columns
# high while panning right, compensating for the border directly -- and it is
# still in scumm.cpp under `#if 0`, disabled because it broke script 95. That
# script does `setCameraAt 16` and then waits for VAR[2] to *equal* 16, so
# adding two makes the doorbell wait forever instead (ScummVM bug #5126). One
# threshold cannot be both raised and left alone, which is why this is two
# targeted byte patches and not a change to the camera.
#
# It cannot be done ScummVM's way here in any case: resources are used in place
# in cartridge ROM and there is nothing to write to. So it happens at build
# time instead, which has the useful side effect of making the change visible
# in the archive rather than hidden in the engine.
#
# The pattern is matched rather than the offset hardcoded, and the match has to
# agree on eleven bytes either side of the one being changed, so a different
# ROM revision fails to match instead of being silently corrupted.

# The CD player, and the character theme song that comes with it.
#
# Every kid carries one -- objects 46 to 52, one per kid, all called "CD
# Player" -- and turning it on loops that kid's theme (sounds 71 to 77) under
# everything else for the rest of the game. Both are cut from this port. With
# the score finally audible the item's whole purpose is to fight it, and on a
# synthesiser with four voices and 500 bytes a second of MIDI there is nothing
# to gain by having a second piece of music running.
#
# Ownership is what changes, and only ownership. o2_setOwnerOf's owner operand
# goes from VAR[0] -- the kid, which script 131 has just set -- to a literal
# zero, which is nobody, and that is one byte: opcode 0x69 reads the owner from
# a variable, 0x29 takes it straight from the instruction stream. Owner zero is
# the case mm_set_owner_of has to unpick, so it runs mm_clear_owner_of and
# empties the inventory slot the pickup a moment earlier filled.
#
# o2_pickupObject is deliberately left in. It is not load-bearing here -- the
# seven objects are already untouchable in globdata, so skipping it would reach
# the same end state -- but leaving it means the cutscene runs exactly as the
# ROM wrote it, pickup blip and all, and the only thing this patch changes about
# the game is who ends up owning something.
#
# The theme start at the end of the cutscene is blanked outright, so VAR[224]
# -- the "which theme is playing" global that rooms 3, 20 and 41 and script 100
# all read -- stays zero for the whole game and every reader takes its no-theme
# path.
#
# (actor, object) for the six kids who may or may not be in the party, in the
# order script 131 tests them. Dave is unconditional and handled separately.
CD_PLAYER_KIDS = ((2, 47), (5, 48), (1, 49), (6, 50), (7, 51), (4, 52))


def cd_player_patches():
    patches = []

    for actor, obj in CD_PLAYER_KIDS:
        patches.append((
            bytes([0x03, 0x01, actor,                   # getActorRoom VAR[1]
                   0x48, 0x01, 0x2C, 0x00, 0x0E, 0x00,  # isEqual 44 -> skip
                   0x1A, 0x00, actor, 0x00,             # move VAR[0] = actor
                   0x50, obj, 0x00,                     # pickupObject
                   0x47, obj, 0x00,                     # setStateIntrinsicOff
                   0x69, obj, 0x00, 0x00]),             # setOwnerOf VAR[0]
            19,                                         # the setOwnerOf opcode
            0x29,                                       # ...owner 0 instead
            "CD player %d goes to nobody instead of actor %d" % (obj, actor),
        ))

    # Dave's block and the theme start that follows it are one pattern, because
    # a second pattern overlapping the first would not be found once the first
    # had rewritten it.
    patches.append((
        bytes([0x1A, 0x00, 0x03, 0x00,          # move VAR[0] = 3 (Dave)
               0x50, 0x2E, 0x00,                # pickupObject 46
               0x69, 0x2E, 0x00, 0x00,          # setOwnerOf 46 VAR[0]
               0x47, 0x2E, 0x00,                # setStateIntrinsicOff 46
               0x40,                            # cutscene
               0x2E, 0xC3, 0xFF, 0xFF,          # delay 60 jiffies
               0x1C, 0x47,                      # startSound 71
               0x1A, 0xE0, 0x47, 0x00]),        # move VAR[224] = 71
        7,
        bytes([0x29, 0x2E, 0x00, 0x00,          # setOwnerOf 46 0
               0x47, 0x2E, 0x00,                # setStateIntrinsicOff 46
               0x40,                            # cutscene
               0x2E, 0xC3, 0xFF, 0xFF])         # delay 60 jiffies
        + bytes([0xEE]) * 6,                    # Dave's theme, not started
        "CD player 46 goes to nobody, and Dave's theme never starts",
    ))

    return patches


# Script 114 is the character-select screen, and it starts the highlighted
# kid's theme whether or not anybody owns a CD player -- so removing the item
# does not remove the music. Each of its seven blocks loses its
# stopMusic/delay/startSound and keeps the tests around it, which leaves the
# screen's own jingle (sound 54) playing rather than being cut off by a theme
# nothing else in the game will ever start again.
#
# The last block jumps seven bytes rather than ten: it is the end of the chain
# and has no jumpRelative after it to skip.
SELECT_THEMES = ((71, 0x0A), (72, 0x0A), (73, 0x0A), (74, 0x0A),
                 (75, 0x0A), (76, 0x0A), (77, 0x07))


def select_theme_patches():
    return [(
        bytes([0x7C, 0x01, theme,               # isSoundRunning VAR[1]
               0x28, 0x01, skip, 0x00,          # equalZero -> next block
               0x20,                            # stopMusic
               0x2E, 0xF0, 0xFF, 0xFF,          # delay 15 jiffies
               0x1C, theme]),                   # startSound theme
        7,
        bytes([0xEE]) * 7,
        "the character-select theme for sound %d" % theme,
    ) for theme, skip in SELECT_THEMES]


# Two more places start the same seven themes, and both stayed hidden until the
# music was switched on: script 4 is the kid-switch dispatcher and script 5 the
# room-change ambient manager, and each restarts the incoming kid's theme from
# the CD player's own state rather than from anybody carrying it. Script 5 is
# the one that matters most -- it runs on every room change, and with
# o5_isSoundRunning answering truthfully it reaches a theme start that the old
# always-zero stub had been jumping straight past for the whole life of the
# port.
#
# The shape is identical in both, and in neither does the theme number vary
# within a block: startSound <theme> immediately followed by move VAR[224] =
# <theme>. Blanking those six bytes drops the block through to the jump that
# already follows it, so the surrounding state tests are left exactly as they
# were.
def theme_start_patches(script):
    return [(
        bytes([0x1C, theme,                     # startSound theme
               0x1A, 0xE0, theme, 0x00]),       # move VAR[224] = theme
        0,
        bytes([0xEE]) * 6,
        "script %d starting character theme %d" % (script, theme),
    ) for theme in range(71, 78)]


SCRIPT_PATCHES = {
    4: theme_start_patches(4),
    5: theme_start_patches(5),
    114: select_theme_patches(),
    131: cd_player_patches(),
    120: [(
        bytes([0x32, 0x0A,          # setCameraAt 10
               0x12, 0x46,          # panCameraTo 70
               0x80,                # breakHere
               0x38, 0x02,          # isLessEqual VAR[2], ...
               0x2D, 0x00,          #   ... 45  <- becomes 44
               0xF9, 0xFF]),        # jump back to the breakHere
        7,                          # index of the byte to change
        0x2C,
        "title-sequence camera wait, unreachable on a 256px view",
    )],
    42: [(
        bytes([0x32, 0x0E,                      # setCameraAt 14
               0x2E, 0x0F, 0xFF, 0xFF,          # delay 240 jiffies
               0x12, 0x2D,                      # panCameraTo 45
               0x80,                            # breakHere
               0x48, 0x02,                      # isEqual VAR[2], ...
               0x2D, 0x00,                      #   ... 45  <- becomes 44
               0xF9, 0xFF]),                    # jump back to the breakHere
        11,                         # index of the byte to change
        0x2C,
        "Meteor Police camera wait, unreachable on a 256px view",
    )],
    # The end credits are a flat print/delay chain with no room to grow, so
    # the port credit is inserted by trampoline: David Warhol's print -- the
    # credit right after David Stifel's -- becomes "start script 198 and
    # wait for it", and script 198 (gamescripts/198.txt) shows the new
    # credit and then Warhol's, relocated verbatim. The o2_dummy padding
    # fills the vacated bytes; every delay around the splice is the ROM's
    # own, so the roll keeps its cadence.
    63: [(
        # 14 FF: print 255, " hardware and technical  {1} support by
        # David Warhol", NUL -- 47 bytes.
        bytes.fromhex(
            "14ff2068617264776172e5616ee4746563686e696361ec2081"
            "737570706f72f462f944617669e4576172686f6c00"),
        0,
        bytes([0x42, 0xC6,               # startScript 198
               0x80,                     # breakHere            <- loop
               0x68, 0x01, 0xC6,         # isScriptRunning VAR[1] = 198
               0x28, 0x01, 0xF8, 0xFF])  # equalZero VAR[1] -> loop
        + bytes([0xEE]) * 36,            # o2_dummy padding
        "the port credit, spliced in after the NES version's",
    )],
}


def patch_script(number, data):
    patches = SCRIPT_PATCHES.get(number)
    if not patches:
        return data

    out = bytearray(data)
    for pattern, offset, value, why in patches:
        found = out.find(pattern)
        if found < 0:
            raise ExtractError(
                "script %d: patch pattern not found (%s)" % (number, why))
        if out.find(pattern, found + 1) >= 0:
            raise ExtractError(
                "script %d: patch pattern is ambiguous (%s)" % (number, why))
        # A byte value rewrites one byte; a bytes value splices a run, which
        # must stay inside the matched pattern so the script never grows.
        if isinstance(value, (bytes, bytearray)):
            if offset + len(value) > len(pattern):
                raise ExtractError(
                    "script %d: patch overruns its pattern (%s)"
                    % (number, why))
            out[found + offset:found + offset + len(value)] = value
        else:
            out[found + offset] = value
    return bytes(out)


# Index slot remapping. ScummVM's costume resource space is overloaded: real
# costumes occupy 0-24, the sprite tables and room graphics are packed in above
# them, and the charset and preposition list get fixed slots at the top.
COSTUME_SLOT_BASE = {
    "NES_COSTUME": 0,
    "NES_SPRDESC": 25,
    "NES_SPRLENS": 27,
    "NES_SPROFFS": 29,
    "NES_SPRDATA": 31,
    "NES_COSTUMEGFX": 33,
    "NES_SPRPALS": 35,
    "NES_ROOMGFX": 37,
}
COSTUME_SLOT_FIXED = {"NES_CHARSET": 77, "NES_PREPLIST": 78}

INDEX_COUNTS = {"room": 55, "costume": 80, "script": 200, "sound": 100}


def build_lfls(rom):
    """Build every LFL image and the index that locates resources within them.

    Returns (files, index) where files maps LFL number -> bytes (unencrypted)
    and index maps kind -> {slot: (lfl_number, offset)}.
    """
    files = {}
    index = {kind: {} for kind in INDEX_COUNTS}

    for num, entries in LFL_LAYOUT:
        out = bytearray()
        for group, res_index in entries:
            res_type = RESOURCES[group]["type"]

            # Record where this resource lands before appending it.
            if res_type == "NES_ROOM":
                index["room"][res_index] = (num, len(out))
            elif res_type == "NES_SCRIPT":
                index["script"][res_index] = (num, len(out))
            elif res_type == "NES_SOUND":
                index["sound"][res_index] = (num, len(out))
            elif res_type in COSTUME_SLOT_FIXED:
                index["costume"][COSTUME_SLOT_FIXED[res_type]] = (num, len(out))
            elif res_type in COSTUME_SLOT_BASE:
                slot = COSTUME_SLOT_BASE[res_type] + res_index
                index["costume"][slot] = (num, len(out))
            else:
                raise ExtractError("unindexed resource type %s" % res_type)

            out += extract(rom, group, res_index)

        out += _le16(0xF5D1)  # end-of-file marker
        files[num] = bytes(out)

    return files, index


def build_index_block(index):
    """Serialise t_lflindex: parallel lfl/addr arrays, addresses little-endian."""
    out = bytearray()
    for kind in ("room", "costume", "script", "sound"):
        count = INDEX_COUNTS[kind]
        entries = index[kind]
        for slot in range(count):
            out.append(entries.get(slot, (0, 0))[0])
        for slot in range(count):
            out += _le16(entries.get(slot, (0, 0))[1])
    return bytes(out)


def build_index_file(rom, index):
    """00.LFL: magic, the global data blob, then the resource index."""
    out = bytearray()
    out += _le16(0x4643)  # 'CF'
    out += extract(rom, "res_globdata", 0)
    out += build_index_block(index)
    return bytes(out)


# ---------------------------------------------------------------------------
# Cartridge archive
#
# The engine addresses resources by ScummVM's own numbering, so the archive is
# a flat directory per resource kind rather than a set of LFL containers: the
# LFL grouping exists only to satisfy ScummVM's generic loader, and since cart
# ROM is memory-mapped every lookup here is one index plus a base pointer, with
# nothing copied into RAM.
#
# Pattern tables are pre-decoded at build time. That costs ~170 KB of a 4 MB
# cart and removes both an RLE pass on every room change and 8 KB of RAM.
# ---------------------------------------------------------------------------

#
# The NES APU period table Maniac Mansion's music driver indexes by pitch.
# Copied from freqTable[64] in ScummVM's players/player_nes.cpp.
#
NES_FREQ_TABLE = [
    0x07F0, 0x077E, 0x0712, 0x06AE, 0x064E, 0x05F3, 0x059E, 0x054D,
    0x0501, 0x04B9, 0x0475, 0x0435, 0x03F8, 0x03BF, 0x0389, 0x0357,
    0x0327, 0x02F9, 0x02CF, 0x02A6, 0x0280, 0x025C, 0x023A, 0x021A,
    0x01FC, 0x01DF, 0x01C4, 0x01AB, 0x0193, 0x017C, 0x0167, 0x0152,
    0x013F, 0x012D, 0x011C, 0x010C, 0x00FD, 0x00EE, 0x00E1, 0x00D4,
    0x00C8, 0x00BD, 0x00B2, 0x00A8, 0x009F, 0x0096, 0x008D, 0x0085,
    0x007E, 0x0076, 0x0070, 0x0069, 0x0063, 0x005E, 0x0058, 0x0053,
    0x004F, 0x004A, 0x0046, 0x0042, 0x003E, 0x003A, 0x0037, 0x0034,
]

# NTSC CPU clock the APU divides down.
NES_CPU_HZ = 1789773.0

# The uPD937's span of genuinely-pitched notes. Outside it the synth folds by
# octaves rather than clamping, so a note that runs off the end comes back
# somewhere musically wrong instead of merely missing -- clamping here is not
# optional.
SYNTH_NOTE_MIN = 36
SYNTH_NOTE_MAX = 96

#
# Noise period -> percussion note.
#
# The uPD937 has no noise voice at all, so the NES noise channel is mapped onto
# its drum kit, program 39. Sixteen entries because the APU's noise period is a
# four-bit index, running from 0, the shortest period and so the brightest
# hiss, to 15, the longest and lowest.
#
# These were General MIDI numbers for a long time -- 42 for a closed hat, 38 for
# a snare, 36 for a kick -- and that was wrong twice over. The kit is Casio's,
# not General MIDI, so those numbers mean nothing here; and worse, all sixteen
# of them fall between 36 and 46, which on this kit is four zones out of
# sixteen. The whole noise channel was playing four low samples and had no
# bright hits available at all.
#
# The numbers below are the kit's canonical slots -- the lowest note of each of
# program 39's sixteen keymap zones, which is the least-transposed and so the
# fullest-sounding note in each -- ordered by measured brightness, brightest
# first, which is the direction the noise index already runs.
#
# The brightness is measured rather than assumed. Each of the sixteen slots was
# recorded off the synth and its spectral centroid taken
# (tools/audition_scan.py --kit), giving 6787 Hz at the top for zone C down to
# 642 Hz at the bottom for zone B. An earlier version of this table ordered the
# slots by sample length on the theory that a short sample is a click and a long
# one rings; the measurement says length is a poor proxy, and moves several
# zones a long way -- zone B is the darkest slot in the kit and had been placed
# near the bright end, while zone C is the brightest and had been placed in the
# middle.
#
# Rendering the intro and comparing its spectrum against a recording of the NES
# playing the same tune says this, and it is worth reading carefully because it
# does not say what it first appears to:
#
#     General MIDI numbers      distance 0.0188, centre of energy 308 Hz
#     slots by sample length    distance 0.0131, centre 333 Hz
#     slots by measured centre  distance 0.0147, centre 333 Hz
#
# against the original's 393 Hz. Every spread beats General MIDI, but the
# length ordering edges out the measured one -- and that result is an artifact,
# not a finding. Maniac Mansion's music barely uses this channel's range: 84%
# of the intro's noise notes are periods 12 and 15, and song 71 puts 97% of its
# on 12 and 15. So the aggregate is decided almost entirely by which two slots
# those two periods land on, and the length ordering happens to put bright
# samples there -- 5470 and 5493 Hz on the two *lowest* noise periods, where the
# NES has a deep rumble. That raises the whole mix toward the original's centre
# of energy, and is rewarded for it, while being backwards about what the sound
# is meant to be.
#
# The port is globally darker than the NES for reasons that belong to the pulse
# voice, and a drum mapping should not be bent to compensate. So the measured
# ordering stays, and the metric is noted as having been fooled. If a console
# says the drums are wrong, the two entries to look at first are indices 12 and
# 15, because between them they are almost all of what anyone will ever hear.
#
NOISE_KIT = [
    73, 43, 45, 52,   # zones C, 2, 3, 5 -- 6787 down to 5493 Hz
    49, 36, 87, 39,   # zones 4, 0, E, 1 -- 5470 to 3305
    69, 96, 56, 62,   # zones A, F, 6, 7 -- 2983 to 1471
    81, 65, 67, 71,   # zones D, 8, 9, B -- 1425 down to 642
]


def nes_pitch_to_midi(pulse):
    """freqTable index -> MIDI note number.

    Precomputed here so the runtime never divides or takes a logarithm: the
    driver's pitch field is an index into freqTable, so it can index this
    instead. Pulse channels divide the CPU clock by 16, the triangle by 32,
    which puts the triangle an octave below for the same period.
    """
    import math

    divisor = 16.0 if pulse else 32.0
    out = []

    for period in NES_FREQ_TABLE:
        freq = NES_CPU_HZ / (divisor * (period + 1))
        note = int(round(69 + 12 * math.log(freq / 440.0, 2)))
        if note < SYNTH_NOTE_MIN:
            note = SYNTH_NOTE_MIN
        if note > SYNTH_NOTE_MAX:
            note = SYNTH_NOTE_MAX
        out.append(note)

    return out


# The APU's period field is eleven bits, so this table is 2048 entries.
NES_PERIOD_MAX = 2048


def nes_period_to_midi(pulse):
    """Raw APU period -> MIDI note number, for the sound effects.

    The music driver never needs this: its pitch field is an index into
    freqTable, so nes_pitch_to_midi covers it in sixty-four entries. Effects are
    a different encoding entirely -- four raw APU register writes per event, of
    which two are the period -- and the periods they use are arbitrary, 13 to
    2047, only a hundred of them distinct and almost none of them in freqTable.

    Two kilobytes per table rather than a runtime logarithm is the same trade
    nes_pitch_to_midi makes, and for the same reason: there is no FPU on an
    SH-1, and a doorbell is not worth linking libm for.

    Both divisors get their own table even though the triangle is exactly an
    octave below the pulse for the same period, because the pulse table reaches
    further out of range: a period of 13 is MIDI 119 on a pulse and 107 on the
    triangle, so subtracting twelve from the pulse table would not give the
    triangle's.

    **Out of range folds by octaves rather than clamping**, which is what the
    synth itself does with a note it is handed outside 36..96 (note_on in
    LoopyMSE's UPD937_Core, and loopy-soundlib's docs/hardware.md says the same
    of the hardware). Clamping threw pitch away that the chip would have kept:
    93 of the 354 pitched notes in the game's effect streams sit above 96, so
    every effect above roughly 1.3 kHz arrived as the same note, on the same
    sample, and a stream sweeping upward simply stopped moving. Folding also
    keeps this table, sfx_note_for_voice's zone steering and the synth all
    working on one number, which they must, because the folded note is what
    picks the keymap zone.

    Entry 0 is a placeholder. An APU period of zero is not a note -- the channel
    is silent -- and the caller has to test for it before indexing.
    """
    import math

    divisor = 16.0 if pulse else 32.0
    out = [SYNTH_NOTE_MIN]

    for period in range(1, NES_PERIOD_MAX):
        freq = NES_CPU_HZ / (divisor * (period + 1))
        note = int(round(69 + 12 * math.log(freq / 440.0, 2)))
        while note < SYNTH_NOTE_MIN:
            note += 12
        while note > SYNTH_NOTE_MAX:
            note -= 12
        out.append(note)

    return out


ARCHIVE_MAGIC = b"MMN1"
ARCHIVE_VERSION = 3
ARCHIVE_HEADER_SIZE = 0x60

# ScummVM's resource-space sizes, from resource_v2.cpp.
NUM_ROOMS = 55
NUM_SCRIPTS = 200
NUM_SOUNDS = 100
NUM_COSTUMES = 80

PATTERN_TABLE_SIZE = 4096
NUM_BG_PATTERN_TABLES = 40
NUM_SPRITE_PATTERN_TABLES = 2


def costume_slot_map():
    """slot -> (group, index) over ScummVM's overloaded costume space."""
    slots = {}
    type_to_group = {info["type"]: name for name, info in RESOURCES.items()}
    for res_type, base in COSTUME_SLOT_BASE.items():
        group = type_to_group[res_type]
        for i in range(len(RESOURCES[group]["entries"])):
            slots[base + i] = (group, i)
    for res_type, slot in COSTUME_SLOT_FIXED.items():
        slots[slot] = (type_to_group[res_type], 0)
    return slots


def build_pattern_tables(rom):
    """Pre-decode every background and sprite pattern table.

    Mirrors decodeNESBaseTiles() followed by decodeNESGfx()'s per-tileset load:
    the shared base tiles sit at tile 0, and each room's tileset is decoded in
    above them. Producing all 40 combined tables here means a room change on
    the Loopy is a pointer assignment.
    """
    base_res = extract(rom, "res_roomgfx", 0)  # costume resource 37
    base_tiles = base_res[2]

    base_table = bytearray(PATTERN_TABLE_SIZE)
    decode_nes_tile_data(base_res, base_table, 0)

    bg_tables = []
    for tileset in range(NUM_BG_PATTERN_TABLES):
        table = bytearray(base_table)
        decode_nes_tile_data(
            extract(rom, "res_roomgfx", tileset), table, base_tiles * 16
        )
        bg_tables.append(bytes(table))

    sprite_tables = []
    for n in range(NUM_SPRITE_PATTERN_TABLES):
        table = bytearray(PATTERN_TABLE_SIZE)
        decode_nes_tile_data(extract(rom, "res_costumegfx", n), table, 0)
        sprite_tables.append(bytes(table))

    return base_tiles, bg_tables, sprite_tables


def build_archive(rom, art_dir=None, preview_dir=None, script_dir=None):
    """Lay out the cartridge resource archive. All header/index fields are
    big-endian and 4-byte aligned, which is what the SH-1 wants natively.

    With art_dir set, PNG overrides (see tools/import_room.py) are spliced
    into the room resources and pattern tables first; an edited room may
    append pattern tables beyond the ROM's 40, which the header's count field
    and lp_res.c's generic directory handling already accommodate.

    With script_dir set, NNN.txt sources are assembled (tools/asm_script.py)
    into global script slots the ROM leaves empty -- the ROM supplies 179
    scripts against a 200-slot directory, so 179..199 are free (199 is the
    ceiling: mm_run_script treats 200+ as room-local). The blobs are appended
    at the payload's very end, after every ROM resource, so every existing
    offset stays byte-identical -- offsets are serialised into savegames
    (actor and object name pointers), and a mid-payload insertion would
    silently break every existing .sav.
    """
    from nes_palette import NES_NTSC_RGB555

    base_tiles, bg_tables, sprite_tables = build_pattern_tables(rom)
    costumes = costume_slot_map()

    rooms = [extract(rom, "res_rooms", i) for i in range(NUM_ROOMS)]
    if art_dir:
        import import_room

        try:
            rooms, bg_tables, _ = import_room.apply_overrides(
                art_dir, rooms, bg_tables, base_tiles,
                preview_dir=preview_dir,
                globdata=extract(rom, "res_globdata", 0))
        except import_room.ImportError_ as e:
            raise ExtractError("art override: %s" % e)

    payload = bytearray()
    directories = {}

    def add(data):
        """Append a blob 4-byte aligned; returns (offset, length)."""
        if not data:
            return (0, 0)
        while len(payload) & 3:
            payload.append(0)
        offset = len(payload)
        payload.extend(data)
        return (offset, len(data))

    def add_table(count, lookup):
        entries = []
        for i in range(count):
            item = lookup(i)
            entries.append(add(item) if item else (0, 0))
        return entries

    directories["rooms"] = add_table(NUM_ROOMS, lambda i: rooms[i])
    directories["scripts"] = add_table(
        NUM_SCRIPTS,
        lambda i: extract(rom, "res_scripts", i)
        if i < len(RESOURCES["res_scripts"]["entries"])
        else None,
    )
    directories["sounds"] = add_table(
        NUM_SOUNDS,
        lambda i: extract(rom, "res_sounds", i)
        if i < len(RESOURCES["res_sounds"]["entries"])
        else None,
    )
    directories["costumes"] = add_table(
        NUM_COSTUMES,
        lambda i: extract(rom, *costumes[i]) if i in costumes else None,
    )
    directories["bgpat"] = add_table(len(bg_tables), lambda i: bg_tables[i])
    directories["sprpat"] = add_table(
        NUM_SPRITE_PATTERN_TABLES, lambda i: sprite_tables[i]
    )

    globdata_ref = add(extract(rom, "res_globdata", 0))

    tables = bytearray()
    for value in NES_NTSC_RGB555:
        tables += struct.pack(">H", value)
    for note in nes_pitch_to_midi(pulse=True):
        tables.append(note)
    for note in nes_pitch_to_midi(pulse=False):
        tables.append(note)
    for note in NOISE_KIT:
        tables.append(note)
    for note in nes_period_to_midi(pulse=True):
        tables.append(note)
    for note in nes_period_to_midi(pulse=False):
        tables.append(note)
    tables_ref = add(bytes(tables))

    # Custom scripts go last so nothing that exists moves (see the docstring).
    if script_dir:
        import asm_script

        for name in sorted(os.listdir(script_dir)):
            m = re.match(r"^(\d+)\.txt$", name)
            if not m:
                continue
            num = int(m.group(1))
            if num >= NUM_SCRIPTS:
                raise ExtractError(
                    "custom script %d: global scripts end at %d"
                    % (num, NUM_SCRIPTS - 1))
            if directories["scripts"][num] != (0, 0):
                raise ExtractError(
                    "custom script %d would overwrite a ROM script" % num)
            try:
                blob = asm_script.assemble_file(
                    os.path.join(script_dir, name))
            except asm_script.AsmError as e:
                raise ExtractError("custom script %d: %s" % (num, e))
            directories["scripts"][num] = add(blob)

    # Directories follow the header; payload offsets are relative to the start
    # of the archive, so shift them once the directory size is known.
    dir_order = ["rooms", "scripts", "sounds", "costumes", "bgpat", "sprpat"]
    dir_size = sum(len(directories[k]) * 8 for k in dir_order)
    payload_base = ARCHIVE_HEADER_SIZE + dir_size

    dir_blob = bytearray()
    dir_offsets = {}
    for key in dir_order:
        dir_offsets[key] = ARCHIVE_HEADER_SIZE + len(dir_blob)
        for offset, length in directories[key]:
            dir_blob += struct.pack(
                ">II", (payload_base + offset) if length else 0, length
            )

    def shift(ref):
        offset, length = ref
        return ((payload_base + offset) if length else 0, length)

    globdata_ref = shift(globdata_ref)
    tables_ref = shift(tables_ref)

    total_size = payload_base + len(payload)

    header = bytearray(ARCHIVE_HEADER_SIZE)
    struct.pack_into(">4s", header, 0x00, ARCHIVE_MAGIC)
    struct.pack_into(">I", header, 0x04, ARCHIVE_VERSION)
    struct.pack_into(">I", header, 0x08, total_size)
    struct.pack_into(">I", header, 0x0C, 0)  # flags: romset 0 = USA
    # 0x10 is the CRC32, filled in once the rest of the image exists.
    struct.pack_into(">I", header, 0x14, dir_offsets["rooms"])
    struct.pack_into(">I", header, 0x18, dir_offsets["scripts"])
    struct.pack_into(">I", header, 0x1C, dir_offsets["sounds"])
    struct.pack_into(">I", header, 0x20, dir_offsets["costumes"])
    struct.pack_into(">I", header, 0x24, dir_offsets["bgpat"])
    struct.pack_into(">I", header, 0x28, dir_offsets["sprpat"])
    struct.pack_into(">II", header, 0x2C, *globdata_ref)
    struct.pack_into(">II", header, 0x34, *tables_ref)
    struct.pack_into(">HH", header, 0x3C, NUM_ROOMS, NUM_SCRIPTS)
    struct.pack_into(">HH", header, 0x40, NUM_SOUNDS, NUM_COSTUMES)
    struct.pack_into(">HH", header, 0x44, len(bg_tables),
                     NUM_SPRITE_PATTERN_TABLES)
    struct.pack_into(">HH", header, 0x48, base_tiles, PATTERN_TABLE_SIZE)

    image = bytes(header) + bytes(dir_blob) + bytes(payload)
    crc = zlib.crc32(image[0x14:]) & 0xFFFFFFFF
    image = image[:0x10] + struct.pack(">I", crc) + image[0x14:]

    return image, {
        "base_tiles": base_tiles,
        "dir_size": dir_size,
        "payload": len(payload),
        "patterns": (len(bg_tables) + NUM_SPRITE_PATTERN_TABLES)
        * PATTERN_TABLE_SIZE,
    }


def xor_bytes(data, key):
    if key == 0:
        return data
    return bytes(b ^ key for b in data)


def check_rom(path):
    with open(path, "rb") as f:
        rom = f.read()

    if rom[:4] == b"NES\x1a":
        raise SystemExit(
            "This is an iNES-headered ROM image, which is not supported.\n"
            "Strip the 16-byte header and supply the PRG section only."
        )
    if len(rom) != ROM_SIZE:
        raise SystemExit(
            "Expected a %d-byte headerless PRG, got %d bytes." % (ROM_SIZE, len(rom))
        )

    md5 = hashlib.md5(rom).hexdigest()
    crc = zlib.crc32(rom) & 0xFFFFFFFF
    if md5 != ROM_MD5 or crc != ROM_CRC32:
        raise SystemExit(
            "Unsupported ROM.\n"
            "  expected md5 %s crc32 0x%08X  (Maniac Mansion, USA)\n"
            "  got      md5 %s crc32 0x%08X" % (ROM_MD5, ROM_CRC32, md5, crc)
        )
    return rom


def check_all(rom, verbose=False):
    """Extract every resource, exercising all of upstream's length invariants."""
    total = 0
    empty = 0
    by_group = {}
    for group in sorted(RESOURCES):
        count = len(RESOURCES[group]["entries"])
        size = 0
        for i in range(count):
            data = extract(rom, group, i)
            if not data:
                empty += 1
            size += len(data)
            total += 1
        by_group[group] = (count, size)
        if verbose:
            print("  %-16s %-16s %3d resources  %7d bytes"
                  % (group, RESOURCES[group]["type"], count, size))
    return total, empty, by_group


def main():
    ap = argparse.ArgumentParser(
        description="Extract Maniac Mansion (NES, USA) resources from a PRG image."
    )
    ap.add_argument("rom", help="headerless 256 KB PRG image (.unh/.prg)")
    ap.add_argument(
        "--archive", metavar="FILE", help="write the cartridge resource archive"
    )
    ap.add_argument(
        "--art-dir", metavar="DIR",
        help="splice PNG art overrides (roomNN.png, roomNN-objNNN.png; see "
             "tools/import_room.py) into the archive; previews land next to "
             "the archive in art-preview/",
    )
    ap.add_argument(
        "--script-dir", metavar="DIR",
        help="assemble NNN.txt custom-script sources (tools/asm_script.py) "
             "into empty global script slots (the ROM uses 1..178; 199 is "
             "the ceiling)",
    )
    ap.add_argument("--lfl", metavar="DIR", help="write 00.LFL..54.LFL")
    ap.add_argument("--dump", metavar="DIR", help="write one .dmp per resource")
    ap.add_argument(
        "--xor",
        type=lambda s: int(s, 0),
        default=0xFF,
        help="XOR key for --lfl output (default 0xFF, matching ScummVM Tools; "
             "use 0 for plaintext)",
    )
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    rom = check_rom(args.rom)
    print("ROM verified: Maniac Mansion (USA), %d bytes, crc32 0x%08X"
          % (len(rom), ROM_CRC32))

    total, empty, _ = check_all(rom, args.verbose)
    print("Extracted %d resources (%d zero-length), all length checks passed."
          % (total, empty))

    files, index = build_lfls(rom)
    index_file = build_index_file(rom, index)
    lfl_bytes = sum(len(v) for v in files.values()) + len(index_file)
    print("Built %d LFL images + index, %d bytes total." % (len(files), lfl_bytes))

    # Every resource must be locatable through the index, and re-reading it at
    # the recorded position must reproduce the bytes we wrote.
    verify_index(rom, files, index)
    print("Index self-check passed: all resources resolve to their recorded offsets.")

    if args.archive:
        parent = os.path.dirname(os.path.abspath(args.archive))
        image, stats = build_archive(
            rom, art_dir=args.art_dir,
            preview_dir=os.path.join(parent, "art-preview")
            if args.art_dir else None,
            script_dir=args.script_dir)
        os.makedirs(parent, exist_ok=True)
        with open(args.archive, "wb") as f:
            f.write(image)
        print(
            "Wrote %s: %d bytes (%d directory, %d pre-decoded pattern tables, "
            "base tiles %d)."
            % (args.archive, len(image), stats["dir_size"], stats["patterns"],
               stats["base_tiles"])
        )

    if args.lfl:
        os.makedirs(args.lfl, exist_ok=True)
        with open(os.path.join(args.lfl, "00.LFL"), "wb") as f:
            f.write(xor_bytes(index_file, args.xor))
        for num, data in sorted(files.items()):
            with open(os.path.join(args.lfl, "%02d.LFL" % num), "wb") as f:
                f.write(xor_bytes(data, args.xor))
        print("Wrote %d LFL files to %s (xor 0x%02X)."
              % (len(files) + 1, args.lfl, args.xor))

    if args.dump:
        os.makedirs(args.dump, exist_ok=True)
        stems = {
            "res_globdata": "globdata",
            "res_roomgfx": "roomgfx",
            "res_costumegfx": "costumegfx",
            "res_rooms": "room",
            "res_scripts": "script",
            "res_sounds": "sound",
            "res_costumes": "costume",
            "res_sprpals": "sprpals",
            "res_sprdata": "sprdata",
            "res_sprlens": "sprlens",
            "res_sprdesc": "sprdesc",
            "res_sproffs": "sproffs",
            "res_charset": "charset",
            "res_preplist": "preplist",
        }
        written = 0
        for group, stem in stems.items():
            for i in range(len(RESOURCES[group]["entries"])):
                data = extract(rom, group, i)
                name = "%s.dmp" % stem if group == "res_globdata" else "%s-%d.dmp" % (stem, i)
                with open(os.path.join(args.dump, name), "wb") as f:
                    f.write(data)
                written += 1
        print("Wrote %d resource dumps to %s." % (written, args.dump))


def verify_index(rom, files, index):
    """Confirm every indexed resource sits where the index says it does."""
    kinds = {
        "room": [("res_rooms", i, i) for i in range(55)],
        "script": [("res_scripts", i, i) for i in range(179)],
        "sound": [("res_sounds", i, i) for i in range(82)],
    }
    for group, base in COSTUME_SLOT_BASE.items():
        name = {v["type"]: k for k, v in RESOURCES.items()}[group]
        kinds.setdefault("costume", [])
        for i in range(len(RESOURCES[name]["entries"])):
            kinds["costume"].append((name, i, base + i))
    for res_type, slot in COSTUME_SLOT_FIXED.items():
        name = {v["type"]: k for k, v in RESOURCES.items()}[res_type]
        kinds["costume"].append((name, 0, slot))

    for kind, items in kinds.items():
        for group, res_index, slot in items:
            expected = extract(rom, group, res_index)
            if not expected:
                continue  # zero-length scripts are never indexed with content
            if slot not in index[kind]:
                raise ExtractError("%s slot %d missing from index" % (kind, slot))
            lfl_num, offset = index[kind][slot]
            actual = files[lfl_num][offset : offset + len(expected)]
            if actual != expected:
                raise ExtractError(
                    "%s slot %d: %s[%d] does not match %02d.LFL at 0x%04X"
                    % (kind, slot, group, res_index, lfl_num, offset)
                )


if __name__ == "__main__":
    try:
        main()
    except ExtractError as e:
        raise SystemExit("error: %s" % e)
