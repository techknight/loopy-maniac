#!/bin/bash
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Run every scripted playthrough against its recorded checkpoints.
#
#   ./scripts/replay.sh              all of them
#   ./scripts/replay.sh opening      just this one
#
# A missing golden file is written rather than treated as a failure -- that is
# how the first one gets recorded. A *mismatched* one fails, which is the whole
# point: a replay that still reaches the end of the game while every state hash
# along the way has moved has not proved much.
#
# Prerequisites: build/mmres.bin (make assets) and ./mmhost (make -f
# Makefile.host).
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

# 40,000 was enough until a replay finished the game. The Meteor Police take
# 18,000 jiffies to arrive and `win-bernard.txt` spends all of them waiting;
# `win-wendy.txt` then spends twice that on a doorbell and a publisher.
FRAMES="${FRAMES:-160000}"
mkdir -p test/golden

if [ $# -gt 0 ]; then
	scripts="test/inputs/$1.txt"
else
	scripts="$(ls test/inputs/*.txt 2>/dev/null)"
fi

if [ -z "$scripts" ]; then
	echo "no replays in test/inputs"
	exit 1
fi

out="$(mktemp)"
trap 'rm -f "$out"' EXIT

fail=0
for script in $scripts; do
	name="$(basename "$script" .txt)"
	golden="test/golden/$name.txt"

	echo "== $name =="
	# Run to a file rather than through a pipe: the exit status is the
	# result, and $PIPESTATUS around an `if` is too easy to get wrong.
	# The engine is chatty about sounds it cannot play yet and about every
	# line of dialogue; neither is what this is testing.
	./mmhost build/mmres.bin --frames "$FRAMES" \
	    --replay "$script" --golden "$golden" >"$out" 2>&1
	status=$?
	grep -avE '^\[debug\]|^archive OK|^running boot|^boot script|^stepping' \
	    "$out"
	[ "$status" != 0 ] && fail=1
	echo
done

if [ "$fail" != 0 ]; then
	echo "FAILED"
	exit 1
fi

echo "all replays passed"
