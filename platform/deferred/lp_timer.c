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
// Casio Loopy timer backend for Sopwith.
//
// Replaces src/sdl/timer.c.
//
// Time comes from a hardware counter (see lp_clock.c). The field counter kept
// alongside it is a fallback, not the primary source -- see Timer_GetMS().
//

#include "loopy.h"

#include "timer.h"

#include "lp_clock.h"

// Video fields observed by code that actually waited for one. This only
// advances when something calls bios_vsync(), so it systematically undercounts
// real time: everything spent drawing a frame passes without being seen. That
// is exactly why it is no longer the primary clock.
static volatile uint32_t frame_count;

void Timer_CountFrame(void)
{
	++frame_count;
}

void Timer_Init(void)
{
	frame_count = 0;
	LP_ClockInit();
}

int Timer_GetMS(void)
{
	// 1000/60 ms per field, in integer arithmetic.
	uint32_t field_ms = (frame_count * 50u) / 3u;
	uint32_t hw_ms = LP_ClockMS();

	// Take whichever is further ahead.
	//
	// The field clock can only ever lag real time, because it misses
	// everything that happens between vblank waits. The hardware clock
	// tracks real time properly, so it normally wins and this is just a
	// slightly long-winded way of returning it.
	//
	// The point of the comparison is what happens if the hardware clock
	// ever fails to start -- a misconfigured ITU channel, or a handler
	// that never fires. LP_ClockMS() would then sit near zero, and a
	// naive implementation would leave the game frozen waiting for a tic
	// that never comes due. Falling back to the field clock degrades to
	// the old, merely slow behaviour instead of a dead console.
	return (int) (hw_ms > field_ms ? hw_ms : field_ms);
}

// Note: despite the parameter name inherited from the original interface,
// this is milliseconds (the SDL backend passed it straight to SDL_Delay).
void Timer_Sleep(int usec)
{
	int fields;

	if (usec <= 0) {
		return;
	}

	// Waiting whole fields is genuinely real-time accurate: each
	// bios_vsync() really does block for one field. Rounding up means
	// short sleeps become 16.7ms, which callers tolerate -- the main loop
	// only uses this to avoid spinning between tics.
	fields = (usec + 16) / 17;
	if (fields < 1) {
		fields = 1;
	}

	while (fields-- > 0) {
		bios_vsync();
		++frame_count;
	}
}
