// This program is free software; you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation; either version 2 of the License, or (at your option)
// any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.

//
// The LOOPY CAM: an instant camera in Jeff's pocket and a viewfinder over the
// frozen game, ending at the Loopy's sticker printer.
//
// The item is synthetic -- object 700 exists in no ROM table -- so everything
// the data would normally provide is provided here instead: the name, the
// preposition, the response to READ and USE. The camera mode itself follows
// the room wipe's precedent for stopping the world (mm_step_frame returns
// early while it is active) and the profile overlay's for drawing on top of
// it. See NES-CHANGES.md for the player-facing description.
//
// Everything here is view state, deliberately outside the save format and the
// replay state hash: the mode cannot survive a save because the save gestures
// are unreachable while it is active, and the seed writes only tables that
// have been saved since version 1 (owner, state, the inventory list).
//

#include <string.h>

#include "gfx.h"
#include "loopycam.h"
#include "lp_print.h"
#include "mm.h"
#include "vm/vars.h"

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

enum {
	CAM_OFF = 0,
	CAM_AIM,          // reticle up, input claimed, VM frozen
	CAM_PRINT_ARMED   // waiting for the render side to capture the rect
};

//
// Reticle sizes, all 16:15 like the 256x241 print window, so a sticker shows
// what the frame showed. The largest is bounded by the room viewport's 128
// lines, not the screen.
//
static const uint8_t cam_sizes[][2] = {
	{ 32,  30 },
	{ 64,  60 },
	{ 96,  90 },
	{ 128, 120 },
};
#define CAM_NUM_SIZES ((int) (sizeof cam_sizes / sizeof cam_sizes[0]))

static struct {
	uint8_t mode;
	uint8_t size;              // index into cam_sizes
	uint8_t captured;          // cam_capture holds a rect awaiting print
	uint8_t cap_w, cap_h;      // dimensions captured, fixed at capture time
	uint8_t framed;            // the capture contained the Purple Tentacle
	uint8_t mouse_ui;          // which band to draw; see mm_loopycam_set_mouse
	char status[32];           // drawn on the inventory rows while active
	uint16_t prints;           // successful prints since boot, for replays
} cam;

//
// The capture is the reticle rect cut from a clean compose; the print buffer
// is that rect scaled up to the printer's window. Both hold palette-slot
// bytes end to end -- the platform's palette table resolves them to colours,
// exactly as the screen path does, so there is no conversion pass anywhere.
//
static uint8_t cam_capture[128 * 120];
static uint8_t cam_print[LP_PRINT_W * LP_PRINT_H];

int mm_loopycam_active(void)
{
	return cam.mode != CAM_OFF;
}

int mm_loopycam_prints(void)
{
	return cam.prints;
}

//
// Which device the band should speak to. The platform reports it -- the
// cartridge from mouse presence on every poll (one port, so a present mouse
// means no pad), the desktop harness from an environment knob -- and it
// lives in the cam struct so the whole-struct ui_hash repaints the band the
// moment a hot-swap flips it, mid-mode included.
//
void mm_loopycam_set_mouse(int present)
{
	cam.mouse_ui = (uint8_t) !!present;
}

// ---------------------------------------------------------------------------
// The spoken line
// ---------------------------------------------------------------------------

