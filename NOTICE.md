# Notices

LoopyManiac is licensed under the GNU General Public License, version 2 or
later. The full text is in `COPYING.md`.

It is the author's own work, except for the third-party parts below.

## Game data

**No game data is distributed with this project.** Building requires your own
dump of *Maniac Mansion (USA)* for the NES, supplied at build time: put it in
`../nes` beside the repository, or

```
scripts/build.sh NESROM=/path/to/rom.nes
```

A `.nes` file, a headerless PRG, or either inside a `.zip` will do. The build
verifies the 256 KB PRG's MD5 (`3905799e081b80a61d4460b7b733c206`) and CRC32
(`0x0D9F5BD1`) and refuses anything else. The extracted archive
(`build/mmres.bin`) and the source ROM are both excluded from version control,
and `scripts/hooks/pre-commit` refuses them.

*Maniac Mansion* is © Lucasfilm Games / LucasArts. This project is unaffiliated
with and unendorsed by any rights holder.

## ScummVM (GPL-2.0-or-later)

The interpreter is derived from [ScummVM](https://github.com/scummvm/scummvm),
and that is why this project is GPL. Its NES-specific engine code (`GdiNES` in
`engines/scumm/gfx.cpp`, `NESCostumeRenderer` in `costume.cpp`,
`CharsetRendererNES` in `charset.cpp`, `ScummNESFile` in `file_nes.cpp`, the
NES palette tables in `palette.cpp`, the music driver in
`players/player_nes.cpp`) and the SCUMM v1/v2 virtual machine (`script.cpp`,
`script_v2.cpp`) are the reference this port was written against.

ScummVM's NES support was originally contributed by **Quietust**, who also
reverse-engineered the ROM layout the tables below encode.

## ScummVM Tools (GPL-2.0-or-later)

[ScummVM Tools](https://github.com/scummvm/scummvm-tools)'
`engines/scumm/extract_mm_nes.cpp` is the source of the ROM offset tables and
the per-resource unpacking rules. `tools/nesrom_tables.py` is generated from it
by `tools/gen_tables.py`.

## Kasami's loopy-homebrew-template (zlib)

[loopy-homebrew-template](https://github.com/kasamikona/loopy-homebrew-template)
supplies the cartridge program's base:
- the SH-1 boot code in `boot/`;
- the Loopy hardware and BIOS headers in `include/`;
- the linker scripts and `platform/serial.c`;
- the SCI1 register setup in `platform/lp_sound.c`.

Altered files are marked as such. The zlib notice is in
`LICENSE-loopy-template.txt`. Kasami's
[Loopy-Tools](https://github.com/kasamikona/Loopy-Tools) documents the
cartridge header, controller matrix and music track format.

## LoopyDOOM (GPL-2.0-or-later)

The sticker printing sequence in `platform/lp_print.c` is adapted from
[LoopyDOOM](https://github.com/ThroatyMumbo/LoopyDOOM)'s
`platform/loopy_print.c` by ThroatyMumbo.

## Sticker Shock splash (mark: the author's own; fonts: CC0 1.0)

The splash before the game (`platform/lp_splash.c`, `platform/lp_splash_art.h`)
uses:
- the mark of the author's Sticker Shock event
  ([loopystickershock.com](https://loopystickershock.com));
- [Home Video](https://ggbot.itch.io/home-video-font) and
  [Public Pixel](https://ggbot.itch.io/public-pixel-font) by GGBotNet, CC0 1.0,
  pre-rendered from loopy-photo-cart's tables by `tools/lp_splash_gen.py`.

## References

LoopyDOOM was also used as a reference for the SH-1 toolchain configuration
and the DMA present path.

[LoopyMSE](https://github.com/LoopyMSE/LoopyMSE) (GPL-3) is the emulator
used for development, and was used only as a reference for how the hardware
behaves; no code was copied from it. It is not distributed here and
requires console BIOS dumps that are not ours to supply. Development runs on a
fork that adds XN-110 mouse emulation and the `--autodrive` flag; the fork is
not part of this repository, and the "Playing it in the emulator" section of
`docs/notes.md` says what it provides.

The author's own loopy-soundlib was used as a reference for the synth's
behaviour: its hardware notes and the preset table read out of the sound ROM
are what `platform/lp_sound.c`'s note-off, `tools/extract_nes.py`'s octave
folding and `src/sound_programs.h`'s zone steering cite, and its audition ROM
made the recordings `tools/audition_scan.py` measures. No code from it is
included.
