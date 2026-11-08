//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Screen composition.
//
// The room is painted a strip at a time into a byte-per-pixel framebuffer of
// palette slots. Dirty-strip tracking and the banded blit arrive in M6; this
// paints the whole room area, which is correct but wasteful and is the right
// order to do it in -- an optimisation that renders the wrong pixels faster is
// worth nothing.
//

#include <string.h>

#include "gfx.h"
#include "mm.h"
#include "vm/vars.h"

// Compiles to nothing outside a PROFILE=1 cartridge build; the host defines
// no LP_PROFILE, so the desktop harness and its goldens never see it.
#include "lp_profile.h"

// ---------------------------------------------------------------------------
// Camera
//
// Transcribed from ScummVM's camera.cpp. Two coordinate spaces are in play at
// once and mixing them is the whole difficulty:
//
//   camera_cur_x, camera_dest_x, VAR_CAMERA_MIN_X, VAR_CAMERA_MAX_X   pixels
//   VAR_CAMERA_POS_X                                                  script
//
// VAR_CAMERA_POS_X is published as camera_cur_x >> 3 once per frame, and it is
// the one scripts poll -- the intro waits for it to reach 45, which is 360
// pixels. Publishing pixels there instead satisfies the comparison on the
// first frame and the intro's pan never happens.
//
// Narrow rooms are centred rather than scrolled: the room is padded out to the
// full screen width in mm_start_scene(), and mm_gfx.start_strip records the
// offset.
// ---------------------------------------------------------------------------

// Where the actor has to get to, in strips from the left edge of the view,
// before the camera starts following. The NES values, which are tighter than
// every other platform's.
#define MM_CAMERA_LEFT_TRIGGER  6
#define MM_CAMERA_RIGHT_TRIGGER 21

// ScummVM's kNormalCameraMode / kFollowActorCameraMode / kPanningCameraMode.
enum {
	MM_CAMERA_NORMAL = 1,
	MM_CAMERA_FOLLOW = 2,
	MM_CAMERA_PAN    = 3
};

//
// The width the camera reasons about, from ScummEngine::setupRoomSubBlocks.
//
// NES rooms are 28 tiles wide where the screen is 32, and a room narrower than
// the screen makes cameraMoved's two clamps contradict each other: with a
// 224-pixel room, 128 is below the lower bound *and* above the upper one, so
// the camera lands on 128 one frame and 96 the next and never settles. VAR[2]
// is published from it once a frame, so it alternates 16, 12, 16, 12 forever
// -- and script 14, which opens the garage door, waits for two consecutive
// frames of the same value before it does anything. It waits for good.
//
// ScummVM widens a narrow NES room to a full screen for this reason, with the
// comment that the right edge renders garbage it never shows. Here it never
// renders at all: mm_draw_room blacks out any strip outside mm_gfx.width, and
// mm_gfx.start_strip centres what is left. So the wider number belongs to the
// camera alone and mm_gfx.width stays the number of strips that exist.
//
static int camera_room_width(void)
{
	int room_w = mm_gfx.width * 8;

	return room_w < MM_SCREEN_W ? MM_SCREEN_W : room_w;
}

//
// Clamp the camera to the room and recompute the visible strip range, from
// ScummEngine::cameraMoved.
//
static void camera_moved(void)
{
	int room_w = camera_room_width();
	int half = MM_SCREEN_W / 2;

	if (mm.camera_cur_x < half)
		mm.camera_cur_x = (int16_t) half;
	else if (mm.camera_cur_x > room_w - half)
		mm.camera_cur_x = (int16_t) (room_w - half);

	mm.screen_start_strip = (int16_t) (mm.camera_cur_x / 8 -
	                                   MM_SCREEN_TILES_W / 2);
}

