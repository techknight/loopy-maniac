//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Opcode tracing and VM state hashing.
//
// The single most useful debugging tool in this project. ScummVM, patched to
// emit the same line format from ScummEngine::executeOpcode, produces a
// reference trace for the same ROM; `diff` then points at the exact opcode
// where the two interpreters first disagree.
//
// That matters because SCUMM bugs do not announce themselves. A wrong operand
// width or an off-by-one in a comparison does not crash -- it quietly writes a
// wrong variable, and the game does something inexplicable several rooms and
// several thousand opcodes later. Catching divergence at the instruction that
// caused it, rather than at the symptom, is the difference between minutes and
// days.
//

#include <stdio.h>
#include <stdlib.h>

#include "host.h"
#include "mm.h"

static FILE *trace_file;
static uint64_t opcode_count;

uint64_t mm_host_opcode_limit;

void mm_host_trace_open(const char *path)
{
	trace_file = fopen(path, "w");
	if (!trace_file) {
		fprintf(stderr, "cannot write trace to %s\n", path);
		exit(1);
	}
}

void mm_host_trace_close(void)
{
	if (trace_file) {
		fclose(trace_file);
		trace_file = NULL;
	}
}

uint64_t mm_host_opcode_count(void)
{
	return opcode_count;
}

// FNV-1a. Chosen for being three lines and dependency-free; the hash only has
// to detect divergence, not resist anything.
#define FNV_OFFSET 2166136261u
#define FNV_PRIME  16777619u

static uint32_t fnv(uint32_t hash, const void *data, size_t len)
{
	const unsigned char *p = data;

	while (len--) {
		hash ^= *p++;
		hash *= FNV_PRIME;
	}
	return hash;
}

//
// Hash the VM state a wrong opcode would disturb.
//
// Deliberately not everything: including volatile things like timers or a
// frame counter would make every trace differ for reasons that are not bugs.
// What is here is what SCUMM scripts actually read and write.
//
uint32_t mm_host_state_hash(void)
{
	return mm_host_hash_vars() ^ mm_host_hash_objects() ^ mm_host_hash_misc();
}

// Three buckets rather than one number. When the hash diverges, the useful
// question is immediately "which part of the state?", and a single hash cannot
// answer it -- so the trace carries all three and the diff points at the one
// that moved.
uint32_t mm_host_hash_vars(void)
{
	return fnv(FNV_OFFSET, mm.vars, sizeof mm.vars);
}

uint32_t mm_host_hash_objects(void)
{
	uint32_t h = FNV_OFFSET;

	h = fnv(h, mm.object_owner, sizeof mm.object_owner);
	h = fnv(h, mm.object_state, sizeof mm.object_state);
	return h;
}

uint32_t mm_host_hash_misc(void)
{
	uint32_t h = FNV_OFFSET;

	h = fnv(h, mm.inventory, sizeof mm.inventory);
	h = fnv(h, &mm.current_room, sizeof mm.current_room);
	return h;
}

//
// One actor's position, appended to every trace line when MM_TRACE_ACTOR is
// set.
//
// The state hashes cover what scripts read and write, which deliberately
// excludes actor positions -- they move every frame and would make every trace
// differ. But "the two interpreters ran the same instructions and the actor
// ended up somewhere else" is precisely the walking bug, and the opcode trace
// alone cannot show it. This is the switch that makes it visible without
// polluting the default comparison.
//
int mm_host_trace_actor = -1;

void mm_trace_opcode(uint8_t opcode)
{
	opcode_count++;

	if (trace_file) {
		fprintf(trace_file, "%llu %d %04lX %02X %s %08X %08X %08X",
		        (unsigned long long) opcode_count,
		        mm_current_script_number(),
		        (unsigned long) mm_current_script_offset(),
		        opcode, mm_opcode_name(opcode),
		        mm_host_hash_vars(), mm_host_hash_objects(),
		        mm_host_hash_misc());

		if (mm_host_trace_actor >= 0 &&
		    mm_host_trace_actor < MM_NUM_ACTORS) {
			const struct mm_actor *a =
			    &mm.actors[mm_host_trace_actor];

			fprintf(trace_file, " a=%d,%d,%d,%d,%d c=%d,%d,%d",
			        a->x, a->y, a->facing, a->moving, a->walkbox,
			        mm.camera_cur_x, mm.camera_dest_x,
			        mm.camera_mode);
			fprintf(trace_file, " v2=%d", (int) mm.vars[2]);
		}
		fprintf(trace_file, "\n");
	}

	if (mm_host_opcode_limit && opcode_count >= mm_host_opcode_limit) {
		printf("reached opcode limit %llu\n",
		       (unsigned long long) mm_host_opcode_limit);
		mm_host_trace_close();
		exit(0);
	}
}
