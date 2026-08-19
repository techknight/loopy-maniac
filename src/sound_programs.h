//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Which uPD937 preset each of the four channels plays.
//
// The synth has 110 presets, numbered 0 to 109, and they are Casio's own set:
// preset N has nothing to do with General MIDI instrument N, and the ROM
// carries no name table. So every number in this file is a judgement, and the
// point of the file is to make changing one cheap. It is a header rather than
// a table in sound.c so that editing it rebuilds sound.o and nothing else --
// the Makefile compares timestamps rather than flags, so a voice moved with
// -DLMSND_PULSE_VOICE needs a `make clean` and a voice moved here does not.
//
// The channel roles come from the NES driver and do not vary: 0 and 1 are the
// two pulse channels, 2 is the triangle, 3 is the noise channel mapped onto the
// synth's drum kit. What can vary is which preset stands in for each, and it
// can vary per song, because a preset that carries the title theme is not
// necessarily the one that should carry a jingle.
//
// Two hard constraints on any number that goes in here, both from the sample
// ROM rather than from taste:
//
//   - it must be 0..109. There is no bounds check in the synth: a program
//     change of 110 or more runs the silencing loop and then fails the range
//     test, so the channel goes quiet and keeps whatever preset it had. That is
//     not a hypothetical -- the noise channel shipped on 118 for months, which
//     is why the drums have never been heard.
//   - twelve presets are layered, costing four raw voices a note instead of
//     two, which halves the channel's polyphony: 2, 6, 8, 31, 33, 44, 45, 64,
//     67, 88, 105 and 109. On channel 2, which has four raw voices, a layered
//     preset is monophonic.
//

#ifndef MM_SOUND_PROGRAMS_H
#define MM_SOUND_PROGRAMS_H

// The defaults, used by every song with no entry of its own. Overridable from
// the Makefile as well (SNDDEFS), which is the older mechanism and still works.
//
// These three were measured rather than guessed, and the measurements are in
// tools/audition_scan.py (every preset recorded and its harmonic shape taken)
// and tools/compare_audio.py (the whole intro rendered and its tonal balance
// compared with a recording of the NES playing the same tune).
//
// The pulse voice is the one the evidence is strongest on, because the intro
// is pulse music: 274 of its 360 notes are on channels 0 and 1. Rendering it
// four ways and comparing the spectrum against the NES gives
//
//     preset 76   distance 0.0187, centre of energy 308 Hz
//     preset 83   distance 0.0585, centre 433 Hz  -- overshoots, too bright
//     preset 80   distance 0.0710, centre 236 Hz  -- what shipped before
//
// against the original's 393 Hz. The old 80 was not wrong so much as dull; 76
// lands most of the way back.
#ifndef LMSND_PULSE_VOICE
#define LMSND_PULSE_VOICE 76
#endif
//
// The triangle is chosen on shape rather than on a comparison, and it is worth
// being clear why. A NES triangle is dark and almost entirely odd harmonics,
// and it sustains. Exactly two presets in the ROM are both dark and
// odd-dominant -- 51 and 81 -- and of those only 51 also sustains, at 1.56 s
// against 0.53 s.
//
// It could not be confirmed the way the pulse was, because the intro barely
// uses this channel: 13 notes out of 360, and swapping the preset moved the
// spectrum by 0.0000. That is not evidence the choice does not matter, it is
// evidence the intro is the wrong tune to judge it on -- across the whole
// replay suite channel 2 carries 56,706 note-ons, more than either pulse
// channel. This is the voice most worth listening to on a console.
//
// What it replaces is 38, which is neither dark nor odd-dominant: 9% of its
// harmonic energy is odd, where a triangle is nearly all of it.
#ifndef LMSND_TRI_VOICE
#define LMSND_TRI_VOICE 51
#endif
#ifndef LMSND_NOISE_VOICE
//
// Program 39 is the drum kit, and it is identifiable: it is the only preset in
// the ROM with sixteen keymap zones, where 70 of the other 109 have five. The
// obvious test -- a sample root note of zero, meaning "unpitched" -- picks out
// programs 95 and 97 instead and misses 39 entirely, because the kit's samples
// are ordinary ones transposed a long way up.
//
#define LMSND_NOISE_VOICE 39
#endif

//
// Per-song overrides. Channels in order: pulse 1, pulse 2, triangle, noise.
//
// Empty means every song takes the defaults above, which is where this starts:
// the four voices were chosen for the game as a whole, and a song only earns a
// row here once someone has heard it and disagreed.
//
struct mm_song_voices {
	uint8_t song;
	uint8_t prog[4];
};

static const struct mm_song_voices mm_song_voices[] = {
	{ 0, { 0, 0, 0, 0 } }   // sentinel; song 0 is not a music resource
};

#define MM_NUM_SONG_VOICES \
	((int) (sizeof mm_song_voices / sizeof mm_song_voices[0]))

#endif
