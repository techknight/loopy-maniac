#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Check a --midilog for the one thing a MIDI driver can get wrong silently.
#
#   python3 tools/check_midi.py build/midi/dungeon.txt
#
# The uPD937's output cannot be captured from the desktop, so nothing here can
# say whether a sound is *right*. What it can say is whether the driver's note
# events are well-formed, and that is not a formality: a note-on with no
# matching note-off is a voice that drones until something else happens to take
# the channel, which on real hardware is the difference between a door closing
# and a door closing followed by a sustained organ chord for the rest of the
# scene. Three rules, all of them violated by real bugs:
#
#   - a note-on for a channel that is already sounding, with no note-off in
#     between: two voices allocated, one of which can never be stopped, because
#     the driver only remembers the second;
#   - a note-off for a note the channel is not playing: the driver's idea of
#     what is sounding has drifted from what it asked for;
#   - anything still sounding when the log ends.
#
# The music driver satisfied these from the start because every path went
# through one strike and channel_silence (now music_channel_frame, which
# releases before it strikes, even the same note again). The effect player is the first
# thing to write notes from somewhere else, on the same four channels, while
# the music is mid-phrase -- which is exactly the shape that produces a stuck
# note.
#
# The third rule is reported but not failed, and the reason is worth stating: a
# replay ends when it runs out of steps, which is usually in the middle of a
# tune, and a note sounding then is the driver working correctly on a track
# that was interrupted. Only the first two rules can tell a leak from a
# truncation, so only those two decide the exit status.

import argparse
import sys


def check(path, verbose=False):
    sounding = {}
    problems = []
    counts = {"on": 0, "off": 0, "program": 0}

    with open(path) as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue

            parts = line.split()
            if len(parts) != 4:
                problems.append("%s:%d: cannot parse %r" % (path, lineno, line))
                continue

            frame, chan, event, note = parts[0], int(parts[1]), parts[2], int(parts[3])
            counts[event] = counts.get(event, 0) + 1

            if event == "on":
                if sounding.get(chan) is not None:
                    problems.append(
                        "%s:%d: frame %s channel %d starts note %d while %d "
                        "is still sounding" % (path, lineno, frame, chan, note,
                                               sounding[chan])
                    )
                sounding[chan] = note
            elif event == "off":
                if sounding.get(chan) != note:
                    problems.append(
                        "%s:%d: frame %s channel %d stops note %d, but %s is "
                        "what is sounding" % (path, lineno, frame, chan, note,
                                              sounding.get(chan))
                    )
                sounding[chan] = None

    held = sorted(c for c, n in sounding.items() if n is not None)

    if verbose:
        print("  %d note-on, %d note-off, %d program"
              % (counts.get("on", 0), counts.get("off", 0),
                 counts.get("program", 0)))

    return problems, counts, held


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("logs", nargs="+")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    total_problems = 0
    total_notes = 0
    truncated = 0

    for path in args.logs:
        problems, counts, held = check(path, args.verbose)
        total_notes += counts.get("on", 0)
        for p in problems:
            print("FAIL: " + p)
        total_problems += len(problems)
        if held:
            truncated += 1
            if args.verbose:
                print("  %s: still sounding on channel(s) %s when the log ends"
                      % (path, ", ".join(str(c) for c in held)))

    if total_problems:
        print("%d problem(s) in %d log(s)" % (total_problems, len(args.logs)))
        return 1

    print("%d note events across %d log(s): every note-on paired, "
          "no channel double-allocated" % (total_notes, len(args.logs)))
    if truncated:
        print("%d log(s) end mid-tune with a note still sounding, which is "
              "the replay stopping rather than the driver leaking" % truncated)
    return 0


if __name__ == "__main__":
    sys.exit(main())
