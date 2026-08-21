//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Scripted playthroughs.
//
// The opcode trace proves the interpreter executes the same instructions as
// ScummVM, but only for the ~1000 opcodes before the title screen's animation
// scripts consult the random number generator. Everything after that -- which
// is to say the entire game -- needs a different kind of evidence: drive the
// game the way a player would and check it arrives where it should.
//
// A replay is a small program, not a list of timestamps. Absolute frame
// numbers were the obvious first idea and are the wrong one: every change to
// walk speed or message timing shifts them, so a script written against one
// build fails against the next for reasons that have nothing to do with the
// change. Instead a step waits for a *condition* -- the room to change, a
// variable to take a value, an actor to stop moving -- and the script stays
// valid as long as the game still does the same thing.
//
//   move 66,148          put the cursor here
//   point 54             put the cursor over object 54, wherever it is
//   point actor 14       the same for an actor, which `point` cannot reach
//                        -- actors are not in the room's object table
//   verb 10              click the verb with this id, wherever it is drawn
//   item 55              put the cursor over object 55 in the inventory
//   click                primary click at the cursor
//   rclick               secondary click
//   skip                 press the cutscene-exit key -- B on the cartridge.
//                        Does nothing unless the running cutscene marked
//                        itself skippable with o2_beginOverride
//   start                press Start: key 16 through script 4, the game's
//                        own dispatcher, which opens the pause/save menu
//                        (script 163, room 50) -- or refuses it during the
//                        endgame. Exactly the cartridge's Start button.
//   sound 58             start a sound the way a script would, which is the
//                        only way to put music under a stretch of route that
//                        the game keeps quiet. `cam-sound.txt` uses it to have
//                        something sounding when the camera opens; note that a
//                        running sound is visible to the scripts through
//                        isSoundRunning, so adding one to an existing route can
//                        move its hashes
//   wait frames 30       let time pass
//   wait room 44         until the room number is this (fails on timeout)
//   wait var 26 == 11    until a variable takes a value
//   wait still 3         until actor 3 stops moving
//   wait walk 3          until actor 3 has walked and stopped -- what a click
//                        on the scene needs, because `wait still` one frame
//                        after the click is satisfied before the walk begins
//   wait iface           until the player has control again
//   expect room 44       assert, and stop the replay if it does not hold
//   expect var 5 1
//   expect owner 46 3    object 46 is carried by actor 3
//   expect state 362 8   object 362's state byte -- how puzzles record progress
//   expect name 84 lit flashlight
//                        what the interface calls it. o5_setObjectName renames
//                        objects as puzzles advance and nothing else records it

//   hash <name>          record a state hash under this name
//   log <text>           narrate, so a failing run reads as a walkthrough
//   dump                 print room, ego, camera, cursor target, sentence,
//                        inventory and everyone else in the room
//
// `dump` is what makes a new stretch of walkthrough writable at all. Aiming a
// click means knowing which object is under a coordinate and what the game did
// with the last one, and neither is guessable from the outside.
//
// One step runs per frame. That is not a performance compromise, it is what
// makes `move` followed by `click` work: the game hit-tests the cursor from
// the previous frame's position -- script 7 only issues a sentence when the
// object under the cursor *changes* -- so a click delivered in the same frame
// as the move it belongs to is read against the wrong place.
//
// This file is also compiled into the cartridge, for the autopilot builds that
// drive LoopyMSE (see platform/lp_main.c). Everything below the parser is
// engine calls and arithmetic and runs unchanged there; what does not survive
// the crossing is the C library. There is no filesystem to read a script from,
// no sscanf to parse it with and no stdout to narrate to, so on that side the
// script arrives pre-parsed as a table in cartridge ROM and the narration goes
// out of the debug serial port instead.
//

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifdef MM_HOST
#include <stdlib.h>
#include "host.h"
#else
#include "lp_platform.h"
#include "hp_replay.h"
#ifdef LP_AUTOPILOT_MOUSE
#include "lp_apmouse.h"
#endif
#endif

#include "gfx.h"
#include "loopycam.h"
#include "mm.h"
#include "vm/vars.h"

#ifndef MM_HOST
//
// The cartridge's stdout.
//
// LP_DebugPrint() takes a whole string, so the line is formatted into a buffer
// first -- and it is a static one because this runs on the SCUMM interpreter's
// stack, which recurses through runScript and has no room to spare for a
// kilobyte of scratch.
//
static char print_buf[256];

static void ap_vprintf(const char *fmt, va_list ap)
{
	vsnprintf(print_buf, sizeof print_buf, fmt, ap);
	LP_DebugPrint(print_buf);
}

static void ap_printf(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	ap_vprintf(fmt, ap);
	va_end(ap);
}

