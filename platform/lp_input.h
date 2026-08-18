//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Casio Loopy input backend.
//

#ifndef __LP_INPUT_H__
#define __LP_INPUT_H__

#include <stdint.h>

//
// Mouse motion shaping, shared by the frame-rate consumer (PollInput) and
// the sample-rate cursor glide in the ISR -- the two must shape identically
// or the per-frame resync would visibly snap. Measured on a real XN-110
// (probe session 2, 2026-08-13): the hardware counts +X right and +Y up, so
// the screen's +Y-down needs the inversion, and the mouse delivers ~145
// counts/cm. The divisor of 2 makes that ~70 px/cm -- a full screen crossing
// in under 4 cm of mat, the sensitivity of the era's desktop mice. All three
// stay overridable with -D (MOUSEDEFS); a gentler feel is -DMM_MOUSE_DIV=4.
//
#ifndef MM_MOUSE_X_SIGN
#define MM_MOUSE_X_SIGN 1
#endif
#ifndef MM_MOUSE_Y_SIGN
#define MM_MOUSE_Y_SIGN (-1)
#endif
#ifndef MM_MOUSE_DIV
#define MM_MOUSE_DIV 2
#endif

// Call once scanning is enabled (i.e. after LP_VideoInit).
void LP_InputInit(void);

// Bracket anything that hands the VDP's IO expansion to the BIOS -- the
// sticker print is the one such thing. Pause stops the sampler; Rescan
// re-arms the controller scan for the attached device, drops every latched
// sample (the print leaves the button image reading "all held", which would
// otherwise block edges forever) and resumes sampling.
void LP_InputPause(void);
void LP_InputRescan(void);

// Current button mask, GAMEPAD_BTN_* from loopy/constants.h. Active high.
uint32_t LP_PadState(void);

// Buttons pressed since the last call, and clears them. Edges are latched in
// the timer interrupt, so a press shorter than one frame is still seen.
uint32_t LP_PadEdges(void);

// Whole pixels of d-pad cursor motion accumulated since the last call, and
// clears them. The speed policy (tap precision, ramp, R turbo, L swallow)
// runs in the timer interrupt at sample rate, where it also glides the
// cursor sprite between game frames -- the caller applies what it takes
// here to the game cursor, exactly as with LP_MouseTake.
void LP_PadCursorTake(int32_t *dx, int32_t *dy);

// Whether an XN-110 mouse is attached. Stock LoopyMSE always reports 0.
int LP_MousePresent(void);

// The buttons as last sampled, MOUSE_BTN_* bits, level not edge. The mouse
// autopilot waits on this between clicks: the next press only makes a fresh
// edge once the hardware has read the button up again.
uint16_t LP_MouseHeld(void);

// Accumulated motion and button press edges since the last call, and clears
// them. Deltas are relative; the hardware counters are cleared by reading
// them, which is why sampling lives in the interrupt. Edges are MOUSE_BTN_*
// bits latched on press, mirroring LP_PadEdges, so a click shorter than one
// frame is still seen and a held button is seen exactly once.
void LP_MouseTake(int32_t *dx, int32_t *dy, uint16_t *edges);

#endif
