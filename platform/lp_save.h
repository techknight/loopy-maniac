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
// Battery-backed save RAM access for the Casio Loopy build of Sopwith.
//

#ifndef __LP_SAVE_H__
#define __LP_SAVE_H__

#include <stdbool.h>
#include <stdint.h>

// Fixed offsets within SRAM for each saved block.
#define LP_SAVE_OFF_CONFIG   0x0000
#define LP_SAVE_OFF_GAME     0x0100

// Everything from LP_SAVE_OFF_GAME to the end of the 8 KB chip, less this
// block's own six-byte header.
//
// One slot, not two. The game itself only ever asks for slot 1 -- Maniac
// Mansion's v1 save screen offers Load and Save and no slot number at all --
// so a second slot would be reachable only from a menu of our own, and the
// plan's own instruction was to ship one slot and measure before splitting.
#define LP_SAVE_GAME_MAX     (8192 - LP_SAVE_OFF_GAME - 6)

// Reads a previously saved block. Returns false (leaving dst untouched) if no
// block of exactly this length has been written at this offset.
bool LP_SaveRead(uint32_t offset, void *dst, uint16_t len);

void LP_SaveWrite(uint32_t offset, const void *src, uint16_t len);

// Payload length of the block at this offset, or 0 if there is none. Lets a
// caller size a variable-length record before reading it.
uint16_t LP_SaveLength(uint32_t offset);

#endif