#define printf  ap_printf
#define vprintf ap_vprintf
#endif

// How long a `wait` may wait before the replay is declared stuck. Generous:
// the intro alone is over 2,000 frames, and a wait that is merely slow should
// not be reported the same way as a wait that will never finish.
#define MM_REPLAY_TIMEOUT 6000

// How long `wait walk` looks for the walk to begin before deciding there was
// never going to be one. Generous next to the one frame it takes the game to
// start an actor moving, and short next to any real walk.
#define MM_REPLAY_WALK_GRACE 45

// And how long it then lets the world settle. Arriving is not the end of it:
// the camera is still catching up, and the next step is usually a `point`,
// which is computed against where the camera has got to.
#define MM_REPLAY_WALK_SETTLE 20

// The script being run. It is only written through on the host, where it is
// the parser's output; the cartridge points this straight at a table in
// cartridge ROM and never copies it.
static const struct replay_step *steps;
static int num_steps;
static int pc;
static long deadline;          // frame by which the current wait must finish
static long wait_began;        // ...and the frame it started on
static int deadline_set;
static int walk_started;       // `wait walk` has seen the actor move
static long walk_stopped;      // ...and the frame it stopped on
static int failed;
static const char *script_name = "";

void mm_replay_load_steps(const char *name, const struct replay_step *table,
                          int count)
{
	script_name = name;
	steps = table;
	num_steps = count;
	pc = 0;
	failed = 0;
	deadline_set = 0;
	printf("replay %s: %d steps\n", name, count);
}

#ifdef MM_HOST

static struct replay_step parsed[MM_REPLAY_MAX_STEPS];

// Recorded hashes, for comparison against a golden file.
struct replay_hash {
	char name[MM_REPLAY_MAX_TEXT];
	uint32_t value;
};

static struct replay_hash hashes[MM_REPLAY_MAX_STEPS];
static int num_hashes;

static int parse_error(int line, const char *what)
{
	fprintf(stderr, "%s:%d: %s\n", script_name, line, what);
	return 0;
}

//
// Parse one line into a step. Returns 0 on a syntax error.
//
static int parse_line(char *s, int line)
{
	struct replay_step *st;
	char *hash_at;

	// Strip comments and trailing whitespace.
	hash_at = strchr(s, '#');
	if (hash_at)
		*hash_at = 0;
	while (*s == ' ' || *s == '\t')
		s++;
	{
		size_t n = strlen(s);

		while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
		             s[n - 1] == ' ' || s[n - 1] == '\t'))
			s[--n] = 0;
	}
	if (!*s)
		return 1;

	if (num_steps >= MM_REPLAY_MAX_STEPS)
		return parse_error(line, "too many steps");

	st = &parsed[num_steps];
	memset(st, 0, sizeof *st);
	st->line = line;

	if (sscanf(s, "move %d,%d", &st->a, &st->b) == 2)
		st->kind = STEP_MOVE;
	else if (sscanf(s, "point actor %d", &st->a) == 1)
		st->kind = STEP_POINT_ACTOR;
	else if (sscanf(s, "point %d", &st->a) == 1)
		st->kind = STEP_POINT;
	else if (sscanf(s, "verb %d", &st->a) == 1)
		st->kind = STEP_VERB;
	else if (sscanf(s, "item %d", &st->a) == 1)
		st->kind = STEP_ITEM;
	else if (!strcmp(s, "click"))
		st->kind = STEP_CLICK;
	else if (!strcmp(s, "rclick"))
		st->kind = STEP_RCLICK;
	else if (!strcmp(s, "start"))
		st->kind = STEP_START;
	else if (!strcmp(s, "skip"))
		st->kind = STEP_SKIP;
	else if (!strcmp(s, "cam zoom in")) {
		st->kind = STEP_CAM_ZOOM;
		st->a = 1;
	} else if (!strcmp(s, "cam zoom out")) {
		st->kind = STEP_CAM_ZOOM;
		st->a = -1;
	} else if (!strcmp(s, "cam print"))
		st->kind = STEP_CAM_PRINT;
	else if (!strcmp(s, "cam exit"))
		st->kind = STEP_CAM_EXIT;
	else if (sscanf(s, "cam expect active %d", &st->b) == 1)
		st->kind = STEP_CAM_EXPECT;   // a == 0: the mode flag
	else if (sscanf(s, "cam expect prints %d", &st->b) == 1) {
		st->kind = STEP_CAM_EXPECT;
		st->a = 1;                    // a == 1: the print counter
	}
	else if (sscanf(s, "sound %d", &st->a) == 1)
		st->kind = STEP_SOUND;
	else if (sscanf(s, "wait frames %d", &st->a) == 1)
		st->kind = STEP_WAIT_FRAMES;
	else if (sscanf(s, "wait room %d", &st->a) == 1)
		st->kind = STEP_WAIT_ROOM;
	else if (sscanf(s, "wait var %d == %d", &st->a, &st->b) == 2)
		st->kind = STEP_WAIT_VAR;
	else if (sscanf(s, "wait still %d", &st->a) == 1)
		st->kind = STEP_WAIT_STILL;
	else if (sscanf(s, "wait walk %d", &st->a) == 1)
		st->kind = STEP_WAIT_WALK;
	else if (!strcmp(s, "wait iface"))
		st->kind = STEP_WAIT_IFACE;
	else if (sscanf(s, "expect room %d", &st->a) == 1)
		st->kind = STEP_EXPECT_ROOM;
	else if (sscanf(s, "expect var %d %d", &st->a, &st->b) == 2)
		st->kind = STEP_EXPECT_VAR;
	else if (sscanf(s, "expect owner %d %d", &st->a, &st->b) == 2)
		st->kind = STEP_EXPECT_OWNER;
	else if (sscanf(s, "expect state %d %d", &st->a, &st->b) == 2)
		st->kind = STEP_EXPECT_STATE;
	else if (sscanf(s, "expect name %d %63[^\n]", &st->a, st->text) == 2)
		st->kind = STEP_EXPECT_NAME;
	else if (!strncmp(s, "hash ", 5)) {
		st->kind = STEP_HASH;
		snprintf(st->text, sizeof st->text, "%s", s + 5);
	} else if (!strncmp(s, "log ", 4)) {
		st->kind = STEP_LOG;
		snprintf(st->text, sizeof st->text, "%s", s + 4);
	} else if (!strcmp(s, "dump"))
		st->kind = STEP_DUMP;
	else
		return parse_error(line, "unrecognised step");

	num_steps++;
	return 1;
}

