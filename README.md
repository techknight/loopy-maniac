# LoopyManiac

[![Part of Sticker Shock](docs/badge-event.svg)](https://loopystickershock.com/)

A port of Maniac Mansion to the Casio Loopy: the NES release, with the NES's
own rooms, scripts, music and effects.

The ROM this builds starts where ScummVM starts the NES game -- "Twenty
years ago today...", the title, the character select -- and runs the game's
own SCUMM scripts from there in an interpreter written for the Loopy's SH-1
(`src/`), with the NES's music and effects played on the Loopy's synth
(`src/sound.c`) and the game's own save screen behind Start. On the host,
all four of Geluf's per-kid walkthroughs and all four of the game's endings
are played to the end by the tests.

Nothing from the game is in this repository but the restyled pause screen
in `art/`: no code, scripts, music or tables. Everything else is extracted
at build time from a ROM image you supply.

## New features

Two things the Loopy can do that the NES cannot:

- **Optional mouse support.** Casio's XN-110 mouse plays the whole game,
  from the character select to the credits: the left button clicks, the
  right button skips a cutscene, and the top-right corner of the screen
  opens the pause menu, where saving is. The pad stays fully supported: the
  two share the controller port, whichever moved last owns the cursor, and
  either can be swapped in mid-game.
  ([NES-CHANGES.md](NES-CHANGES.md), "Controls".)

- **Stickers.** Jeff carries a LOOPY CAM. Use it and the game freezes under
  a viewfinder: frame anything on screen and print it on the Loopy's
  built-in sticker printer. It is also Jeff's own way past the Purple
  Tentacle, which the NES never gave him: photograph the tentacle, print it,
  and give him his portrait. That route costs one real sticker.
  ([NES-CHANGES.md](NES-CHANGES.md), "Additions".)

The rest of the port's own changes -- quicksave and quickload, the status
line, the Sticker Shock screen, the CD player and the outdoor crickets taken
out -- are in [NES-CHANGES.md](NES-CHANGES.md) with everything else that
differs from the NES.

## What you need

- Your own dump of **Maniac Mansion (USA)** for the NES. The build checks
  the game's 256 KB PRG and reads nothing else:

  | PRG | Value |
  |---|---|
  | MD5 | `3905799e081b80a61d4460b7b733c206` |
  | CRC32 | `0D9F5BD1` |

  An ordinary `.nes` file will do (the build drops its iNES header), and
  so will a headerless PRG, or either inside a `.zip`; the name does not
  matter. Put it in `../nes` (beside this repository), or point `NESROM=`
  at the file or the directory that holds it. If it is not there, or is
  another region or a bad dump, the build says what it found instead.
- Linux or WSL2 with GNU make, python3, git and dd, and a native C compiler
  (`cc`) for the host harness, which builds with the address and
  undefined-behaviour sanitisers. On Windows, clone and build from a WSL2
  shell.
- The [Wonderful Toolchain](https://wonderful.asie.pl/)'s `sh-elf-gcc`;
  `scripts/setup-toolchain.sh` installs it. The build finds it in
  `/opt/wonderful` or `~/wonderful`. A Dreamcast SH-4 toolchain will not
  work: it is little-endian and rejects `-m1`.

## Building

    scripts/build.sh

produces

- `LoopyManiac.bin`: native byte order, for LoopyMSE and the Floopy Drive
- `LoopyManiac-little-endian.bin`: for MAME
- `obj/LoopyManiac.elf`: the same with its debug info

and files the same ROM under `release/`, named by the
[No-Intro](https://no-intro.org/) convention with the version from the
newest `v*` tag: `Maniac Mansion (USA) (v1.0) (Aftermarket) (Unl).bin`,
with the little-endian copy of the same name in
`release/LittleEndian-for-MAME/`. A release build starts from clean, and
ends by saying whether its ROM is byte-identical to the released one
(`tools/mm_releases.txt`): the build checks your dump against one MD5, so
the same source and compiler give the same bytes on any machine.

Arguments go on to make (`scripts/build.sh PROFILE=1`, `SPLASH=0`; the
list is in [docs/notes.md](docs/notes.md), "Building"), and a build given
any of them is a test build that leaves `release/` alone. `NESROM=` is the
exception: it only says where the ROM image is. Plain `make` builds the same
ROMs without the release step; run `make clean` after changing a switch
there, because make compares timestamps, not flags.

`scripts/check.sh` runs everything that must pass before a commit, all on
the desktop and in under a minute: the renderer against the reference over
all 54 rooms, the art round trip, the save tests, all 32 playthroughs
against their goldens, every note paired, and the guard that keeps the
game's bytes out of the repository. `scripts/check.sh --regress` adds the
interpreter against ScummVM, opcode by opcode, which takes about six
minutes and needs the instrumented ScummVM described in
[docs/notes.md](docs/notes.md). `scripts/setup-hooks.sh` installs that
guard as a pre-commit hook.

## Playing

Write the ROM in `release/` to a Floopy Drive, or open it in LoopyMSE (LoopyMSE
and the Loopy BIOS images it needs are not part of this repository). The
game saves to the cartridge's battery RAM: the game's own save screen, and
a separate quicksave slot. The ROM's header declares 8 KB, which holds both.

The pad and the XN-110 mouse drive the same cursor:

| Pad | What it does |
|---|---|
| D-pad | move the cursor: a tap is one pixel, a hold speeds up after a second |
| R + D-pad | move the cursor fast from the start |
| A | click |
| B | skip a cutscene |
| C | the next verb, starting at Push |
| D | the next page of the inventory |
| L + Left, L + Right | quicksave, quickload |
| Start | the game's pause and save menu |

| Mouse | What it does |
|---|---|
| Move | the cursor |
| Left button | click; in the top-right corner, the pause menu |
| Right button | skip a cutscene |

In the LOOPY CAM's viewfinder the cursor aims, R and L zoom (or click ZOOM
IN and ZOOM OUT), A or a click prints, and B or a right click goes back to
the game.

## The rules of this port

- **Fidelity to the NES is the default.** The interpreter is transcribed
  from ScummVM's SCUMM v1/v2 virtual machine and its NES-specific code, and
  checked against it: opcode for opcode against ScummVM running the same
  ROM (`scripts/regress.sh`), and the room renderer pixel for pixel against
  a Python transcription of ScummVM's NES decoder (`scripts/check-gfx.sh`).
  Where the NES is quirky, the quirk is kept.
- **Every deviation is declared** in [NES-CHANGES.md](NES-CHANGES.md). A
  difference that is not listed there is a bug.
- **The game's data is used where it sits.** The Loopy maps cartridge ROM
  into memory, so resources are read in place and never loaded. The scripts
  are changed only at build time, by patches in `tools/extract_nes.py` that
  match the surrounding bytes and refuse a ROM they do not recognise.
- **One screen, as ScummVM draws it.** The NES game is 256x240 in 8-bit
  colour, and so is the Loopy's screen: no scaling and no letterboxing.
- **The pad or the XN-110 mouse.** Every screen works with either.
- **How it was built and checked**, the replays, the sound and what the
  console settled: [docs/notes.md](docs/notes.md).

## Layout

    boot/         SH-1 startup and vector table (loopy-homebrew-template)
    include/      Loopy hardware and BIOS headers
    platform/     the Loopy backend: video, input, clock, save, sound, printer, splash
    src/          the interpreter, renderer and sound driver, built for both targets
    host/         native harness for src/: replays, traces, save tests
    tools/        extractor, script assembler, linker script, art and sound tools
    art/          room art edited by hand and spliced in at build time
    gamescripts/  SCUMM scripts the NES never shipped (Jeff's scene)
    emu/          the ScummVM instrumentation behind regress.sh
    test/         replays and their goldens (hashes only), emulator routes
    scripts/      build, checks, regression, hooks, emulator and audio capture
    docs/         development notes

## Licence

GPL-2.0-or-later; see [COPYING.md](COPYING.md) and [NOTICE.md](NOTICE.md)
for the third-party parts: the interpreter is derived from ScummVM (GPL),
the start-up code and hardware headers are Kasami's loopy-homebrew-template
(zlib), and the sticker printing sequence is adapted from LoopyDOOM (GPL).
Maniac Mansion is © Lucasfilm Games / LucasArts; this project is not
affiliated with or endorsed by any rights holder, or by Casio.
