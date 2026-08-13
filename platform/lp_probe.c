//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// XN-110 mouse hardware probe. `make mouseprobe` builds this into its own
// tiny ROM (no game data needed); the game build compiles this file to
// nothing.
//
// The probe answers the questions the documentation leaves open, on the
// theory that a measurement on the screen can be photographed and one in
// SRAM can be recovered: axis polarity, counts per centimetre, read-to-clear
// semantics, button and spare-bit behaviour, counter wrap, and whether pad
// scanning steals counts. Everything it learns is drawn live, narrated on
// the debug serial, and appended to a log in SRAM that tools/decode_probe.py
// reads back from a .sav.
//
// Deliberate absences: LP_InputInit() is never called, so the 100 Hz sampler
// stays disabled and nothing drains the read-to-clear counters behind the
// probe's back; presence is displayed but never gates anything, because
// probing the registers is the whole point.
//

#ifdef LP_MOUSE_PROBE

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "loopy.h"
#include "lp_clock.h"
#include "lp_platform.h"
#include "lp_res.h"
#include "lp_video.h"

// This ROM carries no resource archive; lp_res_cart.c is not linked and
// these stubs satisfy lp_res.c, whose init is never called anyway.
const uint8_t *LP_ResArchiveBase(void) { return 0; }
uint32_t LP_ResArchiveBytes(void) { return 0; }

// ---------------------------------------------------------------------------
// Text. A classic 5x7 font, column-major, LSB at the top -- ASCII 0x20-0x5F,
// which covers digits, uppercase and the punctuation the prompts use.
// ---------------------------------------------------------------------------