//
// An engine-authored line, published exactly as decode_parse_string() would
// publish it: wrapped into 30-glyph lines, two lines to a page, with the
// escaped control codes the pager and renderer already understand (0xFF 01
// line break, 0xFF 03 page break). The epilogue is decode_parse_string()'s
// own, in its order -- HAVE_MSG is what o2_waitForMessage blocks on and
// CHARCOUNT is what script 131 spins on, so an engine line behaves exactly
// like a scripted one, mouth animation included.
//
void mm_say(int actor, const char *text)
{
	uint8_t *out = mm.message;
	const uint8_t *end = mm.message + MM_MESSAGE_MAX - 4;
	const char *p = text;
	int line_len = 0;
	int page_lines = 1;

	while (*p && out < end) {
		int wlen = 0;

		while (p[wlen] && p[wlen] != ' ')
			wlen++;

		if (line_len && line_len + 1 + wlen > 30) {
			// Break before this word: a second line stays on the
			// page, a third starts the next one.
			*out++ = 0xFF;
			if (page_lines == 2) {
				*out++ = 3;
				page_lines = 1;
			} else {
				*out++ = 1;
				page_lines++;
			}
			line_len = 0;
		} else if (line_len) {
			*out++ = ' ';
			line_len++;
		}

		while (wlen-- && out < end) {
			*out++ = (uint8_t) *p++;
			line_len++;
		}
		while (*p == ' ')
			p++;
	}
	*out = 0;

	mm.message_length = (uint16_t) (out - mm.message);
	mm.keep_text = 0;
	mm_write_var(MM_VAR_HAVE_MSG, 0xFF);
	mm_write_var(MM_VAR_CHARCOUNT, mm.message_length);
	mm_message_set_page(0);

	mm.actor_to_print_for = (uint8_t) actor;
	mm_write_var(MM_VAR_TALK_ACTOR, actor);
	{
		struct mm_actor *a = mm_deref_actor(actor, "cam talk colour");

		mm.message_highlight = a && a->talk_color != 0;
	}
	mm_start_talk_anim(actor);

	mm_debug("say(actor %d): \"%s\"", actor, mm.message);
}

// ---------------------------------------------------------------------------
// The item
// ---------------------------------------------------------------------------

//
// Put a synthetic object in a kid's inventory, by hand. mm_pickup_object()
// is the wrong tool twice over: it derives the code-block offset from the
// current room's table (a synthetic object is in no room's table) and it
// credits the object to the current ego (the cam is Jeff's whoever is
// playing). A zero obcd offset is the synthetic object's signature --
// mm_inventory_address() returns NULL for it, and every downstream path
// treats NULL as "no data", which is exactly right.
//
static void synth_pocket(int obj, int owner)
{
	int i;

	for (i = 0; i < MM_NUM_INVENTORY; i++) {
		if (!mm.inventory[i]) {
			mm.inventory[i] = (uint16_t) obj;
			mm.inventory_obcd[i] = 0;
			break;
		}
	}
	if (i == MM_NUM_INVENTORY)
		return;

	mm_put_owner(obj, owner);
	mm_put_state(obj,
	             MM_OBJ_STATE_INTRINSIC | MM_OBJ_STATE_UNTOUCHABLE);
}

//
// The per-kid READ lines. Jeff knows where it came from, Michael the
// photographer is unimpressed, everyone else got it second-hand -- and every
// kid refuses in the dark, because script 2 refuses every READ in the dark
// and this READ never reaches script 2.
//
static const char *cam_read_line(int ego)
{
	if (ego == 7)   // Jeff
		return "It's an instant camera that prints little stickers. "
		       "My cousin in Japan sent it to me.";
	if (ego == 4)   // Michael
		return "It's a toy camera that isn't very useful for real "
		       "photography... The stickers are kind of cute though.";
	return "It's an instant camera that prints little stickers. "
	       "Jeff got it from someone.";
}

