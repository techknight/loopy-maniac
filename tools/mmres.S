/*
 * Copyright (C) 2026 Derek Quenneville
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 2 of the License, or (at your option)
 * any later version. This program is distributed WITHOUT ANY WARRANTY.
 *
 * Bake the extracted game data into the cartridge image.
 *
 * .incbin rather than a generated C array: the archive is ~430 KB, and that
 * many C initialisers is slow to compile and pushes GCC's memory use up for
 * no benefit. The linker script gives this its own .mmres section so
 * --gc-sections cannot drop it -- nothing references mmres_base from C except
 * through the extern below.
 *
 * build/mmres.bin is produced by tools/extract_nes.py from a user-supplied
 * ROM and is never checked in.
 */

	.section .rodata.mmres, "a"
	.balign 4
	.global _mmres_base
	.type _mmres_base, @object
_mmres_base:
	.incbin "build/mmres.bin"
	.global _mmres_end
_mmres_end:
	.size _mmres_base, . - _mmres_base
