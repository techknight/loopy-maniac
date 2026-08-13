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
// Free-running millisecond clock, from an SH7021 ITU channel.
//
// Why this exists: the obvious way to keep time on this machine is to count
// vblanks, and that is what this port did originally. It is wrong in a way
// that is easy to miss -- such a clock only advances when something calls
// bios_vsync(), so all the CPU time spent actually drawing a frame is
// invisible to it. The game paces its 10Hz tic against that clock, so every
// tic cost 100ms of waiting *plus* however long the frame took to render,
// and the game ran measurably slower than intended without anything looking
// wrong from the inside. Counting frames against a frame-derived clock always
// reports the expected number.
//
// A hardware counter does not care what the CPU is doing, so it measures the
// render time too.
//
// Channel choice: ITU0 belongs to the BIOS, which drives BGM playback from it
// (bios_isrAutoUpdateBgm sits on its compare-match vector, and sys_bgmRunning()
// tests its start bit), so it is off limits. Channel 1 is used instead.
//
// Channel 1 rather than one of 2-4 because of the interrupt controller: the
// ITU0 and ITU1 priorities share IPRC, while 2-4 live in IPRD. LoopyMSE only
// implements IPRC, so a higher channel cannot be set up under emulation at
// all. Channel 1 works on both.
//
// Why an interrupt rather than polling: at F_CPU/8 = 2MHz the 16-bit counter
// wraps every 32.768ms, and a single frame takes longer than that to draw, so
// a polling loop would sail straight past wraps and lose time -- reintroducing
// the original bug in a subtler form. The counter is instead cleared on
// compare match, and the handler counts those.
//

#include "loopy.h"

#include "lp_clock.h"
#include "lp_platform.h"

// Counter input is F_CPU/8, and the counter is cleared every TICK_COUNTS,
// giving an interrupt every TICK_MS.
//
// The tick was 10ms until sound was added; two things about the sound backend
// forced it down to 2ms.
//
// Sopwith's engine and hit sounds are 19-42Hz square waves. The synth cannot
// play those as notes -- it folds anything below 65Hz up by octaves -- so they
// are reproduced as a retriggered pulse train instead, and the tick is what
// times the retriggers. At 10ms the rates for plane speeds 5, 6 and 7 all
// quantise to the same value and the engine stops responding to the throttle;
// at 2ms every speed is distinct to within 3%. See lp_sound.c.
//
// The tick is also the MIDI transmit clock. At 2ms it is comfortably longer
// than the 320us it takes SCI1 to shift a byte out, so the handler can emit
// one byte per tick without ever waiting on TDRE -- which matters because a
// TDRE poll cannot work under emulation (LoopyMSE's SCI reads return 0) and
// has no business inside an interrupt handler anyway.
//
// 500 interrupts a second is around 0.3% of the CPU. The gamepad is
// deliberately left at the 100Hz it was validated at -- see PAD_DIV.
#define CLOCK_HZ     (F_CPU / 8)
#define TICK_MS      LP_CLOCK_TICK_MS
#define TICK_COUNTS  (CLOCK_HZ / (1000 / TICK_MS))

#if TICK_COUNTS > 65535
#error "TICK_COUNTS does not fit in GRA1"
#endif

// Sample the pad on every fifth tick. 10 divides by 2 exactly, so this is the
// same 100Hz the title screen input fix in lp_video.c was tested against, and
// it keeps a VDP register read out of the fast path.
#define PAD_DIV      5

#define ITU1_START   0x02 // TSTR bit 1

#define TCR_CLEAR_ON_GRA 0x20 // CCLR = 01
#define TCR_CLOCK_DIV8   0x03 // CKS  = 11
#define TIER_IMIEA       0x01
#define TSR_IMFA         0x01

static volatile uint32_t clock_ticks; // TICK_MS units since init

//
// Wall-time correction, 16.16 fixed point, applied to every LP_ClockMS read.
//
// The tick length above is computed from F_CPU, and F_CPU = 16 MHz is an
// assumption inherited from the homebrew template that no measurement ever
// confirmed -- every emulator agrees with it because they inherited the same
// number, which is exactly why it survived. A stopwatch against real
// hardware finally caught it: the NES-calibrated 1.83 s benchmark walk ran
// in 1.2 s, meaning this clock reads ~1.5x fast on a real console, and with
// it every "real time" thing the engine paces -- scripted delays, the fixed
// interpreter rate, the fps report.
//
// Rather than guess a better constant, LP_ClockCalibrate measures the truth
// each boot against the one wall-time reference the machine itself provides:
// the NTSC field rate. 60 fields are 1001 ms wherever the console is plugged
// in, whatever crystal is on the board. Under LoopyMSE the measurement comes
// out at ~1.0 and changes nothing.
//
// Deliberately NOT corrected: the tick count itself, and with it the ISR
// cadences hung off it (the "100 Hz" pad sampling, the cursor glide feel,
// the sound tick) -- every hardware play-test that approved those ran with
// the fast clock, so their real-world behaviour is the approved behaviour.
//
static uint32_t clock_scale = 1u << 16;

