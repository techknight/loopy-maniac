#!/bin/bash
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Run every replay for its note events and check them for stuck voices, and
# census the sound archive for resources that make no sound at all.
#
#   ./scripts/check-midi.sh              all of them
#   ./scripts/check-midi.sh dungeon      just this one
#
# The replays exist to drive the game somewhere; this takes the sound the
# driver made on the way and checks it is well-formed. Nothing here can say a
# sound is *right* -- the uPD937 cannot be captured from the desktop, and its
# instrument list is undocumented -- but a note that is started and never
# stopped is wrong on any synth, and it is the failure the effect player is
# most likely to introduce: it writes notes on the same four channels the music
# is using, from a completely separate code path, at arbitrary moments.
#
# The census is the other half, and it asks the opposite question: not whether
# the notes that were sent are well-formed, but whether every sound resource
# sends any. That is the failure this suite could not see for the life of the
# port -- a third of the game's effects were dropped before they reached the
# synth, and nothing here noticed, because a note that is never sent breaks no
# rule about pairing. It needs no replay: an effect stream is static data.
#
# Prerequisites: build/mmres.bin and ./mmhost.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

# 40,000 was enough until a replay finished the game. The Meteor Police take
# 18,000 jiffies to arrive and `win-bernard.txt` spends all of them waiting;
# `win-wendy.txt` then spends twice that on a doorbell and a publisher.
FRAMES="${FRAMES:-160000}"

if [ ! -x ./mmhost ]; then
	echo "ERROR: no host harness. Run: make -f Makefile.host"
	exit 1
fi

if [ $# -gt 0 ]; then
	scripts="test/inputs/$1.txt"
else
	scripts="$(ls test/inputs/*.txt 2>/dev/null)"
fi

if [ -z "$scripts" ]; then
	echo "no replays in test/inputs"
	exit 1
fi

mkdir -p build/midi
logs=""

for script in $scripts; do
	name="$(basename "$script" .txt)"
	log="build/midi/$name.txt"

	# The replay's own output is not what this is testing, and a replay
	# that fails to finish still produced valid note events up to the point
	# it stopped -- so the run's exit status is deliberately not checked
	# here. ./scripts/replay.sh is what reports that.
	./mmhost build/mmres.bin --frames "$FRAMES" --replay "$script" \
	    --midilog "$log" >/dev/null 2>&1

	if [ ! -f "$log" ]; then
		echo "ERROR: no note log written for $name"
		exit 1
	fi
	logs="$logs $log"
done

# shellcheck disable=SC2086
python3 tools/check_midi.py $logs
status=$?

python3 tools/sound_census.py build/mmres.bin || status=1

exit $status
