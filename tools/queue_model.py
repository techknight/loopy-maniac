#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# What the transmit queue does with what the driver asks of it.
#
#   python3 tools/queue_model.py build/midi
#   python3 tools/queue_model.py build/midi --reserve 12   # just that setting
#
# One MIDI byte leaves the SH-1 every 2 ms -- the ITU1 tick, shared with input
# sampling -- which is 500 bytes a second, and the queue is 64 bytes. Over a
# second the game asks for well under a third of that; what can fill the
# queue is a burst, when a step's notes, or a catch-up's two or three steps'
# worth, are queued at once.
#
# What is dropped decides whether that matters. A lost note-on is a gap nobody
# notices; a lost note-off is a voice that drones until something else happens
# to take the channel, which is the worst failure this synth has. So
# LP_MidiNoteOn yields while MIDI_ON_RESERVE bytes remain and LP_MidiNoteOff
# spends them, and the constant is chosen by measurement rather than taste:
# the smallest reserve that never loses a note-off.
#
# That measurement used to live in a shell history. It belongs here, because
# the number it produced goes stale every time the driver emits more notes --
# fixing the effect gate alone took the suite from 131,856 note events to
# 141,693 -- and a constant nobody can re-derive is a constant nobody can
# trust.
#
# The model is the queue in platform/lp_sound.c, transcribed:
#
#   - a note is 3 bytes, or 2 under running status, which holds while the
#     channel does not change;
#   - a program change is 2 bytes and always breaks running status;
#   - a note-on is refused unless 3 + reserve bytes are free, a note-off and a
#     program change unless 3 and 2 respectively;
#   - one byte leaves per 2 ms, and a replay's log is stamped once per
#     interpreter step -- 15 a second on the console, each running four 60 Hz
#     sound frames back to back -- so a stamp drains 33 bytes and a third, and
#     a step's notes arrive together, as they do on the console.
#
# Until 2026-11-22 this read a stamp as one 60 Hz sound frame, which squeezed
# every playthrough into a quarter of its time. Everything it said about
# bandwidth was four times too pessimistic: "the busiest second asks for 529
# bytes against 500" was four seconds' worth, and the hundred and sixty lost
# note-ons were the model's. Read correctly, the busiest second asks for about
# 145 bytes, and nothing is lost. (`mmhost --playmusic` logs ARE stamped per
# sound frame; pass --stamp-ms 16.667 for those.)
#
# The drain rate is the one place this is an approximation: the real tick and
# the step are separate clocks, and a step boundary does not fall on a tick
# boundary. Carrying the fraction across stamps keeps the long-run rate exact,
# which is what the queue depth depends on.

import argparse
import os
import sys

QUEUE_SIZE = 64            # MIDI_QUEUE_SIZE
TICK_MS = 2.0              # one byte per ITU1 tick
FRAME_MS = 1000.0 / 15.0   # one log stamp: an interpreter step (MM_LOGIC_FPS)

BYTES_PER_FRAME = FRAME_MS / TICK_MS


class Queue:
    """The transmit side of platform/lp_sound.c."""

    def __init__(self, reserve):
        self.reserve = reserve
        self.used = 0
        self.status = None
        self.credit = 0.0
        self.lost_on = 0
        self.lost_off = 0
        self.lost_program = 0
        self.peak = 0
        self.sent = 0

    def free(self):
        return QUEUE_SIZE - 1 - self.used

    def drain(self, frames):
        """Let time pass: bytes leave at one per tick."""
        self.credit += frames * BYTES_PER_FRAME
        leaving = int(self.credit)
        self.credit -= leaving
        self.used = max(0, self.used - leaving)

    def note(self, channel, on):
        need = 2 if self.status == channel else 3
        headroom = 3 + self.reserve if on else 3
        if self.free() < headroom:
            if on:
                self.lost_on += 1
            else:
                self.lost_off += 1
            return
        self.used += need
        self.status = channel
        self.sent += need
        self.peak = max(self.peak, self.used)

    def program(self, channel):
        if self.free() < 2:
            self.lost_program += 1
            return
        self.used += 2
        self.status = None   # a program change breaks running status
        self.sent += 2
        self.peak = max(self.peak, self.used)


def events(path):
    """(frame, channel, kind) from a --midilog, in order."""
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split()
            if len(parts) != 4:
                continue
            yield int(parts[0]), int(parts[1]), parts[2]


def run(paths, reserve):
    q = Queue(reserve)
    demand_per_second = {}

    for path in paths:
        q.used, q.status, q.credit = 0, None, 0.0
        frame = 0
        for ev_frame, channel, kind in events(path):
            if ev_frame > frame:
                q.drain(ev_frame - frame)
                frame = ev_frame
            if kind == "program":
                cost = 2
                q.program(channel)
            else:
                cost = 2 if q.status == channel else 3
                q.note(channel, kind == "on")
            key = (path, int(frame * FRAME_MS) // 1000)
            demand_per_second[key] = demand_per_second.get(key, 0) + cost

    busiest = max(demand_per_second.values()) if demand_per_second else 0
    return q, busiest


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("logs", nargs="+",
                    help="note logs, or a directory of them")
    ap.add_argument("--reserve", type=int, default=None,
                    help="model one MIDI_ON_RESERVE value instead of a sweep")
    ap.add_argument("--stamp-ms", type=float, default=None,
                    help="what one log stamp is, in ms (default: an "
                         "interpreter step, 66.67; --playmusic logs: 16.667)")
    args = ap.parse_args()

    global FRAME_MS, BYTES_PER_FRAME
    if args.stamp_ms:
        FRAME_MS = args.stamp_ms
        BYTES_PER_FRAME = FRAME_MS / TICK_MS

    paths = []
    for p in args.logs:
        if os.path.isdir(p):
            paths += sorted(os.path.join(p, f) for f in os.listdir(p)
                            if f.endswith(".txt"))
        else:
            paths.append(p)
    if not paths:
        raise SystemExit("no note logs")

    reserves = [args.reserve] if args.reserve is not None else [
        0, 8, 10, 12, 14, 16, 20]

    print("%d log(s), %d bytes a second on the wire, %d-byte queue"
          % (len(paths), int(1000 / TICK_MS), QUEUE_SIZE))

    busiest = 0
    print("\nreserve  note-ons lost  note-offs lost  programs lost")
    fail = 0
    for reserve in reserves:
        q, busiest = run(paths, reserve)
        flag = ""
        if q.lost_off or q.lost_program:
            flag = "   <-- a lost note-off is a drone"
            if reserve == 12:
                fail = 1
        print("%7d  %13d  %14d  %13d%s"
              % (reserve, q.lost_on, q.lost_off, q.lost_program, flag))

    print("\nbusiest second asks for %d bytes against %d available"
          % (busiest, int(1000 / TICK_MS)))
    return fail


if __name__ == "__main__":
    sys.exit(main())