int mm_replay_load(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[256];
	int n = 0;

	if (!f) {
		fprintf(stderr, "cannot read replay %s\n", path);
		return 0;
	}

	script_name = path;
	steps = parsed;
	num_steps = 0;
	pc = 0;
	failed = 0;
	deadline_set = 0;
	num_hashes = 0;

	while (fgets(line, sizeof line, f)) {
		n++;
		if (!parse_line(line, n)) {
			fclose(f);
			return 0;
		}
	}

	fclose(f);
	printf("replay %s: %d steps\n", path, num_steps);
	return 1;
}

//
// Write the loaded script out as a C table, for the cartridge to carry.
//
// The alternative was a second parser -- in Python, in the build -- for a
// syntax that is defined by parse_line() above and nowhere else. Emitting from
// the parser that the suite itself runs means the autopilot cannot drift from
// the replay it was cut from, and that it fails at build time rather than in
// the emulator if a step is mistyped.
//
int mm_replay_emit_c(const char *path)
{
	FILE *f = fopen(path, "w");
	int i;

	if (!f) {
		fprintf(stderr, "cannot write %s\n", path);
		return 0;
	}

	fprintf(f, "// Generated by mmhost --emit-steps from %s.\n"
	           "// Do not edit; edit the replay and rebuild.\n\n"
	           "#include \"hp_replay.h\"\n\n"
	           "const struct replay_step mm_autopilot_steps[] = {\n",
	        script_name);

	for (i = 0; i < num_steps; i++) {
		const struct replay_step *st = &parsed[i];
		const char *p;

		fprintf(f, "\t{ %d, %d, %d, %d, \"", st->kind, st->a, st->b,
		        st->line);
		for (p = st->text; *p; p++) {
			if (*p == '"' || *p == '\\')
				fputc('\\', f);
			fputc(*p, f);
		}
		fprintf(f, "\" },\n");
	}

	fprintf(f, "};\n\n"
	           "const int mm_autopilot_num_steps =\n"
	           "\t(int) (sizeof mm_autopilot_steps / "
	           "sizeof mm_autopilot_steps[0]);\n"
	           "const char mm_autopilot_name[] = \"%s\";\n",
	        script_name);
	fclose(f);
	printf("wrote %d steps to %s\n", num_steps, path);
	return 1;
}

#endif /* MM_HOST -- everything below runs on the cartridge too */

