//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// NES costume (actor sprite) rendering.
//
// A C port of ScummVM's NESCostumeRenderer::drawLimb and NESCostumeLoader,
// restricted to Maniac Mansion. The NES costume format is much simpler than
// the classic SCUMM one: an actor is a flat list of 8x8 sprites rather than a
// hierarchy of limbs, and all of them animate as one unit. That is why only
// costume slot 0 is ever used.
//
// Actors are composited into the framebuffer in software rather than handed to
// the VDP's sprite hardware. That is not for want of trying: SCUMM occludes
// actors against a per-tile z-plane -- walking behind the staircase, a
// doorframe, the bushes -- and hardware sprites have no way to express a mask
// like that. The cursor is the one thing that does go on OAM, because it is
// always on top and needs no masking.
//
// The lookup chain, from ScummVM's comment on NESCostumeLoader::loadCostume:
//
//   costume id -> v1MMNESLookup[] -> desc -> lens & offs -> data -> gfx & pal
//

#include <string.h>

#include "gfx.h"
#include "lp_res.h"
#include "mm.h"
#include "vm/vars.h"

// Costume resource numbers for each of the two sprite sets, from
// v1MMNEScostTables[] in ScummVM's gfx.cpp:  desc lens offs data gfx pal
static const uint8_t cost_tables[2][6] = {
	{ 25, 27, 29, 31, 33, 35 },
	{ 26, 28, 30, 32, 34, 36 }
};

// costume id -> index into the sprite descriptor table.
static const uint8_t v1_mm_nes_lookup[25] = {
	0x00, 0x03, 0x01, 0x06, 0x08,
	0x02, 0x00, 0x07, 0x0C, 0x04,
	0x09, 0x0A, 0x12, 0x0B, 0x14,
	0x0D, 0x11, 0x0F, 0x0E, 0x10,
	0x17, 0x00, 0x01, 0x05, 0x16
};

// The palette actors use when the room lights are off. Note it differs from
// the background's dark palette -- 0x2D,0x1D,0x2D,0x3D rather than
// 0x2D,0x1D,0x3D,0x20 -- which is easy to miss and produces subtly wrong
// colours rather than an obvious failure.
static const uint8_t dark_sprite_palette[16] = {
	0x2D, 0x1D, 0x2D, 0x3D,
	0x2D, 0x1D, 0x2D, 0x3D,
	0x2D, 0x1D, 0x2D, 0x3D,
	0x2D, 0x1D, 0x2D, 0x3D
};

// Lights bit meaning "actors use their own palette" (LIGHTMODE_actor_use_base_palette).
#define LIGHTMODE_ACTOR_USE_BASE_PALETTE 1

// Every actor animation is 0x17 frames.
#define NES_NUM_ANIM 0x17

struct mm_costume_set {
	const uint8_t *desc;
	const uint8_t *lens;
	const uint8_t *offs;
	const uint8_t *data;
	const uint8_t *pat;      // sprite pattern table, pre-decoded in ROM
	uint8_t palette[16];     // NES colour indices for the sprite sub-palettes
	int loaded;
};

static struct mm_costume_set costume_set;

//
// Select one of the two costume sets.
//
// On the original this decoded a 4 KB pattern table; here the tables were
// expanded at build time, so switching sets is five pointer assignments and a
// 16-byte palette copy. o2_switchCostumeSet calls this mid-cutscene, so it
// wants to be cheap.
//
void mm_load_costume_set(int set)
{
	const uint8_t *res;
	int i;

	set &= 1;
	mm.costume_set = (uint8_t) set;

	// Each sprite table resource begins with a 2-byte length, as every
	// extracted SCUMM resource does; the payload starts after it.
	res = LP_ResCostume(cost_tables[set][0]);
	costume_set.desc = res ? res + 2 : 0;
	res = LP_ResCostume(cost_tables[set][1]);
	costume_set.lens = res ? res + 2 : 0;
	res = LP_ResCostume(cost_tables[set][2]);
	costume_set.offs = res ? res + 2 : 0;
	res = LP_ResCostume(cost_tables[set][3]);
	costume_set.data = res ? res + 2 : 0;

	costume_set.pat = LP_ResSpriteTiles(set);

	res = LP_ResCostume(cost_tables[set][5]);
	if (res) {
		for (i = 0; i < 16; i++)
			costume_set.palette[i] = res[2 + i];
	}

	costume_set.loaded = costume_set.desc && costume_set.lens &&
	                     costume_set.offs && costume_set.data &&
	                     costume_set.pat;

	if (!costume_set.loaded)
		mm_error("costume set %d incomplete", set);
}

const uint8_t *mm_sprite_palette(void)
{
	if (mm_read_var(MM_VAR_CURRENT_LIGHTS) & LIGHTMODE_ACTOR_USE_BASE_PALETTE)
		return costume_set.palette;
	return dark_sprite_palette;
}

