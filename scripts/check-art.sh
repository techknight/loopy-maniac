#!/bin/bash
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Round-trip gate for the art pipeline (tools/export_room.py ->
# tools/import_room.py). Exports every room as PNGs and as a layered PSD,
# re-imports each untouched, and requires byte-identical resources; then
# forces a full re-encode of every room and requires pixel-identical
# rendering. See tools/check_art.py.
#
# tools/check_psd.py comes first because it is the narrower question: the
# round trip only ever reads files this project wrote, so it cannot tell
# whether the PSD reader would survive what Photoshop writes. That test
# builds such documents by hand.
#
#   ./scripts/check-art.sh
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

if [ ! -f build/mmres.bin ]; then
	echo "ERROR: no build/mmres.bin. Run: make assets"
	exit 1
fi

status=0
echo "== psd reader =="
python3 tools/check_psd.py || status=1
echo "== art round trip =="
python3 tools/check_art.py build/mmres.bin || status=1
exit $status