//
// Put the cursor over an object, by number.
//
// Doing this by hand means undoing three coordinate transforms -- object space
// to script units to screen, minus the camera, plus the two-column offset
// narrow rooms carry -- and redoing it every time the camera moves. A script
// written that way breaks whenever an actor walks somewhere slightly
// different. This is a convenience for *aiming* only: the click that follows
// still goes through mm_handle_click and script 4 exactly as a player's would.
//
// Returns 1 on success, 0 if the object is not in the room's table, and -1 if
// it is but has scrolled off the screen. Two different mistakes with two
// different fixes -- aim at something else, or walk the ego over first -- and
// telling them apart is worth a return value, because the second one looks
// exactly like the first from the failing line.
// The aiming halves are split from the cursor writes so the mouse autopilot
// (platform/lp_apmouse.c) can reuse them: it chases the coordinates through
// the real mouse hardware instead of teleporting, and a moving target needs
// re-resolving without re-clicking.
int mm_replay_resolve_object(int object, int *cx, int *cy)
{
	int n = mm_num_objects_in_room();
	int i;

	for (i = 1; i <= n; i++) {
		const struct mm_object *o = mm_object_at(i);
		int vx, vy, x, y;

		if (!o || o->obj_nr != object)
			continue;

		// The centre of the object, in the units findObject uses.
		vx = (o->x_pos + o->width / 2) / 8;
		vy = (o->y_pos + o->height / 2) / 2;

		x = (vx + mm_gfx.start_strip) * 8 - mm_camera_x();
		y = vy * 2 + MM_ROOM_TOP;

		if (x < 0 || x >= MM_SCREEN_W || y < MM_ROOM_TOP ||
		    y >= MM_VERB_TOP)
			return -1;

		*cx = x;
		*cy = y;
		return 1;
	}

	return 0;
}

static int point_at_object(int object)
{
	int cx, cy;
	int r = mm_replay_resolve_object(object, &cx, &cy);

	if (r > 0)
		mm_set_cursor(cx, cy);
	return r;
}

//
// Put the cursor over an actor, by number.
//
// Actors are addressed in the same number space as objects but are not in the
// room's object table, so `point` cannot reach them -- and "Give the wax fruit
// to the tentacle" is a sentence whose second half is an actor. Same three
// transforms as point_at_object, except that an actor's position is already in
// the units findObject uses: x is the eight-pixel strip, y is the two-pixel
// row its feet stand on. The cursor goes a little above the feet, which is
// where the sprite is.
//
int mm_replay_resolve_actor(int number, int *cx, int *cy)
{
	const struct mm_actor *a;
	int x, y;

	if (number < 1 || number >= MM_NUM_ACTORS)
		return 0;

	a = &mm.actors[number];
	if (!mm_actor_in_current_room(a) || !a->visible)
		return 0;

	x = (a->x + mm_gfx.start_strip) * 8 - mm_camera_x();
	y = (a->y - 8) * 2 + MM_ROOM_TOP;

	if (x < 0 || x >= MM_SCREEN_W || y < MM_ROOM_TOP || y >= MM_VERB_TOP)
		return -1;

	*cx = x;
	*cy = y;
	return 1;
}

static int point_at_actor(int number)
{
	int cx, cy;
	int r = mm_replay_resolve_actor(number, &cx, &cy);

	if (r > 0)
		mm_set_cursor(cx, cy);
	return r;
}

//
// Click a verb by id, wherever the game has drawn it.
//
// The grid is script-built -- o2_verbOps places every verb -- so a replay that
// hardcodes "Pull is at 16,184" is encoding a fact about one script's layout
// and will click Give the moment anything moves. Ids are stable; positions are
// not. The click itself goes through mm_handle_click, so the verb still has to
// actually be there and actually be hit-testable.
//
int mm_replay_resolve_verb(int verbid, int *cx, int *cy)
{
	int slot;

	for (slot = 1; slot < mm_verb_count(); slot++) {
		int x, y;

		if (mm_verb_id(slot) != verbid || !mm_verb_active(slot))
			continue;

		mm_verb_position(slot, &x, &y);
		// Aim at the first glyph rather than the middle: the names are
		// padded with '@' to a fixed width, and the padding is not
		// part of the hit box the player sees.
		*cx = x + 4;
		*cy = y + 4;
		return 1;
	}

	return 0;
}

static int click_verb(int verbid)
{
	int cx, cy;

	if (!mm_replay_resolve_verb(verbid, &cx, &cy))
		return 0;

	mm_set_cursor(cx, cy);
	mm_handle_click(1);
	return 1;
}

// The inventory's four slots, from initNESMouseOver. Two columns of two,
// starting 48 pixels into the verb area.
#define REPLAY_INV_LEFT_X  20
#define REPLAY_INV_RIGHT_X 156
#define REPLAY_INV_TOP     (MM_VERB_TOP + 48 + 2)
#define REPLAY_INV_ROW_H   8

