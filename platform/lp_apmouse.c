//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// The mouse autopilot: replay actuations through the real mouse hardware.
//
// The plain autopilot injects at the game layer -- mm_set_cursor teleports
// and mm_handle_click dispatches -- which proves the game but leaves the
// entire mouse path untested: the XN-110 counters, the 100 Hz ISR that
// drains them, the sign-and-divide shaping, the button edge latch, the
// pause-menu hotspot. This flavor closes that gap by refusing to touch the
// cursor at all. Instead it *asks the emulator to move the mouse*, and
// everything after that is the same silicon-facing code a human player
// exercises.
//
// The ask rides four VDP registers the game never uses for video -- the BG
// layers are disabled in every room, so BG scroll and subpalette writes draw
// nothing on hardware and cost nothing. (The same trick that proved the pad
// decode bug: writes to unused registers are a printf the emulator can read.)
// A cooperating LoopyMSE build (--autodrive) polls them every frame:
//
//   BG_SUBPAL[0]  where the cursor is,  (y << 8) | x -- one write, no tearing
//   BG_SUBPAL[1]  where it should be,   (y << 8) | x
//   BG_SCROLL[0]  0xA magic in bits 11:8 (so a ROM that is not this one
//                 leaves the emulator inert), target-valid in bit 0, and
//                 button requests in bits 1 (left) and 2 (right)
//   BG_SCROLL[1]  the replay pc, purely for watching a run in --verbose
//
// The emulator injects mouse counts toward the target and holds the
// requested button; the ISR and PollInput do the rest. The loop is closed on
// truth, not dead reckoning: the published cursor is mm_cursor_x/y after
// every clamp and divide, so a lost delta simply gets re-sent and the chase
// cannot drift. A click is confirmed the honest way too -- PollInput hands
// this file the edges it drained (LP_ApMouseNoteEdges), so "the click
// happened" means the game already dispatched it.
//
// An actuation is therefore a little state machine spread over logic steps:
// wait for the mouse to exist, chase the target, press, see the edge,
// release. The replay holds its pc still the whole while, exactly as it does
// inside a wait, and the state-based waits absorb the extra steps -- which
// is also why the hover rule (script 7 only re-sentences when the object
// under the cursor changes between steps) is satisfied *more* thoroughly
// than by the teleporting flavor, never less.
//

// The platform wildcard compiles this file into every cartridge build, but
// it only has meaning -- and its hp_replay.h include only resolves -- in
// the mouse-autopilot flavor.
#ifdef LP_AUTOPILOT_MOUSE

#include <stdint.h>
#include <stdio.h>

#include "loopy.h"
#include "lp_apmouse.h"
#include "lp_input.h"
#include "hp_replay.h"
#include "mm.h"

// How long each actuation may take before the replay is declared stuck --
// 20 seconds of logic steps, hundreds of times the few steps a chase or a
// click really needs, so a trip means broken, not slow.
#define AP_DEADLINE 300

// How long to wait for the emulator to plug the mouse in at boot. Presence
// has an 8-sample hysteresis and the boot script runs first, so this is
// generous; without --autodrive it is what fails, with a message saying so.
#define AP_MOUSE_WAIT 450

// A target that stops resolving mid-chase -- an actor walking out of view,
// the camera sliding an object off the edge -- gets this long to come back
// before the step fails with the same message the teleporting flavor gives.
#define AP_LOST_GRACE 30

// The pause hotspot PollInput opens the menu from: dead space in the top-right
// corner, MOUSE_MENU_W/H in lp_main.c. Aim at the middle of it.
#define AP_START_X (MM_SCREEN_W - 8)
#define AP_START_Y 3

enum {
	AP_IDLE,        // between actuations
	AP_WAIT_MOUSE,  // pre-flight: the mouse must exist before aiming
	AP_CHASE,       // emulator is steering the cursor toward the target
	AP_PRESS,       // button requested, edge not yet seen by PollInput
	AP_RELEASE      // request dropped, waiting for the button to read up
};