//
// Advance the camera one frame, from ScummEngine::moveCamera.
//
// The two early returns matter: a camera outside the room's scroll limits
// walks back one strip per frame and does nothing else that frame, which is
// how the view eases back after a room change rather than snapping.
//
void mm_update_camera(void)
{
	int lo = mm_read_var(MM_VAR_CAMERA_MIN_X);
	int hi = mm_read_var(MM_VAR_CAMERA_MAX_X);
	struct mm_actor *a = 0;

	mm.camera_cur_x &= (int16_t) ~7;

	if (mm.camera_cur_x < lo) {
		mm.camera_cur_x = (int16_t) (mm.camera_cur_x + 8);
		camera_moved();
		return;
	}

	if (mm.camera_cur_x > hi) {
		mm.camera_cur_x = (int16_t) (mm.camera_cur_x - 8);
		camera_moved();
		return;
	}

	if (mm.camera_mode == MM_CAMERA_FOLLOW) {
		int t;

		a = &mm.actors[mm.camera_follows];
		t = (a->x * 8) / 8 - mm.screen_start_strip;
		if (t < MM_CAMERA_LEFT_TRIGGER || t > MM_CAMERA_RIGHT_TRIGGER)
			mm.camera_moving_to_actor = 1;
	}

	if (mm.camera_moving_to_actor) {
		a = &mm.actors[mm.camera_follows];
		mm.camera_dest_x = (int16_t) (a->x * 8);
	}

	if (mm.camera_dest_x < lo)
		mm.camera_dest_x = (int16_t) lo;
	if (mm.camera_dest_x > hi)
		mm.camera_dest_x = (int16_t) hi;

	if (mm.camera_cur_x < mm.camera_dest_x)
		mm.camera_cur_x = (int16_t) (mm.camera_cur_x + 8);
	if (mm.camera_cur_x > mm.camera_dest_x)
		mm.camera_cur_x = (int16_t) (mm.camera_cur_x - 8);

	if (mm.camera_moving_to_actor && a &&
	    (mm.camera_cur_x / 8) == ((a->x * 8) / 8))
		mm.camera_moving_to_actor = 0;

	camera_moved();
}

//
// Publish the camera to the variable scripts poll, from
// scummLoop_updateScummVars. Script units, hence the shift.
//
void mm_publish_camera(void)
{
	mm_write_var(MM_VAR_CAMERA_POS_X, mm.camera_cur_x >> 3);
}

//
// Jump the camera, from ScummEngine::setCameraAt.
//
void mm_set_camera_at(int pos_x)
{
	int lo = mm_read_var(MM_VAR_CAMERA_MIN_X);
	int hi = mm_read_var(MM_VAR_CAMERA_MAX_X);
	int half = MM_SCREEN_W / 2;
	int delta = pos_x - mm.camera_cur_x;

	if (delta < 0)
		delta = -delta;

	if (mm.camera_mode != MM_CAMERA_FOLLOW || delta > half)
		mm.camera_cur_x = (int16_t) pos_x;

	mm.camera_dest_x = (int16_t) pos_x;

	if (mm.camera_cur_x < lo)
		mm.camera_cur_x = (int16_t) lo;
	if (mm.camera_cur_x > hi)
		mm.camera_cur_x = (int16_t) hi;
}

//
// setCameraAtEx: the opcode form, which drops out of follow mode.
//
void mm_set_camera_at_ex(int pos_x)
{
	mm.camera_mode = MM_CAMERA_NORMAL;
	mm.camera_cur_x = (int16_t) pos_x;
	mm_set_camera_at(pos_x);
	mm.camera_moving_to_actor = 0;
}

void mm_pan_camera_to(int pos_x)
{
	mm.camera_dest_x = (int16_t) pos_x;
	mm.camera_mode = MM_CAMERA_PAN;
	mm.camera_moving_to_actor = 0;
}

