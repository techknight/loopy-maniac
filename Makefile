# LoopyManiac - Maniac Mansion (NES) for the Casio Loopy
#
# Produces:
#   LoopyManiac.bin               - native big-endian (LoopyMSE, Floopy Drive)
#   LoopyManiac-little-endian.bin - little-endian 16-bit words (MAME)
#   obj/LoopyManiac.elf           - the same with its debug info
#
# scripts/build.sh with no arguments also files the two ROMs under release/
# by their No-Intro names.
#
# Layout follows loopy-sopwith: boot/ is the SH-1 startup and vector table,
# platform/ is the Casio Loopy backend, src/ is the SCUMM interpreter and is
# kept free of any hardware dependency so host/ can build the same sources
# natively for debugging (see Makefile.host).
#
# The game data is NOT distributed with this project. Point NESROM at your own
# headerless 256 KB PRG dump of Maniac Mansion (USA):
#
#   make NESROM="../nes/Maniac Mansion (USA).unh"

# Cart battery-backed save RAM: config block + one save slot.
SRAMSIZE  = 8K
# The SCUMM VM recurses runScript -> executeOpcode -> runScript, and there is
# no MMU to catch an overflow. RAM is abundant; buy the headroom.
STACKSIZE = 32K
ROMSIZE   = 4M

# Your own dump of the game. Verified by MD5 and CRC32 at extraction time.
NESROM ?= ../nes/Maniac Mansion (USA).unh

# SuperH cross-compiler, from the Wonderful Toolchain.
#
# /opt/wonderful is where the installer puts it, but installing without root
# routinely lands it in a home directory instead, so look there as well
# before settling on the default. Getting this wrong used to surface as a
# bare `Error 127` from make with no indication of what was missing, several
# lines after the asset pipeline had already run and succeeded.
#
# Override explicitly if it is somewhere else again:
#
#   make WONDERFUL_TOOLCHAIN=/path/to/wonderful
#
# Also required: python3 (asset pipeline, ROM checksum) and dd.
WONDERFUL_SEARCH := /opt/wonderful $(HOME)/wonderful
WONDERFUL_FOUND  := $(firstword $(foreach dir,$(WONDERFUL_SEARCH),\
                      $(if $(wildcard $(dir)/toolchain/gcc-sh-elf/bin/sh-elf-gcc),$(dir))))
WONDERFUL_TOOLCHAIN ?= $(if $(WONDERFUL_FOUND),$(WONDERFUL_FOUND),/opt/wonderful)
TOOLBIN ?= $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-sh-elf/bin/
PREFIX  ?= sh-elf-
CC  = $(TOOLBIN)$(PREFIX)gcc
OBJ = $(TOOLBIN)$(PREFIX)objcopy