int mm_loopycam_sentence(int verb, int object_a, int object_b)
{
	int object = object_a;

	// Give sticker to Purple Tentacle: the fifth way past the door, and
	// Jeff's. Room 31 only -- the scene walks him out through that room's
	// lab door; caught by his rare room-8 patrol instead, the give falls
	// through to script 3's stock refusal, which reads as him being too
	// busy hunting to be flattered.
	if (verb == 3 && object_a == MM_OBJ_STICKER && object_b == 13 &&
	    mm.current_room == 31) {
		mm_run_script(MM_SCRIPT_STICKER, 0, 0, (const int *) 0);
		mm_reset_sentence();
		mm_draw_sentence();
		return 1;
	}

	if (object != MM_OBJ_LOOPY_CAM)
		return 0;

	if (verb == 12) {   // Read
		int ego = mm_read_var(MM_VAR_EGO);

		if (mm_read_var(MM_VAR_CURRENT_LIGHTS) == 0)
			mm_say(ego, "It's too dark to read.");
		else
			mm_say(ego, cam_read_line(ego));
		mm_reset_sentence();
		mm_draw_sentence();
		return 1;
	}

	if (verb == 11) {   // Use
		mm_loopycam_enter();
		mm_reset_sentence();
		mm_draw_sentence();
		return 1;
	}

	// Every other verb falls through to script 2 and the stock refusals
	// of script 3, exactly as an unscripted ROM object would.
	return 0;
}

// ---------------------------------------------------------------------------
// The camera mode
// ---------------------------------------------------------------------------

static void cam_set_status(const char *text)
{
	unsigned i;

	for (i = 0; i + 1 < sizeof cam.status && text[i]; i++)
		cam.status[i] = text[i];
	cam.status[i] = 0;
}

//
// The cassette check, shared by entry and the shutter. Type 2 is unassigned
// in the BIOS's answer space; anything that is not known-absent and not the
// VHS cassette is allowed to try, and the print call itself is the final
// authority.
//
static int cam_seal_ok(void)
{
	int seal = LP_PrintSealType();

	if (seal == 0) {
		cam_set_status("NO STICKER CARTRIDGE");
		return 0;
	}
	if (seal == 3) {
		cam_set_status("WRONG CARTRIDGE - NEEDS XS-11");
		return 0;
	}
	return 1;
}

//
// Opening the viewfinder stops the game, and stopping the game stops the
// sound driver: mm_step_frame returns as soon as mm_loopycam_active() is
// true, so scripts, actors, timers and mm_sound_frame all stand still until
// the camera is put away (see the comment there).
//
// The synth does not stand still. It is a separate chip at the end of a
// serial wire, and nothing in a frozen driver will ever tell it to stop, so
// whatever note was sounding when the player pressed USE holds for as long as
// they spend composing the shot -- which is unbounded, and a print in the
// middle of it adds seconds more. Hence a release on the way in and a strike
// on the way out. The channel state is untouched, so the music resumes
// mid-phrase and a cue that sustains by design comes back.
//
// This is the arrangement loopy-sopwith arrived at for its own blocking
// sticker print (hiscore.c calls soundoff() before LP_PrintSticker), and the
// reason it belongs here rather than in the platform's print is that the
// silence has to cover the whole modal pause, not just the BIOS call inside
// it. LP_PrintSticker keeps its own LP_SoundEnable(0)/(1) as a second line.
//
void mm_loopycam_enter(void)
{
	cam.mode = CAM_AIM;
	cam.size = 1;
	cam.captured = 0;
	cam.status[0] = 0;
	mm_sound_suspend();
	(void) cam_seal_ok();   // a missing cassette is worth saying up front
}

void mm_loopycam_exit(void)
{
	cam.mode = CAM_OFF;
	cam.captured = 0;
	cam.status[0] = 0;
	mm_sound_resume();
}

void mm_loopycam_zoom(int dir)
{
	if (cam.mode != CAM_AIM)
		return;
	if (dir > 0 && cam.size + 1 < CAM_NUM_SIZES)
		cam.size++;
	if (dir < 0 && cam.size > 0)
		cam.size--;
}

