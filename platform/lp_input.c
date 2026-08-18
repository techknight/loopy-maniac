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
#include "lp_video.h"

// Gamepad row 0 column 0 doubles as a presence bit. Bit 15 of the same
// register reports a mouse; note that stock LoopyMSE builds the low byte from
// the pad matrix alone, so bit 15 can never be set there.
#define MOUSE_DETECT_BIT 0x8000

// MOUSE_DELTA and MOUSE_BUTTONS come from loopy/macros.h: the delta is a
// 12-bit signed field in the low bits of each register, and the buttons sit
// above it and are active low, so a released button reads as 1.

// How many samples the raw presence bit must hold still before the driver
// believes what it says. Debounces a marginal connector -- and, more
// importantly, blanks ALL input while a device is being plugged or
// unplugged: during that window the pad image is mouse scan noise and an
// unplugged mouse register reads floating, so nothing either register says
// can be trusted. Measured on hardware (play-test 2026-08-13): latching
// through the window opened the save menu on mouse plug-in, fired phantom
// quicksaves, and skipped the intro when powering on with the mouse
// connected.
#define MOUSE_DETECT_HYSTERESIS 8

static volatile uint32_t pad_state;
static volatile uint32_t pad_edges;

static volatile int32_t mouse_accum_x;
static volatile int32_t mouse_accum_y;
static volatile uint16_t mouse_buttons;
static volatile uint16_t mouse_edges;
static volatile int mouse_present;
static int mouse_raw_prev;
static int mouse_settle;

// Remainder carry for the ISR-side cursor glide (see LP_CursorGlide).
static int glide_rem_x;
static int glide_rem_y;

//
// Pad cursor speed policy. This lived in PollInput as pixels per game frame,
// which had two costs: the cursor moved in visible per-frame jumps (the same
// choppiness the mouse glide fixed), and its speed depended on the frame
// rate, which is 20-30 fps depending on the room. Integrating here at the
// fixed 100 Hz sample rate fixes both -- speeds are 8.8 fixed-point pixels
// per sample, tuned to the old feel at a typical 25 fps.
//
// The ramp is there so slow precise motion is the default: the first pixel
// of any hold lands instantly (so a single tap is still worth exactly one
// pixel -- what makes a small object reachable at all), the slow speed
// holds for the first second, then the fast speed takes over. Holding R is
// the way out of that trade rather than a change to it: top speed from the
// first sample, precision stays the default.
//
#define PAD_SPEED_SLOW    64   // 0.25 px/sample =  25 px/s (was 1 px/frame)
#define PAD_SPEED_FAST   192   // 0.75 px/sample =  75 px/s (was 3 px/frame)
#define PAD_SPEED_TURBO  384   // 1.5  px/sample = 150 px/s (was 6 px/frame)
#define PAD_RAMP_SAMPLES 100   // 1 s, was 24 frames

static volatile int32_t pad_cursor_accum_x;
static volatile int32_t pad_cursor_accum_y;
static int32_t pad_fx;
static int32_t pad_fy;
static int pad_held_samples;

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
	mouse_raw_prev = 0;
	mouse_settle = 0;
	glide_rem_x = 0;
	glide_rem_y = 0;
	pad_cursor_accum_x = 0;
	pad_cursor_accum_y = 0;
	pad_fx = 0;
	pad_fy = 0;
	pad_held_samples = 0;

	// Only start sampling once the caller has enabled scanning; before
	// that the controller registers hold nothing meaningful.
	sample_enabled = 1;
}

//
// Hold and release of the sampler around the BIOS print
// (platform/lp_print.c), which drives the printer through the same VDP IO
// expansion the controller scan uses.
//
// The first hardware test (2026-08-17, mouse) showed why both halves are
// needed: a sticker printed, and then nothing could ever be clicked again,
// though the cursor still moved. The print had come back with the scan
// disturbed -- the mouse's delta counters are free-running hardware and
// kept counting, but the button image read idle, and idle through
// MOUSE_BUTTONS's active-low inversion is "every button held". With the
// previous-state latch stuck at held, no real press could make an edge
// again. So: stop sampling before the print (the ISR's counter-clearing
// reads are also a hazard to the BIOS's own IO timing), and afterwards
// re-arm the scan for whichever device is attached and forget everything
// latched -- the stuck "held" image, and any clicks the player banked
// against a print that blocks for seconds.
//
void LP_InputPause(void)
{
	sample_enabled = 0;
}

void LP_InputRescan(void)
{
	uint32_t sr;

	bios_vdpMode(mouse_present
	                     ? CONTROL_MODE_MOUSE
	                     : CONTROL_MODE_GAMEPAD | CONTROL_MODE_MOUSE,
	             VIDEO_HEIGHT_240P);

	sr = IrqBlock();
	mouse_accum_x = 0;
	mouse_accum_y = 0;
	mouse_buttons = 0;
	mouse_edges = 0;
	pad_state = 0;
	pad_edges = 0;
	pad_cursor_accum_x = 0;
	pad_cursor_accum_y = 0;
	pad_fx = 0;
	pad_fy = 0;
	pad_held_samples = 0;
	sample_enabled = 1;
	IrqRestore(sr);
}

