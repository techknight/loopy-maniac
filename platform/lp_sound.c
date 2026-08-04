//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Casio Loopy sound backend: MIDI over SCI1.
//
// The Loopy's sound hardware is a NEC uPD937 wavetable synthesiser, and the
// only way to talk to it is MIDI -- raw bytes clocked out of the SH-1's second
// serial port at 31250 baud. There is no PCM path on a stock cartridge at all,
// which is why ScummVM's NES APU emulator is useless here and why the engine
// side translates the music driver's channel states into notes instead.
//
// Bandwidth is the real constraint. One byte leaves per 2 ms tick, so the
// channel is 500 bytes/second, while a naive 60 Hz update touching four
// channels wants around 720. Three things close that gap, in this order:
//
//   - running status, so a note on the same channel costs two bytes not three
//   - emitting only on change, so a held note costs nothing at all
//   - dropping note-ons before note-offs when the queue backs up, because a
//     stuck note is far worse than a missing one
//
// The SCI1 setup and the tick-paced transmitter are carried over from
// loopy-sopwith, which validated them on real hardware.
//

#include "loopy.h"
#include "lp_platform.h"
#include "lp_sound.h"

// 16 MHz / (32 * (15 + 1)) = 31250 baud, the MIDI rate.
#define SCI1_BRR_31250 15

// Transmit enable, no interrupts -- the ITU1 tick paces us instead.
#define SCI1_SCR_TX_ONLY 0x20

// A byte takes about 320 us to shift out, and the tick is 2 ms, so one byte
// per tick never overruns the shift register.
#define MIDI_QUEUE_SIZE 64

//
// Audio is switched off, by request, until the sound pass comes round.
//
// This is the whole of the off switch: with sound_ready never set, every
// emitter below returns before it queues a byte and LP_SoundTick never reaches
// the transmitter, so SCI1 is left unconfigured and the uPD937 is never handed
// a note. Nothing above this file changes -- src/sound.c still runs the game's
// own music driver and its effect priorities, because those are engine state
// that scripts read back through o5_isSoundRunning, and stopping them would
// change what the game *does* rather than only what it sounds like.
//
// It is worth having at this layer for a second reason: LoopyMSE's SCI model
// asserts if a byte is written while another is still shifting out, so muting
// at the source also keeps the emulator out of a code path the game leans on
// every time an effect plays.
//
// Delete this define to bring the sound back. There is nowhere else to look.
//
#define LP_AUDIO_DISABLED 1

static uint8_t queue[MIDI_QUEUE_SIZE];
static volatile uint8_t queue_head;
static volatile uint8_t queue_tail;
static uint8_t running_status;
static int sound_ready;
static int sound_enabled = 1;

static int queue_free(void)
{
	int used = (int) ((queue_head - queue_tail) & (MIDI_QUEUE_SIZE - 1));

	return MIDI_QUEUE_SIZE - 1 - used;
}

static void queue_byte(uint8_t b)
{
	uint8_t next = (uint8_t) ((queue_head + 1) & (MIDI_QUEUE_SIZE - 1));

	if (next == queue_tail)
		return;   // full; the caller decides what to drop
	queue[queue_head] = b;
	queue_head = next;
}

void LP_SoundInit(void)
{
#ifdef LP_AUDIO_DISABLED
	// Not even the BIOS configuration: the synth is left exactly as the
	// boot ROM left it.
	return;
#else
	// The BIOS owns the synth's channel and volume configuration.
	bios_soundChannels(SOUND_CHANS_4CH);
	bios_soundVolume(SOUND_VOL_CH2_3, SOUND_VOL_100);
	bios_soundVolume(SOUND_VOL_CH4, SOUND_VOL_60);
	bios_initSoundTransmission();

	// Re-init SCI1 ourselves: 8N1 at 31250, transmit only.
	SCI_SMR1 = 0x00;
	SCI_BRR1 = SCI1_BRR_31250;
	SCI_SCR1 = SCI1_SCR_TX_ONLY;
	(void) SCI_SSR1;
	SCI_SSR1 = 0x80;

	queue_head = queue_tail = 0;
	running_status = 0;
	sound_ready = 1;
#endif
}

void LP_SoundEnable(int on)
{
	sound_enabled = on;
	if (!on) {
		// Silence everything currently sounding rather than leaving a
		// note hanging when the player turns music off.
		int ch;

		for (ch = 0; ch < 4; ch++)
			LP_MidiNoteOff(ch, 0);
	}
}

//
// Send a note-on.
//
// The uPD937 ignores velocity, so the value is a formality -- what carries the
// dynamics is whether the note is retriggered and when it is released.
//
void LP_MidiNoteOn(int channel, int note, int velocity)
{
	uint8_t status = (uint8_t) (0x90 | (channel & 0x0F));

	if (!sound_ready || !sound_enabled)
		return;

	// Under pressure a note-on is the right thing to lose: skipping it
	// leaves a gap, whereas losing a note-off leaves a note droning.
	if (queue_free() < 3)
		return;

	if (status != running_status) {
		queue_byte(status);
		running_status = status;
	}
	queue_byte((uint8_t) (note & 0x7F));
	queue_byte((uint8_t) (velocity & 0x7F));
}

void LP_MidiNoteOff(int channel, int note)
{
	// Note-off is a note-on at velocity zero, which keeps running status
	// intact and so costs two bytes rather than three.
	uint8_t status = (uint8_t) (0x90 | (channel & 0x0F));

	if (!sound_ready)
		return;

	if (queue_free() < 3)
		return;

	if (status != running_status) {
		queue_byte(status);
		running_status = status;
	}
	queue_byte((uint8_t) (note & 0x7F));
	queue_byte(0);
}

void LP_MidiProgram(int channel, int program)
{
	uint8_t status = (uint8_t) (0xC0 | (channel & 0x0F));

	if (!sound_ready || !sound_enabled)
		return;
	if (queue_free() < 2)
		return;

	queue_byte(status);
	queue_byte((uint8_t) (program & 0x7F));
	// A program change breaks running status.
	running_status = 0;
}

//
// Called from the ITU1 interrupt every 2 ms; see lp_clock.c.
//
// Deliberately trivial: one byte, no arithmetic, no loops, no polling. The
// transmitter is the one piece of this that runs at interrupt time, and it
// shares that tick with input sampling.
//
void LP_SoundTick(void)
{
	if (!sound_ready || queue_tail == queue_head)
		return;

	SCI_TDR1 = queue[queue_tail];
	SCI_SSR1 &= 0x7F;
	queue_tail = (uint8_t) ((queue_tail + 1) & (MIDI_QUEUE_SIZE - 1));
}
