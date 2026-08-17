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

// For the emulator probe in LP_ClockCalibrate: it pokes the debug SCI's
// registers directly.
#define SH7021_SCI_SHORT_NAMES
#include "loopy.h"

#include "serial.h"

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

static volatile uint32_t clock_ticks; // ISR runs since init (see below)

//
// How the clock really keeps time, and why there are two modes.
//
// Counting tick INTERRUPTS is unreliable on the console: the ITU compare
// flag is a single bit, so whenever the handler is held off past the next
// match -- and the BIOS blocks interrupts for long stretches, worst of all
// inside its vsync wait -- two ticks merge into one and the time is simply
// lost. Measured with a stopwatch against an on-screen counter, the loss
// ran over HALF the ticks while the game sat waiting on vsync, and near
// zero while it was busy composing: the effective clock rate changed with
// what was on screen, which no constant can correct.
//
// So on a real console the ISR instead reads the DELTA of a free-running
// counter (ITU channel 2, no compare, no clear, no interrupt of its own).
// A delayed or merged handler run reads a larger delta; nothing is lost
// unless the handler is held off past a full 16-bit wrap, tens of
// milliseconds, far beyond any observed blocking. The counter's true rate
// is LP_CLOCK_REAL_HZ / 8.
//
// Under LoopyMSE the ISR count is exact (its interrupt model queues rather
// than merges) and 16-bit TCNT reads are unimplemented -- 0 in a release
// build, an assert in a debug one -- so the emulator keeps the
// interrupt-counting mode with the F_CPU model it was built from.
// LP_ClockCalibrate picks the mode. Up to LoopyMSE 0.3 the SCI probe alone
// settled it (SCI reads returned 0 forever, so TDRE never appeared); 0.5
// implements TDRE, so calibration now also watches ITU2 actually count
// before trusting it -- see the notes on LP_ClockCalibrate.
//
// Deliberately unchanged either way: the ISR cadences (pad sampling, the
// cursor glide feel, the sound tick) -- every hardware play-test that
// approved those ran at the cadence the console actually produces.
//
static int hw_counter;                  // console mode: ITU2 deltas
static volatile uint64_t span_accum;    // console: ITU2 counts since boot
static uint16_t tcnt_prev;

