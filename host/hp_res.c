//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Host-side archive provider.
//
// Reads build/mmres.bin into a buffer and hands it to the same lp_res.c the
// console build uses. The archive's directory offsets are all relative to its
// own base, which is what makes the substitution work without a single #ifdef
// anywhere in the engine -- and means the archive parser exercised here is
// literally the code that will run on the Loopy.
//

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "host.h"
#include "lp_res.h"

static uint8_t *archive;
static uint32_t archive_bytes;

int mm_host_load_archive(const char *path)
{
	FILE *f = fopen(path, "rb");
	long size;

	if (!f) {
		fprintf(stderr, "cannot open %s\n", path);
		return 0;
	}

	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);

	if (size <= 0) {
		fprintf(stderr, "%s is empty\n", path);
		fclose(f);
		return 0;
	}

	archive = malloc((size_t) size);
	if (!archive || fread(archive, 1, (size_t) size, f) != (size_t) size) {
		fprintf(stderr, "cannot read %s\n", path);
		fclose(f);
		return 0;
	}
	fclose(f);

	archive_bytes = (uint32_t) size;
	return 1;
}

const uint8_t *LP_ResArchiveBase(void)
{
	return archive;
}

uint32_t LP_ResArchiveBytes(void)
{
	return archive_bytes;
}