//
// Put the cursor over whichever inventory slot is showing an object.
//
// The list scrolls and is drawn back to front on NES, so "the key is in the
// second slot" is only true until something else is picked up. Searching the
// visible slots for the object keeps a script readable and keeps it working.
//
// Moves without clicking, like `point`: an inventory item has to be *hovered*
// for a frame before it can be clicked, because script 7 is what puts it into
// the sentence and it only runs between frames.
//
int mm_replay_resolve_item(int object, int *cx, int *cy)
{
	int ego = (int) mm_read_var(MM_VAR_EGO);
	int count = mm_inventory_count(ego);
	int i;

	for (i = 0; i < 4; i++) {
		if (mm_find_inventory(ego, count - mm.inventory_offset - i) !=
		    object)
			continue;

		*cx = (i & 1) ? REPLAY_INV_RIGHT_X : REPLAY_INV_LEFT_X;
		*cy = REPLAY_INV_TOP + (i >> 1) * REPLAY_INV_ROW_H;
		return 1;
	}

	return 0;
}

static int click_item(int object)
{
	int cx, cy;

	if (!mm_replay_resolve_item(object, &cx, &cy))
		return 0;

	mm_set_cursor(cx, cy);
	return 1;
}

static void fail(const struct replay_step *st, const char *fmt, ...)
{
	va_list args;

	printf("FAIL %s:%d: ", script_name, st->line);
	va_start(args, fmt);
	vprintf(fmt, args);
	va_end(args);
	printf("\n");
	failed = 1;
}

//
// Say that a long wait is still waiting.
//
// Only on the cartridge, and only because of how slowly it runs. The desktop
// gets through the whole suite in about two seconds, so nothing there is ever
// in doubt; under LoopyMSE the game manages twenty frames a second, and
// `win-bernard.txt` spends eighteen thousand of them in a single `wait frames`
// while the Meteor Police drive over. That is twenty-five minutes in which a
// script that is patiently waiting and a game that has hung look exactly
// alike -- and the difference matters enough that one run was killed at the
// forty-five minute mark on the strength of it.
//
// So the wait narrates itself. It is the only thing this file prints that the
// script did not ask for, which is why it is a heartbeat and not a report.
//
#ifdef MM_HOST
static void heartbeat(const struct replay_step *st, long frame) { (void) st; (void) frame; }
#else
// About thirty seconds of wall clock at the frame rates the emulator gives.
#define MM_REPLAY_HEARTBEAT 600

static void heartbeat(const struct replay_step *st, long frame)
{
	long waited = frame - wait_began;

	if (waited < MM_REPLAY_HEARTBEAT || waited % MM_REPLAY_HEARTBEAT)
		return;

	switch (st->kind) {
	case STEP_WAIT_FRAMES:
		printf("  [%ld] still waiting: %ld of %d frames, room %d\n",
		       frame, waited, st->a, mm.current_room);
		break;
	case STEP_WAIT_ROOM:
		printf("  [%ld] still waiting for room %d after %ld frames, "
		       "in room %d\n", frame, st->a, waited, mm.current_room);
		break;
	case STEP_WAIT_VAR:
		printf("  [%ld] still waiting for var %d == %d after %ld "
		       "frames, it is %d\n", frame, st->a, st->b, waited,
		       (int) mm_read_var(st->a));
		break;
	default:
		printf("  [%ld] still waiting after %ld frames, room %d\n",
		       frame, waited, mm.current_room);
		break;
	}
}
#endif