# Say so up front rather than partway through a build, and only for goals
# that actually need to compile -- `make assets` is the art pipeline and
# wants nothing but python3.
TOOLCHAIN_GOALS := $(filter-out assets clean distclean dump,$(or $(MAKECMDGOALS),all))
ifneq ($(TOOLCHAIN_GOALS),)
ifeq ($(wildcard $(CC)),)
$(error No SuperH cross-compiler at $(CC). \
Install the Wonderful Toolchain's gcc-sh-elf, or point at it with \
`make WONDERFUL_TOOLCHAIN=/path/to/wonderful`. \
Searched: $(WONDERFUL_SEARCH). \
(`make assets` needs only python3, if the art pipeline is all you want.))
endif
endif

PYTHON ?= /usr/bin/env python3
FIXROM  = $(PYTHON) ./tools/fixrom.py
EXTRACT = $(PYTHON) ./tools/extract_nes.py

OBJDIR = ./obj
BUILD  = ./build
ROM    = ./LoopyManiac.bin
ROMSWP = ./LoopyManiac-little-endian.bin
# Carries the DWARF info for debugging; kept in obj/, out of players' way.
ELF    = $(OBJDIR)/LoopyManiac.elf

# The baked resource archive. tools/mmres.S .incbin's this, so it must exist
# before that file can be assembled.
MMRES = $(BUILD)/mmres.bin

LDSCRIPT = ./tools/loopy.ld

SRCS_S = $(wildcard boot/*.s) $(wildcard platform/*.s) tools/mmres.S
SRCS_C = $(wildcard boot/*.c) $(wildcard platform/*.c) \
         $(wildcard src/*.c) $(wildcard src/vm/*.c)

OBJS = $(patsubst %.s,$(OBJDIR)/%.o,$(filter %.s,$(SRCS_S))) \
       $(patsubst %.S,$(OBJDIR)/%.o,$(filter %.S,$(SRCS_S))) \
       $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS_C))

OPTIMIZE = -O2

INCLUDES = -Iinclude -Iplatform -Isrc

CFLAGS  = $(OPTIMIZE) -g -gdwarf-4
CFLAGS += -m1 -mrenesas
# Emit header dependencies alongside each object; without these, editing a
# header rebuilds nothing.
CFLAGS += -MMD -MP
CFLAGS += -ffreestanding
CFLAGS += -falign-functions=4 -ffunction-sections -fdata-sections
CFLAGS += -fomit-frame-pointer -fno-asynchronous-unwind-tables -fno-unwind-tables
CFLAGS += $(INCLUDES)
CFLAGS += -DCASIO_LOOPY
# SCUMM resources are little-endian and the SH-1 traps unaligned word loads,
# so every resource read must go through the byte-wise RES_LE16/RES_LE32
# helpers. This makes the intent visible to the sources; scripts/regress.sh
# greps for violations.
CFLAGS += -DMM_BIG_ENDIAN_HOST

# Boot checkpoint trace via a scratch VDP register; see lp_platform.h.
#
# Note: make compares file timestamps, not CFLAGS, so toggling any of these
# rebuilds nothing on its own. Run `make clean` when you change them.
TRACE ?= 0
ifeq ($(TRACE),1)
CFLAGS += -DLP_TRACE_BOOT
endif

# On-screen frame-time breakdown; see platform/lp_profile.c.
PROFILE ?= 0
ifeq ($(PROFILE),1)
CFLAGS += -DLP_PROFILE
endif

# Present the frame with the CPU instead of the on-chip DMAC. The DMA path is
# the default and is several times faster, but a burst stalls the CPU -- so it
# is the first thing to suspect if sound or input ever go wrong.
LP_BLIT_CPU ?= 0
ifeq ($(LP_BLIT_CPU),1)
CFLAGS += -DLP_BLIT_CPU
endif

# Bypass mouse presence detection, for probing real hardware. Normally the
# driver only touches the mouse registers when a mouse reports present, which
# keeps unpatched LoopyMSE from spewing unmapped-read warnings.
MOUSE_FORCE ?= 0
ifeq ($(MOUSE_FORCE),1)
CFLAGS += -DMM_MOUSE_FORCE
endif

# Synth voice overrides. The voices themselves live in src/sound_programs.h,
# which is the better place to change one: editing a header rebuilds the object
# that includes it, whereas a -D here changes CFLAGS and make compares
# timestamps, so this needs a `make clean` to take effect at all. Kept because
# it is the right tool for sweeping a value from a script without touching the
# tree, e.g.
#
#   make clean && make SNDDEFS='-DLMSND_TRI_VOICE=106'
#   make clean && make SNDDEFS='-DLMSND_SFX_ZONES=0 -DLMSND_SFX_NOISE_KIT=0'
SNDDEFS ?=
CFLAGS  += $(SNDDEFS)

# Mouse motion shaping overrides for platform/lp_main.c, for feeding the
# probe ROM's measurements back without editing source, e.g.
#
#   make MOUSEDEFS='-DMM_MOUSE_Y_SIGN=1 -DMM_MOUSE_DIV=3'
MOUSEDEFS ?=
CFLAGS   += $(MOUSEDEFS)

# Interpreter rate calibration for platform/lp_main.c, e.g.
#
#   make LOGICDEFS='-DMM_LOGIC_FPS=30'
LOGICDEFS ?=
CFLAGS   += $(LOGICDEFS)

# The Sticker Shock splash before the game, on by default; see
# platform/lp_splash.c. Like the flags above, SPLASH=0 needs a `make clean`.
SPLASH ?= 1
ifeq ($(SPLASH),0)
CFLAGS += -DLP_NO_SPLASH
endif

# The NES room-entry screen wipe, off by default. See MM_ROOM_REVEAL_STEP in
# src/gfx.h: it is transcribed from the original's redraw loop, stall included,
# so enabling it stops the interpreter for a quarter-second on every room
# change and moves every recorded checkpoint.
WIPE ?= 0
ifeq ($(WIPE),1)
CFLAGS += -DMM_ROOM_WIPE
endif

# Scripted play, for driving LoopyMSE. See the note in platform/lp_main.c.
#
#   make AUTOPILOT=test/emu/to-the-dungeon.txt
#
# The script is compiled to a C table by the desktop harness, which owns the
# only parser for the replay syntax -- so this build needs ./mmhost, and a
# mistyped step fails the build rather than becoming a mystery in the emulator.
# Not a shipping option: the resulting cartridge plays itself.
AUTOPILOT ?=

# The same, but the actuations go through the real mouse hardware: the
# cartridge publishes cursor targets through unused VDP registers and a
# cooperating LoopyMSE (--autodrive) steers the emulated XN-110 to them.
# See platform/lp_apmouse.c.
#
#   make AUTOPILOT_MOUSE=test/emu/to-the-dungeon.txt
AUTOPILOT_MOUSE ?=
ifneq ($(AUTOPILOT_MOUSE),)
AUTOPILOT := $(AUTOPILOT_MOUSE)
SRCS_C    += platform/lp_apmouse.c
CFLAGS    += -DLP_AUTOPILOT_MOUSE
endif

ifneq ($(AUTOPILOT),)
APSTEPS   = $(BUILD)/ap_steps.c
SRCS_C   += host/hp_replay.c $(APSTEPS)
INCLUDES += -Ihost
CFLAGS   += -DLP_AUTOPILOT
endif

SIZEDEFS  = -Wl,--defsym=SRAMSIZE=$(SRAMSIZE)
SIZEDEFS += -Wl,--defsym=STACKSIZE=$(STACKSIZE)

LDFLAGS  = -nostartfiles -Wl,--gc-sections -Wl,--no-warn-rwx-segment
LDFLAGS += -Wl,--orphan-handling=error -Wl,--print-memory-usage
LDFLAGS += $(SIZEDEFS) -Wl,-T $(LDSCRIPT)

# picolibc supplies string/memory routines and malloc. It must come after the
# objects. Note the printf family comes from platform/lp_printf.c, not
# picolibc -- this toolchain's picolibc printf silently drops %s.
LIBS = -lc

.PHONY: all clean rom assets dump ramtext-check FORCE

all: rom

# An empty target for rules that must run their recipe every time and decide
# for themselves whether the output really changed. Used by the art stamp
# below and by the autopilot step table further down.
FORCE:

rom: $(ROM) $(ROMSWP)

assets: $(MMRES)

# Extract the game data. Fails loudly with a usage message if the ROM is
# missing, the wrong size, iNES-headered, or the wrong region.
#
# Art overrides in art/ -- a layered roomNN.psd, or PNGs (see art/README.md
# and tools/import_room.py) -- are spliced in automatically.
#
# The wildcards below cover editing and adding. Deleting needs the stamp
# file, because make cannot see a file that is no longer there: a vanished
# wildcard entry simply stops being a prerequisite, which leaves the archive
# newer than everything left and the deleted override still baked into it.
# Removing your art and rebuilding would then appear to do nothing, which is
# the worst possible moment for a build system to be clever. So the list of
# override files is itself a prerequisite, rewritten only when it changes.
ART_FILES := $(wildcard art/*.png) $(wildcard art/*.psd)
ART_LIST  := $(BUILD)/art.list

# Custom SCUMM scripts (gamescripts/NNN.txt), assembled into the empty
# script slots by extract_nes.py --script-dir. Same stamp trick as the art.
SCRIPT_FILES := $(wildcard gamescripts/*.txt)

$(ART_LIST): FORCE
	@mkdir -p $(BUILD)
	@printf '%s\n' $(ART_FILES) $(SCRIPT_FILES) > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi

$(MMRES): tools/extract_nes.py tools/nesrom_tables.py tools/nes_palette.py \
          tools/import_room.py tools/export_room.py tools/dump_rooms.py \
          tools/psd.py tools/asm_script.py $(ART_LIST) $(ART_FILES) \
          $(SCRIPT_FILES)
	@if [ ! -f "$(NESROM)" ]; then \
		echo "ERROR: game ROM not found: $(NESROM)"; \
		echo "Supply your own headerless 256 KB PRG dump of Maniac Mansion (USA):"; \
		echo "  make NESROM=/path/to/rom.unh"; \
		exit 1; \
	fi
	@mkdir -p $(BUILD)
	$(EXTRACT) "$(NESROM)" --archive $@ --art-dir art --script-dir gamescripts

# The version the splash shows: the newest v* tag in the git history. The tool
# rewrites the header only when the text changes, so running it on every build
# recompiles the splash alone, and only after a new tag.
VERSION_H := $(BUILD)/mm_version.h

.PHONY: version
version:
	@mkdir -p $(BUILD)
	@$(PYTHON) tools/mm_version.py $(VERSION_H)

$(OBJDIR)/platform/lp_splash.o: CFLAGS += -I$(BUILD)
$(OBJDIR)/platform/lp_splash.o: | version

$(ELF): $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) $^ $(LIBS) -o $@

$(ROM): $(ELF)
	$(OBJ) -O binary $< $@
	$(FIXROM) $@

# Little-endian variant for MAME, which wants each 16-bit word's bytes swapped.
$(ROMSWP): $(ROM)
	dd if=$< of=$@ conv=swab status=none

# ---------------------------------------------------------------------------
# Standalone XN-110 mouse probe ROM: `make mouseprobe`.
#
# platform/lp_probe.c with the boot code and the platform layer, and nothing
# else -- no interpreter, no game data, so no NESROM is needed. lp_main.c is
# excluded because the probe carries its own main(); lp_res_cart.c because
# there is no archive to point at (lp_probe.c stubs the two accessors).
#
# Separate object directory: these objects are compiled with -DLP_MOUSE_PROBE,
# and sharing obj/ would leave the game build linking probe-flagged objects
# after any probe build -- the same timestamps-not-flags trap the note above
# describes, made permanent.
#
# Flash it under its own filename so the cart keeps a separate .sav; the log
# lands in SRAM from offset 0 under magic 'MPRB'. tools/decode_probe.py reads
# it back.
# ---------------------------------------------------------------------------
PROBEROM = ./mouseprobe.bin
PROBESWP = ./mouseprobe-little-endian.bin
PROBEOBJ = ./obj-probe
PROBEELF = $(PROBEOBJ)/mouseprobe.elf

PROBE_SRCS_S = $(wildcard boot/*.s) $(wildcard platform/*.s)
PROBE_SRCS_C = $(wildcard boot/*.c) \
               $(filter-out platform/lp_main.c platform/lp_res_cart.c,\
                            $(wildcard platform/*.c))

PROBE_OBJS = $(patsubst %.s,$(PROBEOBJ)/%.o,$(PROBE_SRCS_S)) \
             $(patsubst %.c,$(PROBEOBJ)/%.o,$(PROBE_SRCS_C))

PROBE_CFLAGS = $(CFLAGS) -DLP_MOUSE_PROBE

.PHONY: mouseprobe
mouseprobe: $(PROBEROM) $(PROBESWP)

$(PROBEELF): $(PROBE_OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) $^ $(LIBS) -o $@

$(PROBEROM): $(PROBEELF)
	$(OBJ) -O binary $< $@
	$(FIXROM) $@

$(PROBESWP): $(PROBEROM)
	dd if=$< of=$@ conv=swab status=none

$(PROBEOBJ)/platform/lp_splash.o: CFLAGS += -I$(BUILD)
$(PROBEOBJ)/platform/lp_splash.o: | version

$(PROBEOBJ)/%.o: %.s
	@mkdir -p $(dir $@)
	$(CC) $(PROBE_CFLAGS) -c $< -o $@

$(PROBEOBJ)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(PROBE_CFLAGS) -c $< -o $@

-include $(PROBE_OBJS:.o=.d)

ifneq ($(AUTOPILOT),)
# The desktop harness is the replay compiler. `make -f Makefile.host` builds it;
# it is not built from here, because that would mean this Makefile knowing how
# to build a native binary as well as a cartridge.
#
# FORCE, because the prerequisite that matters is *which* script was asked for,
# and make can only see timestamps. Pointing AUTOPILOT at a different replay
# leaves the generated table newer than the new script, so make would keep the
# old one and build a cartridge that plays the previous route while reporting
# the new one. Regenerating always costs a fraction of a second, and the
# compare keeps the timestamp still when the output has not changed, so this
# does not drag the whole build along with it.
$(APSTEPS): $(AUTOPILOT) ./mmhost FORCE
	@mkdir -p $(BUILD)
	@./mmhost --replay $(AUTOPILOT) --emit-steps $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; \
	    echo "autopilot: $(AUTOPILOT)"; fi

./mmhost:
	@echo "ERROR: AUTOPILOT needs the desktop harness. Run: make -f Makefile.host"
	@exit 1
endif

# tools/mmres.S .incbin's the archive, so it has to exist first.
$(OBJDIR)/tools/mmres.o: tools/mmres.S $(MMRES)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJDIR)/%.o: %.s
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJDIR)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

dump:
	@echo "size: $$(stat -c%s $(ROM)) bytes"
	@od -Ax -tx1 $(ROM) | head -2

clean:
	rm -rf $(OBJDIR) $(ELF) $(ROM) $(ROMSWP)
	rm -rf $(PROBEOBJ) $(PROBEELF) $(PROBEROM) $(PROBESWP)

# Deliberately does NOT remove build/ -- re-extracting the assets is slow and
# they only change when the ROM does. Use `make distclean` for that.
distclean: clean
	rm -rf $(BUILD)

-include $(OBJS:.o=.d)
