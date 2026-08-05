//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// NES text rendering.
//
// A C port of ScummVM's CharsetRendererNES. There is no font in the usual
// sense: glyphs are ordinary background tiles, and costume resource 77 is a
// translation table mapping ASCII to tile numbers. So the same pattern table
// that draws the room draws the dialogue.
//
// Text uses the *background* palette, not the sprite one -- sub-palette 2 for
// unhighlighted text and 3 for highlighted. That is easy to get wrong, because
// everything else about text feels sprite-like.
//

#include <string.h>

#include "gfx.h"
#include "lp_res.h"
#include "mm.h"

// Costume resource 77 holds the ASCII-to-tile table; the payload starts after
// the usual 2-byte resource length.
#define CHARSET_TRANSLATION_RESOURCE 77

#define CHAR_W MM_GLYPH_W
#define CHAR_H 8

// Sub-palette selectors, as CharsetRendererNES::drawBits1 uses them.
#define TEXT_SUBPAL_NORMAL 8
#define TEXT_SUBPAL_HIGHLIGHT 12

static const uint8_t *tr_table;

static const uint8_t *translation_table(void)
{
	if (!tr_table) {
		const uint8_t *res = LP_ResCostume(CHARSET_TRANSLATION_RESOURCE);

		if (res)
			tr_table = res + 2;
	}
	return tr_table;
}

//
// Draw one character. Returns its width so callers can advance.
//
// Characters below 32 are control codes and never reach here; the caller
// filters them out while walking the message.
//
int mm_draw_char(uint8_t *framebuffer, int pitch, int x, int y, int chr,
                 int highlight)
{
	const uint8_t *table = translation_table();
	const uint8_t *glyph;
	uint8_t base;
	int i;

	if (!table || !mm_gfx.pat)
		return CHAR_W;
	if (chr < 32)
		return 0;

	glyph = mm_gfx.pat + table[chr - 32] * 16;
	base = (uint8_t) (highlight ? TEXT_SUBPAL_HIGHLIGHT : TEXT_SUBPAL_NORMAL);

	if (x < 0 || x + CHAR_W > MM_SCREEN_W)
		return CHAR_W;
	if (y < 0 || y + CHAR_H > MM_SCREEN_H)
		return CHAR_W;

	for (i = 0; i < CHAR_H; i++) {
		uint8_t c0 = glyph[i];
		uint8_t c1 = glyph[i + 8];
		uint8_t *dst = framebuffer + (y + i) * pitch + x;
		int j;

		for (j = 0; j < CHAR_W; j++) {
			int pix = ((c0 >> (7 - j)) & 1) |
			          (((c1 >> (7 - j)) & 1) << 1);

			dst[j] = (uint8_t) (base + pix);
		}
	}

	return CHAR_W;
}

//
// Draw a NUL-terminated string, stopping at the right edge.
//
// Escape sequences introduced by 0xFF mostly select colours or insert variable
// values, neither of which this renderer does; they are consumed and dropped.
// Consuming the right number of bytes matters even so, or the rest of the line
// renders as garbage.
//
// Codes 1 and 8 are the exception: both mean newline, in ScummVM's drawString
// and here. Dropping them ran every two-line message together on one line --
// the intro's "Designed and written by / Ron Gilbert and Gary Winnick" is one
// string with a 0xFF 01 in the middle -- and the sentence line depends on the
// same mechanism, because it wraps by having 0xFF 08 inserted at its thirtieth
// character rather than by measuring anything.
//
void mm_draw_string(uint8_t *framebuffer, int pitch, int x, int y,
                    const uint8_t *text, int highlight)
{
	int left = x;

	while (*text) {
		uint8_t c = *text++;

		if (c == 0xFF) {
			uint8_t code = *text++;

			if (code == 1 || code == 8) {
				x = left;
				y += CHAR_H;
				continue;
			}

			// 2 and 3 end the page. What follows is a later
			// screenful of the same speech and is not on display
			// yet -- mm_step_frame() turns to it when this one has
			// been up long enough. Drawing straight through them,
			// as this used to, concatenated every page of a
			// conversation onto one line and clipped all but the
			// first thirty characters at the screen edge.
			if (code == 2 || code == 3)
				break;

			// Codes above 3 carry a parameter byte, mirroring the
			// encoding decode_parse_string() produces. Nothing
			// emits a code above 8, so the two rules cannot
			// collide.
			if (code > 3) {
				text++;   // parameter
				text++;   // its terminator
			}
			continue;
		}

		//
		// '@' is padding and occupies nothing at all.
		//
		// The verb names carry it so the grid's columns line up, and
		// object names carry it too -- "jar of water@@@@@@@@@@@@". It
		// is not a space: ScummVM's CharsetRendererNES::printChar
		// returns on it *before* drawing and before advancing the pen,
		// so it takes no width. Rendering it as the blank glyph the
		// charset table maps it to, which is what this did, spaces a
		// sentence out to "GET    KEY" where the cartridge reads
		// "GET KEY".
		//
		// Skipped here rather than inside mm_draw_char() so that it
		// cannot trip the right-edge wrap below either -- a character
		// that takes no space cannot be what pushes a line over.
		//
		if (c == '@')
			continue;

		// Wrap at the right edge rather than clipping. ScummVM's
		// CHARSET_1() does the same for v1-v2 -- there is no word wrap
		// and no measuring pass at this version, just a pen that starts
		// a new line when it runs out of screen. The game's own text is
		// laid out to fit thirty columns, so this is a backstop rather
		// than the mechanism, and it is what keeps a long verb name or
		// object name in the sentence line from vanishing.
		if (x + CHAR_W > MM_SCREEN_W) {
			x = left;
			y += CHAR_H;
		}

		x += mm_draw_char(framebuffer, pitch, x, y, c, highlight);
	}
}

