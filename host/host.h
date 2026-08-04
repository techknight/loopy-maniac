//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Desktop harness for the SCUMM interpreter.
//
// The same src/ that runs on the Loopy, built natively against a stub platform
// layer, so the virtual machine can be developed under a debugger and a
// sanitiser instead of through a serial port at 16 MHz. This is where the
// opcode trace that gets diffed against ScummVM is produced.
//

#ifndef __MM_HOST_H__
#define __MM_HOST_H__

#include <stdint.h>

int mm_host_load_archive(const char *path);

// Opcode tracing. Each executed opcode emits one line:
//
//   <seq> <script> <offset> <opcode> <name> <state_hash>
//
// state_hash is FNV-1a over the parts of VM state a wrong opcode would
// disturb. Diffing this against the same trace from a patched ScummVM makes
// the first divergent line name the exact opcode at the exact script offset --
// which turns "the game misbehaves three rooms later" into a one-line answer.
void mm_host_trace_open(const char *path);
void mm_host_trace_close(void);
uint32_t mm_host_state_hash(void);
uint32_t mm_host_hash_vars(void);
uint32_t mm_host_hash_objects(void);
uint32_t mm_host_hash_misc(void);

// Number of opcodes executed so far.
uint64_t mm_host_opcode_count(void);

// MIDI event log: which notes the driver produced, and when.
// Backing file for the emulated 8 KB SRAM chip (host/hp_save.c).
void mm_host_set_sram_path(const char *path);

void mm_host_midi_log_open(const char *path);
void mm_host_midi_log_close(void);
void mm_host_midi_frame(void);

// Write an 8-bit indexed PNG of a framebuffer region, resolving palette slots
// exactly as the VDP palette does on hardware.
int mm_host_write_png(const char *path, const uint8_t *pixels,
                      int width, int height, int pitch);

// Stop after this many opcodes; 0 means run until the engine stops.
extern uint64_t mm_host_opcode_limit;

// Actor whose position is appended to each trace line, or -1. Set from
// MM_TRACE_ACTOR; see mm_trace_opcode().
extern int mm_host_trace_actor;

// Scripted playthroughs (host/hp_replay.c). A replay drives the game through
// the interface the way a player would and asserts where it ends up, which is
// the only evidence available past the point where the opcode trace stops
// being comparable with ScummVM's.
int mm_replay_load(const char *path);
void mm_replay_frame(long frame);
int mm_replay_active(void);
int mm_replay_finished(void);
int mm_replay_report(const char *golden_path);

#endif
