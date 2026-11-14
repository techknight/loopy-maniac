#!/bin/bash
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Diff our opcode trace against ScummVM's running the same ROM.
#
#   ./scripts/regress.sh [opcode-limit]
#
# Two comparisons, reported separately because they fail for different reasons
# and at different stages of the port:
#
#   control flow  script / offset / opcode -- did we execute the same
#                 instructions in the same order? This is the one that matters
#                 for interpreter correctness.
#   state         the VM state hash after each instruction. Diverges until
#                 engine initialisation matches ScummVM's exactly, and stays
#                 divergent for any script path through o5_getRandomNr, whose
#                 RNG is deliberately not the same. A control-flow match with a
#                 state mismatch is a real result, not a failure.
#
# There is a ceiling on the control-flow comparison, and it is worth knowing
# where it is before reading a number as a regression. Scripts 177 and 178 --
# the background animations that idle the title screen -- reach
# o5_getRandomNr at about opcode 1010 and then branch on the result. ScummVM
# seeds its RNG from the clock, so two *ScummVM* runs diverge from each other
# at the same place. Run this to see it for yourself:
#
#   for i in 1 2; do MM_TRACE=/tmp/s$i MM_TRACE_LIMIT=2000 ./scummvm ...; done
#   diff /tmp/s1 /tmp/s2
#
# A match of ~1014 opcodes is therefore a full match of everything that can be
# compared this way, not a partial one.
#
# MM_TRACE_ACTOR=<n> adds that actor's position, facing, movement flags and
# walkbox to every line, on both sides. The state hashes deliberately leave
# actor positions out -- they change every frame and would make every trace
# differ -- but "the same instructions ran and the actor ended up somewhere
# else" is exactly what a walking bug looks like, and nothing else in the
# trace can show it.
#
# Prerequisites:
#   - build/mmres.bin              (make assets)
#   - ./mmhost                     (make -f Makefile.host)
#   - ~/scummvm-src/scummvm        instrumented via emu/scummvm-trace.py
#   - ~/mmgame/Maniac Mansion (U).prg
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

LIMIT="${1:-10000}"
SCUMMVM_SRC="${SCUMMVM_SRC:-$HOME/scummvm-src}"
GAMEDIR="${GAMEDIR:-$HOME/mmgame}"

OURS=build/trace-ours.txt
THEIRS=build/trace-scummvm.txt

mkdir -p build

# ---------------------------------------------------------------------------
# The endianness rule, enforced.
#
# SCUMM data is little-endian; the SH-1 is big-endian and traps unaligned word
# loads, so a single cast over a resource pointer is a CPU address error on the
# console. Catch it here rather than on hardware.
# ---------------------------------------------------------------------------
echo "== checking for direct wide casts over resource data =="
# Lines tagged MM_ALIGNED are exempt: they write our own aligned RAM rather
# than reading little-endian resource data. See MM_ALIGNED_STORE32 in gfx.h.
if grep -rn --include='*.c' --include='*.h' -E '\((uint16_t|uint32_t|int16_t|int32_t) \*\)' src/ platform/lp_res.c 2>/dev/null | grep -v MM_ALIGNED; then
	echo "FAIL: cast to a wide pointer type. Use MM_LE16 / MM_LE32."
	exit 1
fi
echo "ok"
echo

echo "== our trace =="
./mmhost build/mmres.bin --trace "$OURS" --limit "$LIMIT" --frames 100000 >/dev/null 2>&1
echo "$(wc -l < "$OURS") opcodes"

echo "== scummvm trace =="
if [ ! -x "$SCUMMVM_SRC/scummvm" ]; then
	echo "SKIP: no instrumented ScummVM at $SCUMMVM_SRC"
	exit 0
fi
( cd "$SCUMMVM_SRC" && MM_TRACE="$ROOT/$THEIRS" MM_TRACE_LIMIT="$LIMIT" \
	timeout 300 ./scummvm --path="$GAMEDIR" --auto-detect >/dev/null 2>&1 )
echo "$(wc -l < "$THEIRS") opcodes"
echo

# Compare line by line rather than with diff(1). Our trace is routinely shorter
# than ScummVM's -- it stops at the first unimplemented handler -- and diff
# reports that as a block of additions at the end, which says nothing useful
# about where the two actually disagree. What matters is the length of the
# matching prefix.
python3 - "$OURS" "$THEIRS" <<'PY'
import sys


# A short line is a truncated one, not a malformed one: ScummVM is killed by
# the timeout above rather than reaching the opcode limit, and the kill lands
# mid-fprintf often enough to matter.
#
# Counting fields is not enough to spot it. A kill partway through the last
# hash leaves eight fields of which the last is "F5" rather than "F51968A8",
# which then compares unequal and is reported as a state divergence at the very
# last opcode -- a convincing-looking result that means nothing. Check the
# widths, not the count.
def load(path):
    rows = []
    for line in open(path):
        fields = line.split()
        if len(fields) >= 8 and all(len(f) == 8 for f in fields[5:8]):
            rows.append(fields)
    return rows


ours = load(sys.argv[1])
theirs = load(sys.argv[2])

def prefix(key):
    n = min(len(ours), len(theirs))
    for i in range(n):
        if key(ours[i]) != key(theirs[i]):
            return i
    return n

# Fields: 0 seq, 1 script, 2 offset, 3 opcode, 4 name,
#         5 vars hash, 6 objects hash, 7 misc hash.
flow = prefix(lambda r: (r[1], r[2], r[3]))
buckets = [("variables", 5), ("object tables", 6), ("inventory/room", 7)]

print("== control flow ==")
if flow == min(len(ours), len(theirs)):
    if len(ours) < len(theirs):
        print("MATCH over all %d of our opcodes "
              "(we stopped early; ScummVM ran %d)" % (flow, len(theirs)))
    else:
        print("MATCH over %d opcodes" % flow)
else:
    print("DIVERGES at opcode %d (matched %d)" % (flow + 1, flow))
    lo = max(0, flow - 3)
    hi = flow + 4
    print("\n-- ours --")
    for r in ours[lo:hi]:
        print(" ".join(r))
    print("-- scummvm --")
    for r in theirs[lo:hi]:
        print(" ".join(r))

print()
print("== state ==")
for name, field in buckets:
    n = prefix(lambda r, f=field: r[f])
    if n == min(len(ours), len(theirs)):
        print("  %-15s MATCH over %d opcodes" % (name, n))
    else:
        print("  %-15s diverges at opcode %d (matched %d)" % (name, n + 1, n))
        print("      ours    %s" % " ".join(ours[n]))
        print("      scummvm %s" % " ".join(theirs[n]))
PY
