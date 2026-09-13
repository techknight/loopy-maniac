// This program is free software; you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation; either version 2 of the License, or (at your option)
// any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.

//
// The sticker printer, through the boot BIOS.
//
// Adapted from LoopyDOOM's platform/loopy_print.c (ThroatyMumbo,
// GPL-2.0-or-later, https://github.com/ThroatyMumbo/LoopyDOOM). See NOTICE.md.
//
// Everything below is the sequence LoopyDOOM proved on hardware
// (platform/loopy_print.c there, itself modelled on floopy-print): the BIOS
// owns the head, the motor and the sensors; the cartridge's whole job is to
// hand bios_print8bpp a 256-strided 8bpp buffer plus an RGB555 palette in
// console RAM and drive its polled state machine until it settles. LoopyMSE
// 0.5.3 hooks the same BIOS entry point and writes a PNG beside the ROM, so
// this path is testable without paper.
//
// The call is synchronous and blocks for the whole print -- seconds. That is
// a feature here, not a hazard: the camera mode has already frozen the
// interpreter and presented its "PRINTING..." frame before this runs (see
// loopycam.c), so the player is looking at exactly what the printer is
// printing for exactly as long as it prints.
//

#include <stdint.h>

#include "loopy.h"
#include "lp_clock.h"
#include "lp_input.h"
#include "lp_print.h"
#include "lp_sound.h"
#include "lp_video.h"

// The head-temperature poll: 0 once warm enough. In bios.h's family but
// absent from it -- the address is LoopyDOOM's, hardware-confirmed, added to
// tools/address_loopy.ld alongside the other print entries.
extern uint32_t bios_checkPrintTemp(void);

//
// Zeroing these BIOS ISR-work pointers selects the synchronous, no-IRQ print
// path. They live in the low-0x100 RAM the linker already reserves for the
// BIOS (tools/loopy.ld).
//
#define BIOS_PRINT_ISR_WORK  (*(volatile uint32_t *) 0x0900000Cu)
#define BIOS_PRINT_ISR_FLAG  (*(volatile uint32_t *) 0x09000010u)
#define BIOS_PRINT_ISR_WORK2 (*(volatile uint32_t *) 0x09000014u)

// LoopyDOOM's guards, kept verbatim: a state machine that will not settle
// and a head that will not warm are both "give up", never "hang the console".
#define PRINT_STEP_GUARD 200000u
#define TEMP_WAIT_GUARD  20000000u

int LP_PrintSealType(void)
{
	return bios_getSealType();
}

int LP_PrintSticker(const uint8_t *slots)
{
	static uint16_t pal[256];   // must live in console RAM, not ROM
	uint32_t guard = PRINT_STEP_GUARD;
	int status;

	LP_PrintPalette(pal);

	// The printer and the controller scan share the VDP's IO expansion,
	// and neither survives the other touching it mid-flight: the first
	// hardware print came back with the mouse's button image dead (see
	// LP_InputRescan). The sampler stops for the whole print and the
	// scan is re-armed after, on every exit path -- refusals included,
	// since the BIOS has been at the IO by the time it refuses.
	LP_InputPause();

	// Refuse new note-ons for the length of the print.
	//
	// The notes that are already sounding have been released by the caller
	// (mm_sound_suspend, in src/sound.c -- it is the layer that knows which
	// notes they are, and the synth's note-off has to name the note). This
	// is the belt to that: bios_print8bpp does not return for several
	// seconds and the interpreter does not run while it works, so nothing
	// should be asking for a note anyway, and if something does it waits.
	//
	// Either way the release itself gets out. The ITU1 tick keeps going
	// through a print -- hardware test 2, where the cursor glided all the
	// way through one -- and that tick is what feeds the transmitter, a
	// byte every 2 ms, so the queue drains while the BIOS works.
	LP_SoundEnable(0);

	BIOS_PRINT_ISR_WORK = 0;
	BIOS_PRINT_ISR_FLAG = 0;
	BIOS_PRINT_ISR_WORK2 = 0;

	for (;;) {
		// The buffer is read, never written, but the BIOS prototype
		// predates const.
		uint8_t r = bios_print8bpp((uint8_t *) slots, pal, 1);

		// Only warm-up (5) is worth retrying: spin the temperature
		// poll until the head is ready, then ask again. Everything
		// else -- 0 done, 3 cancelled, or a refusal (1 general, 2 no
		// cassette, 4 jam) -- is final; retrying a refusal without
		// the player re-pressing the shutter would fight the very
		// sensor that refused. (LoopyDOOM retries those too; its
		// guard makes that a slow failure, this makes it a fast one.)
		if (r != 5) {
			status = r;
			break;
		}

		{
			uint32_t tg = TEMP_WAIT_GUARD;

			while (bios_checkPrintTemp() != 0)
				if (--tg == 0)
					break;
			if (tg == 0) {
				status = 5;
				break;
			}
		}
		if (--guard == 0) {
			status = 5;
			break;
		}
	}

	// The print disturbs more machine state than the IO expansion: on
	// hardware it also stopped the free-running ITU2 counter the console
	// clock reads, and a frozen clock starves the interpreter of time --
	// the game renders and the sprite glides while nothing else ever runs
	// again (hardware test 2). Re-arm both before anyone notices.
	LP_ClockRearm();
	LP_InputRescan();
	LP_SoundEnable(1);
	return status;
}
