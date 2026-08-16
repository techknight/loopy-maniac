// Debug serial port driver for the SH7021 SCI.
//
// Taken from the loopy-homebrew-template by Kasami, used under the zlib
// licence -- see LICENSE-loopy-template.txt and NOTICE.md.
//
// ALTERED from the original for loopy-sopwith: serial_write() waits a bounded
// number of iterations for TDRE rather than spinning forever, so a missing or
// unmodelled serial port cannot hang the game on its first debug message.

#define SH7021_SCI_SHORT_NAMES
#define SH7021_PFC_SHORT_NAMES
#define SH7021_INTC_SHORT_NAMES
#include "loopy.h"

#define SERIAL_BUFFER_SIZE 64

static volatile char serialBuffer[SERIAL_BUFFER_SIZE];
static volatile int serialBufferWrite = 0;
static volatile int serialBufferRead = 0;

static void getSerialDivisor(int baud, int* div, int* cks) {
	// Sets divisor N (0..255) and clock source n (0..3)
	// where output rate is B = F_CPU / (32 x 4^n x (N+1))
	// Supports standard rates up to 38400baud at F_CPU=16M
	int _div, _cks;
	if(baud > 2000) {
		_cks = 0;
		_div = (((F_CPU / (baud*16))+1) / 2) - 1;
	} else {
		_cks = 3;
		_div = (((F_CPU / (baud*64*16))+1) / 2) - 1;
	}
	if(_div < 0) _div = 0;
	if(_div > 255) _div = 255;
	*div = _div;
	*cks = _cks;
}

// Common 8N1 setup, shared by both entry points below.
static void serial_configure(int baud) {
	int div, cks;
	getSerialDivisor(baud, &div, &cks);
	PBCR1 = (PBCR1 & 0xFFF0) | 0x000A;
	SMR0 = 0x00 | cks;
	BRR0 = div;
}

// Transmit only, and deliberately so.
//
// The debug channel is write-only -- nothing here ever reads a byte back --
// so there is no reason to enable the receiver or its interrupt. That matters
// beyond tidiness: enabling RX means giving SCI0 a nonzero interrupt priority,
// which lives in IPRD, and IPRD is one of the INTC registers LoopyMSE does not
// implement. Its read16 handler asserts on anything but IPRC, and the asserts
// are live in the shipped emulator build, so a single read-modify-write of
// IPRD kills the emulator on the first debug message printed. Skipping it
// costs nothing and keeps the channel usable under emulation.
void serial_begin_tx(int baud) {
	serial_configure(baud);
	SCR0 = 0x20; // Transmit enable only; no receiver, no interrupts
	SSR0; SSR0 = 0x80; // Clear all flags except TDRE
}

void serial_begin(int baud) {
	// Set up for 8N1 full duplex. Only use this if you actually need to
	// receive -- see the IPRD warning on serial_begin_tx above.
	serial_configure(baud);
	SCR0 = 0x70; // Enable transmit, receive, receive interrupts
	SSR0; SSR0 = 0x80; // Clear all flags except TDRE
	// Set nonzero interrupt priority for SCI0
	IPRD = (IPRD & 0xFFF0) | 0x000F;
}

// Set once TDRE has been seen to be unobservable, which is how LoopyMSE up
// to 0.3 behaves: its SCI read8 handler returns 0 for every register, so the
// transmit-empty flag never appears no matter how long you wait. LoopyMSE
// 0.5 implements TDRE, so under it this never latches and every byte is
// paced by the real flag -- which also means the emulator/console split here
// no longer matches the one LP_ClockCalibrate decides; they are independent.
static int serial_blind;

// Roughly one character time at 38400 baud 8N1 (~260us, ~4200 cycles at
// 16 MHz). Only used in blind mode, where we cannot ask the hardware whether
// it is ready. The pacing is not optional there: LoopyMSE asserts outright if
// a second byte is written while the first is still shifting out.
#define SERIAL_BLIND_PACE 1200

// How long to look for TDRE before concluding nothing will ever set it. Real
// hardware asserts it within a character time, so this exits almost
// immediately; it only runs to completion once, on the first character.
#define SERIAL_TDRE_SPIN 20000UL

void serial_write(char c) {
	if (!serial_blind) {
		unsigned long spin = 0;
		while(!(SSR0 & 0x80)) {
			if(++spin > SERIAL_TDRE_SPIN) {
				// Stop asking. Without this the debug channel
				// costs ~30ms per dropped character under
				// emulation, which is slow enough to look like
				// a hang during boot.
				serial_blind = 1;
				break;
			}
		}
	}

	if (serial_blind) {
		volatile unsigned int delay = SERIAL_BLIND_PACE;
		while (delay--)
			;
	}

	TDR0 = c; // Set serial data
	SSR0 &= 0x7F; // Send data
}

void serial_print(char *s) {
	while(*s) serial_write(*s++);
}

int serial_available() {
	return (SERIAL_BUFFER_SIZE + serialBufferWrite - serialBufferRead) % SERIAL_BUFFER_SIZE;
}

char serial_read() {
	if(serialBufferWrite == serialBufferRead) return 0;
	char c = serialBuffer[serialBufferRead];
	serialBufferRead = (serialBufferRead+1) % SERIAL_BUFFER_SIZE;
	return c;
}

__attribute__((interrupt_handler))
__attribute__((section(".smallfunc")))
void serial_isrRxI0() {
	char c = (char)RDR0;
	SSR0; SSR0 &= 0xBF; // Clear RDRF flag
	int serialBufferWriteNew = (serialBufferWrite+1) % SERIAL_BUFFER_SIZE;
	if(serialBufferWriteNew != serialBufferRead) {
		serialBuffer[serialBufferWrite] = c;
		serialBufferWrite = serialBufferWriteNew;
	}
}

__attribute__((interrupt_handler))
__attribute__((section(".smallfunc")))
void serial_isrERI0() {
	SSR0; SSR0 &= 0xC7; // Clear error flags
}