//
// Run at most one step. Called once per frame, after the engine has stepped.
//
void mm_replay_frame(long frame)
{
	const struct replay_step *st;

#ifdef LP_AUTOPILOT_MOUSE
	// The emulator reads the published registers between frames, so they
	// are refreshed every step -- waits included, or the cursor report
	// would freeze for the length of every cutscene.
	mm_apmouse_tick(pc);
#endif

	if (failed || pc >= num_steps)
		return;

	st = &steps[pc];

	// Waits latch a deadline the first time they are reached, so a stuck
	// replay reports the step that never completed rather than running to
	// the end of the frame budget with no explanation.
	if (st->kind >= STEP_WAIT_FRAMES && st->kind <= STEP_WAIT_IFACE) {
		int done = 0;

		if (!deadline_set) {
			deadline = frame + MM_REPLAY_TIMEOUT;
			deadline_set = 1;
			wait_began = frame;
			walk_started = 0;
			walk_stopped = 0;
			if (st->kind == STEP_WAIT_FRAMES)
				deadline = frame + st->a;
		}

		switch (st->kind) {
		case STEP_WAIT_FRAMES:
			done = frame >= deadline;
			break;
		case STEP_WAIT_ROOM:
			done = mm.current_room == (uint16_t) st->a;
			break;
		case STEP_WAIT_VAR:
			done = mm_read_var(st->a) == st->b;
			break;
		case STEP_WAIT_STILL:
			done = st->a >= 0 && st->a < MM_NUM_ACTORS &&
			       !mm.actors[st->a].moving;
			break;
		case STEP_WAIT_WALK:
			// "wait still" one frame after the click that starts a
			// walk is always satisfied immediately: the actor has
			// not begun moving yet, and not-yet-started looks
			// exactly like finished. So this waits to see movement
			// first, and gives up looking after a grace period --
			// a walk to where the ego already stands really does
			// finish without a step, and that is not an error.
			if (st->a < 0 || st->a >= MM_NUM_ACTORS) {
				done = 1;
			} else if (mm.actors[st->a].moving) {
				walk_started = 1;
				walk_stopped = 0;
			} else {
				long begun = deadline - MM_REPLAY_TIMEOUT;

				if (!walk_started &&
				    frame < begun + MM_REPLAY_WALK_GRACE)
					break;
				if (!walk_stopped)
					walk_stopped = frame;
				done = frame >= walk_stopped +
				                MM_REPLAY_WALK_SETTLE;
			}
			break;
		case STEP_WAIT_IFACE:
			// o2_cutscene switches the interface off and
			// o2_endCutscene switches it back on, so this is
			// "the cutscene has finished" without the script
			// having to know which cutscene.
			done = mm.user_put &&
			       (mm.user_state & MM_USERSTATE_IFACE_ALL);
#ifdef MM_ROOM_WIPE
			// A room sweeping in stops the interpreter, so the
			// interface being *up* is not the same as the player
			// having control: a click delivered now lands in a
			// game that is not running and is simply lost. That is
			// true of a real player too -- it is just that a
			// replay, unlike a player, cannot see that nothing is
			// moving.
			done = done && mm.room_reveal >= MM_NUM_STRIPS;
#endif
			break;
		default:
			break;
		}

		if (!done) {
			if (st->kind != STEP_WAIT_FRAMES && frame >= deadline) {
				fail(st, "timed out after %d frames "
				         "(room %d)", MM_REPLAY_TIMEOUT,
				     mm.current_room);
			} else {
				heartbeat(st, frame);
			}
			return;
		}

		deadline_set = 0;
		pc++;
		return;
	}

#ifdef LP_AUTOPILOT_MOUSE
	// Actuations go through the real mouse instead of the switch below:
	// lp_apmouse chases the cursor to the target with the emulator
	// injecting genuine XN-110 counts, and clicks arrive as genuine
	// button edges. That takes logic steps, so PENDING holds the pc
	// still, exactly as an unfinished wait does. The step kinds are laid
	// out with the actuations first, which is what makes this one
	// comparison.
	if (st->kind <= STEP_SKIP) {
		switch (mm_apmouse_step(st)) {
		case AP_STEP_FAILED:
			fail(st, "%s", mm_apmouse_error());
			return;
		case AP_STEP_DONE:
			pc++;
			return;
		default:
			return;
		}
	}
#endif

	switch (st->kind) {
	case STEP_MOVE:
		mm_set_cursor(st->a, st->b);
		break;
	case STEP_POINT: {
		int r = point_at_object(st->a);

		if (r < 0)
			fail(st, "object %d is off the side of the screen; "
			     "walk the ego over first", st->a);
		else if (!r)
			fail(st, "object %d is not in room %d", st->a,
			     mm.current_room);
		break;
	}
	case STEP_POINT_ACTOR: {
		int r = point_at_actor(st->a);

		if (r < 0)
			fail(st, "actor %d is off the side of the screen", st->a);
		else if (!r)
			fail(st, "actor %d is not visible in room %d", st->a,
			     mm.current_room);
		break;
	}
	case STEP_VERB:
		if (!click_verb(st->a))
			fail(st, "verb %d is not on screen", st->a);
		break;
	case STEP_ITEM:
		if (!click_item(st->a))
			fail(st, "object %d is not in the visible inventory",
			     st->a);
		break;
	case STEP_CLICK:
		mm_handle_click(1);
		break;
	case STEP_RCLICK:
		mm_handle_click(0);
		break;
	case STEP_SKIP:
		mm_abort_cutscene();
		break;
	case STEP_START:
		mm_write_var(MM_VAR_KEYPRESS, 16);
		mm_run_input_script(MM_CLICK_KEY, 16, 1);
		break;
	case STEP_CAM_ZOOM:
		mm_loopycam_zoom(st->a);
		break;
	case STEP_CAM_PRINT:
		// Arms the print; the render side captures on the next compose
		// and the print lands the step after -- follow with a short
		// `wait frames` before asserting the counter.
		mm_loopycam_print_request();
		break;
	case STEP_CAM_EXIT:
		mm_loopycam_exit();
		break;
	case STEP_SOUND:
		mm_sound_start(st->a);
		break;
	case STEP_CAM_EXPECT:
		if (st->a == 0 && !!mm_loopycam_active() != st->b)
			fail(st, "expected cam active %d, got %d", st->b,
			     !!mm_loopycam_active());
		else if (st->a == 1 && mm_loopycam_prints() != st->b)
			fail(st, "expected %d prints, got %d", st->b,
			     mm_loopycam_prints());
		break;
	case STEP_EXPECT_ROOM:
		if (mm.current_room != (uint16_t) st->a)
			fail(st, "expected room %d, got %d", st->a,
			     mm.current_room);
		break;
	case STEP_EXPECT_VAR:
		if (mm_read_var(st->a) != st->b)
			fail(st, "expected var %d == %d, got %d", st->a,
			     st->b, (int) mm_read_var(st->a));
		break;
	case STEP_EXPECT_OWNER:
		if (mm_get_owner(st->a) != st->b)
			fail(st, "expected object %d owned by %d, got %d",
			     st->a, st->b, mm_get_owner(st->a));
		break;
	case STEP_EXPECT_STATE:
		if (mm_get_state(st->a) != st->b)
			fail(st, "expected object %d state %d, got %d",
			     st->a, st->b, mm_get_state(st->a));
		break;
	case STEP_EXPECT_NAME: {
		// Names are padded with '@' out to a fixed width in the object
		// block, and the interface truncates rather than showing them,
		// so the comparison is a prefix and the padding is not part of
		// what the replay is asserting.
		const uint8_t *name = mm_object_or_actor_name(st->a);
		size_t n = strlen(st->text);

		if (!name || strncmp((const char *) name, st->text, n))
			fail(st, "expected object %d named \"%s\", got \"%s\"",
			     st->a, st->text, name ? (const char *) name : "");
		break;
	}
	case STEP_HASH:
#ifdef MM_HOST
		if (num_hashes < MM_REPLAY_MAX_STEPS) {
			snprintf(hashes[num_hashes].name,
			         sizeof hashes[num_hashes].name, "%s",
			         st->text);
			hashes[num_hashes].value = mm_host_state_hash();
			num_hashes++;
		}
#else
		// No state hash on the cartridge -- fnv over the whole variable
		// space every checkpoint is desktop work. A checkpoint still
		// says where the run got to, which is what it is for here.
		printf("  [%ld] checkpoint %s\n", frame, st->text);
#endif
		break;
	case STEP_LOG:
		printf("  [%ld] %s\n", frame, st->text);
		break;
	case STEP_DUMP: {
		int ego = (int) mm_read_var(MM_VAR_EGO);
		int vx = (int) mm_read_var(MM_VAR_VIRT_MOUSE_X);
		int vy = (int) mm_read_var(MM_VAR_VIRT_MOUSE_Y);
		int obj = mm_find_object(vx * 8, vy * 2);
		const uint8_t *name = mm_object_or_actor_name(obj);
		int valid = ego > 0 && ego < MM_NUM_ACTORS;

		printf("  [%ld] room %d  ego %d at %d,%d box %d %s chore %d "
		       "pos %d/%d  iface %02X  talking %d\n",
		       frame, mm.current_room, ego,
		       valid ? mm.actors[ego].x : -1,
		       valid ? mm.actors[ego].y : -1,
		       valid ? mm.actors[ego].walkbox : -1,
		       (valid && mm.actors[ego].moving) ? "walking" : "still",
		       valid ? mm.actors[ego].anim : -1,
		       valid ? mm.actors[ego].cost_curpos : -1,
		       valid ? mm.actors[ego].cost_end : -1,
		       mm.user_state, mm.talk_anim_actor);
		printf("        cursor %d,%d -> virt %d,%d -> object %d "
		       "\"%s\"\n", mm_cursor_x(), mm_cursor_y(), vx, vy,
		       obj, name ? (const char *) name : "");
		// Where the camera is, what it is chasing, and whether that
		// actor is even in the room being shown -- which is the whole
		// question when the view moves and nothing on screen did.
		{
			int f = mm.camera_follows;
			int here = f > 0 && f < MM_NUM_ACTORS &&
			           mm_actor_in_current_room(&mm.actors[f]);

			printf("        camera %d dest %d mode %d follows %d "
			       "(room %d, %s)\n", mm.camera_cur_x,
			       mm.camera_dest_x, mm.camera_mode, f,
			       (f > 0 && f < MM_NUM_ACTORS) ? mm.actors[f].room
			                                    : -1,
			       here ? "on screen" : "NOT in this room");
		}
		printf("        sentence \"%s\"  verb %d obj1 %d prep %d "
		       "obj2 %d\n", mm.sentence_text,
		       (int) mm_read_var(MM_VAR_SENTENCE_VERB),
		       (int) mm_read_var(MM_VAR_SENTENCE_OBJECT1),
		       (int) mm_read_var(MM_VAR_SENTENCE_PREPOSITION),
		       (int) mm_read_var(MM_VAR_SENTENCE_OBJECT2));

		// What the ego is carrying. The interface shows four at a
		// time, back to front, so reading it off a screenshot answers
		// a different question from "what does this kid own" -- and
		// the second one is what an `item` step is aimed at.
		if (valid) {
			int n = mm_inventory_count(ego), i;

			printf("        carrying %d:", n);
			for (i = 1; i <= n; i++) {
				int obj = mm_find_inventory(ego, i);
				const uint8_t *on = mm_object_or_actor_name(obj);

				printf(" %d \"%s\"", obj,
				       on ? (const char *) on : "");
			}
			printf("\n");
		}

		// Everyone else in the room. Whether Edna has arrived yet, and
		// how far away she is, is the whole of the question in the
		// rooms she patrols -- and there is no other way to see it.
		{
			int a;

			for (a = 1; a < MM_NUM_ACTORS; a++) {
				const struct mm_actor *ac = &mm.actors[a];
				const uint8_t *an;

				if (a == ego || ac->room != mm.current_room ||
				    !ac->visible)
					continue;
				an = mm_object_or_actor_name(a);
				// The chore and where the costume has got to
				// inside it. Without these an actor that is
				// animating and one that is frozen in the same
				// pose look identical from here, which is how
				// the talking chore went unnoticed for so long:
				// every line in the game was delivered by
				// somebody standing perfectly still, and no
				// check this project has could see it.
				printf("        actor %d at %d,%d %s chore %d "
				       "pos %d/%d \"%s\"\n",
				       a, ac->x, ac->y,
				       ac->moving ? "walking" : "still",
				       ac->anim, ac->cost_curpos, ac->cost_end,
				       an ? (const char *) an : "");
			}
		}
		break;
	}
	default:
		break;
	}

	pc++;
}