__attribute__((interrupt_handler))
void LP_ClockISR(void)
{
	static uint8_t pad_div;

	// The flag must be read as 1 before it can be written back as 0.
	(void) ITU_TSR1;
	ITU_TSR1 = (uint8_t) ~TSR_IMFA;

	++clock_ticks;

	// Console mode: elapsed time comes from the free-running counter's
	// delta, so a delayed or merged handler run recovers everything the
	// interrupt count would have lost. Plain 16-bit wrap arithmetic.
	if (hw_counter) {
		uint16_t t = ITU_TCNT2;

		span_accum += (uint16_t) (t - tcnt_prev);
		tcnt_prev = t;
	}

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
// The effective clock the ITU counters are really fed from, expressed as
// the F_CPU-equivalent of the /8 prescale formula. Measured EXACTLY with
// the loss-proof counter and a stopwatch: two independent 120 s rounds both
// counted 2.000 MHz -- the template's 16 MHz was right, and the earlier
// "fast crystal" inference was an artifact of walk-time modelling, not the
// clock. Kept as a knob for other board revisions.
//
#ifndef LP_CLOCK_REAL_HZ
#define LP_CLOCK_REAL_HZ 16000000
#endif

// What the boot probe decided: 1 = real console, 0 = emulator. For the
// PROFILE overlay.
static uint32_t cal_hw;

//
// Decide whether this is a real console, and apply the clock correction if
// so. Runs any time after LP_ClockInit; needs no display.
//
// Detection is in two stages, because one emulator generation defeats
// each single test:
//
// Stage 1 is the transmit-empty flag on the debug SCI: real hardware
// raises TDRE within a character time of a write, and LoopyMSE's SCI reads
// returned 0 forever up to 0.3 -- the same fact serial.c uses to go blind.
// A vsync-counting calibration was tried twice before this and lied twice:
// ticks merge while blocked in the BIOS vblank wait (the ITU compare flag
// is one bit; a handler held off past the next match loses a tick), and
// they merge at a rate that made the fast clock coincidentally read as
// correct. The SCI probe classifies without measuring time at all, and the
// correction itself is a constant.
//
// Stage 2 exists because LoopyMSE 0.5 implements TDRE (double-buffered, so
// it reads back set immediately) and passes stage 1 -- which then froze
// the whole game at boot: its ITU 16-bit reads still return 0, so the
// "console" clock read a counter that never moved and LP_ClockMS stood
// still. So before committing to the counter, start it and watch it move.
// At phi/8 = 2MHz real silicon shows a nonzero delta within a few
// iterations; a counter that does not count is an emulator, and the
// interrupt-counted mode is correct there anyway. (A debug build of
// LoopyMSE would assert on the probe's TCNT2 read; shipped builds compile
// asserts out.)
//
void LP_ClockCalibrate(void)
{
	unsigned long spin;
	uint16_t t0;
	int moved;
	uint32_t sr;

	// Stage 1: does TDRE ever rise?
	serial_begin_tx(38400);
	TDR0 = 0x55;
	SSR0 &= 0x7F;
	for (spin = 0; spin < 50000UL; spin++) {
		if (SSR0 & 0x80)
			break;
	}
	if (spin >= 50000UL) {
		// LoopyMSE up to 0.3: SCI reads are 0 forever.
		cal_hw = 0;
		return;
	}

	// Stage 2: TDRE rose, but LoopyMSE 0.5+ raises it too. Start ITU2
	// free-running at phi/8 -- no compare clear, no interrupt, just a
	// counter the tick ISR reads deltas from -- and only trust it once
	// it has been seen to count.
	ITU_TSTR &= (uint8_t) ~0x04;
	ITU_TCR2 = TCR_CLOCK_DIV8;
	ITU_TSTR |= 0x04;

	t0 = ITU_TCNT2;
	moved = 0;
	for (spin = 0; spin < 4096UL; spin++) {
		if ((uint16_t) (ITU_TCNT2 - t0) != 0) {
			moved = 1;
			break;
		}
	}
	if (!moved) {
		// A counter that does not count is an emulator whose SCI
		// happens to work. Interrupt-counted mode, as ever.
		ITU_TSTR &= (uint8_t) ~0x04;
		cal_hw = 0;
		return;
	}

	cal_hw = 1;

	// Seed the accumulator with the boot-so-far time from the interrupt
	// count so LP_ClockMS is continuous across the switch. clock_ticks
	// kept advancing through the probes above, so nothing is lost.
	sr = IrqBlock();
	span_accum = ((uint64_t) clock_ticks * TICK_MS *
	              LP_CLOCK_REAL_HZ) / 8000u;
	tcnt_prev = ITU_TCNT2;
	hw_counter = 1;
	IrqRestore(sr);
}

uint32_t LP_ClockCalDT(void)
{
	return cal_hw;
}

//
// Re-arm the console time base after the BIOS print (platform/lp_print.c).
//
// Hardware test 2 (2026-08-17) is the reason: after a sticker printed, the
// cursor sprite still glided -- the ITU1 tick ISR was alive -- but the
// reticle, the buttons and the whole interpreter were dead. The catch-up
// loop is paced by LP_ClockMS, and LP_ClockMS was standing still: the
// print's own head/motor timing had stopped the free-running ITU2 counter
// this clock reads its deltas from, and a frozen counter reads delta 0
// forever. A game paced by a frozen clock runs zero steps while rendering
// happily, which is exactly what the console showed.
//
// So: restart ITU2 exactly as LP_ClockCalibrate's stage 2 started it, and
// resynchronise the delta origin so the first ISR read after the print is
// not a wild wrap. span_accum is deliberately kept -- the time blocked
// inside the BIOS is forfeited, the same stall-forfeit the catch-up loop
// applies to every other stall. Emulator mode counts interrupts, reads no
// ITU2, and needs none of this (and must not: 16-bit TCNT reads assert in
// a debug LoopyMSE).
//
void LP_ClockRearm(void)
{
	uint32_t sr;

	if (!hw_counter)
		return;

	sr = IrqBlock();
	ITU_TSTR &= (uint8_t) ~0x04;
	ITU_TCR2 = TCR_CLOCK_DIV8;
	ITU_TSTR |= 0x04;
	tcnt_prev = ITU_TCNT2;
	IrqRestore(sr);
}

uint32_t LP_ClockMS(void)
{
	// Console mode: counts at LP_CLOCK_REAL_HZ/8, converted to true ms.
	// The 64-bit accumulator is written by the ISR, so the read is
	// guarded -- torn halves of a 64-bit value are a real failure mode.
	if (hw_counter) {
		uint64_t counts;
		uint32_t sr = IrqBlock();

		counts = span_accum;
		IrqRestore(sr);
		return (uint32_t) ((counts * 8000u) / LP_CLOCK_REAL_HZ);
	}

	// Emulator: interrupt counting is exact there, and its resolution is
	// TICK_MS, not 1ms. That is deliberate -- the game paces itself in
	// far coarser steps, and a single volatile read needs no guard.
	return clock_ticks * TICK_MS;
}

uint32_t LP_ClockTicks(void)
{
	return clock_ticks;
}

//
// Span measurement for the profiler: a monotonic unit counter and the
// conversion to tenths of a true millisecond. In console mode the unit is
// an ITU2 count (loss-proof); under emulation it is an ISR tick (exact
// there). Wrap-safe as long as spans are accumulated as uint32 deltas.
//
uint32_t LP_ClockSpanUnits(void)
{
	if (hw_counter) {
		uint32_t units;
		uint32_t sr = IrqBlock();

		units = (uint32_t) span_accum;
		IrqRestore(sr);
		return units;
	}
	return clock_ticks;
}

uint32_t LP_ClockSpanTenths(uint32_t units)
{
	if (hw_counter)
		return (uint32_t) (((uint64_t) units * 80000u) /
		                   LP_CLOCK_REAL_HZ);
	return units * TICK_MS * 10u;
}
