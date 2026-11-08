//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// NES background rendering.
//
// A C port of ScummVM's GdiNES -- decodeNESGfx, decodeNESObject, drawStripNES
// and drawStripNESMask -- with two deliberate changes for this target.
//
// First, pattern tables are not decoded here. tools/extract_nes.py already
// expanded all 42 of them at build time, so selecting a room's tileset is a
// pointer assignment into cartridge ROM rather than an RLE pass plus 4 KB of
// RAM.
//
// Second, and more consequential: this writes *palette slots*, not raw NES
// colour indices. ScummVM stores 0x00-0x3F and resolves the active sub-palette
// per pixel, because it has to map through a 64-entry host palette. The Loopy
// has 256 palette entries and needs only 32 live ones, so the sub-palette is
// folded into the byte instead:
//
//     slot = pixel | (subpalette << 2)      -- 0..15 for backgrounds
//
// That turns the innermost loop from a table read per pixel into an OR against
// a constant, which is what makes this affordable on a 16 MHz part with no
// cache. It also makes the flashlight free: turning the lights off swaps 16
// palette registers instead of repainting the screen.
//
// The reference implementation is tools/dump_rooms.py, which renders the same
// rooms in Python. Output must be identical; scripts/check-gfx.sh diffs them.
//

#include <string.h>

#include "gfx.h"
#include "lp_res.h"
#include "mm.h"
#include "vm/vars.h"

// Room header offsets used here (the rest live in object.c).
#define ROOM_GFX_PTR   0x0A
#define ROOM_ATTR_PTR  0x0C
#define ROOM_MASK_PTR  0x0E

// Every room leaves a two-tile gap at each edge of the nametable.
#define NAMETABLE_GAP 2

// Lights bits from VAR_CURRENT_LIGHTS, named as ScummVM names them.
#define LIGHTMODE_ROOM_LIGHTS_ON 2
#define LIGHTMODE_FLASHLIGHT_ON  4

struct mm_nes_gfx mm_gfx;

//
// The palette Maniac Mansion uses when the room lights are off.
//
// Not a darkened version of the room palette -- it is a fixed four-colour set
// repeated across all four sub-palettes, which is why turning the lights off
// flattens everything to the same murk regardless of the room.
//
static const uint8_t dark_palette[16] = {
	0x2D, 0x1D, 0x3D, 0x20,
	0x2D, 0x1D, 0x3D, 0x20,
	0x2D, 0x1D, 0x3D, 0x20,
	0x2D, 0x1D, 0x3D, 0x20
};

int mm_is_light_on(void)
{
	return (mm_read_var(MM_VAR_CURRENT_LIGHTS) & LIGHTMODE_ROOM_LIGHTS_ON) != 0;
}

//
// Whether the flashlight is showing anything.
//
// A separate bit from the room lights, and the strip counts are not it: script
// 55 sets the size once with `o2_lights 6 4 1` and never clears it, so a room
// entered later with the light switched off still has 6 and 4 sitting there.
// What says the light is on is bit 2 of the same variable the room lights use.
//
int mm_is_flashlight_on(void)
{
	return (mm_read_var(MM_VAR_CURRENT_LIGHTS) & LIGHTMODE_FLASHLIGHT_ON) != 0;
}

// ---------------------------------------------------------------------------
// Run-length decoding
//
// The same encoding appears for nametables, attributes and masks: a command
// byte whose low 7 bits are a run length and whose top bit selects literal
// (copy that many bytes) or repeat (one byte, repeated).
// ---------------------------------------------------------------------------

static const uint8_t *rle_expand(const uint8_t *src, uint8_t *out, int count)
{
	int n = 0;

	while (n < count) {
		uint8_t data = *src++;
		int run = data & 0x7F;
		int i;

		for (i = 0; i < run; i++) {
			out[n++] = *src;
			if (data & 0x80)
				src++;
		}
		if (!(data & 0x80))
			src++;
	}
	return src;
}

// ---------------------------------------------------------------------------
// Room decoding
// ---------------------------------------------------------------------------