//
// The reticle, centred on the cursor and clamped to the room viewport. The
// cursor is the aim: the ordinary cursor motion -- pad speed policy, mouse,
// boost and all -- keeps running while the mode is active, so aiming needs no
// code of its own here.
//
void mm_loopycam_rect(int *rx, int *ry, int *rw, int *rh)
{
	int w = cam_sizes[cam.size][0];
	int h = cam_sizes[cam.size][1];
	int x = mm_cursor_x() - w / 2;
	int y = mm_cursor_y() - h / 2;

	if (x < 0)
		x = 0;
	if (x > MM_SCREEN_W - w)
		x = MM_SCREEN_W - w;
	if (y < MM_ROOM_TOP)
		y = MM_ROOM_TOP;
	if (y > MM_ROOM_TOP + MM_ROOM_H - h)
		y = MM_ROOM_TOP + MM_ROOM_H - h;

	*rx = x;
	*ry = y;
	*rw = w;
	*rh = h;
}

void mm_loopycam_print_request(void)
{
	if (cam.mode != CAM_AIM)
		return;
	if (!cam_seal_ok())
		return;

	// Arm rather than print: the render side captures the rect from the
	// next clean compose, and the print itself runs on the step after --
	// which guarantees the "PRINTING..." frame below has actually been
	// composed and presented before the BIOS blocks the world for the
	// whole print.
	cam.mode = CAM_PRINT_ARMED;
	cam.captured = 0;
	cam_set_status("PRINTING...");
}

//
// A left click below the room: the two pseudo-verbs, drawn where TURN ON and
// TURN OFF normally sit (168,184 and 168,192 -- script 164's grid). The hit
// boxes follow find_verb_at()'s rule: the name's width in glyphs. The pad
// band draws no buttons, so it takes no clicks either -- unreachable anyway
// without a mouse, but the guard keeps what is clickable and what is drawn
// the same fact.
//
void mm_loopycam_band_click(int x, int y)
{
	if (!cam.mouse_ui)
		return;

	if (y >= MM_VERB_TOP + 24 && y < MM_VERB_TOP + 32 &&
	    x >= 168 && x < 168 + 7 * MM_GLYPH_W)
		mm_loopycam_zoom(1);    // ZOOM IN
	else if (y >= MM_VERB_TOP + 32 && y < MM_VERB_TOP + 40 &&
	         x >= 168 && x < 168 + 8 * MM_GLYPH_W)
		mm_loopycam_zoom(-1);   // ZOOM OUT
}

// ---------------------------------------------------------------------------
// Capture, scale, print
// ---------------------------------------------------------------------------

void mm_loopycam_after_compose(const uint8_t *framebuffer, int pitch)
{
	int x, y, w, h, row;

	if (cam.mode != CAM_PRINT_ARMED || cam.captured)
		return;

	mm_loopycam_rect(&x, &y, &w, &h);
	for (row = 0; row < h; row++)
		memcpy(cam_capture + row * w,
		       framebuffer + (y + row) * pitch + x, (size_t) w);
	cam.cap_w = (uint8_t) w;
	cam.cap_h = (uint8_t) h;

	// Did the frame contain the Purple Tentacle? Judged here, against the
	// rect actually captured, by the same anchor point the replay
	// harness aims clicks at -- so a replay that `move`s to his resolved
	// position and shoots is framing him by construction. The flag is
	// acted on at print time: the sticker of him exists only if the
	// print SUCCEEDS, which on hardware means it cost a real sticker.
	cam.framed = 0;
	{
		const struct mm_actor *t = &mm.actors[13];

		if (mm_actor_in_current_room(t) && t->visible) {
			int ax = (t->x + mm_gfx.start_strip) * 8 -
			         mm_camera_x();
			int ay = (t->y - 8) * 2 + MM_ROOM_TOP;

			if (ax >= x && ax < x + w && ay >= y && ay < y + h)
				cam.framed = 1;
		}
	}

	cam.captured = 1;
}

