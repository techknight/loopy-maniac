//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Diagnostics, and the object-location functions the VM needs before
// src/object.c exists.
//

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "mm.h"
#include "vm/vars.h"

#define MM_NO_SCRIPT 0xFF

int mm_current_script_number(void)
{
	if (mm.current_script == MM_NO_SCRIPT)
		return -1;
	return mm.vm.slot[mm.current_script].number;
}

uint32_t mm_current_script_offset(void)
{
	if (mm.current_script == MM_NO_SCRIPT || !mm.script_org)
		return 0;
	return (uint32_t) (mm.script_ptr - mm.script_org);
}

// ---------------------------------------------------------------------------
// Reporting
//
// Both funnel through the platform's debug channel: serial on the Loopy,
// stderr in the host harness. mm_error does not return -- there is no way to
// carry on meaningfully once the VM's state is wrong, and continuing would
// only move the symptom further from the cause.
// ---------------------------------------------------------------------------

static void report(const char *kind, const char *fmt, va_list args)
{
	char buf[192];

	vsnprintf(buf, sizeof buf, fmt, args);
	printf("[%s] script %d @ 0x%04lX: %s\n", kind,
	       mm_current_script_number(),
	       (unsigned long) mm_current_script_offset(), buf);
}

void mm_debug(const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	report("debug", fmt, args);
	va_end(args);
}

void mm_error(const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	report("ERROR", fmt, args);
	va_end(args);

	mm_halt();
}

//
// Reached when the game executes an opcode whose handler has not been written.
//
// This is the mechanism that drives implementation order: rather than guessing
// which of the 107 handlers Maniac Mansion needs, run it and let it say so, in
// the order it actually needs them.
//
void mm_unimplemented_opcode(const char *name)
{
	printf("[TODO] opcode 0x%02X %s() not implemented "
	       "-- reached from script %d @ 0x%04lX\n",
	       mm.opcode, name, mm_current_script_number(),
	       (unsigned long) mm_current_script_offset());

	mm_halt();
}

// ---------------------------------------------------------------------------
// Object location -- placeholders
//
// Object code lives inside the room resource and is reached through the room's
// object offset table. That parsing belongs in src/object.c and arrives with
// the rest of the object model; until then these keep the VM linking and make
// any dependency on them loud rather than silent.
// ---------------------------------------------------------------------------

__attribute__((weak)) int mm_where_is_object(int object)
{
	(void) object;
	return MM_WIO_NONE;
}

__attribute__((weak)) uint32_t mm_get_obcd_offset(int object)
{
	(void) object;
	return 0;
}

__attribute__((weak)) int mm_get_verb_entrypoint(int object, int entry)
{
	(void) object;
	(void) entry;
	return 0;
}

__attribute__((weak)) const uint8_t *mm_inventory_address(int index)
{
	(void) index;
	return 0;
}