void mm_gfx_room_changed(const uint8_t *room)
{
	const uint8_t *gdata;
	const uint8_t *adata;
	const uint8_t *mdata;
	int tileset, width, i, n;

	// Everything the composed-room cache is built from is about to
	// change.
	mm.room_image_gen++;

	if (!room) {
		mm_gfx.has_mask = 0;
		mm_gfx.width = 0;
		return;
	}

	gdata = room + MM_LE16(room + ROOM_GFX_PTR);
	tileset = *gdata++;
	width = MM_LE16(room + 0x04);
	mm_gfx.width = (uint16_t) width;

	// Narrow rooms are centred; the strips outside are never drawn.
	mm_gfx.start_strip = (width < 32) ? (uint8_t) ((32 - width) >> 1) : 0;

	// Pre-decoded at build time: base tiles already merged in.
	mm_gfx.pat = LP_ResBackgroundTiles(tileset);
	if (!mm_gfx.pat) {
		mm_error("missing background tileset %d", tileset);
		return;
	}

	for (i = 0; i < 16; i++)
		mm_gfx.palette[i] = *gdata++;

	for (i = 0; i < 16; i++) {
		uint8_t *nt = mm_gfx.nametable[i];

		nt[0] = nt[1] = 0;
		gdata = rle_expand(gdata, nt + NAMETABLE_GAP, width);
		nt[width + 2] = nt[width + 3] = 0;
	}
	memcpy(mm_gfx.nametable_obj, mm_gfx.nametable, sizeof mm_gfx.nametable);

	// Attributes: 64 entries, but a 28-tile-wide room skips eight every
	// eight, because its attribute grid is narrower than the nametable's.
	adata = room + MM_LE16(room + ROOM_ATTR_PTR);
	n = 0;
	while (n < 64) {
		uint8_t data = *adata++;
		int run = data & 0x7F;
		int j;

		for (j = 0; j < run; j++) {
			mm_gfx.attributes[n++] = *adata;
			if (data & 0x80)
				adata++;
		}
		if (!(n & 7) && width == 0x1C)
			n += 8;
		if (!(data & 0x80))
			adata++;
	}
	memcpy(mm_gfx.attributes_obj, mm_gfx.attributes, sizeof mm_gfx.attributes);

	// Mask (the z-plane actors are occluded by).
	mdata = room + MM_LE16(room + ROOM_MASK_PTR);
	if (*mdata++ == 0) {
		mm_gfx.has_mask = 0;
		memset(mm_gfx.masktable, 0, sizeof mm_gfx.masktable);
		memset(mm_gfx.masktable_obj, 0, sizeof mm_gfx.masktable_obj);
		return;
	}
	mm_gfx.has_mask = 1;

	{
		int mwidth = *mdata++;

		for (i = 0; i < 16; i++)
			mdata = rle_expand(mdata, mm_gfx.masktable[i], mwidth);
	}
	memcpy(mm_gfx.masktable_obj, mm_gfx.masktable, sizeof mm_gfx.masktable);
}

//
// Put the room back the way it was loaded.
//
// The composed tables are the pristine room plus every object image patched
// over it, and patching is destructive -- there is no per-object undo, because
// an object image can overwrite anything and knows nothing about what was
// underneath. Erasing one therefore means starting again from the pristine
// copy and redrawing whatever is still meant to be showing, which is what
// mm_draw_room_objects() does.
//
// This is ScummVM's redrawBGAreas() reduced to what this renderer needs: there
// the background strips are re-blitted from the room and drawRoomObjects()
// then draws over them, which comes to the same thing.
//
void mm_gfx_reset_objects(void)
{
	memcpy(mm_gfx.nametable_obj, mm_gfx.nametable, sizeof mm_gfx.nametable);
	memcpy(mm_gfx.attributes_obj, mm_gfx.attributes,
	       sizeof mm_gfx.attributes);
	memcpy(mm_gfx.masktable_obj, mm_gfx.masktable, sizeof mm_gfx.masktable);
}

