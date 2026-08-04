//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Host video output: dump the framebuffer as a PNG.
//
// This exists so the renderer can be checked against tools/dump_rooms.py --
// the Python reference that was verified by eye in M0 -- without involving an
// emulator, a cartridge or an SH-1. If src/gfx_nes.c and the Python produce
// identical images for all 54 rooms, the C port is correct, and any later
// difference on the console is a platform problem rather than a decoding one.
//
// The slot-to-colour mapping here has to mirror what the VDP palette does on
// hardware: slots 0-15 index the room's background sub-palettes, slots 64-127
// are the absolute NES palette.
//

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "gfx.h"
#include "host.h"
#include "mm.h"

// Mesen's NTSC palette, the same table tools/extract_nes.py bakes into the
// archive and ScummVM uses by default.
extern const uint8_t *LP_ResPaletteTable(void);

static void rgb_from_nes(int index, uint8_t *out)
{
	// The archive stores RGB555 big-endian; unpack back to 8 bits per
	// channel for the PNG. The low bits are replicated so white stays white.
	const uint8_t *table = LP_ResPaletteTable();
	uint16_t v;
	int r, g, b;

	if (!table) {
		out[0] = out[1] = out[2] = 0;
		return;
	}

	index &= 0x3F;
	v = (uint16_t) ((table[index * 2] << 8) | table[index * 2 + 1]);

	r = (v >> 10) & 0x1F;
	g = (v >> 5) & 0x1F;
	b = v & 0x1F;

	out[0] = (uint8_t) ((r << 3) | (r >> 2));
	out[1] = (uint8_t) ((g << 3) | (g >> 2));
	out[2] = (uint8_t) ((b << 3) | (b >> 2));
}

//
// Resolve a framebuffer slot to an NES colour index, exactly as the hardware
// palette would.
//
static int nes_index_for_slot(uint8_t slot)
{
	const uint8_t *bg = mm_gfx_background_palette();

	if (slot >= MM_SLOT_NES_BASE)
		return slot - MM_SLOT_NES_BASE;
	if (slot < MM_SLOT_SPR_BASE)
		return bg[slot];
	if (slot < MM_SLOT_SPR_BASE + 16)
		return mm_sprite_palette()[slot - MM_SLOT_SPR_BASE];

	return MM_NES_BLACK;
}

static void put_chunk(FILE *f, const char *tag, const uint8_t *data, size_t len)
{
	uint8_t hdr[8];
	uint32_t crc;
	uint8_t crcbuf[4];

	hdr[0] = (uint8_t) (len >> 24);
	hdr[1] = (uint8_t) (len >> 16);
	hdr[2] = (uint8_t) (len >> 8);
	hdr[3] = (uint8_t) len;
	memcpy(hdr + 4, tag, 4);
	fwrite(hdr, 1, 8, f);
	if (len)
		fwrite(data, 1, len, f);

	crc = crc32(0, hdr + 4, 4);
	if (len)
		crc = crc32(crc, data, (unsigned) len);
	crcbuf[0] = (uint8_t) (crc >> 24);
	crcbuf[1] = (uint8_t) (crc >> 16);
	crcbuf[2] = (uint8_t) (crc >> 8);
	crcbuf[3] = (uint8_t) crc;
	fwrite(crcbuf, 1, 4, f);
}

//
// Write an 8-bit indexed PNG. Indexed rather than RGB so the output is
// byte-comparable with what tools/dump_rooms.py produces.
//
int mm_host_write_png(const char *path, const uint8_t *pixels,
                      int width, int height, int pitch)
{
	FILE *f = fopen(path, "wb");
	uint8_t ihdr[13];
	uint8_t plte[64 * 3];
	uint8_t *raw;
	uLongf comp_len;
	uint8_t *comp;
	int y, i;

	if (!f) {
		fprintf(stderr, "cannot write %s\n", path);
		return 0;
	}

	fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);

	ihdr[0] = (uint8_t) (width >> 24);  ihdr[1] = (uint8_t) (width >> 16);
	ihdr[2] = (uint8_t) (width >> 8);   ihdr[3] = (uint8_t) width;
	ihdr[4] = (uint8_t) (height >> 24); ihdr[5] = (uint8_t) (height >> 16);
	ihdr[6] = (uint8_t) (height >> 8);  ihdr[7] = (uint8_t) height;
	ihdr[8] = 8;   // bit depth
	ihdr[9] = 3;   // colour type: indexed
	ihdr[10] = ihdr[11] = ihdr[12] = 0;
	put_chunk(f, "IHDR", ihdr, sizeof ihdr);

	for (i = 0; i < 64; i++)
		rgb_from_nes(i, plte + i * 3);
	put_chunk(f, "PLTE", plte, sizeof plte);

	// One filter byte per row, filter type 0.
	raw = malloc((size_t) height * (width + 1));
	for (y = 0; y < height; y++) {
		uint8_t *row = raw + (size_t) y * (width + 1);
		int x;

		row[0] = 0;
		for (x = 0; x < width; x++)
			row[1 + x] = (uint8_t) nes_index_for_slot(
			    pixels[(size_t) y * pitch + x]);
	}

	comp_len = compressBound((uLong) height * (width + 1));
	comp = malloc(comp_len);
	compress2(comp, &comp_len, raw, (uLong) height * (width + 1), 9);
	put_chunk(f, "IDAT", comp, comp_len);
	put_chunk(f, "IEND", NULL, 0);

	free(raw);
	free(comp);
	fclose(f);
	return 1;
}