//
// Point an actor's animation at a frame.
//
// Transcribed from NESCostumeLoader::costumeDecodeData. The animation index
// folds the facing in -- four directions per frame -- which is why turning
// around is a costume change rather than a mirror.
//
void mm_costume_decode_data(struct mm_actor *a, int frame)
{
	const uint8_t *base;
	const uint8_t *offsets;
	int anim;

	if (!a)
		return;

	base = LP_ResCostume(a->costume);
	if (!base)
		return;
	offsets = base + 2;

	anim = 4 * frame + mm_new_dir_to_old_dir(a->facing);
	if (anim > NES_NUM_ANIM)
		return;

	a->cost_curpos = 0;
	a->cost_start = 0;
	a->cost_end = offsets[2 * anim + 1];
	a->cost_frame = (uint16_t) anim;
}

//
// Advance one animation step. Returns non-zero if the frame changed.
//
int mm_costume_increase_anim(struct mm_actor *a)
{
	uint16_t old;

	if (!a || a->cost_curpos == 0xFFFF)
		return 0;

	old = a->cost_curpos++;
	if (a->cost_curpos >= a->cost_end)
		a->cost_curpos = a->cost_start;

	return a->cost_curpos != old;
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

#define REV_BIT_MASK(x) (0x80 >> (x))

//
// Draw one actor.
//
// Sprites are walked backwards through the list, which is how the original
// gets its layering: earlier entries are drawn last and so end up on top.
//
// Each sprite is three bytes:
//   [0] bit 7 = horizontal mirror, bits 6-0 = signed Y offset
//   [1] tile index into the sprite pattern table
//   [2] bits 1-0 = sub-palette, bits 7-2 = signed X offset
//
MM_HOT void mm_draw_actor(struct mm_actor *a, uint8_t *framebuffer, int pitch,
                   const uint8_t *zmask)
{
	const uint8_t *sprdata;
	int anim, frame_num, frame, offset, num_sprites, spr;
	int actor_x, actor_y;
	int flipped;
	int clipped;

	if (!a || !costume_set.loaded)
		return;
	if (a->cost_curpos == 0xFFFF)
		return;
	if (!mm_actor_in_current_room(a) || !a->visible)
		return;
	if (a->costume >= 25)
		return;

	{
		const uint8_t *base = LP_ResCostume(a->costume);
		const uint8_t *offsets;

		if (!base)
			return;
		offsets = base + 2;

		anim = a->cost_frame;
		frame_num = a->cost_curpos;
		frame = offsets[offsets[2 * anim] + frame_num];
	}

	offset = MM_LE16(costume_set.desc + v1_mm_nes_lookup[a->costume] * 2);
	num_sprites = costume_set.lens[offset + frame] + 1;

	// The data pointer starts past the end of the sprite list and walks
	// backwards; see the layering note above.
	sprdata = costume_set.data +
	          MM_LE16(costume_set.offs + 2 * (offset + frame)) +
	          num_sprites * 3;

	// Positions are script units; the renderer is where they scale up.
	actor_x = a->x * 8;
	actor_y = (a->y - a->elevation) * 2;
	actor_x -= mm_camera_x();

	//
	// And then the same centring the scenery gets.
	//
	// A room narrower than the screen is padded out and centred: mm_draw_
	// room() offsets every strip it blits by mm_gfx.start_strip, which is two
	// for the twenty-eight-strip rooms this game is mostly built from. Actor
	// positions are in room space exactly as the scenery's are, so they need
	// the identical shift, and without it every actor in every narrow room
	// stood sixteen pixels left of the world it was standing in.
	//
	// Sixteen pixels is just over a kid's width, which is why this survived a
	// whole playthrough: on an open floor it is invisible -- the actor is
	// merely somewhere slightly different on a wide expanse of the same
	// floor -- and it only becomes unmistakable against something narrow and
	// vertical that the actor is supposed to line up with. A ladder, or a
	// staircase.
	//
	// The engine already knew about the border at the other end of the same
	// journey: mm_update_virtual_mouse() takes it off every click, with a
	// comment saying so, because the click path could not work at all
	// without it. This is the same correction on the way out.
	//
	// It also fixes the z-plane, for free and less visibly. The mask is
	// indexed by *screen* strip -- mm_draw_room() fills it as it blits -- so
	// an actor drawn two strips out was being occluded by the scenery two
	// strips away from the scenery it was actually behind.
	//
	actor_x += mm_gfx.start_strip * 8;

	// Facing right shifts the sprite eight pixels left. NES-specific, and
	// without it every right-facing actor stands half a tile off.
	if (a->facing == 90)
		actor_x -= 8;

	flipped = (mm_new_dir_to_old_dir(a->facing) == 1);

	//
	// Whether the room's z-plane applies to this actor at all.
	//
	// It is not a property of the room, it is a property of the box the
	// actor is standing in -- ScummVM's Actor::prepareDrawActorCostume()
	// sets the costume renderer's _zbuf from getMaskFromBox(_walkbox), and
	// NESCostumeRenderer::drawLimb() then consults the mask only when
	// _zbuf is non-zero. The other two terms of that expression are dead
	// here: _forceClip is only ever written by the v5/v6/v8 opcodes and by
	// AKOS, and the kObjectClassNeverClip test cannot fire because v2's
	// readGlobalObjects() reads owner and state only and never fills
	// _classData at all. So the walkbox is the whole rule.
	//
	// Applying the mask unconditionally, as this did, is right only where
	// the two happen to agree. Room 44's fence is box 2 (mask 1) while the
	// driveway beside it is boxes 0 and 1 (mask 0), and room 1's porch
	// railing is boxes 3 and 7 against a lawn of unmasked boxes -- so a kid
	// standing on the near side of either was drawn behind scenery he
	// should have been in front of.
	//
	// The value is a z-plane index that ScummVM clamps to _numZBuffer - 1,
	// and _numZBuffer is 2 for every game up to v3, so it is only ever 0
	// or 1. There is one plane; this is a flag.
	//
	clipped = mm_get_box_mask(a->walkbox) != 0;

	for (spr = 0; spr < num_sprites; spr++) {
		const uint8_t *pat;
		uint8_t mask, tile, sprpal;
		int8_t y, x;
		int ty;

		sprdata -= 3;

		mask = (sprdata[0] & 0x80) ? 0x01 : 0x80;
		// Sign-extend a 7-bit field by shifting it up and back down.
		y = (int8_t) (sprdata[0] << 1);
		y = (int8_t) (y >> 1);

		tile = sprdata[1];

		sprpal = (uint8_t) ((sprdata[2] & 0x03) << 2);
		x = (int8_t) sprdata[2];
		x = (int8_t) (x >> 2);

		if (flipped) {
			mask = (mask == 0x80) ? 0x01 : 0x80;
			x = (int8_t) -x;
		}

		if (actor_x + x < 0 || actor_x + x + 8 >= MM_SCREEN_W)
			continue;
		if (actor_y + y < 0 || actor_y + y + 8 >= MM_ROOM_H)
			continue;

		pat = costume_set.pat + tile * 16;

		for (ty = 0; ty < 8; ty++) {
			uint8_t c1 = pat[ty];
			uint8_t c2 = pat[ty + 8];
			int tx;

			for (tx = 0; tx < 8; tx++) {
				int c = ((c1 & mask) ? 1 : 0) |
				        ((c2 & mask) ? 2 : 0) | sprpal;
				int mx, my;

				if (mask == 0x01) {
					c1 = (uint8_t) (c1 >> 1);
					c2 = (uint8_t) (c2 >> 1);
				} else {
					c1 = (uint8_t) (c1 << 1);
					c2 = (uint8_t) (c2 << 1);
				}

				// Colour 0 of each sub-palette is transparent.
				if (!(c & 3))
					continue;

				mx = actor_x + x + tx;
				my = actor_y + y + ty;

				// Skip where scenery is in front of the actor --
				// but only if this actor's box says the z-plane
				// applies to it at all. See `clipped` above.
				if (clipped && zmask &&
				    (zmask[my * MM_NUM_STRIPS + mx / 8] &
				     REV_BIT_MASK(mx & 7)))
					continue;

				framebuffer[(MM_ROOM_TOP + my) * pitch + mx] =
				    (uint8_t) (MM_SLOT_SPR_BASE + c);
			}
		}
	}
}

//
// Draw everyone in the room, back to front, from ScummEngine::processActors.
//
// Actor number is not the order. Whoever is further down the screen is nearer
// the camera and has to be drawn last, so the list is sorted by y first --
// without which the lower-numbered actor always wins an overlap, whatever the
// two are actually standing on. Dr Fred is actor 9 and Sandy is 23, so he
// could never pass in front of her.
//
// The sort is ScummVM's, quirks intact, and its comment is worth repeating:
// this is what the original engine did, several games depend on the exact
// order it produces for equal keys, and it has caused bugs every time somebody
// has tidied it. It is a double loop over twenty-five actors once a frame;
// there is nothing here worth optimising.
//
// The `- layer * 2000` term of the original is dropped rather than
// transcribed: _layer is only ever written by the v6-and-later actor opcodes,
// so it is zero for every actor in this game and the term is zero with it.
//
void mm_draw_actors(uint8_t *framebuffer, int pitch, const uint8_t *zmask)
{
	struct mm_actor *sorted[MM_NUM_ACTORS];
	int n = 0, i, j;

	for (i = 1; i < MM_NUM_ACTORS; i++)
		if (mm_actor_in_current_room(&mm.actors[i]))
			sorted[n++] = &mm.actors[i];

	if (!n)
		return;

	for (j = 0; j < n; j++) {
		for (i = 0; i < n; i++) {
			if (sorted[j]->y < sorted[i]->y) {
				struct mm_actor *t = sorted[i];

				sorted[i] = sorted[j];
				sorted[j] = t;
			}
		}
	}

	for (i = 0; i < n; i++)
		mm_draw_actor(sorted[i], framebuffer, pitch, zmask);
}
