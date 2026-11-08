//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Casio Loopy video backend.
//

#ifndef __LP_VIDEO_H__
#define __LP_VIDEO_H__

#include <stdint.h>

// Maniac Mansion NES renders at 256x240, and the Loopy displays exactly that
// in 240-line mode -- no scaling, no letterboxing, no aspect correction.
// MM_SCREEN_W/H and the palette-slot layout come from src/gfx.h: they are
// rendering conventions shared with the desktop harness, not VDP properties.
// The palette-slot layout lives in src/gfx.h -- it is a rendering convention
// shared by the console and the desktop harness, not a property of the VDP.
#include "gfx.h"

void LP_VideoInit(void);

// Arm the BIOS's controller scan: the mouse alone, or pad and mouse together
// (the only mode that can detect either). Every bios_vdpMode() call goes
// through here, because it can reset the bitmap's fast memory mode, which
// this sets again.
void LP_VideoScan(int mouse_only);

// The frame under construction. MM_SCREEN_W * MM_SCREEN_H bytes, one slot per
// pixel, and it persists between frames so only changed regions need redrawing.
uint8_t *LP_Framebuffer(void);

// Load 16 background and 16 sprite entries from NES palette indices into the
// live slots. Cheap enough to call on every room change.
void LP_SetNESPalette(const uint8_t *bg16, const uint8_t *spr16);

// Stage one screen palette slot (0-31), or the backdrop, directly as RGB555,
// for what draws before the game has a palette: the splash. LP_Present
// publishes them in the blank like any other palette change.
void LP_StagePalette(int slot, uint16_t rgb555);
void LP_StageBackdrop(uint16_t rgb555);

// Fill a 256-entry RGB555 table resolving every framebuffer palette slot,
// for the printer: 0-31 from the staged screen palette, 64-127 the absolute
// NES mirror, everything else black. Built rather than snapshotted because
// the absolute slots live only in VDP registers.
void LP_PrintPalette(uint16_t out[256]);

// Blit the framebuffer to the back page, wait for vblank, flip.
void LP_Present(void);

// Move the hardware cursor sprite. Parked off-screen when not visible.
void LP_SetCursor(int x, int y, int visible);

// Nudge the cursor sprite by already-shaped pixel deltas without the game's
// involvement -- the input ISR calls this at sample rate so the sprite moves
// smoothly between 20-30 fps game frames. No-op while the cursor is hidden;
// the next LP_SetCursor re-asserts the game's authoritative position.
void LP_CursorGlide(int dx, int dy);

// Stage the cursor glyph into tile VRAM from a sprite pattern table.
void LP_CursorInit(const uint8_t *sprite_pattern);

// Frames presented since boot.
uint32_t LP_FrameCount(void);

#endif
