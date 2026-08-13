//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Entry point and boot sequence.
//
// M0 milestone build: bring the console up, verify the baked resource archive,
// and prove the 240-line video path by drawing the 64 NES colours from that
// archive. The SCUMM interpreter arrives on top of this.
//

#include <stdint.h>
#include <stdio.h>

#include "loopy.h"
#include "lp_clock.h"
#include "lp_input.h"
#include "lp_platform.h"
#include "lp_res.h"
#include "lp_sound.h"
#include "lp_video.h"
#include "gfx.h"
#include "mm.h"
#include "vm/vars.h"

#ifdef LP_AUTOPILOT
//
// Scripted play, for driving the emulator.
//
// Reaching anything past the title screen under LoopyMSE by synthesising
// keystrokes turned out not to be practical: a held key only reaches the game
// on a fraction of the frames it covers, the fraction varies run to run, and
// every run restarts from power-on -- so the cursor cannot be steered to a
// door handle twenty steps into a route with any confidence. The route through
// the mansion is already written down, though, in the same replays the desktop
// suite runs, and those aim by object number rather than by pixel.
//
// So this build carries one of them. `mmhost --emit-steps` compiles the script
// with the suite's own parser (see host/hp_replay.c) into the table below, and
// the driver runs a step per frame exactly as it does on the desktop. What that
// leaves untested is the pad decode and the cursor, and only those; everything
// past mm_handle_click() is the same code path a player's click takes.
//
// It is a debug build and says so on the serial port. `make AUTOPILOT=<script>`.
//
#include "hp_replay.h"

extern const struct replay_step mm_autopilot_steps[];
extern const int mm_autopilot_num_steps;
extern const char mm_autopilot_name[];
#endif

// Boot checkpoints, readable even if the console hangs before serial is up.
#define BOOT_ENTER   1
#define BOOT_CLOCK   2
#define BOOT_RES     3
#define BOOT_VIDEO   4
#define BOOT_INPUT   5
#define BOOT_RUNNING 6

//
// The engine's unrecoverable stop. Mirrors the CPU fault reporter: a
// saturated backdrop so the failure is visible on hardware with no serial
// cable attached, then halt. The message itself has already been printed by
// whoever called us.
//
void mm_halt(void)
{
	VDP.BACKDROP_A = 0x001F;
	VDP.BACKDROP_B = 0x001F;

	for (;;)
		;
}

//
// Turn a frame's worth of input into engine events.
//
// Both pointers drive the same virtual cursor and the same click dispatch, so
// the engine never learns which one the player used. Whichever moved last owns
// the cursor -- there is no mode to switch.
//
// The gamepad scheme maps twelve verbs onto seven buttons by moving a cursor
// rather than by cycling a highlight, because the verbs are script-created and
// their positions are not known to the engine ahead of time.
//
#define CURSOR_STEP_SLOW 1
#define CURSOR_STEP_FAST 3
#define CURSOR_RAMP_FRAMES 24

//
// Holding R moves the cursor at this speed from the first frame, ramp and all
// skipped.
//
// The ramp is there so a single tap is worth exactly one pixel, which is what
// makes a small object reachable at all; the cost is that crossing the screen
// takes a hundred frames, and at the twenty to thirty frames a second the game
// actually manages in a room that is three or four seconds. R is the way out of
// that trade rather than a change to it: precision stays the default and the
// speed is there when it is wanted.
//
#define CURSOR_STEP_TURBO 6

//
// Mouse motion shaping. Measured on a real XN-110 (probe session 2,
// 2026-08-13): the hardware counts +X right and +Y up, so the screen's
// +Y-down needs the inversion, and the mouse delivers ~145 counts/cm. The
// divisor of 2 makes that ~70 px/cm -- a full screen crossing in under 4 cm
// of mat, the sensitivity of the era's desktop mice. All three stay
// overridable with -D (MOUSEDEFS); a gentler feel is -DMM_MOUSE_DIV=4.
//
#ifndef MM_MOUSE_X_SIGN
#define MM_MOUSE_X_SIGN 1
#endif
#ifndef MM_MOUSE_Y_SIGN
#define MM_MOUSE_Y_SIGN (-1)
#endif
#ifndef MM_MOUSE_DIV
#define MM_MOUSE_DIV 2
#endif