//
// Follow an actor, from ScummEngine::setCameraFollows.
//
void mm_set_camera_follows(struct mm_actor *a)
{
	int t;

	mm.camera_mode = MM_CAMERA_FOLLOW;
	mm.camera_follows = a->number;

	if (!mm_actor_in_current_room(a)) {
		mm_start_scene(a->room);
		mm.camera_mode = MM_CAMERA_FOLLOW;
		mm.camera_cur_x = (int16_t) (a->x * 8);
		mm_set_camera_at(a->x * 8);
	}

	t = (a->x * 8) / 8 - mm.screen_start_strip;
	if (t < MM_CAMERA_LEFT_TRIGGER || t > MM_CAMERA_RIGHT_TRIGGER)
		mm_set_camera_at(a->x * 8);

	// runInventoryScriptEx: redraw the inventory and recompose the sentence
	// line. The inventory half needs nothing here -- it is painted from the
	// live list every frame -- but the sentence is latched, and this is the
	// path that refreshes it after a room change. Without it the line still
	// names an object from the room just left.
	mm_draw_sentence();
}

//
// actorFollowCamera: the opcode form.
//
void mm_actor_follow_camera(struct mm_actor *a)
{
	if (!a)
		return;

	mm_set_camera_follows(a);
	mm.camera_moving_to_actor = 0;
}

//
// Where the visible window starts, in pixels. This is ScummVM's
// _virtscr[kMainVirtScreen].xstart -- the strip index times eight, not the
// camera centre, so it is already the left edge and needs no further
// adjustment by the renderer.
//
int mm_camera_x(void)
{
	int room_w = camera_room_width();

	if (room_w <= MM_SCREEN_W)
		return 0;

	return mm.screen_start_strip * 8;
}

//
// The z-plane: one bit per pixel, set where scenery is in front of actors.
//
// Built in two passes, exactly as the original does. mm_gfx_draw_strip writes
// the union of both bitplanes -- which pixels of the background are opaque --
// and mm_gfx_draw_strip_mask then ANDs in whether that tile is flagged as
// foreground. What survives is "an opaque pixel of a tile that occludes",
// which is precisely what an actor has to test before writing.
//
static uint8_t zmask[MM_ROOM_H * MM_NUM_STRIPS] __attribute__((aligned(4)));

const uint8_t *mm_zmask(void)
{
	return zmask;
}

//
// Where the flashlight is showing, from ScummEngine_v5::drawFlashlight.
//
// Returns 0 when there is nothing to show, and otherwise fills in a rectangle
// in screen coordinates. Two things about it are Maniac-specific and neither is
// guessable from the general case:
//
// - **It follows the mouse, not the ego.** ScummVM branches on GID_ZAK and
//   GID_MANIAC to take the cursor position, and every other game in the family
//   takes the actor's. Pointing the light is something the player does.
// - **It moves in eight-pixel steps horizontally and two vertically**, because
//   the original masks the room coordinate rather than the screen one -- so
//   which eight-pixel boundary it snaps to depends on where the camera is, and
//   the mask has to happen on the room side of the conversion to match.
//
// The `- mm_camera_x()` at the end undoes the `+ mm_camera_x()` at the start.
// That looks like a cancellation worth removing and is not: the mask in between
// is what makes the two different, and dropping either one puts the light up to
// seven pixels from where the original puts it.
//
static int flashlight_rect(int *out_x, int *out_y, int *out_w, int *out_h)
{
	int x, y, w, h;

	if (!mm_is_flashlight_on())
		return 0;

	if (mm.flashlight_x_strips == 0 || mm.flashlight_y_strips == 0)
		return 0;

	w = mm.flashlight_x_strips * MM_STRIP_W;
	h = mm.flashlight_y_strips * MM_STRIP_W;

	x = mm_cursor_x() + mm_camera_x();
	y = mm_cursor_y() - MM_ROOM_TOP;
	x &= ~7;
	y &= ~1;

	x = x - w / 2 - mm_camera_x();
	y = y - h / 2;

	// Clipped rather than allowed off the edge, so the lit area shrinks
	// against a wall instead of sliding past it.
	if (x < 0)
		x = 0;
	else if (x + w > MM_SCREEN_W)
		x = MM_SCREEN_W - w;
	if (y < 0)
		y = 0;
	else if (y + h > MM_ROOM_H)
		y = MM_ROOM_H - h;

	*out_x = x;
	*out_y = y;
	*out_w = w;
	*out_h = h;
	return 1;
}