int mm_replay_active(void)
{
	return num_steps > 0;
}

int mm_replay_finished(void)
{
	return failed || pc >= num_steps;
}

//
// Report, and compare against a golden file if one was given.
//
// The golden file is `<name> <hash>` per line, in order. A missing golden file
// is not an error -- it is how one gets written -- but a *mismatched* one is,
// because that is the whole point: a replay that still reaches the end of the
// game while every state hash along the way has changed has not proved much.
//
#ifdef MM_HOST
int mm_replay_report(const char *golden_path)
{
	FILE *f;
	int i, mismatches = 0;

	if (failed) {
		printf("replay FAILED at step %d of %d\n", pc + 1, num_steps);
		return 0;
	}

	if (pc < num_steps) {
		printf("replay INCOMPLETE: stopped at step %d of %d "
		       "(line %d) -- ran out of frames\n",
		       pc + 1, num_steps, steps[pc].line);
		return 0;
	}

	printf("replay complete: %d steps, %d checkpoints\n",
	       num_steps, num_hashes);

	if (!golden_path) {
		for (i = 0; i < num_hashes; i++)
			printf("%s %08X\n", hashes[i].name,
			       (unsigned) hashes[i].value);
		return 1;
	}

	f = fopen(golden_path, "r");
	if (!f) {
		printf("no golden file at %s -- writing one\n", golden_path);
		f = fopen(golden_path, "w");
		if (!f) {
			printf("FAIL: cannot write %s\n", golden_path);
			return 0;
		}
		for (i = 0; i < num_hashes; i++)
			fprintf(f, "%s %08X\n", hashes[i].name,
			        (unsigned) hashes[i].value);
		fclose(f);
		return 1;
	}

	for (i = 0; i < num_hashes; i++) {
		char name[MM_REPLAY_MAX_TEXT];
		unsigned value;

		if (fscanf(f, "%63s %x", name, &value) != 2) {
			printf("FAIL: golden file ends after %d of %d "
			       "checkpoints\n", i, num_hashes);
			mismatches++;
			break;
		}
		if (strcmp(name, hashes[i].name)) {
			printf("FAIL: checkpoint %d is \"%s\", golden says "
			       "\"%s\"\n", i, hashes[i].name, name);
			mismatches++;
			continue;
		}
		if (value != hashes[i].value) {
			printf("FAIL: %s hash %08X, golden %08X\n",
			       hashes[i].name, (unsigned) hashes[i].value,
			       value);
			mismatches++;
		}
	}
	fclose(f);

	if (mismatches) {
		printf("replay: %d checkpoint mismatch(es)\n", mismatches);
		return 0;
	}

	printf("replay: all %d checkpoints match %s\n", num_hashes,
	       golden_path);
	return 1;
}
#endif /* MM_HOST */
