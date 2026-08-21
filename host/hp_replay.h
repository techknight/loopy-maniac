//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// The replay step, shared by the desktop harness and the cartridge.
//
// A replay is text on the desktop, where there is a filesystem to read it from
// and a C library to parse it with. The cartridge has neither, so the same
// script is compiled to this structure ahead of time -- `mmhost --emit-steps`
// does it with the parser below, so there is exactly one parser and the
// emulator runs the identical script the suite does. See the autopilot notes in
// platform/lp_main.c.
//

#ifndef HP_REPLAY_H
#define HP_REPLAY_H

// Raised from 2048 when the first replay to finish the game overran it: the
// walkthrough files are a whole playthrough rather than one puzzle, and
// `win-michael.txt` is a little over 2,200 steps.
#define MM_REPLAY_MAX_STEPS 4096
#define MM_REPLAY_MAX_TEXT  64

enum {
	STEP_MOVE, STEP_POINT, STEP_POINT_ACTOR, STEP_VERB, STEP_ITEM,
	STEP_CLICK, STEP_RCLICK, STEP_START, STEP_SKIP,
	STEP_WAIT_FRAMES, STEP_WAIT_ROOM, STEP_WAIT_VAR, STEP_WAIT_STILL,
	STEP_WAIT_WALK, STEP_WAIT_IFACE,
	STEP_EXPECT_ROOM, STEP_EXPECT_VAR, STEP_EXPECT_OWNER,
	STEP_EXPECT_STATE, STEP_EXPECT_NAME,
	STEP_HASH, STEP_LOG, STEP_DUMP,
	// The LOOPY CAM's controls, appended: the dispatcher tests
	// `<= STEP_SKIP` for mouse-actuated steps and the contiguous
	// STEP_WAIT_* range for waits, so new kinds may only grow the tail.
	// These call the camera's own API rather than acting through the
	// cursor -- entering the mode is the real path (verb 11 + item 700 +
	// click), but zoom and shutter are pad buttons, which replays have no
	// vocabulary for.
	STEP_CAM_ZOOM, STEP_CAM_PRINT, STEP_CAM_EXIT, STEP_CAM_EXPECT,
	// `sound <n>` starts a sound the way a script would. There is no
	// vocabulary for "wait until the room is one where something hums",
	// and questions about what the driver does while a sound is playing --
	// the sticker print being the first -- need one sounding on a known
	// frame.
	STEP_SOUND
};

struct replay_step {
	int kind;
	int a, b;
	int line;
	char text[MM_REPLAY_MAX_TEXT];
};

// Run at most one step; call once per frame, after the engine has stepped.
void mm_replay_frame(long frame);
int mm_replay_active(void);
int mm_replay_finished(void);

// The aiming halves of point/verb/item, exposed for the mouse autopilot
// (platform/lp_apmouse.c), which chases the coordinates through the real
// mouse hardware instead of teleporting. Return codes as the steps document:
// 1 found, 0 absent, -1 resolvable but off the screen.
int mm_replay_resolve_object(int object, int *cx, int *cy);
int mm_replay_resolve_actor(int number, int *cx, int *cy);
int mm_replay_resolve_verb(int verbid, int *cx, int *cy);
int mm_replay_resolve_item(int object, int *cx, int *cy);

// Hand the driver a table compiled ahead of time. The table is not copied, so
// it may live in cartridge ROM.
void mm_replay_load_steps(const char *name, const struct replay_step *table,
                          int count);

#ifdef MM_HOST
int mm_replay_load(const char *path);
int mm_replay_report(const char *golden_path);
// Write the loaded script out as the C table above.
int mm_replay_emit_c(const char *path);
#endif

#endif
