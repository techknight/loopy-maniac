//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Access to the game data baked into the cartridge.
//
// Cartridge ROM is memory-mapped read-only at 0x0E000000, so every accessor
// here returns a pointer straight into it. Nothing is copied, decompressed or
// cached at runtime: the build-time pipeline (tools/extract_nes.py) already
// expanded the pattern tables, and the remaining resources are used in the
// same packed form ScummVM uses them in. That is what keeps the engine's RAM
// footprint at a fraction of what a desktop SCUMM interpreter needs.
//

#ifndef __LP_RES_H__
#define __LP_RES_H__

#include <stdint.h>

// ScummVM's resource-space sizes (resource_v2.cpp). Costume space is
// overloaded: 0-24 are real costumes, 25-36 the sprite tables, 37-76 the room
// graphics, 77 the charset translation table and 78 the preposition list.
#define MM_NUM_ROOMS    55
#define MM_NUM_SCRIPTS  200
#define MM_NUM_SOUNDS   100
#define MM_NUM_COSTUMES 80

#define MM_PATTERN_TABLE_SIZE 4096

// SCUMM stores multi-byte values little-endian. The SH-1 is big-endian and
// raises a CPU address error on an unaligned 16- or 32-bit load, so resource
// reads must go through these byte-wise accessors. Never cast a resource
// pointer to uint16_t * or uint32_t *; scripts/regress.sh greps for it.
#define RES_LE16(p) ((uint16_t) ((p)[0] | ((p)[1] << 8)))
#define RES_LE32(p) ((uint32_t) ((p)[0] | ((p)[1] << 8) | \
                                 ((uint32_t) (p)[2] << 16) | \
                                 ((uint32_t) (p)[3] << 24)))

// Where the archive lives, supplied by whoever is hosting the engine:
// platform/lp_res_cart.c points at the .incbin'd copy in cartridge ROM,
// host/hp_res.c at a buffer read from disk. Everything above this line is
// then identical in both builds, which is the point -- the archive parser
// that runs on the console is the same code the desktop harness exercises.
const uint8_t *LP_ResArchiveBase(void);
uint32_t LP_ResArchiveBytes(void);

// Returns 0 and leaves the accessors returning NULL if the archive is
// missing, the wrong version, or fails its CRC.
int LP_ResInit(void);

// Human-readable reason LP_ResInit() failed, or NULL on success.
const char *LP_ResError(void);

// NULL for a resource that does not exist -- notably the nine zero-length
// scripts, which the original also has no data for.
const uint8_t *LP_ResRoom(int id);
const uint8_t *LP_ResScript(int id);
const uint8_t *LP_ResSound(int id);
const uint8_t *LP_ResCostume(int id);

// Pre-decoded pattern tables, MM_PATTERN_TABLE_SIZE bytes each. Background
// tables already have the shared base tiles merged in, so selecting a room's
// tileset (or switching costume set) is a pointer assignment.
const uint8_t *LP_ResBackgroundTiles(int tileset);
const uint8_t *LP_ResSpriteTiles(int set);

// The 64-entry NES palette, already converted to the VDP's RGB555.
const uint8_t *LP_ResPaletteTable(void);

const uint8_t *LP_ResGlobalData(void);
uint32_t LP_ResGlobalDataSize(void);

// Tile index at which each background pattern table's room-specific tiles
// begin; below it are the shared base tiles.
int LP_ResBaseTiles(void);

// Total archive size, for the boot banner.
uint32_t LP_ResSize(void);

#endif
