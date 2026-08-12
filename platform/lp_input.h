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

// Call once scanning is enabled (i.e. after LP_VideoInit).
void LP_InputInit(void);

// Current button mask, GAMEPAD_BTN_* from loopy/constants.h. Active high.
uint32_t LP_PadState(void);

// Buttons pressed since the last call, and clears them. Edges are latched in
// the timer interrupt, so a press shorter than one frame is still seen.
uint32_t LP_PadEdges(void);

// Whether an XN-110 mouse is attached. Stock LoopyMSE always reports 0.
int LP_MousePresent(void);

// Accumulated motion and button press edges since the last call, and clears
// them. Deltas are relative; the hardware counters are cleared by reading
// them, which is why sampling lives in the interrupt. Edges are MOUSE_BTN_*
// bits latched on press, mirroring LP_PadEdges, so a click shorter than one
// frame is still seen and a held button is seen exactly once.
void LP_MouseTake(int32_t *dx, int32_t *dy, uint16_t *edges);

#endif