//
// A mouse player has no pad -- the console has one port -- so the pause menu
// needs a pointer route: a left click in the top-right corner of the screen.
// The region is dead space in every room (the status line ends before it), and
// pad players are unaffected because the hotspot is only tested on mouse
// clicks.
//
#define MOUSE_MENU_W 16
#define MOUSE_MENU_H 8

//
// Start's key event, shared by the Start button and the mouse corner hotspot.
// A key event rather than a direct run of script 163, so the game's own
// dispatcher keeps its endgame refusal -- see the comment at the Start branch.
//
static void OpenPauseMenu(void)
{
	mm_write_var(MM_VAR_KEYPRESS, 16);
	mm_run_input_script(MM_CLICK_KEY, 16, 1);
}

static void PollInput(void)
{
	static int held_frames;
	static int mouse_rem_x, mouse_rem_y;
	static int scan_mouse_only;
	uint32_t pad = LP_PadState();
	uint32_t edges = LP_PadEdges();
	uint16_t mouse_edges = 0;
	int x = mm_cursor_x();
	int y = mm_cursor_y();
	int step, moved = 0;

	// The scan mode has to follow the connected device. Measured on
	// hardware (probe session, 2026-08-12): with both scan bits set the
	// mouse delta counters never accumulate at all -- 0 counts against
	// 2706 for the same motion under mouse-only scan -- and the pad
	// registers read noise while a mouse is on the port. Boot arms
	// GAMEPAD|MOUSE (lp_video.c), which is the mode that can *detect* a
	// mouse; the moment one is present, scanning must drop to mouse-only
	// or the cursor stays frozen. One port, so no pad is lost by this.
	if (!!LP_MousePresent() != scan_mouse_only) {
		scan_mouse_only = !!LP_MousePresent();
		bios_vdpMode(scan_mouse_only
		                     ? CONTROL_MODE_MOUSE
		                     : CONTROL_MODE_GAMEPAD | CONTROL_MODE_MOUSE,
		             VIDEO_HEIGHT_240P);
	}

	// Mouse first: it reports relative motion, so a still mouse contributes
	// nothing and the D-pad keeps working. Clicks are dispatched further
	// down, after mm_set_cursor, so a click made mid-motion lands where the
	// cursor is now and not where it was last frame.
	if (LP_MousePresent()) {
		int32_t dx, dy;

		LP_MouseTake(&dx, &dy, &mouse_edges);

		// Sign, then scale with a running remainder, so a slow single
		// count is banked rather than truncated away by the divide.
		mouse_rem_x += MM_MOUSE_X_SIGN * (int) dx;
		mouse_rem_y += MM_MOUSE_Y_SIGN * (int) dy;
		if (mouse_rem_x / MM_MOUSE_DIV || mouse_rem_y / MM_MOUSE_DIV) {
			x += mouse_rem_x / MM_MOUSE_DIV;
			y += mouse_rem_y / MM_MOUSE_DIV;
			mouse_rem_x %= MM_MOUSE_DIV;
			mouse_rem_y %= MM_MOUSE_DIV;
			moved = 1;
		}
	}

	//
	// L is a modifier: L+Left quicksaves, L+Right quickloads.
	//
	// The quickload was asked for on R+Right, and that cannot work: R+Right
	// is the cursor boost, so every fast move to the right would load the
	// game. There is no way to tell the two apart -- they are the same two
	// buttons in the same order. So both halves live on L, which the
	// inventory scroll vacated, and the pair stays symmetric.
	//
	// The direction is swallowed rather than also nudging the cursor, so
	// that L behaves like a modifier and not like a button that happens to
	// coincide with one.
	//
	if (pad & GAMEPAD_BTN_LTRIG) {
		if (edges & GAMEPAD_BTN_LEFT)
			mm_set_status(mm_quick_save() ? "quicksave"
			                              : "quicksave failed");
		if (edges & GAMEPAD_BTN_RIGHT) {
			// Two different failures, and a player needs to be able
			// to tell them apart: nothing saved yet is not the same
			// news as a save that will not read back.
			if (mm_quick_load())
				mm_set_status("quickload");
			else if (!mm_quick_exists())
				mm_set_status("quickload failed - no data");
			else
				mm_set_status("quickload failed");
		}
		held_frames = 0;
	} else if (pad & (GAMEPAD_BTN_UP | GAMEPAD_BTN_DOWN |
	           GAMEPAD_BTN_LEFT | GAMEPAD_BTN_RIGHT)) {
		// Nudge a pixel at a time at first so single taps are precise,
		// then accelerate once the direction is clearly being held --
		// unless R is down, which asks for the top speed immediately
		// and does not wait for the ramp.
		held_frames++;
		if (pad & GAMEPAD_BTN_RTRIG)
			step = CURSOR_STEP_TURBO;
		else
			step = (held_frames > CURSOR_RAMP_FRAMES)
			               ? CURSOR_STEP_FAST : CURSOR_STEP_SLOW;

		if (pad & GAMEPAD_BTN_LEFT)
			x -= step;
		if (pad & GAMEPAD_BTN_RIGHT)
			x += step;
		if (pad & GAMEPAD_BTN_UP)
			y -= step;
		if (pad & GAMEPAD_BTN_DOWN)
			y += step;
		moved = 1;
	} else {
		held_frames = 0;
	}

	if (moved)
		mm_set_cursor(x, y);

	// Mouse clicks, on press edges exactly like the pad's A and B below.
	if (mouse_edges & MOUSE_BTN_LEFT) {
		if (mm_cursor_x() >= MM_SCREEN_W - MOUSE_MENU_W &&
		    mm_cursor_y() < MOUSE_MENU_H)
			OpenPauseMenu();
		else
			mm_handle_click(1);
	}
	if (mouse_edges & MOUSE_BTN_RIGHT) {
		// The same pairing as pad B: the abort only acts during a
		// skippable cutscene, and the click is dropped during one, so
		// the two cannot collide.
		mm_abort_cutscene();
		mm_handle_click(0);
	}

	if (edges & GAMEPAD_BTN_A)
		mm_handle_click(1);
	if (edges & GAMEPAD_BTN_B) {
		// B is the cartridge's own cutscene-exit key -- script 1 writes
		// its code, 64, into VAR_CUTSCENEEXIT_KEY at boot. It does
		// nothing unless a cutscene that marked itself skippable is
		// running, and the secondary click below is dropped during a
		// cutscene anyway, so the two cannot collide.
		mm_abort_cutscene();
		mm_handle_click(0);
	}

	//
	// Inventory scrolling, on C and D. The list moves two at a time because
	// the NES layout shows two rows of two.
	//
	// These were on L and R until R was given the cursor boost above. The
	// two uses of R did not conflict outright -- the scroll fires on the
	// press and the boost lasts as long as the hold -- but they did overlap
	// in practice: crossing the screen with R held meant pressing it, and
	// every press walked the inventory down a row. C and D were doing
	// nothing at all, so the scroll moved rather than the boost.
	//
	if (edges & GAMEPAD_BTN_C) {
		if (mm.inventory_offset >= 2)
			mm.inventory_offset -= 2;
	}
	if (edges & GAMEPAD_BTN_D) {
		if (mm.inventory_offset + 4 <
		    mm_inventory_count(mm_read_var(MM_VAR_EGO)))
			mm.inventory_offset += 2;
	}

	// Start opens the game's own pause/save menu -- as a key event, the way
	// the NES did it, not as a direct run of script 163, which is ScummVM's
	// Alt-F5 shortcut for MANIAC NES. The difference is script 4's guard:
	// key 16 goes through the game's own dispatcher, which refuses during
	// the endgame with "The Meteor has control, and he says, `No saved
	// games!`" -- a message that is in the shipped ROM because this is the
	// only path that ever reached it. Upstream's shortcut skips it.
	if (edges & GAMEPAD_BTN_START)
		OpenPauseMenu();

	mm_update_virtual_mouse();
}

