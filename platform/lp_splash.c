// LoopyManiac
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// **The Sticker Shock splash**, the port's own, before anything of the
// game's (NES-CHANGES.md): on the event's navy, its mark (four screen
// pixels to a grid pixel, the brand's whole multiples), "Sticker Shock"
// in pink Home Video centred below it and the event's address in grey
// Public Pixel below that, all centred on the 240-line screen; the build's
// version (the newest v* tag, tools/mm_version.py) at the lower right,
// inside the safe area. The colours are the brand sheet's, at the Loopy's
// five bits a channel. The art is tools/lp_splash_gen.py's. It is
// loopy-attorney's splash, placed for this port's taller frame.
//
// It fades in, holds two seconds and fades out, by the clock, so a slow
// field cannot stretch it. The fade is the palette's: the pixels are drawn
// once, and each frame stages the entries at their level, which LP_Present
// publishes in the blank, as it does every other palette change.

#include <stdint.h>
#include <string.h>

#include "loopy.h"

#include "lp_clock.h"
#include "lp_splash.h"
#include "lp_splash_art.h"
#include "lp_video.h"
#include "mm_version.h"

#define FADE_MS  333u           // in, and out
#define HOLD_MS  2000u

// The entries, in the bitmap's own numbering; 0 is the backdrop's. The game
// has not staged a palette yet, so the low slots are free.
enum { C_WHITE = 1, C_PINK, C_YELLOW, C_FOLD, C_UNDER, C_GREY, C_COUNT };

// The brand sheet's hex, each channel's top five bits.
#define BRAND(rgb) RGB555(((rgb) >> 19) & 31, ((rgb) >> 11) & 31, ((rgb) >> 3) & 31)
static const uint16_t colour[C_COUNT] = {
	BRAND(0x181F42),        // navy, the backdrop
	BRAND(0xFFFFFF),        // the die-cut border
	BRAND(0xFF73A5),        // the sticker's face, the name
	BRAND(0xFFDB42),        // the spark
	BRAND(0xC94F7F),        // the fold's shadow
	BRAND(0xD8D8E6),        // the peeled corner's underside
	BRAND(0xB4B4C6),        // the address and the version
};

#define MARK_SCALE  4
#define MARK_PX     (LP_SPLASH_MARK_N * MARK_SCALE)
#define GAP_NAME    8           // the mark's clear space and a little more
#define GAP_URL     10
#define BLOCK_H     (MARK_PX + GAP_NAME + LP_SPLASH_NAME_H + GAP_URL + LP_SPLASH_URL_H)
#define TOP         ((MM_SCREEN_H - BLOCK_H) / 2)
// The version's corner: the same place on the television as loopy-attorney's,
// whose 224 lines sit 8 down this 240-line frame, so 24 up from the bottom.
#define VERSION_RIGHT  (MM_SCREEN_W - 16)
#define VERSION_BOTTOM (MM_SCREEN_H - 24)

static void Bits(uint8_t *fb, const uint8_t *row, int w, int x, int y, uint8_t ink)
{
	uint8_t *p = fb + (unsigned) y * MM_SCREEN_W + (unsigned) x;
	int i;

	for (i = 0; i < w; ++i)
		if (row[i >> 3] & (0x80u >> (i & 7)))
			p[i] = ink;
}

static void Draw(uint8_t *fb)
{
	static const char kinds[] = ".WPYDU";
	int r, c, x, y;
	const char *v;

	// The mark, centred.
	x = (MM_SCREEN_W - MARK_PX) / 2;
	for (r = 0; r < LP_SPLASH_MARK_N; ++r)
		for (c = 0; c < LP_SPLASH_MARK_N; ++c) {
			const char *k = strchr(kinds, lp_splash_mark[r][c]);
			uint8_t ink = k ? (uint8_t) (k - kinds) : 0u;
			int dy;

			if (!ink)
				continue;
			for (dy = 0; dy < MARK_SCALE; ++dy)
				memset(fb + (unsigned) (TOP + r * MARK_SCALE + dy) * MM_SCREEN_W
				          + (unsigned) (x + c * MARK_SCALE), ink, MARK_SCALE);
		}
	// The name and the address, each centred.
	y = TOP + MARK_PX + GAP_NAME;
	for (r = 0; r < LP_SPLASH_NAME_H; ++r)
		Bits(fb, lp_splash_name[r], LP_SPLASH_NAME_W, (MM_SCREEN_W - LP_SPLASH_NAME_W) / 2,
		     y + r, C_PINK);
	y += LP_SPLASH_NAME_H + GAP_URL;
	for (r = 0; r < LP_SPLASH_URL_H; ++r)
		Bits(fb, lp_splash_url[r], LP_SPLASH_URL_W, (MM_SCREEN_W - LP_SPLASH_URL_W) / 2,
		     y + r, C_GREY);
	// The version, its right edge at VERSION_RIGHT.
	x = VERSION_RIGHT - (int) strlen(MM_VERSION) * LP_SPLASH_VCELL;
	y = VERSION_BOTTOM - LP_SPLASH_VROWS;
	for (v = MM_VERSION; *v; ++v, x += LP_SPLASH_VCELL) {
		const char *k = strchr(LP_SPLASH_VCHARS, *v);

		if (!k)
			continue;
		for (r = 0; r < LP_SPLASH_VROWS; ++r)
			Bits(fb, &lp_splash_vglyph[k - LP_SPLASH_VCHARS][r], LP_SPLASH_VCELL,
			     x, y + r, C_GREY);
	}
}

// A colour at `level` sixteenths.
static uint16_t Dim(uint16_t c, unsigned level)
{
	unsigned r = (c >> 10) & 31u, g = (c >> 5) & 31u, b = c & 31u;

	return (uint16_t) ((((r * level) >> 4) << 10) | (((g * level) >> 4) << 5)
	                   | ((b * level) >> 4));
}

static void Level(unsigned level)
{
	unsigned i;

	LP_StageBackdrop(Dim(colour[0], level));
	for (i = 1; i < C_COUNT; ++i)
		LP_StagePalette(i, Dim(colour[i], level));
}

void LP_Splash(void)
{
	uint8_t *fb = LP_Framebuffer();
	uint32_t t0, t;

	Level(0);
	memset(fb, 0, MM_SCREEN_W * MM_SCREEN_H);
	Draw(fb);
	t0 = LP_ClockMS();
	do {
		unsigned level = 16u;

		t = LP_ClockMS() - t0;
		if (t < FADE_MS)
			level = t * 16u / FADE_MS;
		else if (t >= FADE_MS + HOLD_MS)
			level = t >= 2u * FADE_MS + HOLD_MS ? 0u
			        : (2u * FADE_MS + HOLD_MS - t) * 16u / FADE_MS;
		Level(level);
		LP_Present();
	} while (t < 2u * FADE_MS + HOLD_MS);
	// Blank, on both pages, while the entries are still black -- and with
	// the absolute black slot, not 0. The game never draws the rows above
	// its text line (or below its verbs), so they keep what is left here
	// for good, and a 0 pixel shows BACKDROP_A, which the game sets to
	// each room's colour 0: a stripe of room colour across the top.
	Level(0);
	memset(fb, MM_SLOT_NES_BASE + MM_NES_BLACK, MM_SCREEN_W * MM_SCREEN_H);
	LP_Present();
	LP_Present();
}
