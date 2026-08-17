//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// The mouse autopilot: replay actuations through the real mouse hardware.
// See the essay at the top of lp_apmouse.c. Compiled only under
// LP_AUTOPILOT_MOUSE.
//

#ifndef LP_APMOUSE_H
#define LP_APMOUSE_H

#include <stdint.h>

struct replay_step;

// What mm_apmouse_step says about the actuation it was handed. PENDING holds
// the replay's pc still, exactly as an unfinished wait does.
#define AP_STEP_PENDING 0
#define AP_STEP_DONE    1
#define AP_STEP_FAILED  2

int mm_apmouse_step(const struct replay_step *st);
const char *mm_apmouse_error(void);

// Whether an actuation is mid-flight. The main loop deals no o2_delay
// jiffies on such steps, so a chase costs the game clock exactly what the
// teleporting flavor's single step costs -- see the note at the jiffy
// dealing in lp_main.c.
int mm_apmouse_busy(void);

// Publish cursor, target and button requests to the emulator. Called every
// logic step, waits included, so the registers never go stale.
void mm_apmouse_tick(int pc);

// PollInput reports the button edges it drained, which is how a requested
// click is confirmed delivered -- the ack rides the same edge the game acted
// on, so there is nothing extra for the emulator to say.
void LP_ApMouseNoteEdges(uint16_t edges);

#endif
