// This program is free software; you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation; either version 2 of the License, or (at your option)
// any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.

//
// The sticker printer, desktop edition: a PNG instead of paper.
//
// Two environment knobs let a replay exercise the paths a desk has no
// hardware for: MM_PRINT_SEAL overrides the cassette answer (0 none,
// 3 the VHS cassette), MM_PRINT_STATUS forces the print call's return code
// (say, 4 for a jam). Unset, the printer is a healthy XS-11 -- the same
// answer LoopyMSE's emulated printer gives.
//

#include <stdio.h>
#include <stdlib.h>

#include "host.h"
#include "lp_print.h"

int LP_PrintSealType(void)
{
	const char *s = getenv("MM_PRINT_SEAL");

	return s ? atoi(s) : 1;
}

int LP_PrintSticker(const uint8_t *slots)
{
	static int counter;
	const char *s = getenv("MM_PRINT_STATUS");
	char path[64];

	if (s)
		return atoi(s);

	counter++;
	// The console spends seconds inside this call with the interpreter
	// stopped; here it returns at once. Marking both ends anyway is what
	// lets a note log show whether anything was left sounding across it.
	mm_host_midi_mark("print begin");
	snprintf(path, sizeof path, "build/print-%03d.png", counter);
	if (!mm_host_write_png(path, slots, LP_PRINT_W, LP_PRINT_H,
	                       LP_PRINT_W))
		return 1;
	fprintf(stderr, "[print] sticker %d -> %s\n", counter, path);
	mm_host_midi_mark("print end");
	return 0;
}