//
// Patch the nametable, attributes and mask with an object's graphics.
//
// Objects are drawn by overwriting the background tables rather than by
// compositing, which is why the *_obj copies exist: the pristine room stays in
// the base tables so an object can be erased again.
//
void mm_gfx_decode_object(const uint8_t *ptr, int xpos, int ypos,
                          int width, int height)
{
	int x, y, ax, ay;

	mm_gfx.obj_x = (uint8_t) xpos;

	width /= 8;
	ypos /= 8;
	height /= 8;

	// Guard the table bounds.
	//
	// On a desktop a stale or malformed object walks off the nametable and
	// the sanitiser says so; on the Loopy it silently overwrites whatever
	// follows in work RAM, and the symptom appears somewhere else entirely.
	// This is cheap and turns that into a visible complaint.
	if (ypos < 0 || height < 0 || ypos + height > 16 ||
	    xpos < 0 || width < 0 || xpos + width + NAMETABLE_GAP > 64) {
		mm_debug("object out of bounds: x %d y %d w %d h %d",
		         xpos, ypos, width, height);
		return;
	}

	for (y = ypos; y < ypos + height; y++) {
		x = xpos;
		while (x < xpos + width) {
			uint8_t len = *ptr++;
			int i;

			for (i = 0; i < (len & 0x7F); i++) {
				// A run may be longer than the space left --
				// the encoder assumes the caller stops at the
				// object's edge. Consume the byte either way so
				// the stream stays aligned, but do not write
				// past the row.
				if (NAMETABLE_GAP + x < 64)
					mm_gfx.nametable_obj[y][NAMETABLE_GAP + x] = *ptr;
				x++;
				if (len & 0x80)
					ptr++;
			}
			if (!(len & 0x80))
				ptr++;
		}
	}

	// Attributes are packed two bits per 16x16 quadrant, four to a byte.
	y = height / 2;
	ay = ypos;
	while (y) {
		int adata = 0;

		ax = xpos + 2;
		x = 0;
		while (x < (width >> 1)) {
			uint8_t *dest;
			int aand = 3;
			int aor;

			if (!(x & 3))
				adata = *ptr++;

			dest = &mm_gfx.attributes_obj[((ay << 2) & 0x30) |
			                              ((ax >> 2) & 0xF)];
			aor = adata & 3;
			if (ay & 0x02) {
				aand <<= 4;
				aor <<= 4;
			}
			if (ax & 0x02) {
				aand <<= 2;
				aor <<= 2;
			}
			*dest = (uint8_t) (((~aand) & *dest) | aor);

			adata >>= 2;
			ax += 2;
			x++;
		}
		ay += 2;
		y--;
	}

	if (!mm_gfx.has_mask)
		return;

	{
		int mx = *ptr++;
		int mwidth = *ptr++;
		int lmask = *ptr++;
		int rmask = *ptr++;

		for (y = 0; y < height; y++) {
			uint8_t *dest = &mm_gfx.masktable_obj[y + ypos][mx];

			*dest = (uint8_t) ((*dest & lmask) | *ptr++);
			dest++;
			for (x = 1; x < mwidth; x++) {
				if (x + 1 == mwidth)
					*dest = (uint8_t) ((*dest & rmask) | *ptr++);
				else
					*dest = *ptr++;
				dest++;
			}
		}
	}
}

// ---------------------------------------------------------------------------
// Strip rendering
// ---------------------------------------------------------------------------

//
// Nibble expansion table: four bits in, four bytes out, one bit per byte.
//
// This is what turns the inner loop from eight bit-extractions and eight byte
// stores into two table reads and one 32-bit store. A tile row is two nibbles
// per bitplane, so:
//
//     word = expand[plane0_nibble] | (expand[plane1_nibble] << 1) | attr
//
// Each byte holds 0 or 1, so shifting the whole word left by one cannot carry
// between bytes -- that is the trick that lets the two planes be combined
// without unpacking.
//
// Built at runtime rather than as a constant array because the byte order
// matters: pixel 0 is leftmost and must land at the lowest address, which is
// the most significant byte on the SH-1 and the least significant one on the
// x86 host that verifies this. Writing through a union gets it right on both
// without an #ifdef, and costs sixteen iterations once.
//
static uint32_t expand4[16];
static int expand_ready;

static void init_expand(void)
{
	int n;

	for (n = 0; n < 16; n++) {
		union {
			uint32_t w;
			uint8_t b[4];
		} u;

		u.b[0] = (uint8_t) ((n >> 3) & 1);
		u.b[1] = (uint8_t) ((n >> 2) & 1);
		u.b[2] = (uint8_t) ((n >> 1) & 1);
		u.b[3] = (uint8_t) (n & 1);
		expand4[n] = u.w;
	}
	expand_ready = 1;
}