//
// M2: put a real room on the screen.
//
// Loads a room straight out of the archive, decodes its graphics and paints
// it. No virtual machine yet -- this proves the renderer and the display path
// on real hardware, against an image already verified pixel-for-pixel against
// the Python reference on the desktop. If this looks right, anything that
// looks wrong later is the VM's doing, not the decoder's.
//
#define MM_DEMO_ROOM 1   // the mansion exterior

static void ShowRoom(int room)
{
	const uint8_t *ptr = LP_ResRoom(room);
	char line[80];

	if (!ptr) {
		LP_DebugPrint("room not found in archive\r\n");
		return;
	}

	mm.room_ptr = ptr;
	// Actors are only drawn when their room matches this; setting only
	// room_ptr leaves every actor filtered out as "not here".
	mm.current_room = (uint16_t) room;
	mm_write_var(MM_VAR_ROOM, room);

	// Nothing has run a script, so the lights variable is still zero and
	// the renderer would pick the lights-off palette. Turn them on.
	// Room lights on, actors using their own palette, actor colours enabled --
	// the combination the game itself sets (VAR_CURRENT_LIGHTS = 0x0B).
	mm_write_var(MM_VAR_CURRENT_LIGHTS, 1 | 2 | 8);

	mm_gfx_room_changed(ptr);

	snprintf(line, sizeof line, "room %d: %d tiles wide, %s\r\n",
	         room, mm_gfx.width, mm_gfx.has_mask ? "masked" : "no mask");
	LP_DebugPrint(line);

	mm_load_costume_set(0);
	mm.objects_dirty = 1;
	mm.room_reveal = MM_NUM_STRIPS;

	// Stage a few actors so the costume path is exercised on hardware. The
	// scripts place them properly once the verb interface exists (M4); until
	// then this is the same staged scene the desktop harness renders.
	{
		int n;

		for (n = 0; n < 3; n++) {
			struct mm_actor *a = &mm.actors[1 + n];

			a->costume = (uint8_t) (1 + n);
			a->room = (uint8_t) room;
			a->visible = 1;
			a->x = (int16_t) (12 + n * 8);
			a->y = 40;
			a->elevation = 0;
			a->facing = 180;
			mm_costume_decode_data(a, 0);
		}
	}

	// Background sub-palettes into slots 0-15, sprite sub-palettes into
	// 16-31. Both are just NES colour indices resolved through the archive.
	LP_SetNESPalette(mm_gfx_background_palette(), mm_sprite_palette());

	mm_draw_screen(LP_Framebuffer(), MM_SCREEN_W);
}