//
// Black out everything the flashlight is not showing.
//
// With the room lights off the original draws the room into the *back* buffer
// and clears the front one -- `Gdi::drawBitmap` picks `clear8Col` over
// `copy8Col` on exactly that test -- so a dark room is solid NES black and the
// only thing that ever copies any of it forward is drawFlashlight. What the
// light reveals is the room drawn in the four-colour murk, not the room drawn
// properly: "MM NES does not paint the background when lit with a flashlight"
// is the comment in `drawStripNES`, and the dark palette is selected there
// whether the flashlight is on or not.
//
// So both halves are the same operation here. Draw the room as usual, which is
// what builds the z-plane, and then black everything outside the lit rectangle
// -- all of it when there is no rectangle.
//
static void apply_darkness(uint8_t *framebuffer, int pitch)
{
	const uint8_t black = MM_SLOT_NES_BASE + MM_NES_BLACK;
	int fx, fy, fw, fh, y;

	if (!flashlight_rect(&fx, &fy, &fw, &fh)) {
		for (y = 0; y < MM_ROOM_H; y++)
			memset(framebuffer + (MM_ROOM_TOP + y) * pitch, black,
			       MM_SCREEN_W);
		return;
	}

	for (y = 0; y < MM_ROOM_H; y++) {
		uint8_t *row = framebuffer + (MM_ROOM_TOP + y) * pitch;

		if (y < fy || y >= fy + fh) {
			memset(row, black, MM_SCREEN_W);
			continue;
		}

		if (fx > 0)
			memset(row, black, (size_t) fx);
		if (fx + fw < MM_SCREEN_W)
			memset(row + fx + fw, black,
			       (size_t) (MM_SCREEN_W - fx - fw));
	}
}

//
// The composed room, cached.
//
// Hardware profiling put the per-frame strip decode at ~37 ms -- the
// largest slice of the frame once the interface band learned to skip --
// and its inputs change rarely: the object nametable a handful of times a
// minute (mm.room_image_gen counts exactly those writes), the camera only
// while it scrolls. A frame whose inputs match the cache is a 41 KB copy
// instead of a decode, and the z-plane rides along because it was built
// from the same inputs. Darkness is deliberately NOT cached: the
// flashlight follows the cursor, so apply_darkness runs over the restored
// pixels every frame exactly as it ran over the composed ones.
//
// The wipe build keeps the plain path -- a half-revealed room is exactly
// the state a cache must never capture.
//
#ifndef MM_ROOM_WIPE
// Aligned for MM_COPY_RAM, which moves halfwords.
static uint8_t room_cache[MM_ROOM_H * MM_SCREEN_W] __attribute__((aligned(4)));
static uint8_t zmask_cache[MM_ROOM_H * MM_NUM_STRIPS] __attribute__((aligned(4)));
static int16_t room_cache_strip = -1;
static uint8_t room_cache_gen;
#endif

