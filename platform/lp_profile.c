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
// Frame-time profiler for the Casio Loopy build. See lp_profile.h.
//

#include "lp_profile.h"

#ifdef LP_PROFILE

#include <stdio.h>

#include "lp_clock.h"

// Frames per report. A power of two so the divide is a shift, and long enough
// that the 2ms tick quantisation averages out: a span that really takes 12.3ms
// is sampled as 6 or 7 ticks frame to frame, and 64 samples pin the mean to
// well under a tenth of a millisecond. It is also about six seconds of play at
// the 10Hz tic, which is slow enough to read off a CRT.
#define PROFILE_FRAMES 64

static uint32_t start_ticks[LP_PHASE_COUNT];
static uint32_t accum_ticks[LP_PHASE_COUNT];
static uint32_t frames;
static uint32_t oneshot_ms;
static char report[40];

void LP_ProfileEnter(enum lp_phase phase)
{
	start_ticks[phase] = LP_ClockTicks();
}

void LP_ProfileLeave(enum lp_phase phase)
{
	accum_ticks[phase] += LP_ClockTicks() - start_ticks[phase];
}

uint32_t LP_ProfileOneShotStart(void)
{
	return LP_ClockTicks();
}

void LP_ProfileMarkOneShot(uint32_t start)
{
	oneshot_ms = (LP_ClockTicks() - start) * LP_CLOCK_TICK_MS;
}

// Tenths of a TRUE millisecond per frame, from a raw tick total: the clock
// calibration scale converts the assumed tick length to measured wall time,
// so these numbers survive the F_CPU assumption being wrong. Ordered to keep
// the multiplies first: dividing to ms and then scaling would throw away
// exactly the precision the accumulation was there to recover.
static uint32_t TenthsPerFrame(uint32_t ticks)
{
	return (uint32_t) ((((uint64_t) ticks * LP_CLOCK_TICK_MS * 10u *
	                     LP_ClockScale16()) >> 16) / PROFILE_FRAMES);
}

const char *LP_ProfileFrame(void)
{
	uint32_t r, a, m, u, b;

	int i;

	// The line persists between recomputations rather than flashing up for
	// one frame in 64. There is no other way to read it: the console has no
	// console, and a number visible for a sixtieth of a second is not a
	// measurement you can write down.
	if (++frames < PROFILE_FRAMES) {
		return report[0] ? report : 0;
	}

	r = TenthsPerFrame(accum_ticks[LP_PHASE_ROOM]);
	a = TenthsPerFrame(accum_ticks[LP_PHASE_ACTORS]);
	m = TenthsPerFrame(accum_ticks[LP_PHASE_TEXT]);
	u = TenthsPerFrame(accum_ticks[LP_PHASE_UI]);
	b = TenthsPerFrame(accum_ticks[LP_PHASE_BLIT]);

	// 32 text columns on this screen, so keep it terse, and print what the
	// first hardware profile said matters: the compose breakdown -- room,
	// actors, message band, interface band -- plus the blit, in true ms.
	// V and W were measured trivial and D is the sum of the middle four.
	// The C tail is the boot probe's verdict: C1 = real console with the
	// clock correction applied, C0 = emulator (see LP_ClockCalDT).
	snprintf(report, sizeof(report), "R%lu.%lu A%lu.%lu M%lu.%lu U%lu.%lu B%lu.%lu C%lu",
	         (unsigned long) (r / 10), (unsigned long) (r % 10),
	         (unsigned long) (a / 10), (unsigned long) (a % 10),
	         (unsigned long) (m / 10), (unsigned long) (m % 10),
	         (unsigned long) (u / 10), (unsigned long) (u % 10),
	         (unsigned long) (b / 10), (unsigned long) (b % 10),
	         (unsigned long) LP_ClockCalDT());

	for (i = 0; i < LP_PHASE_COUNT; ++i) {
		accum_ticks[i] = 0;
	}
	frames = 0;

	return report;
}

#else

// Keep the translation unit non-empty: platform/*.c is compiled by wildcard,
// and an empty file is not valid ISO C.
typedef int lp_profile_disabled;

#endif // LP_PROFILE