//
// Nearest-neighbour upscale of the captured rect to the print window, 16.16
// fixed point (LoopyDOOM's loop shape). One-shot per print, so plain code
// rather than MM_HOT: ~62 KB of byte stores is well under a tenth of a second
// even on the console, against a print measured in whole seconds.
//
static void cam_scale_capture(void)
{
	uint32_t xstep = ((uint32_t) cam.cap_w << 16) / LP_PRINT_W;
	uint32_t ystep = ((uint32_t) cam.cap_h << 16) / LP_PRINT_H;
	uint32_t sy = 0;
	int dx, dy;

	for (dy = 0; dy < LP_PRINT_H; dy++) {
		const uint8_t *srow = cam_capture + (sy >> 16) * cam.cap_w;
		uint8_t *drow = cam_print + dy * LP_PRINT_W;
		uint32_t sx = 0;

		for (dx = 0; dx < LP_PRINT_W; dx++) {
			drow[dx] = srow[sx >> 16];
			sx += xstep;
		}
		sy += ystep;
	}
}

static void cam_finish_print(int status)
{
	switch (status) {
	case 0:
		cam.prints++;
		cam_set_status("STICKER PRINTED");
		// A successful print with the Purple Tentacle in frame mints
		// his sticker -- object 701, the item Jeff's route turns on
		// -- into the photographer's pocket, once ever: after the
		// give his owner-of-record is actor 13, and before it the
		// first mint holds the object, so the condition never
		// re-fires. The kid who pressed the shutter gets it,
		// whoever that is; it is Jeff's camera, not Jeff's monopoly.
		if (cam.framed &&
		    mm_get_owner(MM_OBJ_STICKER) == 0 &&
		    mm_where_is_object(MM_OBJ_STICKER) == MM_WIO_NONE) {
			synth_pocket(MM_OBJ_STICKER,
			             mm_read_var(MM_VAR_EGO));
			cam_set_status("GOT A STICKER OF THE TENTACLE");
		}
		break;
	case 2:
		cam_set_status("NO STICKER CARTRIDGE");
		break;
	case 3:
		cam_set_status("PRINT CANCELLED");
		break;
	case 4:
		cam_set_status("STICKER JAM");
		break;
	case 5:
		cam_set_status("PRINTER OVERHEATED");
		break;
	default:
		cam_set_status("PRINT FAILED");
		break;
	}
	cam.mode = CAM_AIM;
	cam.captured = 0;
}