MM_HOT void mm_draw_room(uint8_t *framebuffer, int pitch)
{
	int camera = mm_camera_x();
	int first_strip = camera / MM_STRIP_W;
	int strip;

	if (!mm.room_ptr || !mm_gfx.pat) {
		// No room loaded: NES black, which is palette index 0x1D and so
		// lives in the absolute-colour range rather than a room slot.
		int y;

		memset(zmask, 0, sizeof zmask);
#ifndef MM_ROOM_WIPE
		room_cache_strip = -1;
#endif
		for (y = 0; y < MM_ROOM_H; y++)
			memset(framebuffer + (MM_ROOM_TOP + y) * pitch,
			       MM_SLOT_NES_BASE + MM_NES_BLACK, MM_SCREEN_W);
		return;
	}

#ifndef MM_ROOM_WIPE
	if (first_strip == room_cache_strip &&
	    mm.room_image_gen == room_cache_gen) {
		if (pitch == MM_SCREEN_W) {
			MM_COPY_RAM(framebuffer + MM_ROOM_TOP * pitch,
			            room_cache, sizeof room_cache);
		} else {
			int y;

			for (y = 0; y < MM_ROOM_H; y++)
				memcpy(framebuffer + (MM_ROOM_TOP + y) * pitch,
				       room_cache + y * MM_SCREEN_W,
				       MM_SCREEN_W);
		}
		MM_COPY_RAM(zmask, zmask_cache, sizeof zmask);

		if (!mm_is_light_on())
			apply_darkness(framebuffer, pitch);
		return;
	}
#endif

	memset(zmask, 0, sizeof zmask);

	for (strip = 0; strip < MM_NUM_STRIPS; strip++) {
		int src_strip = first_strip + strip - mm_gfx.start_strip;
		uint8_t *dst = framebuffer + MM_ROOM_TOP * pitch +
		               strip * MM_STRIP_W;

		if (src_strip < 0 || src_strip >= mm_gfx.width
#ifdef MM_ROOM_WIPE
		    || strip >= mm.room_reveal
#endif
		   ) {
			// Outside a narrow room, or not yet swept in. The
			// original leaves whatever was there; black is the
			// honest choice here.
			int y;

			for (y = 0; y < MM_ROOM_H; y++)
				memset(dst + y * pitch,
				       MM_SLOT_NES_BASE + MM_NES_BLACK,
				       MM_STRIP_W);
			continue;
		}

		mm_gfx_draw_strip(dst, pitch, src_strip, 0, MM_ROOM_H,
		                  zmask + strip, MM_NUM_STRIPS, 0);
		mm_gfx_draw_strip_mask(zmask + strip, MM_NUM_STRIPS,
		                       src_strip, 0, MM_ROOM_H, 0);
	}

#ifndef MM_ROOM_WIPE
	// Keep what was just composed, before darkness touches it.
	if (pitch == MM_SCREEN_W) {
		MM_COPY_RAM(room_cache, framebuffer + MM_ROOM_TOP * pitch,
		            sizeof room_cache);
	} else {
		int y;

		for (y = 0; y < MM_ROOM_H; y++)
			memcpy(room_cache + y * MM_SCREEN_W,
			       framebuffer + (MM_ROOM_TOP + y) * pitch,
			       MM_SCREEN_W);
	}
	MM_COPY_RAM(zmask_cache, zmask, sizeof zmask);
	room_cache_strip = (int16_t) first_strip;
	room_cache_gen = mm.room_image_gen;
#endif

	// The z-plane is built from the room whether it is visible or not, so
	// this comes last and leaves it alone: scenery still occludes actors in
	// the dark, which is what the original does and what the game's own
	// walkboxes assume.
	if (!mm_is_light_on())
		apply_darkness(framebuffer, pitch);
}

//
// Compose one complete frame: background, then actors on top of it.
//
// Text and the verb interface join this in M4. The cursor deliberately does
// not -- it lives on a hardware sprite, so it never touches the framebuffer.
//
void mm_draw_screen(uint8_t *framebuffer, int pitch)
{
	// Objects overwrite the nametable rather than compositing over it, so
	// they have to be applied before the room is painted.
	LP_PROF_ENTER(LP_PHASE_ROOM);
	mm_update_room_objects();
	mm_draw_room(framebuffer, pitch);
	LP_PROF_LEAVE(LP_PHASE_ROOM);

	LP_PROF_ENTER(LP_PHASE_ACTORS);
	mm_draw_actors(framebuffer, pitch, zmask);
	LP_PROF_LEAVE(LP_PHASE_ACTORS);

	LP_PROF_ENTER(LP_PHASE_TEXT);
	mm_draw_message(framebuffer, pitch);
	LP_PROF_LEAVE(LP_PHASE_TEXT);

	LP_PROF_ENTER(LP_PHASE_UI);
	mm_draw_verbs(framebuffer, pitch);
	LP_PROF_LEAVE(LP_PHASE_UI);
}
