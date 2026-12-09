#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Check that the MIDI the cartridge actually puts on the wire is the MIDI the
# driver meant to send.
#
#   python3 tools/compare_wire.py cap_out.txt build/midi/opening.txt
#
# check_midi.py proves the note events are well-formed; this proves they
# survived the trip. Between the two there is a whole layer that check_midi.py
# cannot see -- the 64-byte queue, running status, the one-byte-per-2ms
# transmitter and SCI1 itself -- and every one of those can corrupt a stream
# that was correct when the driver emitted it. A dropped status byte does not
# lose one note, it re-channels every note after it until the next program
# change.
#
# The two inputs come from opposite ends of that layer:
#
#   - LoopyMSE's --verbose log, which prints every byte the SH-1 clocks out of
#     SCI1 as "[Serial] port1 tx XX". That is the wire, one hop before the
#     synth. (Port 0 is the debug channel decode_serial.py reads; ignore it.)
#   - a --midilog from mmhost, which is what the driver asked for, recorded
#     before any of this layer exists.
#
# Timestamps are deliberately thrown away. The host log is stamped in sound
# frames and the emulator run has its own boot timing, so the only thing the
# two agree on is *order* -- which is enough, because order is what the queue
# and running status can damage.
#
# The one legitimate difference is a drop: both emitters bail when the queue is
# nearly full (lp_sound.c), so under sustained pressure the wire is a
# subsequence of the log, not a copy. Those show up here as events the log has
# and the wire does not, and they are counted rather than failed. Anything else
# -- a wire event the log never asked for, a note on the wrong channel, a
# different note number -- is a hard mismatch and the thing this exists to
# catch.

import argparse
import re
import sys

WIRE_RE = re.compile(r"\[Serial\] port1 tx ([0-9A-Fa-f]{2})")


def read_wire(path):
    """Decode the emulator's port-1 byte log into note/program events."""
    events = []
    status = 0
    data = []
    started = False

    with open(path, "r", errors="replace") as f:
        for line in f:
            m = WIRE_RE.search(line)
            if not m:
                continue
            b = int(m.group(1), 16)

            if b >= 0x80:
                # A status byte. Skip whatever the BIOS handshake left on the
                # wire before the driver's first program change: the driver
                # always opens by setting all four programs, so the first 0xCn
                # is an unambiguous start of our own stream.
                if not started:
                    if b & 0xF0 != 0xC0:
                        continue
                    started = True
                status = b
                data = []
                continue

            if not started:
                continue
            if status == 0:
                # A data byte with no running status to attach it to. The
                # driver never emits one, so this is real corruption.
                events.append(("orphan", -1, b))
                continue

            data.append(b)
            kind, chan = status & 0xF0, status & 0x0F

            if kind == 0x90 and len(data) == 2:
                note, vel = data
                events.append(("off" if vel == 0 else "on", chan, note))
                data = []
            elif kind == 0x80 and len(data) == 2:
                events.append(("off", chan, data[0]))
                data = []
            elif kind == 0xC0 and len(data) == 1:
                events.append(("program", chan, data[0]))
                # A program change breaks running status on this driver.
                status = 0
                data = []
            elif kind not in (0x80, 0x90, 0xC0):
                events.append(("unexpected", chan, status))
                data = []

    return events


def read_log(path):
    """Parse an mmhost --midilog into the same event tuples."""
    events = []
    with open(path) as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split()
            if len(parts) != 4:
                raise SystemExit("%s:%d: cannot parse %r" % (path, lineno, line))
            _frame, chan, event, note = parts
            events.append((event, int(chan), int(note)))
    return events


def describe(ev):
    kind, chan, value = ev
    if kind == "program":
        return "ch%d program %d" % (chan, value)
    return "ch%d %s %d" % (chan, kind, value)


def compare(wire, log, window, max_events):
    """Walk both sequences in order, allowing the wire to skip dropped events.

    Returns (matched, dropped, mismatches). A mismatch is reported with the
    surrounding context because the interesting failure -- a lost status byte
    re-channelling everything after it -- looks identical to a one-event
    disagreement until you see what follows.
    """
    i = j = 0
    matched = 0
    dropped = []
    mismatches = []

    while i < len(wire) and j < len(log):
        if max_events and matched >= max_events:
            break

        if wire[i] == log[j]:
            matched += 1
            i += 1
            j += 1
            continue

        # The wire is behind: look for the log event it actually is, within a
        # window. Require the next event to line up too, so a coincidental
        # single-event match does not resync onto the wrong place.
        resync = None
        for k in range(j + 1, min(j + 1 + window, len(log))):
            if wire[i] != log[k]:
                continue
            if i + 1 < len(wire) and k + 1 < len(log) and wire[i + 1] != log[k + 1]:
                continue
            resync = k
            break

        if resync is None:
            mismatches.append((i, j, wire[i], log[j]))
            if len(mismatches) >= 10:
                break
            # Step both and carry on, so one disagreement does not report as
            # hundreds.
            i += 1
            j += 1
            continue

        dropped.extend(log[j:resync])
        j = resync

    return matched, dropped, mismatches


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("wire", help="LoopyMSE --verbose stdout (cap_out.txt)")
    ap.add_argument("log", help="mmhost --midilog note log")
    ap.add_argument("--window", type=int, default=8,
                    help="how many log events a resync may skip (default 8)")
    ap.add_argument("--max-events", type=int, default=0,
                    help="stop after N matched events (default: all)")
    args = ap.parse_args()

    wire = read_wire(args.wire)
    log = read_log(args.log)

    if not wire:
        print("FAIL: no '[Serial] port1 tx' bytes in %s -- was the emulator "
              "run with --verbose, and is the cartridge's audio enabled?"
              % args.wire)
        return 1

    matched, dropped, mismatches = compare(wire, log, args.window,
                                           args.max_events)

    print("wire: %d events, log: %d events" % (len(wire), len(log)))
    print("matched %d event(s) in order" % matched)

    offs = progs = 0
    if dropped:
        ons = sum(1 for d in dropped if d[0] == "on")
        offs = sum(1 for d in dropped if d[0] == "off")
        progs = sum(1 for d in dropped if d[0] == "program")
        print("dropped before reaching the wire: %d (%d note-on, %d note-off, "
              "%d program)" % (len(dropped), ons, offs, progs))

    for i, j, w, l in mismatches:
        print("FAIL: wire event %d is %s, but the driver asked for %s "
              "(log event %d)" % (i, describe(w), describe(l), j))

    bad = [e for e in wire if e[0] in ("orphan", "unexpected")]
    for e in bad[:5]:
        print("FAIL: malformed wire event: %r" % (e,))

    # A dropped note-on is the driver working as designed: the queue backed up
    # and it chose to lose a note rather than delay everything behind it. A
    # dropped note-off is not, because the note it would have stopped goes on
    # sounding, and a dropped program change leaves the channel on the wrong
    # voice for the rest of the tune. Those two are failures here even though
    # the same line of code produces all three.
    if offs or progs:
        print("FAIL: %d note-off(s) and %d program change(s) never reached the "
              "wire -- a lost note-off is a note that drones" % (offs, progs))

    if mismatches or bad or offs or progs:
        return 1

    if matched == 0:
        print("FAIL: the two streams share no common prefix at all")
        return 1

    print("the wire carries what the driver asked for")
    return 0


if __name__ == "__main__":
    sys.exit(main())