static const uint8_t font5x7[0x40][5] = {
	{0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00},
	{0x00,0x07,0x00,0x07,0x00}, {0x14,0x7F,0x14,0x7F,0x14},
	{0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62},
	{0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00},
	{0x00,0x1C,0x22,0x41,0x00}, {0x00,0x41,0x22,0x1C,0x00},
	{0x14,0x08,0x3E,0x08,0x14}, {0x08,0x08,0x3E,0x08,0x08},
	{0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08},
	{0x00,0x60,0x60,0x00,0x00}, {0x20,0x10,0x08,0x04,0x02},
	{0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00},
	{0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31},
	{0x18,0x14,0x12,0x7F,0x10}, {0x27,0x45,0x45,0x45,0x39},
	{0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
	{0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E},
	{0x00,0x36,0x36,0x00,0x00}, {0x00,0x56,0x36,0x00,0x00},
	{0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14},
	{0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06},
	{0x32,0x49,0x79,0x41,0x3E}, {0x7E,0x11,0x11,0x11,0x7E},
	{0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
	{0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41},
	{0x7F,0x09,0x09,0x09,0x01}, {0x3E,0x41,0x49,0x49,0x7A},
	{0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00},
	{0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41},
	{0x7F,0x40,0x40,0x40,0x40}, {0x7F,0x02,0x0C,0x02,0x7F},
	{0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
	{0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E},
	{0x7F,0x09,0x19,0x29,0x46}, {0x46,0x49,0x49,0x49,0x31},
	{0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F},
	{0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F},
	{0x63,0x14,0x08,0x14,0x63}, {0x07,0x08,0x70,0x08,0x07},
	{0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00},
	{0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00},
	{0x04,0x02,0x01,0x02,0x04}, {0x40,0x40,0x40,0x40,0x40},
};

// Palette slot the ink uses; index 0 is backdrop (black) on the bitmap layer.
#define INK (MM_SLOT_BG_BASE + 1)

static void DrawText(int x, int y, const char *s)
{
	uint8_t *fb = LP_Framebuffer();

	for (; *s; s++, x += 6) {
		unsigned ch = (unsigned char) *s;
		const uint8_t *glyph;
		int cx, cy;

		if (ch < 0x20 || ch > 0x5F)
			ch = '?';
		glyph = font5x7[ch - 0x20];

		if (x < 0 || x + 6 > MM_SCREEN_W || y < 0 ||
		    y + 8 > MM_SCREEN_H)
			continue;

		for (cx = 0; cx < 5; cx++)
			for (cy = 0; cy < 7; cy++)
				fb[(unsigned) (y + cy) * MM_SCREEN_W + x + cx] =
				    (glyph[cx] >> cy & 1) ? INK : 0;
	}
}

static void DrawTextf(int x, int y, const char *fmt, ...)
{
	char line[44];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	DrawText(x, y, line);
}

static void ClearScreen(void)
{
	memset(LP_Framebuffer(), 0, MM_SCREEN_W * MM_SCREEN_H);
}

static void Narrate(const char *s)
{
	LP_DebugPrint(s);
	LP_DebugPrint("\r\n");
}

// ---------------------------------------------------------------------------
// SRAM log. Own layout, own magic, so a game save can never be mistaken for
// a probe log or vice versa. Header is sealed after every phase, count last
// -- a run that loses power mid-phase still decodes up to the last seal.
//
//   0x00  u32 magic 'MPRB' (big-endian on the wire: 4D 50 52 42)
//   0x04  u16 version
//   0x06  u16 record count
//   0x08  records, 8 bytes each: u8 type, u8 phase, 3 x u16 payload
// ---------------------------------------------------------------------------

#define SRAM ((volatile uint8_t *) 0x02000000)

#define LOG_VERSION 1
#define LOG_BASE    8
#define LOG_MAX     ((8192 - LOG_BASE) / 8)

#define REC_RAW       0x01   // a=IO_MOUSEX b=IO_MOUSEY c=IO_GAMEPAD0
#define REC_SCANMODE  0x02   // a=mode bits b=IO_GAMEPAD0 c=IO_MOUSEX
#define REC_CALIB     0x03   // a=direction b,c=s32 total (hi,lo)
#define REC_DBLREAD   0x04   // a=first X b=second X c=second Y
#define REC_WRAP      0x05   // a=X after blind spin b=Y c=blind ms
#define REC_INTERFERE 0x06   // a=scan mode bits b,c=u32 |counts| (hi,lo)
#define REC_BUTTONS   0x07   // a=idle X high bits b=OR of pressed X c=idle Y
#define REC_MARK      0x7F   // phase entry marker; a=LP_ClockMS()/1000

static uint16_t log_count;

static void LogSeal(void)
{
	SRAM[4] = 0;
	SRAM[5] = LOG_VERSION;
	SRAM[6] = (uint8_t) (log_count >> 8);
	SRAM[7] = (uint8_t) log_count;
	SRAM[0] = 'M';
	SRAM[1] = 'P';
	SRAM[2] = 'R';
	SRAM[3] = 'B';
}

static void LogRecord(uint8_t type, uint8_t phase,
                      uint16_t a, uint16_t b, uint16_t c)
{
	uint32_t off;

	if (log_count >= LOG_MAX)
		return;

	off = LOG_BASE + (uint32_t) log_count * 8;
	SRAM[off + 0] = type;
	SRAM[off + 1] = phase;
	SRAM[off + 2] = (uint8_t) (a >> 8);
	SRAM[off + 3] = (uint8_t) a;
	SRAM[off + 4] = (uint8_t) (b >> 8);
	SRAM[off + 5] = (uint8_t) b;
	SRAM[off + 6] = (uint8_t) (c >> 8);
	SRAM[off + 7] = (uint8_t) c;
	log_count++;
}

static void LogRecord32(uint8_t type, uint8_t phase, uint16_t a, uint32_t v)
{
	LogRecord(type, phase, a, (uint16_t) (v >> 16), (uint16_t) v);
}

// ---------------------------------------------------------------------------
// Register access. Reading IO_MOUSEX or IO_MOUSEY clears its counter, so
// every phase routes its reads through here and gets edges and accumulation
// for free; the phases that must NOT read (wrap) simply do not call it.
// ---------------------------------------------------------------------------

static uint16_t raw_x, raw_y, raw_gp0;
static uint16_t btn_state, btn_edges;
static int32_t acc_dx, acc_dy;
static uint32_t acc_abs;

static void PollRegs(void)
{
	uint16_t held;
	int dx, dy;

	raw_gp0 = VDP.IO_GAMEPAD[0];
	raw_x = VDP.IO_MOUSEX;
	raw_y = VDP.IO_MOUSEY;

	held = MOUSE_BUTTONS(raw_x);
	btn_edges |= held & ~btn_state;
	btn_state = held;

	dx = MOUSE_DELTA(raw_x);
	dy = MOUSE_DELTA(raw_y);
	acc_dx += dx;
	acc_dy += dy;
	// Distance as well as displacement: back-and-forth motion sums to
	// nothing in acc_dx, which is exactly wrong for the interference
	// comparison.
	acc_abs += (uint32_t) ((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy));
}

static int TakeClick(void)
{
	int hit = (btn_edges & MOUSE_BTN_LEFT) != 0;

	btn_edges &= (uint16_t) ~MOUSE_BTN_LEFT;
	return hit;
}

// The always-on status row: live registers, so any photograph of any phase
// also captures the raw state that produced it.
static void DrawStatus(void)
{
	DrawTextf(8, 4, "XN-110 PROBE  GP0:%04X X:%04X Y:%04X",
	          raw_gp0, raw_x, raw_y);
	DrawTextf(8, 14, "PRESENT:%c", (raw_gp0 & 0x8000) ? 'Y' : 'N');
}

static void Present(void)
{
	LP_Present();
}

// One frame of the standard loop: poll, redraw chrome. Returns ms now.
static uint32_t Frame(void)
{
	PollRegs();
	ClearScreen();
	DrawStatus();
	return LP_ClockMS();
}

static void WaitClick(const char *prompt)
{
	for (;;) {
		Frame();
		DrawText(8, 220, prompt);
		Present();
		if (TakeClick())
			return;
	}
}

// ---------------------------------------------------------------------------
// Phases
// ---------------------------------------------------------------------------

static const char *ModeName(int mode)
{
	switch (mode) {
	case 0:                                            return "NONE    ";
	case CONTROL_MODE_MOUSE:                           return "MOUSE   ";
	case CONTROL_MODE_GAMEPAD:                         return "GAMEPAD ";
	default:                                           return "BOTH    ";
	}
}

// Which scan-enable combinations make the presence bit (and the counters)
// live. Automatic: with scanning off the mouse cannot click us forward.
static void PhaseScanModes(void)
{
	static const int modes[4] = {
		0, CONTROL_MODE_MOUSE, CONTROL_MODE_GAMEPAD,
		CONTROL_MODE_GAMEPAD | CONTROL_MODE_MOUSE
	};
	uint16_t got_gp0[4], got_x[4];
	int i;

	Narrate("phase 1: scan modes");
	LogRecord(REC_MARK, 1, (uint16_t) (LP_ClockMS() / 1000), 0, 0);

	for (i = 0; i < 4; i++) {
		uint32_t until;

		bios_vdpMode(modes[i], VIDEO_HEIGHT_240P);

		// Let the BIOS scan a few fields before believing the result.
		until = LP_ClockMS() + 500;
		while (LP_ClockMS() < until) {
			ClearScreen();
			DrawTextf(8, 40, "PHASE 1: SCAN MODES  %d/4", i + 1);
			DrawTextf(8, 60, "MODE %s - MOVE THE MOUSE", ModeName(modes[i]));
			Present();
		}

		got_gp0[i] = VDP.IO_GAMEPAD[0];
		got_x[i] = VDP.IO_MOUSEX;
		LogRecord(REC_SCANMODE, 1, (uint16_t) modes[i], got_gp0[i],
		          got_x[i]);
	}

	// Mouse-only from here on. The first hardware run (2026-08-12)
	// re-armed GAMEPAD|MOUSE here and got zero motion counts through
	// phases 2-5: with the pad scan bit set the delta counters simply
	// never accumulate (phase 6 measured 0 against 2706). Every phase
	// that measures motion must run under CONTROL_MODE_MOUSE alone.
	bios_vdpMode(CONTROL_MODE_MOUSE, VIDEO_HEIGHT_240P);
	LogSeal();

	for (;;) {
		Frame();
		DrawText(8, 40, "PHASE 1 RESULT    GP0   MOUSEX");
		for (i = 0; i < 4; i++)
			DrawTextf(8, 54 + i * 12, "%s  %04X  %04X",
			          ModeName(modes[i]), got_gp0[i], got_x[i]);
		DrawText(8, 220, "PHOTO THIS THEN CLICK L");
		Present();
		if (TakeClick())
			return;
	}
}

// Move a known distance in each direction; the totals give sign and
// counts-per-cm in one pass.
static void PhaseCalibrate(void)
{
	static const char *dirs[4] = { "RIGHT", "LEFT", "UP", "DOWN" };
	int32_t totals[4][2];
	int d;

	Narrate("phase 2: calibration");
	LogRecord(REC_MARK, 2, (uint16_t) (LP_ClockMS() / 1000), 0, 0);

	for (d = 0; d < 4; d++) {
		uint32_t next_raw = 0;

		acc_dx = 0;
		acc_dy = 0;
		for (;;) {
			uint32_t now = Frame();

			DrawTextf(8, 40, "PHASE 2: MOVE MOUSE %s 10 CM", dirs[d]);
			DrawText(8, 52, "ON THE MAT, THEN CLICK L");
			DrawTextf(8, 72, "DX TOTAL: %ld", (long) acc_dx);
			DrawTextf(8, 84, "DY TOTAL: %ld", (long) acc_dy);
			Present();

			// A sparse raw-sample trail, so the decoder can see the
			// shape of the motion and not only the endpoint.
			if (now >= next_raw) {
				LogRecord(REC_RAW, 2, raw_x, raw_y, raw_gp0);
				next_raw = now + 250;
			}
			if (TakeClick())
				break;
		}
		totals[d][0] = acc_dx;
		totals[d][1] = acc_dy;
		LogRecord32(REC_CALIB, 2, (uint16_t) (d * 2),
		            (uint32_t) totals[d][0]);
		LogRecord32(REC_CALIB, 2, (uint16_t) (d * 2 + 1),
		            (uint32_t) totals[d][1]);
	}
	LogSeal();

	for (;;) {
		Frame();
		DrawText(8, 40, "PHASE 2 RESULT      DX      DY");
		for (d = 0; d < 4; d++)
			DrawTextf(8, 54 + d * 12, "%-6s %7ld %7ld", dirs[d],
			          (long) totals[d][0], (long) totals[d][1]);
		DrawText(8, 220, "PHOTO THIS THEN CLICK L");
		Present();
		if (TakeClick())
			return;
	}
}

// Two reads back to back: if reading clears the counter, the second is the
// few counts that arrived between the two instructions, i.e. almost zero.
static void PhaseDoubleRead(void)
{
	uint32_t next_log = 0;

	Narrate("phase 3: read-to-clear");
	LogRecord(REC_MARK, 3, (uint16_t) (LP_ClockMS() / 1000), 0, 0);

	for (;;) {
		uint16_t x1, x2, y1, y2;
		uint32_t now;

		x1 = VDP.IO_MOUSEX;
		x2 = VDP.IO_MOUSEX;
		y1 = VDP.IO_MOUSEY;
		y2 = VDP.IO_MOUSEY;

		// Keep the shared state coherent for click detection.
		raw_gp0 = VDP.IO_GAMEPAD[0];
		btn_edges |= MOUSE_BUTTONS(x1) & ~btn_state;
		btn_state = MOUSE_BUTTONS(x1);
		raw_x = x1;
		raw_y = y1;

		now = LP_ClockMS();
		ClearScreen();
		DrawStatus();
		DrawText(8, 40, "PHASE 3: MOVE MOUSE FAST");
		DrawText(8, 52, "SECOND READ SHOULD BE NEAR 0");
		DrawTextf(8, 72, "X: %04X THEN %04X", x1, x2);
		DrawTextf(8, 84, "Y: %04X THEN %04X", y1, y2);
		DrawText(8, 220, "CLICK L WHEN SATISFIED");
		Present();

		if ((MOUSE_DELTA(x1) || MOUSE_DELTA(y1)) && now >= next_log) {
			LogRecord(REC_DBLREAD, 3, x1, x2, y2);
			next_log = now + 250;
		}
		if (TakeClick()) {
			LogSeal();
			return;
		}
	}
}

// Live view of the bits above the delta: the two buttons, the unconnected
// column 5, and whatever bit 15 turns out to be.
static void PhaseButtons(void)
{
	uint16_t idle_x = 0, idle_y = 0, seen_x = 0;
	uint32_t both_since = 0;
	int have_idle = 0;

	Narrate("phase 4: buttons");
	LogRecord(REC_MARK, 4, (uint16_t) (LP_ClockMS() / 1000), 0, 0);

	for (;;) {
		uint32_t now = Frame();

		if (!have_idle) {
			// The baseline must be taken with nothing pressed, and
			// the click that advanced the previous phase can still
			// be held on the first frames of this one.
			if (btn_state & (MOUSE_BTN_LEFT | MOUSE_BTN_RIGHT)) {
				DrawText(8, 40, "PHASE 4: RELEASE ALL BUTTONS");
				Present();
				continue;
			}
			idle_x = raw_x & 0xF000;
			idle_y = raw_y & 0xF000;
			have_idle = 1;
		}
		seen_x |= (idle_x ^ (raw_x & 0xF000));

		DrawText(8, 40, "PHASE 4: PRESS EACH BUTTON");
		DrawTextf(8, 60, "X BITS 15-12: %d%d%d%d",
		          raw_x >> 15 & 1, raw_x >> 14 & 1,
		          raw_x >> 13 & 1, raw_x >> 12 & 1);
		DrawTextf(8, 72, "Y BITS 15-12: %d%d%d%d",
		          raw_y >> 15 & 1, raw_y >> 14 & 1,
		          raw_y >> 13 & 1, raw_y >> 12 & 1);
		DrawTextf(8, 92, "IDLE X:%04X  CHANGED:%04X", idle_x, seen_x);
		DrawText(8, 220, "HOLD BOTH BUTTONS 2S TO ADVANCE");
		Present();

		if ((btn_state & (MOUSE_BTN_LEFT | MOUSE_BTN_RIGHT)) ==
		    (MOUSE_BTN_LEFT | MOUSE_BTN_RIGHT)) {
			if (!both_since)
				both_since = now;
			if (now - both_since >= 2000) {
				LogRecord(REC_BUTTONS, 4, idle_x, seen_x, idle_y);
				LogSeal();
				return;
			}
		} else {
			both_since = 0;
		}
	}
}

// Leave the counters unread while the mouse moves fast, then one read:
// a wrapping counter shows a small (aliased) value, a saturating one pins.
#define WRAP_BLIND_MS 3000

static void PhaseWrap(void)
{
	uint32_t until, blind_start;
	uint16_t wx, wy;

	Narrate("phase 5: wrap");
	LogRecord(REC_MARK, 5, (uint16_t) (LP_ClockMS() / 1000), 0, 0);

	// Drain once so the blind window starts from zero.
	PollRegs();

	blind_start = LP_ClockMS();
	until = blind_start + WRAP_BLIND_MS;
	while (LP_ClockMS() < until) {
		// No register reads at all in here -- that is the experiment.
		ClearScreen();
		DrawText(8, 40, "PHASE 5: SWIPE FAST AND FAR");
		DrawTextf(8, 52, "NOT READING FOR %lu MS...",
		          (unsigned long) (until - LP_ClockMS()));
		Present();
	}

	wx = VDP.IO_MOUSEX;
	wy = VDP.IO_MOUSEY;
	LogRecord(REC_WRAP, 5, wx, wy, WRAP_BLIND_MS);
	LogSeal();

	for (;;) {
		Frame();
		DrawText(8, 40, "PHASE 5 RESULT");
		DrawTextf(8, 54, "X AFTER %d MS BLIND: %04X", WRAP_BLIND_MS, wx);
		DrawTextf(8, 66, "Y AFTER %d MS BLIND: %04X", WRAP_BLIND_MS, wy);
		DrawText(8, 220, "PHOTO THIS THEN CLICK L");
		Present();
		if (TakeClick())
			return;
	}
}

// The same steady motion with and without the gamepad scan enabled; if row
// strobing steals counts, the totals differ.
#define INTERFERE_MS 5000

static uint32_t InterfereRun(int mode, const char *label)
{
	uint32_t until;

	bios_vdpMode(mode, VIDEO_HEIGHT_240P);
	acc_abs = 0;

	until = LP_ClockMS() + INTERFERE_MS;
	while (LP_ClockMS() < until) {
		PollRegs();
		ClearScreen();
		DrawStatus();
		DrawTextf(8, 40, "PHASE 6: %s", label);
		DrawText(8, 52, "MOVE SIDE TO SIDE STEADILY");
		DrawTextf(8, 72, "COUNTS: %lu", (unsigned long) acc_abs);
		DrawTextf(8, 220, "%lu MS LEFT",
		          (unsigned long) (until - LP_ClockMS()));
		Present();
	}

	return acc_abs;
}

static void PhaseInterference(void)
{
	uint32_t with_pad, without_pad;

	Narrate("phase 6: pad-scan interference");
	LogRecord(REC_MARK, 6, (uint16_t) (LP_ClockMS() / 1000), 0, 0);

	with_pad = InterfereRun(CONTROL_MODE_GAMEPAD | CONTROL_MODE_MOUSE,
	                        "SCAN BOTH");
	without_pad = InterfereRun(CONTROL_MODE_MOUSE, "SCAN MOUSE ONLY");
	bios_vdpMode(CONTROL_MODE_MOUSE, VIDEO_HEIGHT_240P);

	LogRecord32(REC_INTERFERE, 6,
	            CONTROL_MODE_GAMEPAD | CONTROL_MODE_MOUSE, with_pad);
	LogRecord32(REC_INTERFERE, 6, CONTROL_MODE_MOUSE, without_pad);
	LogSeal();

	for (;;) {
		Frame();
		DrawText(8, 40, "PHASE 6 RESULT");
		DrawTextf(8, 54, "BOTH SCANS:  %lu", (unsigned long) with_pad);
		DrawTextf(8, 66, "MOUSE ONLY:  %lu", (unsigned long) without_pad);
		DrawText(8, 220, "PHOTO THIS THEN CLICK L");
		Present();
		if (TakeClick())
			return;
	}
}

// ---------------------------------------------------------------------------

int main(void)
{
	LP_ClockInit();
	Narrate("");
	Narrate("XN-110 mouse probe");
	LP_VideoInit();

	// White ink; everything else stays the backdrop.
	VDP.PALETTE[INK] = 0x7FFF;

	log_count = 0;
	LogSeal();

	WaitClick("XN-110 PROBE - CLICK L TO BEGIN");

	PhaseScanModes();
	PhaseCalibrate();
	PhaseDoubleRead();
	PhaseButtons();
	PhaseWrap();
	PhaseInterference();

	Narrate("probe complete");
	for (;;) {
		Frame();
		DrawText(8, 40, "PROBE COMPLETE - LOG SEALED");
		DrawTextf(8, 54, "%u RECORDS IN SRAM", (unsigned) log_count);
		DrawText(8, 74, "POWER OFF AND RECOVER THE SAV");
		DrawText(8, 86, "THEN: TOOLS/DECODE_PROBE.PY");
		Present();
	}
}

#else

// The game build compiles this file to nothing.
typedef int lp_probe_not_built;

#endif // LP_MOUSE_PROBE