static int phase = AP_IDLE;
static int tgt_x, tgt_y;
static int tgt_valid;
static uint16_t req;         // MOUSE_BTN_* currently requested
static uint16_t seen_edges;  // what PollInput drained since the press began
static int age;              // logic steps spent in this actuation
static int lost;             // consecutive steps the target failed to resolve
static int published_pc;
static char err[96];

const char *mm_apmouse_error(void)
{
	return err;
}

int mm_apmouse_busy(void)
{
	return phase != AP_IDLE;
}

void LP_ApMouseNoteEdges(uint16_t edges)
{
	seen_edges |= edges;
}

static void publish(void)
{
	uint16_t ctl = 0x0A00;

	if (tgt_valid)
		ctl |= 0x001;
	if (req & MOUSE_BTN_LEFT)
		ctl |= 0x002;
	if (req & MOUSE_BTN_RIGHT)
		ctl |= 0x004;

	VDP.BG_SUBPAL[0] = (uint16_t) ((mm_cursor_y() << 8) | mm_cursor_x());
	VDP.BG_SUBPAL[1] = (uint16_t) ((tgt_y << 8) | tgt_x);
	VDP.BG_SCROLL[0] = ctl;
	VDP.BG_SCROLL[1] = (uint16_t) (published_pc & 0xFFF);
}

void mm_apmouse_tick(int pc)
{
	published_pc = pc;
	publish();
}

// End the actuation and leave the registers idle, so a failure cannot strand
// a button request for an emulator that is still faithfully holding it.
static int finish(int result)
{
	phase = AP_IDLE;
	req = 0;
	tgt_valid = 0;
	publish();
	return result;
}

// Which button the step ends on. Aim-only steps end on none. `skip` and
// `rclick` are both the right button, which is skip-only on the mouse (the
// left is any click, exactly like pad A) -- the same collapse a real mouse
// player lives with, and no route relies on the difference.
static uint16_t button_for(int kind)
{
	switch (kind) {
	case STEP_CLICK:
	case STEP_VERB:
	case STEP_START:
		return MOUSE_BTN_LEFT;
	case STEP_RCLICK:
	case STEP_SKIP:
		return MOUSE_BTN_RIGHT;
	default:
		return 0;
	}
}

static int clamp(int v, int max)
{
	if (v < 0)
		return 0;
	if (v >= max)
		return max - 1;
	return v;
}

// Where the step wants the cursor, re-resolved every chase step because
// actors walk and cameras pan while the cursor is still on its way. Same
// return codes as the resolvers: 1 found, 0 absent, -1 off screen.
static int resolve_target(const struct replay_step *st, int *x, int *y)
{
	switch (st->kind) {
	case STEP_MOVE:
		// mm_set_cursor would clamp; the chase needs the target already
		// inside the reachable rectangle or arrival never happens.
		*x = clamp(st->a, MM_SCREEN_W);
		*y = clamp(st->b, MM_SCREEN_H);
		return 1;
	case STEP_POINT:
		return mm_replay_resolve_object(st->a, x, y);
	case STEP_POINT_ACTOR:
		return mm_replay_resolve_actor(st->a, x, y);
	case STEP_VERB:
		return mm_replay_resolve_verb(st->a, x, y);
	case STEP_ITEM:
		return mm_replay_resolve_item(st->a, x, y);
	case STEP_START:
		*x = AP_START_X;
		*y = AP_START_Y;
		return 1;
	default:
		// click, rclick, skip: wherever the cursor already is.
		*x = mm_cursor_x();
		*y = mm_cursor_y();
		return 1;
	}
}

