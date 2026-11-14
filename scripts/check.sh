#!/bin/bash
# LoopyManiac
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Everything that must be green before a commit, all on the desktop: the
# game data extracted from your ROM (make assets, NESROM= as for the build);
# the host harness, built under the address and undefined-behaviour
# sanitisers; the renderer against the Python reference over all 54 rooms;
# the art pipeline's round trip; the save tests; every replay against its
# goldens (hashes only, test/golden/); every note paired and every sound
# audible; and the guard against the game's bytes in the tree.
#
# Usage: scripts/check.sh [--regress] [make args...]
#   --regress also runs scripts/regress.sh 40000, the interpreter against
#   ScummVM opcode by opcode. It takes about six minutes and needs the
#   instrumented ScummVM described in docs/notes.md, so it is not run by
#   default.
#
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)"
cd "$SRC"

REGRESS=0
if [ "$1" = "--regress" ]; then
    REGRESS=1
    shift
fi

echo "== the game data"
make -s assets "$@"

echo "== the host harness"
make -s -f Makefile.host

echo "== renderer against the reference"
./scripts/check-gfx.sh

echo "== art round trip"
./scripts/check-art.sh

echo "== saves"
./mmhost build/mmres.bin --frames 9000 --sram build/sram.bin --savetest

echo "== replays"
./scripts/replay.sh

echo "== notes and sounds"
./scripts/check-midi.sh

if [ "$REGRESS" = 1 ]; then
    echo "== the interpreter against ScummVM"
    ./scripts/regress.sh 40000
fi

echo "== tree guard"
bash scripts/hooks/pre-commit --all

echo "== check.sh: all green"
