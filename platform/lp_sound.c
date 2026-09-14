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
// loopy-sopwith, which validated them on real hardware. The register setup
// itself follows Kasami's loopy-homebrew-template (zlib; see NOTICE.md).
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

// Bytes at the end of the queue that only a note-off or a program change may
// use.
//
// The comment above promises note-ons are dropped first, and for a while that
// was only an aspiration: both emitters tested the same threshold, so once the
// queue filled it dropped whichever event happened to arrive, note-offs
// included. That matters because the queue really does fill -- the busiest
// second of the replay suite asks for 581 bytes against a 500-byte budget, and
// the whole queue is 63 bytes, so a dense passage drains the headroom in well
// under a second.
//
// Reserving the tail makes the promise real: note-ons stop queueing while
// twelve bytes remain, held back for the events that cannot be lost. A dropped
// note-on is a note that never sounds; a dropped note-off is a note that never
// stops.
//
// Twelve rather than a rounder number because the size is measured, not
// chosen: `python3 tools/queue_model.py build/midi` replays every note log
// through this queue and sweeps the reserve. Against the current suite -- 32
// logs, 141,693 note events:
//
//     reserve  0:  35 note-ons lost,  35 note-offs lost
//     reserve  8:  96 note-ons lost,   3 note-offs lost
//     reserve 10: 128 note-ons lost,   0 note-offs lost
//     reserve 12: 160 note-ons lost,   0 note-offs lost
//     reserve 16: 249 note-ons lost,   0 note-offs lost
//
// Ten is the smallest that never loses a note-off; twelve costs a few note-ons
// over ten and leaves margin for music these logs do not contain. Above that
// the price climbs for no benefit. A hundred and sixty lost note-ons across
// thirty-two playthroughs is about five a game, and each is a gap rather than
// a drone, which is why the tick stays at 2 ms: doubling the wire would buy
// back a note every twenty minutes, and the clock it runs on was hard to get
// right.
//
// Re-run that tool after anything that makes the driver emit more. The busiest
// second currently asks for 529 bytes against the 500 the wire carries, so the
// margin here is real but thin.
#define MIDI_ON_RESERVE 12

static uint8_t queue[MIDI_QUEUE_SIZE];
static volatile uint8_t queue_head;
static volatile uint8_t queue_tail;
static uint8_t running_status;
static int sound_ready;
static int sound_enabled = 1;

//
// The note each channel is sounding, or MIDI_NONE. Only LP_SoundEnable needs
// it -- the driver knows its own notes -- but it must be kept here, because
// the release it sends has to name the note the synth has on that channel and
// nothing else in this file would know it.
//
#define MIDI_NONE 0xFF
static uint8_t midi_sounding[4] = { MIDI_NONE, MIDI_NONE, MIDI_NONE, MIDI_NONE };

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

//
// The two volume groups the BIOS exposes, and what they actually cover.
//
// This is not a mixer. There are two sliders, each with three settings, and
// they do not reach every channel: the group named CH2_3 sets channels 1 and 2
// together, CH4 sets channel 3 alone, and channel 0 has no slider at all and
// always plays at full. That shapes the channel assignment as much as any
// judgement about voices -- the drums sit on channel 3 because it is the only
// one that can be turned down on its own, and the melody stays off channel 0
// only in the sense that channel 0 can never be turned down.
//
// Three settings, measured as amplitudes 0.63, 0.79 and 1.00, so the whole
// range is about four decibels. Do not expect a balance problem to be fixable
// from here; the lever that actually moves loudness is which preset plays.
#ifndef LMSND_VOL_MELODY
#define LMSND_VOL_MELODY SOUND_VOL_100   // channels 1 and 2
#endif
#ifndef LMSND_VOL_DRUMS
#define LMSND_VOL_DRUMS SOUND_VOL_60     // channel 3, the drum kit
#endif

void LP_SoundInit(void)
{
	// The BIOS owns the synth's channel and volume configuration.
	bios_soundChannels(SOUND_CHANS_4CH);
	bios_soundVolume(SOUND_VOL_CH2_3, LMSND_VOL_MELODY);
	bios_soundVolume(SOUND_VOL_CH4, LMSND_VOL_DRUMS);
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
}

//
// Suspend and resume, for the seconds the BIOS spends printing a sticker.
//
// Disabling releases whatever is sounding and refuses new note-ons; enabling
// strikes the released notes again. Both halves matter, because a print stops
// the interpreter without stopping the ITU1 tick: nothing decides that a note
// should end, so an unreleased note holds for the whole print, and nothing
// re-commands a channel afterwards either, so a note released and not restruck
// stays silent until the stream next changes it -- which for a sustained cue
// like the pool radio is never.
//
// The release has to name the note. This synth's note-off scans the channel's
// voices for one whose *raw* note number matches and does nothing if none does
// (loopy-soundlib docs/hardware.md, and UPD937_Core::note_off in LoopyMSE
// agrees), so a blanket note-off on note 0 -- which is what this used to send
// -- silences nothing at all. Hence midi_sounding[], which is the same
// bookkeeping Sopwith's speaker layer keeps in cur_note for the same reason:
// its print is bracketed by soundoff(), which releases the note it knows is
// sounding.
//
// One note per channel is the whole truth here, not a simplification: these
// four channels are the NES's, the driver plays one note on each (see
// channel_attack in src/sound.c), and an effect that takes a channel takes it
// whole.
//
void LP_SoundEnable(int on)
{
	int ch;

	if (on == sound_enabled)
		return;

	sound_enabled = on;

	for (ch = 0; ch < 4; ch++) {
		if (midi_sounding[ch] == MIDI_NONE)
			continue;
		if (on) {
			uint8_t note = midi_sounding[ch];

			// Restrike: LP_MidiNoteOn records it again, so this
			// does not need to.
			LP_MidiNoteOn(ch, note, 0x40);
		} else {
			// Note-off clears midi_sounding, so stash the note
			// first and put it back: the resume needs it, and the
			// synth has genuinely let it go in the meantime.
			uint8_t note = midi_sounding[ch];

			LP_MidiNoteOff(ch, note);
			midi_sounding[ch] = note;
		}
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
	// leaves a gap, whereas losing a note-off leaves a note droning. So it
	// yields the reserve rather than spending the last of the queue.
	if (queue_free() < 3 + MIDI_ON_RESERVE)
		return;

	if (status != running_status) {
		queue_byte(status);
		running_status = status;
	}
	queue_byte((uint8_t) (note & 0x7F));
	queue_byte((uint8_t) (velocity & 0x7F));
	midi_sounding[channel & 3] = (uint8_t) (note & 0x7F);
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
	midi_sounding[channel & 3] = MIDI_NONE;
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

	// A program change is destructive on this synth: it deactivates every
	// voice on the channel and ramps them down over about 6 ms. So nothing
	// is sounding here any more, and a later note-off naming the old note
	// would be a stale one -- which is not harmless, because by then an
	// effect may hold the channel and could be playing that same pitch.
	midi_sounding[channel & 3] = MIDI_NONE;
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
