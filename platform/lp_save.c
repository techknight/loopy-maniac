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
// The cartridge's SRAM stands in for the config file and high score file that
// the desktop build keeps on disk. Saved blocks are tagged with a magic value
// and a length so that a fresh (or differently-sized) cart is detected as
// empty rather than loaded as garbage.
//
// SRAM is mapped at 0x02000000; the linker script sizes the region from
// SRAMSIZE in the makefile.
//

#include <string.h>

#include "loopy.h"

#include "lp_save.h"

#define SRAM_BASE ((volatile uint8_t *) 0x02000000)

#define SAVE_MAGIC 0x53575054u // "SWPT"

// Each block: magic (4) + length (2) + payload. Blocks sit at fixed offsets
// so they can grow independently without disturbing each other.
struct block_header {
	uint32_t magic;
	uint16_t len;
};

static uint8_t ReadByte(uint32_t off)
{
	return SRAM_BASE[off];
}

static void WriteByte(uint32_t off, uint8_t v)
{
	SRAM_BASE[off] = v;
}

bool LP_SaveRead(uint32_t offset, void *dst, uint16_t len)
{
	struct block_header hdr;
	uint8_t *p = (uint8_t *) dst;
	uint16_t i;

	for (i = 0; i < sizeof(hdr); ++i) {
		((uint8_t *) &hdr)[i] = ReadByte(offset + i);
	}

	if (hdr.magic != SAVE_MAGIC || hdr.len != len) {
		return false;
	}

	for (i = 0; i < len; ++i) {
		p[i] = ReadByte(offset + sizeof(hdr) + i);
	}
	return true;
}

uint16_t LP_SaveLength(uint32_t offset)
{
	struct block_header hdr;
	uint16_t i;

	for (i = 0; i < sizeof(hdr); ++i) {
		((uint8_t *) &hdr)[i] = ReadByte(offset + i);
	}

	return (hdr.magic == SAVE_MAGIC) ? hdr.len : 0;
}

void LP_SaveWrite(uint32_t offset, const void *src, uint16_t len)
{
	struct block_header hdr;
	const uint8_t *p = (const uint8_t *) src;
	uint16_t i;

	hdr.magic = SAVE_MAGIC;
	hdr.len = len;

	for (i = 0; i < len; ++i) {
		WriteByte(offset + sizeof(hdr) + i, p[i]);
	}

	// Write the header last: if power is lost mid-save the block simply
	// reads back as absent rather than as a truncated record.
	for (i = 0; i < sizeof(hdr); ++i) {
		WriteByte(offset + i, ((const uint8_t *) &hdr)[i]);
	}
}
