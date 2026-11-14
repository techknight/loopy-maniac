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
# Both renderers read the same archive, so art overrides (art/, spliced in by
# `make assets`) are part of what is being checked: an overridden room must
# still agree between the two renderers, and its importer preview
# (build/art-preview/) must be exactly what renders.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

if [ ! -f build/mmres.bin ]; then
	echo "ERROR: no build/mmres.bin. Run: make assets"
	exit 1
fi

if [ ! -x ./mmhost ]; then
	echo "ERROR: no host harness. Run: make -f Makefile.host"
	exit 1
fi

mkdir -p build/rooms build/rooms-c

echo "== python reference =="
python3 tools/dump_rooms.py --archive build/mmres.bin build/rooms | tail -1

echo "== c renderer =="
./mmhost build/mmres.bin --dumprooms build/rooms-c | tail -1

echo "== pixel comparison =="
python3 tools/compare_png.py build/rooms build/rooms-c
status=$?

# Art previews, when present, must match what actually renders.
previews=0
for p in build/art-preview/room-[0-9][0-9].png; do
	[ -e "$p" ] || continue
	if [ $previews -eq 0 ]; then
		echo "== art preview comparison =="
	fi
	previews=$((previews + 1))
	if ! python3 tools/compare_png.py "$p" "build/rooms/$(basename "$p")"; then
		status=1
	fi
done
if [ $previews -gt 0 ]; then
	echo "previews checked: $previews"
fi

exit $status
