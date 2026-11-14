//
// Copyright(C) 2026 Derek Quenneville
//
// You can redistribute and/or modify this program under the terms of the
// GNU General Public License version 2 as published by the Free Software
// Foundation, or any later version. This program is distributed WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.
//
//
// System glue for LoopyManiac (carried over from loopy-sopwith).
//
// Provides the handful of hosted-C-library facilities the game expects but
// that a freestanding ROM does not get for free:
//
//   - sbrk(), backing picolibc's malloc with the RAM left above .bss
//   - the printf family, routed to the debug serial port
//   - process control (exit/abort), which on a console means "stop"
//
// Formatted output goes through picolibc's vsnprintf into a fixed buffer;
// we never pull in picolibc's stdio FILE machinery, which would drag in a
// filesystem layer that has nothing to talk to here.
//

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "loopy.h"
#include "serial.h"

#include "lp_platform.h"

// --------------------------------------------------------------------------
// Heap
// --------------------------------------------------------------------------

// Defined by the linker script; the heap runs from the end of .bss up to the
// base of the stack, which sits at the top of the 512K RAM region.
extern char __bss_link_end __asm("__bss_link_end");
extern char __stack_end __asm("__stack_end");

// Leave a margin below the stack so a deep call chain cannot collide with the
// last allocation. STACKSIZE in the makefile reserves the stack itself; this
// is additional slack.
#define HEAP_GUARD 4096

static char *heap_ptr;

void *sbrk(ptrdiff_t incr)
{
	char *prev, *next;

	if (heap_ptr == NULL) {
		heap_ptr = &__bss_link_end;
	}

	prev = heap_ptr;
	next = prev + incr;

	if (next > &__stack_end - HEAP_GUARD) {
		return (void *) -1;
	}

	heap_ptr = next;
	return prev;
}

void *_sbrk(ptrdiff_t incr)
{
	return sbrk(incr);
}

// --------------------------------------------------------------------------
// Debug output
// --------------------------------------------------------------------------

static bool serial_ready;

void LP_DebugPrint(const char *s)
{
	if (!serial_ready) {
		// Transmit-only: enabling the receiver would mean touching IPRD,
		// which LoopyMSE asserts on. See serial_begin_tx().
		serial_begin_tx(38400);
		serial_ready = true;
	}
	serial_print((char *) s);
}

static int VPrintToSerial(const char *fmt, va_list args)
{
	char buf[256];
	int n = vsnprintf(buf, sizeof(buf), fmt, args);

	LP_DebugPrint(buf);
	return n;
}

int printf(const char *fmt, ...)
{
	va_list args;
	int n;

	va_start(args, fmt);
	n = VPrintToSerial(fmt, args);
	va_end(args);
	return n;
}

// The game only ever writes to stderr/stdout, so the stream argument is
// irrelevant; everything lands on the serial port.
int fprintf(FILE *stream, const char *fmt, ...)
{
	va_list args;
	int n;

	(void) stream;
	va_start(args, fmt);
	n = VPrintToSerial(fmt, args);
	va_end(args);
	return n;
}

int puts(const char *s)
{
	LP_DebugPrint(s);
	LP_DebugPrint("\r\n");
	return 0;
}

void perror(const char *s)
{
	LP_DebugPrint(s);
	LP_DebugPrint("\r\n");
}

// --------------------------------------------------------------------------
// POSIX syscall stubs
//
// Referencing stderr (which the game does, via fprintf) pulls in picolibc's
// stdin/stdout/stderr FILE table, and that table wants the usual file
// descriptor syscalls. Nothing here ever reaches a real file, so these just
// fail politely; actual output is handled by our own printf family above.
// --------------------------------------------------------------------------

int open(const char *path, int flags, ...)
{
	(void) path;
	(void) flags;
	return -1;
}

int close(int fd)
{
	(void) fd;
	return -1;
}

long read(int fd, void *buf, size_t count)
{
	(void) fd;
	(void) buf;
	(void) count;
	return -1;
}

long write(int fd, const void *buf, size_t count)
{
	// Anything that does reach a stdio stream is debug output; forward it
	// rather than dropping it silently.
	(void) fd;
	if (count > 0) {
		char tmp[128];
		size_t n = count < sizeof(tmp) - 1 ? count : sizeof(tmp) - 1;

		memcpy(tmp, buf, n);
		tmp[n] = '\0';
		LP_DebugPrint(tmp);
	}
	return (long) count;
}

long lseek(int fd, long offset, int whence)
{
	(void) fd;
	(void) offset;
	(void) whence;
	return -1;
}

int times(void *buf)
{
	(void) buf;
	return -1;
}

// --------------------------------------------------------------------------
// Process control
//
// There is no operating system to return to. Anything that would terminate
// the process instead parks the CPU; the user power-cycles the console.
// --------------------------------------------------------------------------

static void Halt(void)
{
	for (;;) {
	}
}

void exit(int status)
{
	(void) status;
	Halt();
}

void abort(void)
{
	Halt();
}

// Fatal error handler, normally provided by the SDL backend. There is no
// console to print to and nothing to exit to, so report on the serial port
// and park.
void ErrorExit(char *s, ...)
{
	char buf[256];
	va_list args;

	va_start(args, s);
	vsnprintf(buf, sizeof(buf), s, args);
	va_end(args);

	LP_DebugPrint("LoopyManiac: fatal: ");
	LP_DebugPrint(buf);
	LP_DebugPrint("\r\n");
	Halt();
}

// picolibc calls this when an assert fires.
void __assert_func(const char *file, int line, const char *func,
                   const char *failedexpr)
{
	char buf[192];

	snprintf(buf, sizeof(buf), "assert: %s:%d: %s: %s\r\n",
	         file ? file : "?", line, func ? func : "?",
	         failedexpr ? failedexpr : "?");
	LP_DebugPrint(buf);
	Halt();
}