static void lost_text(const struct replay_step *st, int r)
{
	switch (st->kind) {
	case STEP_POINT:
		if (r < 0)
			snprintf(err, sizeof err, "object %d is off the side "
			         "of the screen; walk the ego over first", st->a);
		else
			snprintf(err, sizeof err, "object %d is not in room %d",
			         st->a, mm.current_room);
		break;
	case STEP_POINT_ACTOR:
		if (r < 0)
			snprintf(err, sizeof err,
			         "actor %d is off the side of the screen", st->a);
		else
			snprintf(err, sizeof err,
			         "actor %d is not visible in room %d", st->a,
			         mm.current_room);
		break;
	case STEP_VERB:
		snprintf(err, sizeof err, "verb %d is not on screen", st->a);
		break;
	default:
		snprintf(err, sizeof err,
		         "object %d is not in the visible inventory", st->a);
		break;
	}
}

int mm_apmouse_step(const struct replay_step *st)
{
	// A walking actor is a moving target; demanding exact coincidence with
	// one can chase forever. One pixel is under the hit-test's resolution
	// (findObject works in 8x2 units), so close enough is exact enough.
	int tol = st->kind == STEP_POINT_ACTOR ? 1 : 0;
	int cx, cy, dx, dy, r;

	if (phase == AP_IDLE) {
		phase = AP_WAIT_MOUSE;
		age = 0;
		lost = 0;
	}
	age++;

	if (phase == AP_WAIT_MOUSE) {
		if (!LP_MousePresent()) {
			if (age <= AP_MOUSE_WAIT)
				return AP_STEP_PENDING;
			snprintf(err, sizeof err, "no mouse after %d steps -- "
			         "run LoopyMSE with --autodrive", AP_MOUSE_WAIT);
			return finish(AP_STEP_FAILED);
		}
		phase = AP_CHASE;
	}

	if (phase == AP_CHASE) {
		r = resolve_target(st, &tgt_x, &tgt_y);
		if (r <= 0) {
			// Unresolvable at step entry and unresolvable after the
			// grace read the same; the message tells the author what
			// to aim at instead either way.
			tgt_valid = 0;
			if (++lost <= AP_LOST_GRACE)
				return AP_STEP_PENDING;
			lost_text(st, r);
			return finish(AP_STEP_FAILED);
		}
		lost = 0;
		tgt_valid = 1;

		cx = mm_cursor_x();
		cy = mm_cursor_y();
		dx = cx - tgt_x;
		dy = cy - tgt_y;
		if (dx < -tol || dx > tol || dy < -tol || dy > tol) {
			if (age <= AP_DEADLINE)
				return AP_STEP_PENDING;
			snprintf(err, sizeof err, "never arrived at %d,%d "
			         "(stuck at %d,%d)", tgt_x, tgt_y, cx, cy);
			return finish(AP_STEP_FAILED);
		}

		// Arrived. Stop steering -- no valid target means no more
		// injections, so the cursor is guaranteed stationary for the
		// press -- and stay in the same logic step's cadence the
		// teleporting flavor has: aim-only steps end here.
		tgt_valid = 0;
		if (!button_for(st->kind))
			return finish(AP_STEP_DONE);
		seen_edges = 0;
		req = button_for(st->kind);
		phase = AP_PRESS;
		return AP_STEP_PENDING;
	}

	if (phase == AP_PRESS) {
		// PollInput ran earlier this same step, so an edge it drained
		// is already visible here -- and by the time it is, the click
		// has been dispatched.
		if (seen_edges & req) {
			req = 0;
			phase = AP_RELEASE;
			return AP_STEP_PENDING;
		}
		if (age <= AP_DEADLINE)
			return AP_STEP_PENDING;
		snprintf(err, sizeof err, "click never delivered");
		return finish(AP_STEP_FAILED);
	}

	// AP_RELEASE: the next press must make a fresh edge, so wait until the
	// hardware reads the button as up again.
	if (!(LP_MouseHeld() & button_for(st->kind)))
		return finish(AP_STEP_DONE);
	if (age <= AP_DEADLINE)
		return AP_STEP_PENDING;
	snprintf(err, sizeof err, "button never released");
	return finish(AP_STEP_FAILED);
}

#endif /* LP_AUTOPILOT_MOUSE */
