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
// Battery-backed save RAM access for LoopyManiac (carried over from loopy-sopwith).
//

#ifndef __LP_SAVE_H__
#define __LP_SAVE_H__

#include <stdbool.h>
#include <stdint.h>

// Fixed offsets within SRAM for each saved block.
#define LP_SAVE_OFF_CONFIG   0x0000
#define LP_SAVE_OFF_GAME     0x0100
#define LP_SAVE_OFF_QUICK    0x1000

//
// Two slots now: the game's own, which its save screen writes, and the
// quicksave the shoulder buttons reach. Each is everything up to the next
// block, less its own six-byte header.
//
// This header used to say one slot, and to say that a second would be
// reachable only from a menu of our own and that the thing to do was measure
// before splitting. Measured: a save is 20,581 bytes raw and compresses to
// 1,374 early on and 2,554 at the end of a full playthrough, so 12% is the
// realistic worst case and just under 4 KB a slot is comfortably above it.
//
// What the split does cost is headroom against a *pathological* state. RLE's
// true worst case is larger than the whole chip, so neither one slot nor two
// could hold it; the difference is only how much slack there is before that
// stops being theoretical. rle_encode() is given the cap and refuses rather
// than overrunning, so the failure is a save that does not happen rather than
// one that lands in the neighbouring slot.
//
#define LP_SAVE_GAME_MAX     (LP_SAVE_OFF_QUICK - LP_SAVE_OFF_GAME - 6)
#define LP_SAVE_QUICK_MAX    (8192 - LP_SAVE_OFF_QUICK - 6)

// Reads a previously saved block. Returns false (leaving dst untouched) if no
// block of exactly this length has been written at this offset.
bool LP_SaveRead(uint32_t offset, void *dst, uint16_t len);

void LP_SaveWrite(uint32_t offset, const void *src, uint16_t len);

// Payload length of the block at this offset, or 0 if there is none. Lets a
// caller size a variable-length record before reading it.
uint16_t LP_SaveLength(uint32_t offset);

#endif
