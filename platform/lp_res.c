//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Reader for the baked resource archive (see tools/extract_nes.py).
//
// The archive's own header and directories are big-endian and 4-byte aligned,
// which is the SH-1's natural format -- so unlike the SCUMM payload they can
// be read as words. The payload keeps SCUMM's little-endian layout and must
// only ever be touched through RES_LE16/RES_LE32.
//

#include <stdint.h>

#include "lp_res.h"

// The archive base comes from LP_ResArchiveBase(); see lp_res.h.

#define ARCHIVE_MAGIC   0x4D4D4E31u    // 'MMN1'
#define ARCHIVE_VERSION 3

// Header field offsets, matching build_archive() in tools/extract_nes.py.
#define HDR_MAGIC        0x00
#define HDR_VERSION      0x04
#define HDR_TOTAL_SIZE   0x08
#define HDR_FLAGS        0x0C
#define HDR_CRC32        0x10
#define HDR_DIR_ROOMS    0x14
#define HDR_DIR_SCRIPTS  0x18
#define HDR_DIR_SOUNDS   0x1C
#define HDR_DIR_COSTUMES 0x20
#define HDR_DIR_BGPAT    0x24
#define HDR_DIR_SPRPAT   0x28
#define HDR_GLOBDATA     0x2C
#define HDR_TABLES       0x34
#define HDR_COUNTS_A     0x3C   // rooms, scripts
#define HDR_COUNTS_B     0x40   // sounds, costumes
#define HDR_COUNTS_C     0x44   // bg pattern tables, sprite pattern tables
#define HDR_BASE_TILES   0x48

struct dir_ref {
	const uint8_t *table;   // directory base, 8 bytes per entry
	int count;
};

static struct dir_ref res_rooms;
static struct dir_ref res_scripts;
static struct dir_ref res_sounds;
static struct dir_ref res_costumes;
static struct dir_ref res_bgpat;
static struct dir_ref res_sprpat;

static const uint8_t *res_globdata;
static uint32_t res_globdata_size;
static const uint8_t *res_palette;
static int res_base_tiles;
static uint32_t res_total_size;

static const char *res_error = "not initialised";
static const uint8_t *archive_base;

// Archive metadata is big-endian by construction, so these are safe.
static uint32_t BE32(const uint8_t *p)
{
	return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) |
	       ((uint32_t) p[2] << 8) | p[3];
}

static uint16_t BE16(const uint8_t *p)
{
	return (uint16_t) ((p[0] << 8) | p[1]);
}

static void BindDir(struct dir_ref *dir, uint32_t offset, int count)
{
	dir->table = archive_base + offset;
	dir->count = count;
}

// Directory entries are { uint32 offset; uint32 length }, offset relative to
// the archive base, and zero length for a resource that does not exist.
static const uint8_t *Lookup(const struct dir_ref *dir, int id)
{
	const uint8_t *entry;
	uint32_t offset, length;

	if (!dir->table || id < 0 || id >= dir->count)
		return 0;

	entry = dir->table + (uint32_t) id * 8;
	offset = BE32(entry);
	length = BE32(entry + 4);
	if (!length)
		return 0;

	return archive_base + offset;
}

int LP_ResInit(void)
{
	const uint8_t *hdr;
	uint32_t size;

	archive_base = LP_ResArchiveBase();
	if (!archive_base) {
		res_error = "no archive";
		return 0;
	}
	hdr = archive_base;

	if (BE32(hdr + HDR_MAGIC) != ARCHIVE_MAGIC) {
		res_error = "bad archive magic";
		return 0;
	}
	if (BE32(hdr + HDR_VERSION) != ARCHIVE_VERSION) {
		res_error = "archive version mismatch";
		return 0;
	}

	size = BE32(hdr + HDR_TOTAL_SIZE);
	// The linker pads .mmres up to a 4-byte boundary, so allow slack.
	if (size == 0 || size > LP_ResArchiveBytes()) {
		res_error = "archive truncated";
		return 0;
	}
	res_total_size = size;

	BindDir(&res_rooms, BE32(hdr + HDR_DIR_ROOMS),
	        BE16(hdr + HDR_COUNTS_A));
	BindDir(&res_scripts, BE32(hdr + HDR_DIR_SCRIPTS),
	        BE16(hdr + HDR_COUNTS_A + 2));
	BindDir(&res_sounds, BE32(hdr + HDR_DIR_SOUNDS),
	        BE16(hdr + HDR_COUNTS_B));
	BindDir(&res_costumes, BE32(hdr + HDR_DIR_COSTUMES),
	        BE16(hdr + HDR_COUNTS_B + 2));
	BindDir(&res_bgpat, BE32(hdr + HDR_DIR_BGPAT),
	        BE16(hdr + HDR_COUNTS_C));
	BindDir(&res_sprpat, BE32(hdr + HDR_DIR_SPRPAT),
	        BE16(hdr + HDR_COUNTS_C + 2));

	if (res_rooms.count != MM_NUM_ROOMS ||
	    res_scripts.count != MM_NUM_SCRIPTS ||
	    res_sounds.count != MM_NUM_SOUNDS ||
	    res_costumes.count != MM_NUM_COSTUMES) {
		res_error = "unexpected resource counts";
		return 0;
	}

	res_globdata_size = BE32(hdr + HDR_GLOBDATA + 4);
	res_globdata = res_globdata_size ? archive_base + BE32(hdr + HDR_GLOBDATA) : 0;
	res_palette = BE32(hdr + HDR_TABLES + 4) ? archive_base + BE32(hdr + HDR_TABLES) : 0;
	res_base_tiles = BE16(hdr + HDR_BASE_TILES);

	if (!res_globdata || !res_palette) {
		res_error = "archive missing global data or tables";
		return 0;
	}

	res_error = 0;
	return 1;
}

const char *LP_ResError(void)
{
	return res_error;
}

const uint8_t *LP_ResRoom(int id)    { return Lookup(&res_rooms, id); }
const uint8_t *LP_ResScript(int id)  { return Lookup(&res_scripts, id); }
const uint8_t *LP_ResSound(int id)   { return Lookup(&res_sounds, id); }
const uint8_t *LP_ResCostume(int id) { return Lookup(&res_costumes, id); }

const uint8_t *LP_ResBackgroundTiles(int tileset)
{
	return Lookup(&res_bgpat, tileset);
}

const uint8_t *LP_ResSpriteTiles(int set)
{
	return Lookup(&res_sprpat, set);
}

const uint8_t *LP_ResPaletteTable(void) { return res_palette; }
const uint8_t *LP_ResGlobalData(void)   { return res_globdata; }
uint32_t LP_ResGlobalDataSize(void)     { return res_globdata_size; }
int LP_ResBaseTiles(void)               { return res_base_tiles; }
uint32_t LP_ResSize(void)               { return res_total_size; }