//
// Draw the NES palette as a grid of swatches: four rows of sixteen, matching
// how the hardware palette is laid out.
//
// This is the M0 exit criterion, and it is deliberately end-to-end rather than
// a hardcoded pattern. Every swatch's colour comes from the archive's own
// table, so a correct screen proves the ROM was found, the archive header
// parsed, a payload pointer resolved into cartridge space, the palette
// uploaded, and the DMA blit and page flip both work. A hardcoded gradient
// would prove only the last two.
//
static void DrawPaletteBars(void)
{
	uint8_t *fb = LP_Framebuffer();
	const int cols = 16;
	const int rows = 4;
	const int cell_w = MM_SCREEN_W / cols;   // 16
	const int cell_h = MM_SCREEN_H / rows;   // 60
	int x, y;

	for (y = 0; y < MM_SCREEN_H; y++) {
		int row = y / cell_h;
		uint8_t *line = fb + (unsigned) y * MM_SCREEN_W;

		for (x = 0; x < MM_SCREEN_W; x++) {
			int col = x / cell_w;
			// Slots 64-127 mirror the NES palette one-for-one.
			line[x] = (uint8_t) (MM_SLOT_NES_BASE +
			                     row * cols + col);
		}
	}
}

int main(void)
{
	LP_TRACE(BOOT_ENTER);

	// Clock first: the debug channel paces itself, and having a running
	// millisecond tick before anything prints keeps that honest.
	LP_TRACE(BOOT_CLOCK);
	LP_ClockInit();

	LP_DebugPrint("\r\nLoopyManiac -- Maniac Mansion (NES) for the Casio Loopy\r\n");

	LP_TRACE(BOOT_RES);
	if (!LP_ResInit()) {
		LP_DebugPrint("mmres FAILED: ");
		LP_DebugPrint(LP_ResError());
		LP_DebugPrint("\r\n");
		// Nothing can run without the game data, so stop here rather
		// than failing in a less obvious place later.
		for (;;)
			;
	}

	{
		char line[96];
		snprintf(line, sizeof line,
		         "mmres OK: %lu bytes, %d rooms, %d scripts, "
		         "%d sounds, %d costumes, globdata 0x%04lX, "
		         "base tiles %d\r\n",
		         (unsigned long) LP_ResSize(), MM_NUM_ROOMS,
		         MM_NUM_SCRIPTS, MM_NUM_SOUNDS, MM_NUM_COSTUMES,
		         (unsigned long) LP_ResGlobalDataSize(),
		         LP_ResBaseTiles());
		LP_DebugPrint(line);
	}

	LP_TRACE(BOOT_VIDEO);
	LP_VideoInit();

	LP_TRACE(BOOT_INPUT);
	LP_InputInit();
	LP_SoundInit();

	//
	// Run the game.
	//
	// The staged-room demo that stood in for this through M2 and M3 is gone:
	// the interpreter now drives everything. The boot script starts the
	// intro, which loads its own rooms, places its own actors and builds its
	// own verbs.
	//
	LP_TRACE(BOOT_RUNNING);
	mm_vm_init();
	mm_init_global_data();
	mm_init_actors();
	mm_reset_verbs();
	mm_sound_init();

	LP_DebugPrint("running boot script...\r\n");
	mm_run_script(1, 0, 0, 0);
	LP_DebugPrint("running.\r\n");

	// The cursor glyph is tile 0xFA of sprite pattern table 0 -- and only
	// of table 0: set 1, the intro's, is empty at that slot. The boot
	// script has already entered room 33 by now, whose entry code switches
	// to set 1, so staging from mm.costume_set here staged sixteen zero
	// bytes and the cursor never existed anywhere. ScummVM has the same
	// asymmetry and dodges it the same way: setBuiltinCursor grabs the
	// glyph once at reset, while set 0 is the loaded set, and caches the
	// pixels.
	LP_CursorInit(LP_ResSpriteTiles(0));

#ifdef LP_AUTOPILOT
	LP_DebugPrint("AUTOPILOT BUILD -- the game is driving itself\r\n");
	mm_replay_load_steps(mm_autopilot_name, mm_autopilot_steps,
	                     mm_autopilot_num_steps);
#endif

	for (;;) {
		PollInput();
		mm_step_frame();

#ifdef LP_AUTOPILOT
		{
			static int announced;

			if (!mm_replay_finished()) {
				// The script drives the cursor, so the virtual
				// mouse has to be republished after it moves --
				// the game hit-tests from that, not from the
				// cursor directly.
				mm_replay_frame((long) LP_FrameCount());
				mm_update_virtual_mouse();
			} else if (!announced) {
				announced = 1;
				// The pad still works, so the run can be picked
				// up by hand from wherever the script left it.
				LP_DebugPrint("autopilot: script finished\r\n");
			}
		}
#endif

		// The palette can change on any frame -- a room change, the
		// lights going out, a costume set swap -- and reloading it is
		// 32 register writes, so there is no benefit to tracking it.
		LP_SetNESPalette(mm_gfx_background_palette(), mm_sprite_palette());

		// Cursor rides the sprite layer, so it is positioned rather than drawn.
		LP_SetCursor(mm_cursor_x(), mm_cursor_y(), mm.user_put);

		mm_draw_screen(LP_Framebuffer(), MM_SCREEN_W);
		LP_Present();

		// Frame-rate report, once a second by the millisecond clock.
		// The intro is timed in frames, so how fast this runs decides
		// how long it takes to get anywhere -- worth knowing precisely
		// rather than estimating from a stopwatch.
		{
			static uint32_t next_report;
			static uint32_t last_frames;
			uint32_t now = LP_ClockMS();

			if (now >= next_report) {
				char line[64];
				uint32_t f = LP_FrameCount();

				snprintf(line, sizeof line,
				         "frame %lu (%lu fps) room %d\r\n",
				         (unsigned long) f,
				         (unsigned long) (f - last_frames),
				         mm.current_room);
				LP_DebugPrint(line);
				last_frames = f;
				next_report = now + 1000;
			}
		}
	}
}
