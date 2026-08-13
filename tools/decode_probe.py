#!/usr/bin/env python3
"""Decode the SRAM log written by the XN-110 mouse probe ROM.

Usage:
    decode_probe.py probe.sav [--cm 10] [-v] [--map]

The input is a raw SRAM image (a Floopy Drive / LoopyMSE .sav). The probe
writes from offset 0 under magic 'MPRB'; see platform/lp_probe.c for the
record layout. --cm is the distance the calibration phase asked for per
stroke (default 10), used to derive counts per centimetre. --map instead
prints the standard save-block map of a game SRAM image (magic 'SWPT'),
for looking at recovered saves generally.
"""

import argparse
import struct
import sys

MAGIC = b"MPRB"

REC_RAW = 0x01
REC_SCANMODE = 0x02
REC_CALIB = 0x03
REC_DBLREAD = 0x04
REC_WRAP = 0x05
REC_INTERFERE = 0x06
REC_BUTTONS = 0x07
REC_MARK = 0x7F

DIRS = ["RIGHT", "LEFT", "UP", "DOWN"]

# VDP_MODE controller-scan bits, matching include/loopy/constants.h.
CONTROL_MODE_MOUSE = 1
CONTROL_MODE_GAMEPAD = 2


def s12(v):
    """Sign-extend the low 12 bits of a register value."""
    v &= 0xFFF
    return v - 0x1000 if v & 0x800 else v


def s32(hi, lo):
    v = (hi << 16) | lo
    return v - 0x100000000 if v & 0x80000000 else v


def mode_name(bits):
    names = {0: "NONE", CONTROL_MODE_MOUSE: "MOUSE",
             CONTROL_MODE_GAMEPAD: "GAMEPAD",
             CONTROL_MODE_GAMEPAD | CONTROL_MODE_MOUSE: "BOTH"}
    return names.get(bits, f"0x{bits:02X}")


def print_block_map(data):
    """--map: the standard SWPT block layout of a game save image."""
    for off, label in ((0x0000, "config"), (0x0100, "game save"),
                       (0x1000, "quicksave")):
        if off + 6 > len(data):
            print(f"  0x{off:04X} {label:10s} (beyond image)")
            continue
        magic, length = struct.unpack_from(">4sH", data, off)
        if magic == b"SWPT":
            print(f"  0x{off:04X} {label:10s} SWPT, {length} byte payload")
        else:
            print(f"  0x{off:04X} {label:10s} empty (magic {magic.hex()})")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("sav")
    ap.add_argument("--cm", type=float, default=10.0,
                    help="distance per calibration stroke in cm (default 10)")
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="also list raw motion samples")
    ap.add_argument("--map", action="store_true",
                    help="print the SWPT save-block map instead")
    args = ap.parse_args()

    with open(args.sav, "rb") as f:
        data = f.read()

    if args.map:
        print(f"{args.sav}: {len(data)} bytes")
        print_block_map(data)
        return 0

    if data[:4] != MAGIC:
        print(f"not a probe log: magic {data[:4].hex()} (want {MAGIC.hex()})")
        print("a game save image? try --map")
        return 1

    version, count = struct.unpack_from(">HH", data, 4)
    print(f"probe log v{version}, {count} records")

    records = []
    for i in range(count):
        off = 8 + i * 8
        if off + 8 > len(data):
            print(f"truncated at record {i}")
            break
        rtype, phase, a, b, c = struct.unpack_from(">BBHHH", data, off)
        records.append((rtype, phase, a, b, c))

    calib = {}
    raws = []

    for rtype, phase, a, b, c in records:
        if rtype == REC_MARK:
            print(f"\n== phase {phase} (t={a}s) ==")
        elif rtype == REC_SCANMODE:
            present = "present" if b & 0x8000 else "absent"
            print(f"  scan {mode_name(a):8s} GP0={b:04X} ({present})  "
                  f"MOUSEX={c:04X} (delta {s12(c)})")
        elif rtype == REC_RAW:
            raws.append((phase, a, b, c))
            if args.verbose:
                print(f"  raw X={a:04X}({s12(a):+d}) Y={b:04X}({s12(b):+d}) "
                      f"GP0={c:04X}")
        elif rtype == REC_CALIB:
            calib[a] = s32(b, c)
        elif rtype == REC_DBLREAD:
            print(f"  double-read X {a:04X}({s12(a):+d}) then "
                  f"{b:04X}({s12(b):+d}); Y second {c:04X}({s12(c):+d})")
        elif rtype == REC_WRAP:
            print(f"  after {c} ms unread: X={a:04X} (s12 {s12(a):+d}) "
                  f"Y={b:04X} (s12 {s12(b):+d})")
            print("    small values = counter wraps; pinned near "
                  "+2047/-2048 = saturates")
        elif rtype == REC_BUTTONS:
            print(f"  X high bits idle={a:04X} changed-by-presses={b:04X} "
                  f"Y idle={c:04X}")
            for bit, name in ((0x1000, "bit12 (LB)"), (0x2000, "bit13 (n/c)"),
                              (0x4000, "bit14 (RB)"), (0x8000, "bit15")):
                state = "idle-high" if a & bit else "idle-low"
                moved = "toggled by a press" if b & bit else "never changed"
                print(f"    {name}: {state}, {moved}")
        elif rtype == REC_INTERFERE:
            print(f"  scan {mode_name(a):8s} total counts = {(b << 16) | c}")

    if calib:
        print("\n== calibration ==")
        print(f"  ({args.cm:g} cm per stroke)")
        for d in range(4):
            dx = calib.get(d * 2)
            dy = calib.get(d * 2 + 1)
            if dx is None or dy is None:
                continue
            major = dx if d < 2 else dy
            print(f"  {DIRS[d]:6s} dx={dx:+6d} dy={dy:+6d}   "
                  f"{abs(major) / args.cm:.1f} counts/cm on its axis")

        r, dn = calib.get(0), calib.get(7)
        if r is not None and dn is not None:
            print("\n== suggested build flags ==")
            print(f"  MM_MOUSE_X_SIGN={'1' if r > 0 else '-1'}   "
                  f"(hand right moved X {'+' if r > 0 else '-'})")
            # Screen y grows downward, so hand-down should end up positive
            # after the sign is applied.
            print(f"  MM_MOUSE_Y_SIGN={'1' if dn > 0 else '-1'}   "
                  f"(hand down moved Y {'+' if dn > 0 else '-'})")
            per_cm = abs(r) / args.cm
            print(f"  MM_MOUSE_DIV: {per_cm:.0f} counts/cm raw; the default "
                  f"2 gives {per_cm / 2:.0f} px/cm on the 256 px screen")

    if raws and not args.verbose:
        print(f"\n({len(raws)} raw motion samples; -v to list)")

    return 0


if __name__ == "__main__":
    sys.exit(main())