//
// Draw one 8-pixel-wide column of tiles.
//
// The attribute lookup is genuine NES semantics rather than an approximation:
// one attribute byte covers a 32x32 pixel cell and carries four 2-bit
// sub-palette selectors, one per 16x16 quadrant, hence the shift built from
// bit 1 of the tile's x and y.
//
// `mask_out`, when supplied, receives the union of both bitplanes per row --
// that is, which pixels of this strip are non-transparent. The actor renderer
// in M3 uses it for z-ordering.
//
MM_ONCHIP void mm_gfx_draw_strip(uint8_t *dst, int pitch, int strip, int top, int height,
                       uint8_t *mask_out, int mask_pitch, int object_mode)
{
	// Always the *composed* tables -- the pristine copy plus every object
	// image mm_draw_queued_objects() has patched in. The pristine tables
	// exist only as the source to restore from when an object is erased.
	// For most of this port's life the room path read the pristine copy
	// here, which meant no object image had ever actually been rendered:
	// every open door and revealed object that looked right on screen was
	// background art or a costume, and the first image with no such twin
	// -- the wall safe's combination in room 34 -- is what gave it away.
	const uint8_t *attrs = mm_gfx.attributes_obj;
	const uint8_t (*nametable)[64] = mm_gfx.nametable_obj;
	int x = strip + NAMETABLE_GAP;
	int y;

	if (!expand_ready)
		init_expand();

	if (object_mode)
		x += mm_gfx.obj_x;

	if (x > 63) {
		mm_debug("invalid strip %d", strip);
		return;
	}

	top /= 8;
	height /= 8;

	for (y = top; y < top + height; y++) {
		int shift = ((y & 2) << 1) | (x & 2);
		int subpal = (attrs[((y << 2) & 0x30) | ((x >> 2) & 0xF)]
		              >> shift) & 3;
		uint8_t base = (uint8_t) (subpal << 2);
		const uint8_t *tile = mm_gfx.pat + nametable[y][x] * 16;
		int i;

		uint32_t attr = (uint32_t) base * 0x01010101u;

		for (i = 0; i < 8; i++) {
			uint8_t c0 = tile[i];
			uint8_t c1 = tile[i + 8];

			// Two 32-bit stores per row instead of eight byte
			// stores plus sixteen shifts. Strips are eight pixels
			// wide at multiples of eight, so dst is always aligned.
			MM_ALIGNED_STORE32(dst, expand4[c0 >> 4] |
			                   (expand4[c1 >> 4] << 1) | attr);
			MM_ALIGNED_STORE32(dst + 4, expand4[c0 & 15] |
			                   (expand4[c1 & 15] << 1) | attr);
			dst += pitch;

			if (mask_out) {
				*mask_out = (uint8_t) (c0 | c1);
				mask_out += mask_pitch;
			}
		}
	}
}

//
// The z-plane for one strip: 0xFF where scenery is in front of actors.
//
// Note the strip is *not* shifted by the two-tile gap here. Masks are indexed
// differently from room graphics, which looks like an inconsistency and is
// simply how the data is laid out.
//
MM_ONCHIP void mm_gfx_draw_strip_mask(uint8_t *dst, int pitch, int strip, int top,
                            int height, int object_mode)
{
	// The composed mask for the same reason as the composed nametable
	// above: object images bring their own z-mask contribution.
	const uint8_t (*masktable)[8] = mm_gfx.masktable_obj;
	int x = strip;
	int y;

	if (object_mode)
		x += mm_gfx.obj_x;

	if (x > 63) {
		mm_debug("invalid mask strip %d", strip);
		return;
	}

	top /= 8;
	height /= 8;

	for (y = top; y < top + height; y++) {
		uint8_t c = 0;
		int i;

		if (mm_gfx.has_mask)
			c = ((masktable[y][x >> 3] >> (x & 7)) & 1) ? 0xFF : 0x00;

		for (i = 0; i < 8; i++) {
			*dst &= c;
			dst += pitch;
		}
	}
}

// ---------------------------------------------------------------------------
// Palette
// ---------------------------------------------------------------------------

const uint8_t *mm_gfx_background_palette(void)
{
	// With the lights off the room's own palette is not used at all.
	return mm_is_light_on() ? mm_gfx.palette : dark_palette;
}
