// LoopyManiac
// Copyright (C) 2026 Derek Quenneville
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Sticker Shock splash before the game (platform/lp_splash.c).

#ifndef LP_SPLASH_H
#define LP_SPLASH_H

// Fades the splash in, holds it two seconds and fades it out, then leaves
// the screen black (every pixel 0, both pages). The game's first
// LP_SetNESPalette replaces the palette entries it used. Returns when done.
void LP_Splash(void);

#endif
