//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// MIDI output to the Loopy's uPD937 synthesiser.
//
// The engine's music driver (src/sound.c) speaks in notes; this speaks to the
// hardware. Keeping the split there is what lets the same driver run in the
// desktop harness, where the note events are written to a log instead.
//

#ifndef __LP_SOUND_H__
#define __LP_SOUND_H__

void LP_SoundInit(void);
void LP_SoundEnable(int on);

void LP_MidiNoteOn(int channel, int note, int velocity);
void LP_MidiNoteOff(int channel, int note);
void LP_MidiProgram(int channel, int program);

#endif
