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
// Free-running millisecond clock for LoopyManiac (carried over from loopy-sopwith).
//

#ifndef __LP_CLOCK_H__
#define __LP_CLOCK_H__

#include <stdint.h>

// Start the hardware clock. Safe to call more than once.
void LP_ClockInit(void);

// Decide emulator or real console (an SCI TDRE probe -- LoopyMSE's SCI
// reads return 0 forever, hardware raises the flag in a character time) and
// apply the fixed clock correction on the console: the template's F_CPU
// assumption is ~2.1x off there (see LP_CLOCK_REAL_HZ in lp_clock.c).
// Instant; needs only LP_ClockInit.
void LP_ClockCalibrate(void);

// Re-arm the console time base after the BIOS has owned the machine -- the
// sticker print is the one caller. The print stops (or retimes) the
// free-running ITU2 counter the console clock reads deltas from, and a
// frozen counter freezes LP_ClockMS, which starves the interpreter's
// catch-up loop of time: the game renders, the sprite glides, and nothing
// else ever runs again. No-op under emulation.
void LP_ClockRearm(void);

// Milliseconds since LP_ClockInit(). Counts real elapsed time whatever the
// CPU is doing, which is the whole point -- see lp_clock.c. Wall-true only
// after LP_ClockCalibrate has run.
uint32_t LP_ClockMS(void);

// Raw compare-match ticks since LP_ClockInit(), in LP_CLOCK_TICK_MS units.
// LP_ClockMS() is this scaled; the unscaled count exists for the profiler,
// which accumulates deltas across many frames and only divides at the end.
uint32_t LP_ClockTicks(void);

// Span measurement for the profiler: a monotonic unit counter (ITU2 counts
// on a console, ISR ticks under emulation) and the conversion of a unit
// total to tenths of a true millisecond. Accumulate spans as uint32 deltas;
// both are wrap-safe that way.
uint32_t LP_ClockSpanUnits(void);
uint32_t LP_ClockSpanTenths(uint32_t units);

// What the boot probe decided: 1 = real console (correction applied),
// 0 = emulator. Shown on the PROFILE overlay as a diagnostic.
uint32_t LP_ClockCalDT(void);

// Duration of one tick. Deliberately exposed rather than assumed: this is the
// resolution of every measurement taken through LP_ClockTicks().
#define LP_CLOCK_TICK_MS 2

// ITU4 compare-match handler. Referenced by the vector table in boot/.
void LP_ClockISR(void);

#endif
