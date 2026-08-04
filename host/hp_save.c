//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Host stand-in for the cartridge's battery-backed SRAM.
//
// A flat 8 KB file, addressed exactly as the chip is, so the engine's save code
// is the same code on both targets and a save written here is byte-identical to
// one written on hardware. That equivalence is the point: the round-trip test
// that proves save/load works can then run under a debugger with ASan rather
// than over a serial cable.
//
// The block header is duplicated from platform/lp_save.c rather than shared,
// because that file is SH-1-only (it dereferences 0x02000000 directly) and the
// header is six bytes.
//

#include <stdio.h>
#include <string.h>

#include "host.h"
#include "lp_save.h"

#define SRAM_SIZE 8192
#define SAVE_MAGIC 0x53575054u   // "SWPT"

struct block_header {
	uint32_t magic;
	uint16_t len;
};

static uint8_t sram[SRAM_SIZE];
static const char *sram_path = "build/sram.bin";
static int loaded;

void mm_host_set_sram_path(const char *path)
{
	sram_path = path;
	loaded = 0;
	memset(sram, 0, sizeof sram);
}

//
// Read the file lazily.
//
// The engine can save before it ever loads, and a missing file has to look like
// a blank chip rather than an error -- which is also what a fresh cartridge
// does, so the two agree.
//
static void ensure_loaded(void)
{
	FILE *f;

	if (loaded)
		return;
	loaded = 1;

	f = fopen(sram_path, "rb");
	if (!f)
		return;
	if (fread(sram, 1, sizeof sram, f) == 0) {
		// A zero-length file is a blank chip, not a failure.
	}
	fclose(f);
}

static void flush(void)
{
	FILE *f = fopen(sram_path, "wb");

	if (!f) {
		fprintf(stderr, "hp_save: cannot write %s\n", sram_path);
		return;
	}
	fwrite(sram, 1, sizeof sram, f);
	fclose(f);
}

bool LP_SaveRead(uint32_t offset, void *dst, uint16_t len)
{
	struct block_header hdr;

	ensure_loaded();
	if (offset + sizeof hdr + len > SRAM_SIZE)
		return false;

	memcpy(&hdr.magic, sram + offset, 4);
	memcpy(&hdr.len, sram + offset + 4, 2);

	if (hdr.magic != SAVE_MAGIC || hdr.len != len)
		return false;

	memcpy(dst, sram + offset + sizeof hdr, len);
	return true;
}

uint16_t LP_SaveLength(uint32_t offset)
{
	struct block_header hdr;

	ensure_loaded();
	if (offset + sizeof hdr > SRAM_SIZE)
		return 0;

	memcpy(&hdr.magic, sram + offset, 4);
	memcpy(&hdr.len, sram + offset + 4, 2);

	return (hdr.magic == SAVE_MAGIC) ? hdr.len : 0;
}

void LP_SaveWrite(uint32_t offset, const void *src, uint16_t len)
{
	struct block_header hdr;

	ensure_loaded();
	if (offset + sizeof hdr + len > SRAM_SIZE) {
		fprintf(stderr, "hp_save: block at 0x%04X + %u overruns SRAM\n",
		        (unsigned) offset, (unsigned) len);
		return;
	}

	hdr.magic = SAVE_MAGIC;
	hdr.len = len;

	memcpy(sram + offset + sizeof hdr, src, len);
	memcpy(sram + offset, &hdr.magic, 4);
	memcpy(sram + offset + 4, &hdr.len, 2);
	flush();
}