//
// Called from the timer interrupt every 10 ms -- on every fifth 2 ms tick.
// See lp_clock.c.
//
void LP_PadSample(void)
{
	uint32_t now, newly;
	uint16_t row0, row1;
	int raw;

	if (!sample_enabled)
		return;

	row0 = VDP.IO_GAMEPAD[0];
	row1 = VDP.IO_GAMEPAD[1];

	// Presence tracking. Every flip of the raw bit re-arms the settle
	// counter, so contact bounce keeps the blanking window open; nothing
	// below this block runs until the bit has held still for the full
	// window, which is what makes a plug, an unplug, and a power-on with
	// the mouse already connected all silent. The flip itself starts both
	// devices from a clean slate: whatever was latched before the window
	// belonged to the other device or to noise.
	raw = !!(row0 & MOUSE_DETECT_BIT);
	if (raw != mouse_raw_prev) {
		mouse_raw_prev = raw;
		mouse_settle = MOUSE_DETECT_HYSTERESIS;
	}
	if (mouse_settle) {
		if (--mouse_settle == 0 && raw != !!mouse_present) {
			mouse_present = raw;
			mouse_accum_x = 0;
			mouse_accum_y = 0;
			mouse_buttons = 0;
			mouse_edges = 0;
			pad_state = 0;
			pad_edges = 0;
			pad_cursor_accum_x = 0;
			pad_cursor_accum_y = 0;
			pad_fx = 0;
			pad_fy = 0;
			pad_held_samples = 0;
		}
		return;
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

		newly = now & ~pad_state;
		pad_edges |= newly;
		pad_state = now;

		// Integrate d-pad cursor motion at sample rate. L swallows the
		// directions (they are the quicksave/quickload chords), and a
		// release resets the ramp and drops the sub-pixel remainder so
		// repeated taps stay exactly one pixel each.
		if (now & GAMEPAD_BTN_LTRIG) {
			pad_held_samples = 0;
			pad_fx = 0;
			pad_fy = 0;
		} else if (now & (GAMEPAD_BTN_UP | GAMEPAD_BTN_DOWN |
		                  GAMEPAD_BTN_LEFT | GAMEPAD_BTN_RIGHT)) {
			int32_t speed;
			int gx, gy;

			pad_held_samples++;
			if (now & GAMEPAD_BTN_RTRIG)
				speed = PAD_SPEED_TURBO;
			else if (pad_held_samples > PAD_RAMP_SAMPLES)
				speed = PAD_SPEED_FAST;
			else
				speed = PAD_SPEED_SLOW;

			if (now & GAMEPAD_BTN_LEFT)
				pad_fx -= speed;
			if (now & GAMEPAD_BTN_RIGHT)
				pad_fx += speed;
			if (now & GAMEPAD_BTN_UP)
				pad_fy -= speed;
			if (now & GAMEPAD_BTN_DOWN)
				pad_fy += speed;

			// The first pixel of a hold lands on the press edge
			// itself, so a tap moves before the slow speed has had
			// time to accumulate anything.
			if (newly & GAMEPAD_BTN_LEFT)
				pad_fx -= 256;
			if (newly & GAMEPAD_BTN_RIGHT)
				pad_fx += 256;
			if (newly & GAMEPAD_BTN_UP)
				pad_fy -= 256;
			if (newly & GAMEPAD_BTN_DOWN)
				pad_fy += 256;

			gx = (int) (pad_fx / 256);
			gy = (int) (pad_fy / 256);
			if (gx || gy) {
				pad_fx %= 256;
				pad_fy %= 256;
				pad_cursor_accum_x += gx;
				pad_cursor_accum_y += gy;
				LP_CursorGlide(gx, gy);
			}
		} else {
			pad_held_samples = 0;
			pad_fx = 0;
			pad_fy = 0;
		}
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
		int16_t dx = MOUSE_DELTA(x);
		int16_t dy = MOUSE_DELTA(y);
		int gx, gy;

		// Latch press edges exactly the way pad_edges is latched, so a
		// click shorter than one frame is still seen and a held button
		// is seen exactly once.
		mouse_edges |= buttons & ~mouse_buttons;
		mouse_buttons = buttons;
		mouse_accum_x += dx;
		mouse_accum_y += dy;

		// Glide the cursor sprite now rather than waiting for the next
		// game frame -- at 20-30 fps the per-frame update alone reads
		// as choppy on hardware. Shaped exactly the way PollInput
		// shapes the same accumulated deltas, remainder carry and all,
		// so its per-frame resync lands where the glide already is.
		glide_rem_x += MM_MOUSE_X_SIGN * dx;
		glide_rem_y += MM_MOUSE_Y_SIGN * dy;
		gx = glide_rem_x / MM_MOUSE_DIV;
		gy = glide_rem_y / MM_MOUSE_DIV;
		if (gx || gy) {
			glide_rem_x %= MM_MOUSE_DIV;
			glide_rem_y %= MM_MOUSE_DIV;
			LP_CursorGlide(gx, gy);
		}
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

void LP_PadCursorTake(int32_t *dx, int32_t *dy)
{
	uint32_t sr = IrqBlock();

	*dx = pad_cursor_accum_x;
	*dy = pad_cursor_accum_y;
	pad_cursor_accum_x = 0;
	pad_cursor_accum_y = 0;
	IrqRestore(sr);
}

int LP_MousePresent(void)
{
	return mouse_present;
}

uint16_t LP_MouseHeld(void)
{
	return mouse_buttons;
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
