//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// CPU exception reporting.
//
// SCUMM stores 16-bit operands little-endian; the SH-1 is big-endian and
// raises a CPU address error on an unaligned 16- or 32-bit access. Together
// those mean a single `(uint16_t *)` cast over a resource pointer -- the exact
// mistake this codebase is most exposed to -- manifests as an exception rather
// than as wrong data. The stock vector table sent that to a silent halt, which
// is indistinguishable from a hang.
//
// Two output channels, because early boot has no reliable one:
//   - the debug serial port, which is the readable one when something is
//     listening;
//   - a scratch VDP register, which emulators log on write and which survives
//     a hang with interrupts off.
//

#include <stdint.h>

#include "loopy.h"
#include "lp_platform.h"

// Kept in step with the codes in boot/fault.s.
static const char *const kFaultNames[] = {
	"unknown",
	"CPU address error (unaligned access?)",
	"DMA address error",
	"illegal instruction",
	"illegal slot instruction",
};

#define NUM_FAULTS ((int) (sizeof kFaultNames / sizeof kFaultNames[0]))

// Marker written to the scratch register ahead of the faulting PC, so a
// trace shows 0xFAxx followed by the two halves of the address.
#define FAULT_TRACE_MARK 0xFA00

static void TraceWord(uint16_t value)
{
	VDP.BM_COL_LATCH[0] = value;
}

static void PrintHex32(uint32_t value)
{
	static const char digits[] = "0123456789ABCDEF";
	char buf[11];
	int i;

	buf[0] = '0';
	buf[1] = 'x';
	for (i = 0; i < 8; i++)
		buf[2 + i] = digits[(value >> (28 - 4 * i)) & 0xF];
	buf[10] = '\0';

	LP_DebugPrint(buf);
}

//
// Entry point for every trampoline in boot/fault.s.
//
// `frame` points at the exception stack frame: the SH-1 pushes SR and then PC,
// so frame[0] is the PC that faulted and frame[1] the SR at the time. Nothing
// here may return -- the exception is not recoverable and re-executing the
// faulting instruction would just loop.
//
__attribute__((noreturn))
void LP_FaultReport(const uint32_t *frame, int kind)
{
	uint32_t pc = frame[0];
	uint32_t sr = frame[1];

	if (kind < 0 || kind >= NUM_FAULTS)
		kind = 0;

	// Scratch-register trace first: it needs no initialised peripheral and
	// is the only channel that works if the fault happened before serial
	// came up.
	TraceWord(FAULT_TRACE_MARK | (uint16_t) kind);
	TraceWord((uint16_t) (pc >> 16));
	TraceWord((uint16_t) pc);

	LP_DebugPrint("\r\n*** FAULT: ");
	LP_DebugPrint(kFaultNames[kind]);
	LP_DebugPrint("\r\n    PC = ");
	PrintHex32(pc);
	LP_DebugPrint("\r\n    SR = ");
	PrintHex32(sr);
	LP_DebugPrint("\r\n    halted.\r\n");

	// A saturated backdrop is the visible signal on hardware, where there
	// may be no serial cable attached.
	VDP.BACKDROP_A = 0x001F;
	VDP.BACKDROP_B = 0x001F;

	for (;;)
		;
}
