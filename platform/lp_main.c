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
#include "lp_profile.h"
#include "lp_res.h"
#include "lp_sound.h"
#include "lp_splash.h"
#include "lp_video.h"
#include "gfx.h"
#include "loopycam.h"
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

// The mouse flavor (`make AUTOPILOT_MOUSE=<script>`) runs the same table,
// but actuations go through the real mouse hardware -- see lp_apmouse.c,
// which leaves only the pad decode untested instead.
#ifdef LP_AUTOPILOT_MOUSE
#include "lp_apmouse.h"
#endif

extern const struct replay_step mm_autopilot_steps[];
extern const int mm_autopilot_num_steps;
extern const char mm_autopilot_name[];
#endif

#ifdef LP_COST_DUMP
//
// make LOGICDEFS='-DLP_COST_DUMP=<step> -DLP_COST_EVERY=<steps> -DLP_COST_DUMPS=<n>':
// just before the screen is composed, on the first rendered frame at or past
// interpreter step <step> and every <steps> after it, n times in all, work
// RAM up to the end of .bss and the CPU's on-chip RAM go out over the serial
// port as they are. tools/mm_cost.py reads them out of a LoopyMSE --verbose
// log and runs mm_draw_screen from each one in LoopyAttorney's model of the
// console (tools/lp_cost.py, copied from there), which charges what LoopyMSE does not:
// every fetch and data access by where it is. The format is that tool's:
// "COSTDUMP <hex address> <bytes>" and the bytes, then "COSTEND". The game
// stands still while it sends; the clock forfeits the lost time, and the
// autopilot runs in step-space, so a route is unaffected.
//
#include "serial.h"

#ifndef LP_COST_EVERY
#define LP_COST_EVERY 1000
#endif
#ifndef LP_COST_DUMPS
#define LP_COST_DUMPS 1
#endif

extern uint8_t __bss_link_end[] __asm("__bss_link_end");

static void CostBlock(const volatile uint8_t *p, unsigned n)
{
	char line[40];

	snprintf(line, sizeof line, "COSTDUMP %lx %u\n", (unsigned long) p, n);
	LP_DebugPrint(line);
	while (n--)
		serial_write((char) *p++);
}

static void CostDumpMaybe(unsigned long steps)
{
	static unsigned sent;
	static unsigned long next = LP_COST_DUMP;

	if (sent >= LP_COST_DUMPS || steps < next)
		return;
	// 500 kbaud, the SCI's fastest at 16 MHz: half a megabyte at the
	// boot rate would stand the game still for minutes.
	serial_begin_tx(500000);
	CostBlock((const volatile uint8_t *) 0x09000000u,
	          (unsigned) ((uintptr_t) __bss_link_end - 0x09000000u));
	CostBlock((const volatile uint8_t *) 0x0F000000u, 1u << 10);
	LP_DebugPrint("COSTEND\n");
	sent++;
	next = steps + LP_COST_EVERY;
}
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
// The cursor speed policies live in lp_input.c now, where both pointers are
// integrated at the 100 Hz sample rate: the mouse shaping (MM_MOUSE_* in
// lp_input.h) and the pad's tap/ramp/turbo scheme (PAD_SPEED_* constants).
// PollInput only consumes whole accumulated pixels from each.

//
// The interpreter's fixed rate, in steps per second, decoupled from the
// render rate by the accumulator in the main loop.
//
// 15 is measured, not chosen, and it took the whole calibration saga to
// pin: with the clock proven true and the overlay counting raw steps, the
// benchmark walk is ~27.5 actor-steps (220 px at 8 px a step), and a real
// NES covers it in 1.83 s -- 27.5 / 1.83 = 15.0. Which is no coincidence:
// the SCUMM v2 engine runs its main loop once per FOUR jiffies (ScummVM
// transcribes the same quantum), so 60/4 = 15 steps a second IS the
// original game's heartbeat, and o2_delay's jiffies deal out at exactly 4
// per step with no remainder. The first estimate of 35 came from trusting
// a "60 fps" emulator measurement that was really running ~27.
// Overridable with -D (make LOGICDEFS='-DMM_LOGIC_FPS=...').
//
// The sound driver does not run on this clock: the NES driver expects the
// 60 Hz NMI cadence, so mm_sound_frame() is ticked four times per
// interpreter step in src/vm/script.c -- 15 * 4 = 60.
//
#ifndef MM_LOGIC_FPS
#define MM_LOGIC_FPS 15
#endif