__attribute__((interrupt_handler))
void LP_ClockISR(void)
{
	static uint8_t pad_div;

	// The flag must be read as 1 before it can be written back as 0.
	(void) ITU_TSR1;
	ITU_TSR1 = (uint8_t) ~TSR_IMFA;

	++clock_ticks;

	// Feed the MIDI transmitter. Deliberately O(1) with no polling: this
	// handler runs 500 times a second and must never approach TICK_MS.
	// See lp_sound.c.
	LP_SoundTick();

	// Sample the gamepad here too, every fifth tick. This is the only
	// place that keeps running while the main loop is busy redrawing,
	// which is what stops presses being missed during a slow redraw --
	// see lp_video.c.
	if (++pad_div >= PAD_DIV) {
		pad_div = 0;
		LP_PadSample();
	}
}

void LP_ClockInit(void)
{
	// Hold the channel stopped while it is reprogrammed.
	ITU_TSTR &= (uint8_t) ~ITU1_START;

	ITU_TCR1 = TCR_CLEAR_ON_GRA | TCR_CLOCK_DIV8;
	ITU_GRA1 = (uint16_t) (TICK_COUNTS - 1);

	// TCNT is deliberately not written. The channel is stopped and clears
	// itself on the first compare match, so at worst the very first tick
	// is short. It is also the one register LoopyMSE cannot emulate --
	// it asserts on any 16-bit access -- so touching it would make the
	// emulator unusable for no real benefit.

	(void) ITU_TSR1;
	ITU_TSR1 = (uint8_t) ~TSR_IMFA;
	ITU_TIER1 = TIER_IMIEA;

	clock_ticks = 0;

	// Priority 15, and unmask everything below it, matching what the
	// homebrew template does for the BIOS sound interrupt.
	sys_setInterruptPriority(INT_PRIO_ITU1, 0xF);
	sys_setInterruptMask(0xE);

	ITU_TSTR |= ITU1_START;
}

//
// The Loopy's real clock, for the scale below. 24.576 MHz fits the stopwatch
// evidence exactly: the NES-calibrated 1.83 s benchmark walk ran in 1.2 s
// uncorrected, a ratio of 1.53, and 24.576/16 = 1.536 -- and it is a stock
// crystal. Overridable if a better measurement ever lands
// (LOGICDEFS='-DLP_CLOCK_REAL_HZ=...').
//
#ifndef LP_CLOCK_REAL_HZ
#define LP_CLOCK_REAL_HZ 24576000
#endif

// What the calibration window measured, for the PROFILE overlay: ticks
// counted across 60 fields. ~500 self-consistent (emulator), more on real
// hardware.
static uint32_t cal_dt;

//
// Must run after LP_VideoInit (bios_vsync needs the display armed) and
// LP_ClockInit. Costs one second of black screen at boot; a field boundary
// is waited for first so the count covers exactly 60 whole fields.
//
// This measurement CLASSIFIES rather than corrects. Correcting from it was
// tried first and under-corrected by ~25% on the console: ticks are lost
// while blocked in bios_vsync -- the ITU's compare flag is a single bit, so
// a handler held off past the next match (by the BIOS's own vblank work, or
// its sleep) merges two ticks into one, and LoopyMSE's interrupt model
// queues instead of merging, which is why the emulator never showed it. So:
// a window that measures ~500 ticks means the F_CPU model is
// self-consistent (an emulator built from the same assumption) and the
// scale stays 1.0; anything else is a real console, which gets the measured
// crystal ratio above. Both branches are exact; the window only picks one.
//
void LP_ClockCalibrate(void)
{
	uint32_t t0;
	int i;

	bios_vsync();
	t0 = clock_ticks;
	for (i = 0; i < 60; i++)
		bios_vsync();
	cal_dt = clock_ticks - t0;

	if (cal_dt < 450 || cal_dt > 550)
		clock_scale = (uint32_t) (((uint64_t) F_CPU << 16) /
		                          LP_CLOCK_REAL_HZ);
}

uint32_t LP_ClockCalDT(void)
{
	return cal_dt;
}

uint32_t LP_ClockMS(void)
{
	// Resolution is TICK_MS, not 1ms. That is deliberate: reading TCNT for
	// the sub-tick remainder would be more precise, but the game paces
	// itself in 100ms steps, so 2ms is already two orders of magnitude
	// finer than anything that reads this. A single volatile read also
	// avoids having to guard against the handler firing mid-read.
	// The calibration scale (see LP_ClockCalibrate) converts the assumed
	// tick length into measured wall time.
	return (uint32_t) (((uint64_t) clock_ticks * TICK_MS * clock_scale)
	                   >> 16);
}

uint32_t LP_ClockTicks(void)
{
	return clock_ticks;
}

uint32_t LP_ClockScale16(void)
{
	return clock_scale;
}