//
// The once-per-step tick, called from the top of mm_step_frame() -- before
// its frozen-VM early return, so it runs in and out of camera mode alike.
//
void mm_loopycam_frame(void)
{
	// The default equipment: the first time Jeff is the ego, the cam is
	// his. Lazily rather than at init, and the difference is not
	// cosmetic: owner, state and the inventory list are all inside the
	// replay state hash, and no existing route ever plays Jeff, so a
	// seed that waits for him moves no golden and stays invisible to the
	// ScummVM trace comparison. It also survives save/load for free --
	// all three tables are saved, so a loaded game either has the cam
	// already or seeds it here on the next Jeff frame.
	if (mm_read_var(MM_VAR_EGO) == 7 &&
	    mm_get_owner(MM_OBJ_LOOPY_CAM) == 0 &&
	    mm_where_is_object(MM_OBJ_LOOPY_CAM) == MM_WIO_NONE)
		synth_pocket(MM_OBJ_LOOPY_CAM, 7);

	if (cam.mode == CAM_PRINT_ARMED && cam.captured) {
		cam_scale_capture();
		cam_finish_print(LP_PrintSticker(cam_print));
	}
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

//
// The reticle outline: one pixel of absolute white over the clean compose.
// Absolute (slot 64 + NES 0x30) because the room's own sub-palettes are
// whatever the room says they are; white is the one colour a viewfinder is
// expected to be, and unlike the status line's colour experiment this is a
// moving one-pixel frame, not a line of text to mistake for scenery.
//
#define CAM_RETICLE_COLOUR (MM_SLOT_NES_BASE + 0x30)

void mm_loopycam_draw_overlay(uint8_t *framebuffer, int pitch)
{
	int x, y, w, h, row;

	if (cam.mode == CAM_OFF)
		return;

	mm_loopycam_rect(&x, &y, &w, &h);
	memset(framebuffer + y * pitch + x, CAM_RETICLE_COLOUR, (size_t) w);
	memset(framebuffer + (y + h - 1) * pitch + x, CAM_RETICLE_COLOUR,
	       (size_t) w);
	for (row = 1; row < h - 1; row++) {
		framebuffer[(y + row) * pitch + x] = CAM_RETICLE_COLOUR;
		framebuffer[(y + row) * pitch + x + w - 1] = CAM_RETICLE_COLOUR;
	}
}

//
// The interface band while the camera is up: instructions where the verbs
// were, the status centred on the inventory rows, and a layout per device --
// one port, so exactly one of the two is ever plugged in. mm_draw_verbs()
// has already cleared the band; everything here is layout, no state.
//
// The mouse band names the two buttons on the left and keeps the clickable
// ZOOM IN / ZOOM OUT labels in TURN ON / TURN OFF's cells, each legend line
// on the same row as the button it sits beside. The pad band has no pointer,
// so nothing is clickable and the labels go: the controls read as two
// columns, R over A and L over B, the two shoulder buttons above the two
// face buttons that pair with them.
//
void mm_loopycam_draw_band(uint8_t *framebuffer, int pitch)
{
	int n, x;

	mm_draw_string(framebuffer, pitch, 16, MM_VERB_TOP,
	               (const uint8_t *) "LOOPY CAM", 1);

	if (cam.mouse_ui) {
		mm_draw_string(framebuffer, pitch, 8, MM_VERB_TOP + 24,
		               (const uint8_t *) "LEFT BTN  PRINT", 0);
		mm_draw_string(framebuffer, pitch, 8, MM_VERB_TOP + 32,
		               (const uint8_t *) "RIGHT BTN EXIT", 0);
		mm_draw_string(framebuffer, pitch, 168, MM_VERB_TOP + 24,
		               (const uint8_t *) "ZOOM IN", 1);
		mm_draw_string(framebuffer, pitch, 168, MM_VERB_TOP + 32,
		               (const uint8_t *) "ZOOM OUT", 1);
	} else {
		mm_draw_string(framebuffer, pitch, 8, MM_VERB_TOP + 16,
		               (const uint8_t *) "MOVE CURSOR TO AIM", 0);
		mm_draw_string(framebuffer, pitch, 8, MM_VERB_TOP + 24,
		               (const uint8_t *) "R ZOOM IN", 0);
		mm_draw_string(framebuffer, pitch, 104, MM_VERB_TOP + 24,
		               (const uint8_t *) "L ZOOM OUT", 0);
		mm_draw_string(framebuffer, pitch, 8, MM_VERB_TOP + 32,
		               (const uint8_t *) "A PRINT", 0);
		mm_draw_string(framebuffer, pitch, 104, MM_VERB_TOP + 32,
		               (const uint8_t *) "B EXIT", 0);
	}

	if (!cam.status[0])
		return;
	n = 0;
	while (cam.status[n])
		n++;
	x = (MM_SCREEN_W - n * MM_GLYPH_W) / 2;
	if (x < 0)
		x = 0;
	mm_draw_string(framebuffer, pitch, x, MM_VERB_TOP + 48,
	               (const uint8_t *) cam.status, 0);
}

//
// The mode's contribution to the band's repaint checksum -- the same FNV-1a
// step as ui_hash_bytes() in verbs.c. Without this the replaced band would
// draw once and never again: none of its inputs are among the things
// ui_hash() reads. The reticle rect is deliberately absent -- the outline is
// redrawn after every compose, not part of the band.
//
uint32_t mm_loopycam_ui_hash(uint32_t h)
{
	const uint8_t *b = (const uint8_t *) &cam;
	unsigned n = sizeof cam;

	while (n--) {
		h ^= *b++;
		h *= 16777619u;
	}
	return h;
}
