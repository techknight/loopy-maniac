# Notices and attribution

LoopyManiac is a native SCUMM v1 interpreter for the Casio Loopy that plays the
NES version of *Maniac Mansion*. It is licensed under the GNU General Public
License, version 2 or later — see `COPYING.md`.

## Game data

**No game data is distributed with this project.** Building requires your own
dump of *Maniac Mansion (USA)* for the NES, supplied at build time:

```
make NESROM=/path/to/rom.unh
```

It must be a **headerless 256 KB PRG image** — an iNES-headered `.nes` file has
a 16-byte header that must be stripped first. The build verifies both the MD5
(`3905799e081b80a61d4460b7b733c206`) and the CRC32 (`0x0D9F5BD1`) and refuses
anything else. The extracted archive (`build/mmres.bin`) and the source ROM are
both excluded from version control.

*Maniac Mansion* is © Lucasfilm Games / LucasArts. This project is unaffiliated
with and unendorsed by any rights holder.

## Derived work

The interpreter is derived from **ScummVM** and **ScummVM Tools**, both GPL, and
that is why this project is GPL:

- [ScummVM](https://github.com/scummvm/scummvm) — the NES-specific engine code
  (`GdiNES` in `engines/scumm/gfx.cpp`, `NESCostumeRenderer` in `costume.cpp`,
  `CharsetRendererNES` in `charset.cpp`, `ScummNESFile` in `file_nes.cpp`, the
  NES palette tables in `palette.cpp`, the music driver in
  `players/player_nes.cpp`) and the SCUMM v1/v2 virtual machine
  (`script.cpp`, `script_v2.cpp`) are the reference this port was written
  against.
- [ScummVM Tools](https://github.com/scummvm/scummvm-tools) —
  `engines/scumm/extract_mm_nes.cpp` is the source of the ROM offset tables and
  the per-resource unpacking rules. `tools/nesrom_tables.py` is generated from
  it by `tools/gen_tables.py`.

ScummVM's NES support was originally contributed by **Quietust**, who also
reverse-engineered the ROM layout these tables encode.

## Platform layer

The Casio Loopy backend's boot code, linker script and hardware headers come
from [Kasami's loopy-homebrew-template](https://github.com/kasamikona/loopy-homebrew-template),
which is zlib licensed. Its notice is in `LICENSE-loopy-template.txt`, and
altered files are marked as such. [Loopy-Tools](https://github.com/kasamikona/Loopy-Tools)
documents the cartridge header, controller matrix and music track format.

[LoopyDOOM](https://github.com/ThroatyMumbo/LoopyDOOM) by ThroatyMumbo is
licensed under the GNU General Public License, version 2 or later. The
sticker-printing sequence in `platform/lp_print.c` is adapted from its
`platform/loopy_print.c`. LoopyDOOM was also a reference for the SH-1
toolchain configuration and the DMA present path.

## Testing

[LoopyMSE](https://github.com/PSI-Rockin/LoopyMSE) is the emulator used for
development. It is not distributed here and requires console BIOS dumps that
are not ours to supply. `emu/loopymse-mouse.patch` adds XN-110 mouse emulation,
which stock LoopyMSE does not implement; it applies to upstream `b32ce2c`, and
its header carries the apply-and-build steps.
