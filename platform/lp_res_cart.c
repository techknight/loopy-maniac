//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Cartridge-side archive provider.
//
// The archive is linked into the .mmres section by tools/mmres.S and lives in
// memory-mapped ROM at 0x0E......, so there is nothing to load -- the base
// address is simply the linker's symbol. host/hp_res.c is the other half of
// this pair.
//

#include <stdint.h>

#include "lp_res.h"

extern const uint8_t mmres_base[];
extern const uint8_t mmres_end[];

const uint8_t *LP_ResArchiveBase(void)
{
	return mmres_base;
}

uint32_t LP_ResArchiveBytes(void)
{
	return (uint32_t) (mmres_end - mmres_base);
}