// How many interpreter steps one rendered frame may run to hold the rate:
// even a 7.5 fps frame needs only a sustained 2, and 3 absorbs a single
// 200 ms frame whole. Anything longer forfeits its debt (see the main
// loop).
#ifndef MM_LOGIC_CATCHUP_MAX
#define MM_LOGIC_CATCHUP_MAX 3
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
	static int mouse_rem_x, mouse_rem_y;
	static int scan_mouse_only;
	uint32_t pad = LP_PadState();
	uint32_t edges = LP_PadEdges();
	uint16_t mouse_edges = 0;
	int x = mm_cursor_x();
	int y = mm_cursor_y();
	int moved = 0;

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
		LP_VideoScan(scan_mouse_only);
	}

	// The camera band shows pad or mouse instructions to match; told every
	// poll so plugging or unplugging mid-viewfinder flips the band too.
	mm_loopycam_set_mouse(LP_MousePresent());

	// Mouse first: it reports relative motion, so a still mouse contributes
	// nothing and the D-pad keeps working. Clicks are dispatched further
	// down, after mm_set_cursor, so a click made mid-motion lands where the
	// cursor is now and not where it was last frame.
	if (LP_MousePresent()) {
		int32_t dx, dy;

		LP_MouseTake(&dx, &dy, &mouse_edges);

#ifdef LP_AUTOPILOT_MOUSE
		// The mouse autopilot confirms click delivery from the same
		// edges the dispatch below consumes.
		LP_ApMouseNoteEdges(mouse_edges);
#endif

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
	if ((pad & GAMEPAD_BTN_LTRIG) && !mm_loopycam_active()) {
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
	}

	// D-pad cursor motion, integrated in the ISR (speed policy and all)
	// and consumed whole here, the same shape as the mouse above.
	{
		int32_t pdx, pdy;

		LP_PadCursorTake(&pdx, &pdy);
		if (pdx || pdy) {
			x += (int) pdx;
			y += (int) pdy;
			moved = 1;
		}
	}

	if (moved)
		mm_set_cursor(x, y);

	//
	// The camera mode claims every button while it is up. Cursor motion
	// stays live above -- the cursor IS the aim, mouse and pad speed
	// policy included -- but every edge is consumed here and nothing
	// below runs: no clicks reach the game, no verb cycling, no Start,
	// and with the L chord guarded above, no quicksave. Two quirks worth
	// the note: holding L freezes d-pad aiming (the ISR swallows the
	// direction while L is a modifier -- L is a tap here), and R still
	// selects the turbo cursor speed in the ISR, which while aiming is a
	// feature.
	//
	if (mm_loopycam_active()) {
		if (mouse_edges & MOUSE_BTN_LEFT) {
			if (mm_cursor_y() < MM_VERB_TOP)
				mm_loopycam_print_request();
			else
				mm_loopycam_band_click(mm_cursor_x(),
				                       mm_cursor_y());
		}
		if (mouse_edges & MOUSE_BTN_RIGHT)
			mm_loopycam_exit();
		if (edges & GAMEPAD_BTN_A)
			mm_loopycam_print_request();
		if (edges & GAMEPAD_BTN_B)
			mm_loopycam_exit();
		if (edges & GAMEPAD_BTN_RTRIG)
			mm_loopycam_zoom(1);
		if (edges & GAMEPAD_BTN_LTRIG)
			mm_loopycam_zoom(-1);
		mm_update_virtual_mouse();
		return;
	}

	// Mouse clicks, on press edges exactly like the pad's A and B below.
	if (mouse_edges & MOUSE_BTN_LEFT) {
		if (mm_cursor_x() >= MM_SCREEN_W - MOUSE_MENU_W &&
		    mm_cursor_y() < MOUSE_MENU_H)
			OpenPauseMenu();
		else
			mm_handle_click(1);
	}
	if (mouse_edges & MOUSE_BTN_RIGHT) {
		// Skip only, same as pad B below. The right button used to
		// also send a secondary click, but the game reads any click as
		// a primary anyway, so outside a cutscene the button acted as
		// a stray left click; removed until a secondary has a real
		// meaning here.
		mm_abort_cutscene();
	}

	if (edges & GAMEPAD_BTN_A)
		mm_handle_click(1);
	if (edges & GAMEPAD_BTN_B) {
		// B is the cartridge's own cutscene-exit key -- script 1 writes
		// its code, 64, into VAR_CUTSCENEEXIT_KEY at boot. It does
		// nothing unless a cutscene that marked itself skippable is
		// running. The secondary click it used to send as well acted
		// as a stray left click outside cutscenes (the game reads any
		// click as primary), so B is skip-only now.
		mm_abort_cutscene();
	}

	//
	// C cycles the sentence verb, D cycles the inventory -- one button
	// each, wrapping, instead of pointing at the grid. They started out as
	// up/down inventory scroll (and before that lived on L and R, until L
	// took the quicksaves and R the cursor boost); cycling covers the same
	// ground with a button to spare, and the mouse still has the scroll
	// arrows for direct control.
	//
	if (edges & GAMEPAD_BTN_C)
		mm_cycle_verb();
	if (edges & GAMEPAD_BTN_D) {
		// A page is the four visible items; stepping past the end
		// wraps back to the top.
		if (mm.inventory_offset + 4 <
		    mm_inventory_count(mm_read_var(MM_VAR_EGO)))
			mm.inventory_offset += 4;
		else
			mm.inventory_offset = 0;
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

	// Decide emulator or console (an SCI probe, instant) and apply the
	// clock correction on the console. Everything paced in real time --
	// the interpreter rate, scripted delays, the fps report -- rides on
	// this.
	LP_ClockCalibrate();

	// The Sticker Shock splash, before anything of the game's and before
	// input starts sampling, so a press during it cannot reach the game.
	// `make SPLASH=0` leaves it out.
#ifndef LP_NO_SPLASH
	LP_Splash();
#endif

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

	//
	// The interpreter runs at a fixed rate; the renderer takes whatever is
	// left. This is the split the comment over mm_step_frame() always
	// promised, and welding them 1:1 instead is what a stopwatch caught:
	// the same benchmark walk took 1.06 s under 60 fps emulation and
	// 3.31 s in a 20 fps room on hardware, against 1.83 s on a real NES.
	// The accumulator below owes one step per 1/MM_LOGIC_FPS of real time
	// and runs up to MM_LOGIC_CATCHUP_MAX of them per rendered frame; a
	// longer stall (a room decode) forfeits the debt, so it reads as a
	// beat and not a fast-forward, the same rule mm_set_frame_jiffies
	// applies to o2_delay.
	//
	{
		uint32_t last_ms = LP_ClockMS();
		uint32_t acc = 0;      // owed steps, in 1/1000ths of a step
		uint32_t jacc = 0;     // owed jiffies, in 1/MM_LOGIC_FPS jiffies
		unsigned long logic_steps = 0;

		for (;;) {
			uint32_t now = LP_ClockMS();
			int ran;

			acc += (now - last_ms) * MM_LOGIC_FPS;
			last_ms = now;

			LP_PROF_ENTER(LP_PHASE_VM);
			for (ran = 0; acc >= 1000 && ran < MM_LOGIC_CATCHUP_MAX;
			     ran++) {
				acc -= 1000;

				// o2_delay's jiffies, dealt out in step-space:
				// 60 per second spread over MM_LOGIC_FPS steps,
				// remainder carried -- exactly 4 per step at the
				// measured 15 Hz, the engine's own quantum.
				// Deliberately NOT wall time: if the engine ever
				// falls below rate, delays dilate in lockstep
				// with walking and animation rather than running
				// ahead of them -- on the NES both were the same
				// clock and never disagreed.
#ifdef LP_AUTOPILOT_MOUSE
				// A mouse actuation is several steps -- chase,
				// press, release -- where the teleporting
				// flavor spends one. Those extra steps must
				// not consume game time: every timed script
				// (Edna's patrols, the tentacle's hunger) is
				// validated against the desktop's cadence, and
				// charging jiffies for the chase fired the
				// tentacle cutscene mid-route where the
				// desktop run never sees it at all. Dealing
				// only on the actuation's entry step -- before
				// the machine reports busy -- prices it back
				// at exactly one step.
				if (mm_apmouse_busy()) {
					mm_set_frame_jiffies(0);
				} else
#endif
				{
					jacc += 60;
					mm_set_frame_jiffies((int) (jacc / MM_LOGIC_FPS));
					jacc %= MM_LOGIC_FPS;
				}

				PollInput();
#ifdef LP_AUTOPILOT_MOUSE
				// The world does not run while an actuation is
				// mid-flight. The jiffy freeze above is not
				// enough on its own: NES scripts also time
				// things by stepping -- a breakHere loop counts
				// interpreter steps, not jiffies -- so the
				// chase's extra steps advanced those timers and
				// the tentacle's hunger cutscene fired against
				// a route the desktop had validated without it.
				// Skipping mm_step_frame prices the whole
				// actuation at its entry step: scripts, walks
				// and timers evolve step-for-step as in the
				// teleporting flavor, and the game only ever
				// sees the cursor already arrived. PollInput
				// still runs -- it is what integrates the
				// injected motion and dispatches the button
				// edge the machine is waiting on.
				if (!mm_apmouse_busy())
					mm_step_frame();
#else
				mm_step_frame();
#endif
				logic_steps++;

#ifdef LP_AUTOPILOT
				{
					static int announced;

					if (!mm_replay_finished()) {
						// Step-space, the same timebase
						// the desktop suite runs the
						// identical steps in. The script
						// drives the cursor, so the
						// virtual mouse has to be
						// republished after it moves --
						// the game hit-tests from that,
						// not from the cursor directly.
						mm_replay_frame((long) logic_steps);
						mm_update_virtual_mouse();
					} else if (!announced) {
						announced = 1;
						// The pad still works, so the
						// run can be picked up by hand
						// from wherever the script left
						// it.
						LP_DebugPrint("autopilot: script finished\r\n");
					}
				}
#endif

				// Cursor rides the sprite layer, so it is
				// positioned rather than drawn. Published per
				// step, not per rendered frame: on a frame that
				// ran no step the game-side position is stale
				// while the 100 Hz ISR glide has already moved
				// the sprite, and re-asserting the stale spot
				// would snap it backwards.
				LP_SetCursor(mm_cursor_x(), mm_cursor_y(),
				             mm.user_put);
			}

			LP_PROF_LEAVE(LP_PHASE_VM);

			// Whatever the cap would not absorb is forfeited, not
			// owed.
			if (acc >= 1000)
				acc = 0;

#ifdef LP_PROFILE
			// The report rides the status line, which is the one
			// row of the layout nothing else writes; a profile
			// build gives it up. V interpreter, D compose, W vsync
			// wait, B blit, all ms per rendered frame.
			{
				const char *r = LP_ProfileFrame();

				if (r)
					mm_set_status(r);
			}
#endif

			// The palette can change on any frame -- a room change,
			// the lights going out, a costume set swap -- so it is
			// offered every frame. LP_SetNESPalette only stages it:
			// the register writes happen in LP_Present, inside the
			// blanking window, because palette stores during active
			// display collide with the VDP's per-pixel palette fetch
			// on real hardware (the dot-row noise, 2026-08).
			LP_SetNESPalette(mm_gfx_background_palette(),
			                 mm_sprite_palette());

#ifdef LP_COST_DUMP
			CostDumpMaybe(logic_steps);
#endif
			LP_PROF_ENTER(LP_PHASE_DRAW);
			mm_draw_screen(LP_Framebuffer(), MM_SCREEN_W);

			// The camera's render half, over the clean compose in
			// this order exactly: the capture must never contain
			// the reticle it is being aimed with. The room repaint
			// erases the outline again next frame, so this is a
			// per-frame overlay like the profile clock below, not
			// retained state.
			if (mm_loopycam_active()) {
				mm_loopycam_after_compose(LP_Framebuffer(),
				                          MM_SCREEN_W);
				mm_loopycam_draw_overlay(LP_Framebuffer(),
				                         MM_SCREEN_W);
			}
			LP_PROF_LEAVE(LP_PHASE_DRAW);

#ifdef LP_PROFILE
			// The measurement overlay: the clock in seconds, total
			// interpreter steps, total rendered frames -- raw
			// counters, so two photos bracketing a stopwatched
			// window yield exact real-world steps/s and fps with no
			// modelling in between. Overlaid on the top of the room
			// view: the whole text band sits in a real television's
			// vertical overscan.
			{
				char clk[32];
				uint32_t ms = LP_ClockMS();

				snprintf(clk, sizeof clk,
				         "CLK %lu.%lu S%lu F%lu",
				         (unsigned long) (ms / 1000),
				         (unsigned long) ((ms % 1000) / 100),
				         logic_steps,
				         (unsigned long) LP_FrameCount());
				mm_draw_string(LP_Framebuffer(), MM_SCREEN_W,
				               32, 24, (const uint8_t *) clk, 1);
			}
#endif
			LP_Present();

			// Rate report, once a second by the millisecond clock.
			// fps is the renderer, sps the interpreter; the whole
			// point of the split is that the second number holds
			// MM_LOGIC_FPS while the first goes wherever the room's
			// drawing cost puts it.
			{
				static uint32_t next_report;
				static uint32_t last_frames;
				static unsigned long last_steps;

				if (now >= next_report) {
					char line[80];
					uint32_t f = LP_FrameCount();

					snprintf(line, sizeof line,
					         "frame %lu (%lu fps, %lu sps) room %d\r\n",
					         (unsigned long) f,
					         (unsigned long) (f - last_frames),
					         logic_steps - last_steps,
					         mm.current_room);
					LP_DebugPrint(line);
					last_frames = f;
					last_steps = logic_steps;
					next_report = now + 1000;
				}
			}
		}
	}
}
