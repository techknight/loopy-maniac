//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Host MIDI sink: log note events instead of playing them.
//
// The uPD937's instrument list is undocumented, so what is worth verifying on
// the desktop is the *driver* -- which notes, on which channels, at which
// frames. That is checkable by eye against the game, and comparable against a
// note list dumped from ScummVM's driver state if it ever comes to that.
//
// How it sounds is a separate question with its own answers elsewhere:
// scripts/capture-audio.ps1 records the synth out of LoopyMSE, and
// scripts/capture-nes.ps1 records the original to compare it against.
//

#include <stdio.h>

#include "host.h"
#include "lp_sound.h"

static FILE *midi_log;
static unsigned long midi_frame;

void mm_host_midi_log_open(const char *path)
{
	midi_log = fopen(path, "w");
	if (midi_log)
		fprintf(midi_log, "# frame chan event note\n");
}

void mm_host_midi_log_close(void)
{
	if (midi_log) {
		fclose(midi_log);
		midi_log = NULL;
	}
}

void mm_host_midi_frame(void)
{
	midi_frame++;
}

void LP_SoundInit(void) {}
void LP_SoundEnable(int on) { (void) on; }

void LP_MidiNoteOn(int channel, int note, int velocity)
{
	(void) velocity;
	if (midi_log)
		fprintf(midi_log, "%lu %d on %d\n", midi_frame, channel, note);
}

void LP_MidiNoteOff(int channel, int note)
{
	if (midi_log)
		fprintf(midi_log, "%lu %d off %d\n", midi_frame, channel, note);
}

void LP_MidiProgram(int channel, int program)
{
	if (midi_log)
		fprintf(midi_log, "%lu %d program %d\n", midi_frame, channel,
		        program);
}
