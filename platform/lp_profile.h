//
// Copyright(C) 2026 Derek Quenneville
//
// You can redistribute and/or modify this program under the terms of the
// GNU General Public License version 2 as published by the Free Software
// Foundation, or any later version. This program is distributed WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.
//
//
// Frame-time profiler. Built only with `make PROFILE=1`; compiles to nothing
// otherwise, so the macros can be left in the sources permanently.
//
// Why this exists: nothing had ever measured where a frame goes on this
// machine, and the two obvious candidates for optimisation -- the per-pixel
// draw calls and the 51200-byte blit -- are both hardware-only problems. The
// emulator does not model the cart ROM fetch penalty or the VDP bus, so a
// number taken under LoopyMSE says nothing about either. Every claim about
// this port's speed has to come off the console.
//
// Resolution is one ITU tick, LP_CLOCK_TICK_MS (2ms) -- too coarse to time a
// single frame, which is why spans are accumulated across PROFILE_FRAMES
// frames and only divided at the end. Reading TCNT for the sub-tick remainder
// would be finer but LoopyMSE asserts on any 16-bit TCNT access, and a
// profiler that only runs on hardware is not much use for narrowing down
// where to look first.
//

#ifndef __LP_PROFILE_H__
#define __LP_PROFILE_H__

#include <stdint.h>

#ifdef LP_PROFILE

enum lp_phase {
	LP_PHASE_VM,     // interpreter steps and input, per rendered frame
	LP_PHASE_DRAW,   // building the frame in the RAM buffer (whole)
	LP_PHASE_WAIT,   // blocked in bios_vsync()
	LP_PHASE_BLIT,   // moving the RAM buffer into VRAM
	// The compose broken down, probed inside mm_draw_screen. The first
	// hardware profile read D at ~87% of the frame with V, W and B all
	// trivial, so the question became which part of D.
	LP_PHASE_ROOM,   // object nametable update + background
	LP_PHASE_ACTORS, // costumes, with z-masking
	LP_PHASE_TEXT,   // the message band
	LP_PHASE_UI,     // sentence, verb grid, inventory, status
	LP_PHASE_COUNT
};

void LP_ProfileEnter(enum lp_phase phase);
void LP_ProfileLeave(enum lp_phase phase);

// Latch a one-shot duration, in ms, for something that does not happen every
// frame. Used for the title-screen redraw, which is where the per-pixel draw
// calls hurt most and which no per-frame average would ever see.
void LP_ProfileMarkOneShot(uint32_t start_ticks);
uint32_t LP_ProfileOneShotStart(void);

// Count a presented frame. Returns the report line once every PROFILE_FRAMES
// frames and NULL otherwise; the caller draws it. Keeping the drawing out of
// here means the text path stays where it already lives, and means the report
// is not itself inside any of the spans being measured.
const char *LP_ProfileFrame(void);

#define LP_PROF_ENTER(p)      LP_ProfileEnter(p)
#define LP_PROF_LEAVE(p)      LP_ProfileLeave(p)
#define LP_PROF_ONESHOT_START() LP_ProfileOneShotStart()
#define LP_PROF_ONESHOT_END(t)  LP_ProfileMarkOneShot(t)

#else

#define LP_PROF_ENTER(p)        ((void) 0)
#define LP_PROF_LEAVE(p)        ((void) 0)
#define LP_PROF_ONESHOT_START() 0u
#define LP_PROF_ONESHOT_END(t)  ((void) (t))

#endif // LP_PROFILE

#endif
