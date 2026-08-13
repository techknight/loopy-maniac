//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Casio Loopy input backend: gamepad, and the XN-110 mouse.
//
// Sampling happens in the timer interrupt rather than the main loop. Sampling
// around the vblank wait means sampling only between redraws, and a room
// change here is a long redraw -- presses made during one would simply be
// lost. This is the arrangement the Sopwith port arrived at for the same
// reason.
//
// The mouse is strictly additive: it is only touched when one reports present.
// That is not politeness, it is necessary. An unpatched LoopyMSE has no mouse
// registers at all and prints "[IO] unmapped read16" on every access, so
// polling blind at 100 Hz would emit hundreds of log lines a second and
// measurably slow the emulator. Presence-gating makes the fallback to gamepad
// silent and automatic.
//

#include <stdint.h>

#include "loopy.h"
#include "lp_input.h"
#include "lp_platform.h"

// Gamepad row 0 column 0 doubles as a presence bit. Bit 15 of the same
// register reports a mouse; note that stock LoopyMSE builds the low byte from
// the pad matrix alone, so bit 15 can never be set there.
#define MOUSE_DETECT_BIT 0x8000

// MOUSE_DELTA and MOUSE_BUTTONS come from loopy/macros.h: the delta is a
// 12-bit signed field in the low bits of each register, and the buttons sit
// above it and are active low, so a released button reads as 1.

// How many consecutive samples a mouse must be seen (or missed) before the
// driver changes its mind. Debounces a marginal connector.
#define MOUSE_DETECT_HYSTERESIS 8

static volatile uint32_t pad_state;
static volatile uint32_t pad_edges;

static volatile int32_t mouse_accum_x;
static volatile int32_t mouse_accum_y;
static volatile uint16_t mouse_buttons;
static volatile uint16_t mouse_edges;
static volatile int mouse_present;
static int mouse_detect_run;

static int sample_enabled;

void LP_InputInit(void)
{
	pad_state = 0;
	pad_edges = 0;
	mouse_accum_x = 0;
	mouse_accum_y = 0;
	mouse_buttons = 0;
	mouse_edges = 0;
	mouse_present = 0;
	mouse_detect_run = 0;

	// Only start sampling once the caller has enabled scanning; before
	// that the controller registers hold nothing meaningful.
	sample_enabled = 1;
}

//
// Called from the timer interrupt every 10 ms -- on every fifth 2 ms tick.
// See lp_clock.c.
//
void LP_PadSample(void)
{
	uint32_t now;
	uint16_t row0, row1;

	if (!sample_enabled)
		return;

	row0 = VDP.IO_GAMEPAD[0];
	row1 = VDP.IO_GAMEPAD[1];

	// Presence tracking, with hysteresis in both directions.
	if (!!(row0 & MOUSE_DETECT_BIT) == !!mouse_present) {
		mouse_detect_run = 0;
	} else if (++mouse_detect_run >= MOUSE_DETECT_HYSTERESIS) {
		mouse_present = !mouse_present;
		mouse_detect_run = 0;
		mouse_accum_x = 0;
		mouse_accum_y = 0;
		mouse_buttons = 0;
		mouse_edges = 0;
		// The pad image is scan noise whenever a mouse is on the port
		// (measured on hardware, 2026-08-12: IO_GAMEPAD jitters
		// through D8D8/969F/C8C8...), and during the hysteresis window
		// some of that noise was latched as edges. Drop it all at the
		// flip so a plug-in cannot fire phantom presses.
		pad_state = 0;
		pad_edges = 0;
	}

	// The console has one controller port, so a present mouse means no
	// pad: skip the pad decode entirely rather than latch noise.
	if (!mouse_present) {
		// Controller 1's bits are split across both registers and are
		// NOT one contiguous byte: detect/Start/L/R sit in row0 bits
		// 0-3, but A/D/C/B sit in row0 bits 8-11 and must come down by
		// four to line up with the GAMEPAD_BTN_x masks, and the d-pad
		// is row1 bits 0-3 shifted up. This is READ_GAMEPAD1_RAW from
		// the homebrew template, inlined so each register is read
		// exactly once per sample. The previous hand-rolled version
		// took row0's LOW byte whole -- bits 4-7 there belong to
		// controller 2 -- so A, B, C and D could never register: on
		// hardware that was "the cursor moves but A does nothing", and
		// every replay hid it because the host injects clicks below
		// this layer.
		now = ((uint32_t) (row1 & 0x000F) << 8) |
		      ((uint32_t) (row0 & 0x0F00) >> 4) |
		      (uint32_t) (row0 & 0x000F);

		pad_edges |= now & ~pad_state;
		pad_state = now;
	}

#ifndef MM_MOUSE_FORCE
	if (!mouse_present)
		return;
#endif

	{
		// Reading either register clears its counter, so each must be
		// read exactly once per sample and the result accumulated. At
		// 100 Hz an 11-bit counter cannot overflow with a real mouse.
		uint16_t x = VDP.IO_MOUSEX;
		uint16_t y = VDP.IO_MOUSEY;
		uint16_t buttons = MOUSE_BUTTONS(x);

		// Latch press edges exactly the way pad_edges is latched, so a
		// click shorter than one frame is still seen and a held button
		// is seen exactly once.
		mouse_edges |= buttons & ~mouse_buttons;
		mouse_buttons = buttons;
		mouse_accum_x += MOUSE_DELTA(x);
		mouse_accum_y += MOUSE_DELTA(y);
	}
}

uint32_t LP_PadState(void)
{
	return pad_state;
}

uint32_t LP_PadEdges(void)
{
	uint32_t edges;
	uint32_t sr;

	// The ISR ORs into pad_edges, so consume it with interrupts masked or
	// a press landing mid-read is dropped.
	sr = IrqBlock();
	edges = pad_edges;
	pad_edges = 0;
	IrqRestore(sr);

	return edges;
}

int LP_MousePresent(void)
{
	return mouse_present;
}

void LP_MouseTake(int32_t *dx, int32_t *dy, uint16_t *edges)
{
	uint32_t sr = IrqBlock();

	*dx = mouse_accum_x;
	*dy = mouse_accum_y;
	*edges = mouse_edges;
	mouse_accum_x = 0;
	mouse_accum_y = 0;
	mouse_edges = 0;
	IrqRestore(sr);
}
