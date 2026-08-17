// This program is free software; you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation; either version 2 of the License, or (at your option)
// any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.

#ifndef LP_PRINT_SEAM_H
#define LP_PRINT_SEAM_H

#include <stdint.h>

//
// The sticker printer, behind the same seam as lp_res.h: pure C declarations
// so src/ can print without seeing a Loopy header. The cartridge implements
// them over the BIOS print calls (platform/lp_print.c); the desktop harness
// writes a PNG instead (host/hp_print.c).
//
// The print window is fixed by the BIOS: 256 dots wide by 241 lines, one
// byte per pixel at a 256-byte stride, resolved through a 256-entry RGB555
// palette. The pixels handed over are the engine's own palette-slot bytes --
// the platform resolves slots to colours, exactly as the screen path does.
//

#define LP_PRINT_W 256
#define LP_PRINT_H 241

// bios_getSealType()'s answer: 0 = no cassette, 1 = the standard XS-11 seal
// (and what the XS-14 four-up reports), 3 = the XS-31 VHS spine cassette.
int LP_PrintSealType(void);

// Print one LP_PRINT_W x LP_PRINT_H buffer of palette-slot bytes. Blocks for
// the whole print -- seconds on hardware -- and returns the BIOS status:
// 0 done, 1 failed, 2 no cassette, 3 cancelled, 4 jam, 5 overheat.
int LP_PrintSticker(const uint8_t *slots);

#endif
