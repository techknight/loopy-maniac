#!/bin/bash
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Check the C background renderer against the Python reference.
#
#   ./scripts/check-gfx.sh
#
# tools/dump_rooms.py is a direct transcription of ScummVM's decodeNESGfx and
# drawStripNES, verified by eye in M0 -- the mansion exterior, the library, the
# bathroom all came out recognisable. src/gfx_nes.c must produce the same
# pixels for all 54 rooms.
#
# This runs entirely on the desktop. No emulator, no cartridge, no SH-1: if the
# two agree here, any later difference on the console is a platform problem
# rather than a decoding one, which is a much smaller place to look.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

NESROM="${NESROM:-../nes/Maniac Mansion (USA).unh}"

if [ ! -f "$NESROM" ]; then
	echo "ERROR: game ROM not found: $NESROM"
	echo "Set NESROM to your headerless 256 KB PRG dump."
	exit 1
fi

if [ ! -x ./mmhost ]; then
	echo "ERROR: no host harness. Run: make -f Makefile.host"
	exit 1
fi

mkdir -p build/rooms build/rooms-c

echo "== python reference =="
python3 tools/dump_rooms.py "$NESROM" build/rooms | tail -1

echo "== c renderer =="
./mmhost build/mmres.bin --dumprooms build/rooms-c | tail -1

echo "== pixel comparison =="
python3 tools/compare_png.py build/rooms build/rooms-c