//
// Draw a line of the engine's own text in one absolute NES colour.
//
// Everything the *game* prints takes a background sub-palette, which belongs
// to the room and is not ours to pick -- that is what the highlight flag on
// mm_draw_char() chooses between. A status line the engine invents is not the
// game's text and should not pretend to be, so it names a colour out of the
// slots that mirror the NES palette one for one and paints its own background
// black rather than borrowing colour 0 of somebody else's sub-palette.
//
// Two colours rather than the charset's four: these glyphs are the game's, but
// the ink is ours, and a status message has no use for shading.
//
void mm_draw_status_string(uint8_t *framebuffer, int pitch, int x, int y,
                           const uint8_t *text, uint8_t nes_colour)
{
	const uint8_t *table = translation_table();
	uint8_t on = (uint8_t) (MM_SLOT_NES_BASE + nes_colour);
	uint8_t off = (uint8_t) (MM_SLOT_NES_BASE + MM_NES_BLACK);

	if (!table || !mm_gfx.pat)
		return;

	while (*text) {
		uint8_t c = *text++;
		const uint8_t *glyph;
		int i, j;

		if (c < 32 || x < 0 || x + CHAR_W > MM_SCREEN_W)
			break;
		if (y < 0 || y + CHAR_H > MM_SCREEN_H)
			break;

		glyph = mm_gfx.pat + table[c - 32] * 16;
		for (i = 0; i < CHAR_H; i++) {
			uint8_t c0 = glyph[i];
			uint8_t c1 = glyph[i + 8];
			uint8_t *dst = framebuffer + (y + i) * pitch + x;

			// The ink is the *high* bitplane, not "any bit set".
			// Every charset tile carries its low plane all ones --
			// glyph[0] reads FF for every letter -- so a pixel is 1
			// where the cell is blank and 3 where the letter is, and
			// never 0. mm_draw_char() does not care, because it maps
			// all four values into a sub-palette whose entry 1 is the
			// background colour; picking two colours out of it means
			// knowing which plane is the glyph. Testing for non-zero
			// paints every cell solid.
			for (j = 0; j < CHAR_W; j++) {
				int pix = ((c0 >> (7 - j)) & 1) |
				          (((c1 >> (7 - j)) & 1) << 1);

				dst[j] = (pix & 2) ? on : off;
			}
		}
		x += CHAR_W;
	}
}

//
// Paint the sentence/message line.
//
// The NES layout puts messages in the text band above the room, indented by
// two characters to clear the border.
//
#define MM_TEXT_LEFT 16

void mm_draw_message(uint8_t *framebuffer, int pitch)
{
	int y;

	// Clear the band first: text is drawn over background tiles elsewhere,
	// but this strip belongs to it alone.
	for (y = 0; y < MM_TEXT_H; y++)
		memset(framebuffer + (MM_TEXT_TOP + y) * pitch,
		       MM_SLOT_NES_BASE + MM_NES_BLACK, MM_SCREEN_W);

	// Kept text is still on screen with no message outstanding: control code
	// 2 ends the message the instant it is laid out and leaves the words up,
	// waiting for the print that finishes the sentence. See mm.keep_text.
	if (!mm.message_length ||
	    (!mm_read_var(3 /* VAR_HAVE_MSG */) && !mm.keep_text))
		return;

	// Only the page currently on display; mm_draw_string() stops at the
	// break that ends it anyway, but starting from the right place is what
	// makes the later pages appear at all.
	mm_draw_string(framebuffer, pitch, MM_TEXT_LEFT, MM_TEXT_TOP,
	               mm.message + mm.message_page, 0);
}
