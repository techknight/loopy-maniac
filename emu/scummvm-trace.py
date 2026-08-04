#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Instrument a ScummVM checkout to emit an opcode trace comparable with ours.
#
#   python3 emu/scummvm-trace.py ~/scummvm-src
#
# The patched binary writes one line per executed opcode to $MM_TRACE and stops
# after $MM_TRACE_LIMIT of them. The format is byte-identical to host/trace.c:
#
#   <seq> <script> <offset> <opcode> <name> <state_hash>
#
# so `diff` between the two files points straight at the first instruction
# where the interpreters disagree. That is the whole reason this exists: SCUMM
# bugs do not crash, they quietly write a wrong variable and surface as odd
# behaviour thousands of opcodes later.
#
# Idempotent -- running it twice is harmless.

import re
import sys

MARKER = "LoopyManiac trace instrumentation"

# Both engines hash the same fields in the same order over the same raw bytes.
# Sizes are pinned to our engine's array dimensions rather than ScummVM's
# runtime counts, and short reads are zero-padded, so the two agree even if
# ScummVM allocates its tables differently.
PREAMBLE = r"""// --- %s ---
// ScummVM's common/forbidden.h poisons fopen/getenv/exit unless a file opts
// out before any include. This is debug instrumentation, not shipping code.
#define FORBIDDEN_SYMBOL_ALLOW_ALL
#include <stdio.h>
#include <stdlib.h>
// --- end %s ---
""" % (MARKER, MARKER)

HELPERS = r"""
// --- %s ---
//
// Emits one line per executed opcode, for diffing against the LoopyManiac
// host harness. Enabled by the MM_TRACE environment variable; inert otherwise.
//
// The includes live in PREAMBLE at the top of the file, not here -- this block
// lands inside the Scumm namespace, and pulling system headers in there would
// declare every libc symbol as Scumm::something.

namespace {

FILE *mmTraceFile = nullptr;
uint64 mmTraceSeq = 0;
uint64 mmTraceLimit = 0;
int mmTraceActor = -1;
bool mmTraceReady = false;

inline uint32 mmFnv(uint32 h, const void *data, size_t len) {
	const unsigned char *p = (const unsigned char *)data;
	while (len--) {
		h ^= *p++;
		h *= 16777619u;
	}
	return h;
}

} // namespace
// --- end %s ---
""" % (MARKER, MARKER)

CALL = r"""	// --- %s ---
	if (!mmTraceReady) {
		mmTraceReady = true;
		const char *path = getenv("MM_TRACE");
		if (path)
			mmTraceFile = fopen(path, "w");
		const char *lim = getenv("MM_TRACE_LIMIT");
		if (lim)
			mmTraceLimit = strtoull(lim, nullptr, 0);
		const char *act = getenv("MM_TRACE_ACTOR");
		if (act)
			mmTraceActor = atoi(act);
	}
	if (mmTraceFile) {
		uint32 mmHV = 2166136261u, mmHO = 2166136261u, mmHM = 2166136261u;
		for (int mmV = 0; mmV < 800; mmV++) {
			int32 mmVal = (mmV < _numVariables) ? (int32)_scummVars[mmV] : 0;
			mmHV = mmFnv(mmHV, &mmVal, 4);
		}
		for (int mmO = 0; mmO < 775; mmO++) {
			byte mmB = (mmO < _numGlobalObjects) ? _objectOwnerTable[mmO] : 0;
			mmHO = mmFnv(mmHO, &mmB, 1);
		}
		for (int mmO = 0; mmO < 775; mmO++) {
			byte mmB = (mmO < _numGlobalObjects) ? _objectStateTable[mmO] : 0;
			mmHO = mmFnv(mmHO, &mmB, 1);
		}
		for (int mmN = 0; mmN < 80; mmN++) {
			uint16 mmInv = (mmN < _numInventory) ? _inventory[mmN] : 0;
			mmHM = mmFnv(mmHM, &mmInv, 2);
		}
		uint16 mmRoom = (uint16)_currentRoom;
		mmHM = mmFnv(mmHM, &mmRoom, 2);

		mmTraceSeq++;
		fprintf(mmTraceFile, "%%llu %%d %%04X %%02X %%s %%08X %%08X %%08X",
		        (unsigned long long)mmTraceSeq,
		        (_currentScript == 0xFF) ? -1 : (int)vm.slot[_currentScript].number,
		        (unsigned)(_scriptPointer - _scriptOrgPointer),
		        i, getOpcodeDesc(i), mmHV, mmHO, mmHM);

		// Optional trailing field: one actor's position, in script
		// units -- getRealPos, not getPos, because getPos scales by
		// the v1/v2 8x2 multipliers and our engine stores the
		// unscaled value.
		//
		// The state
		// hashes deliberately exclude actor positions -- they change
		// every frame and would make every trace differ -- but "same
		// instructions, actor in a different place" is exactly what a
		// walking bug looks like, and nothing else in the trace shows
		// it. Set MM_TRACE_ACTOR on both sides to compare.
		if (mmTraceActor >= 0 && mmTraceActor < _numActors) {
			Actor *mmA = _actors[mmTraceActor];
			fprintf(mmTraceFile, " a=%%d,%%d,%%d,%%d,%%d c=%%d,%%d,%%d",
			        mmA->getRealPos().x, mmA->getRealPos().y,
			        mmA->getFacing(), mmA->_moving,
			        mmA->_walkbox,
			        camera._cur.x, camera._dest.x, camera._mode);
			fprintf(mmTraceFile, " v2=%%d", (int)VAR(2));
		}
		fprintf(mmTraceFile, "\n");

		if (mmTraceLimit && mmTraceSeq >= mmTraceLimit) {
			fclose(mmTraceFile);
			mmTraceFile = nullptr;
			exit(0);
		}
	}
	// --- end %s ---
""" % (MARKER, MARKER)

TARGET = "void ScummEngine::executeOpcode(byte i) {"


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: scummvm-trace.py <scummvm source dir>")

    path = sys.argv[1].rstrip("/") + "/engines/scumm/script.cpp"

    with open(path, "r", encoding="utf-8") as f:
        text = f.read()

    if MARKER in text:
        print("already instrumented: %s" % path)
        return

    if TARGET not in text:
        raise SystemExit("could not find executeOpcode() in %s" % path)

    # The opt-out and its includes must come before everything else in the file.
    text = PREAMBLE + "\n" + text

    # Helpers go immediately before the function, inside the Scumm namespace.
    text = text.replace(TARGET, HELPERS + "\n" + TARGET, 1)
    # The call goes at the top of the function body.
    text = text.replace(TARGET, TARGET + "\n" + CALL, 1)

    with open(path, "w", encoding="utf-8") as f:
        f.write(text)

    print("instrumented %s" % path)


if __name__ == "__main__":
    main()
