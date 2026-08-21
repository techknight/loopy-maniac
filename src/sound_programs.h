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
// The triangle could not be judged on the intro at all: that tune spends 13 of
// its 360 notes on this channel, and swapping the preset moved the spectrum by
// 0.0000. The fix was to find a tune that does use it. Counting every song's
// notes by channel puts song 71 at the top -- 38% channel 2, against the
// intro's 3% -- and song 71 is also one of the few there is a recording of the
// NES playing. LMSND_TEST_SONG in sound.c redirects the game's music to it.
//
// Rendering that song five ways and comparing against the NES gives
//
//     preset 106  distance 0.0680, centre of energy 400 Hz
//     preset 51   distance 0.0761, centre 380 Hz
//     preset 65   distance 0.0872, centre 352 Hz
//     preset 38   distance 0.1032, centre 366 Hz  -- what shipped before
//     preset 81   distance 0.1623, centre 259 Hz
//
// against the original's 374 Hz.
//
// 106 wins the fuller measure and 51 the narrower one, and the console was
// asked to break the tie. Its verdict, 2026-08-20, comparing two builds that
// differed in nothing else: neither preset is close to a NES triangle, and of
// the two, 51. That is the number below. The measurement that agrees with it is
// the narrower one -- 51 is much the more triangle-shaped preset on its own
// (63% of its harmonic energy is odd against 106's 49%, where a NES triangle is
// nearly all odd) and its centre of energy lands almost exactly on the
// original's -- and the disagreement is left on the record rather than tidied
// away, because it is the reason there was a question at all.
//
// "Neither is close" is worth taking at face value and not re-litigating with
// another A/B. This synth is a Casio sample player and none of its 110 presets
// is a filtered-down triangle wave; the whole spread of candidates was 0.068 to
// 0.162 on the same measure. Getting closer than 51 means a preset chosen for
// some property nobody has measured yet, not another two builds an hour apart.
//
// What both replace is 38, which is neither dark nor odd-dominant: 9% of its
// harmonic energy is odd.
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
// A separate preset for sound effects, or 0 to leave them on the music's.
//
// Effects and music share these four channels -- that is the NES driver's own
// design, and an effect takes whichever channel the original's effect used --
// so an effect is played on whatever preset the music left behind. The presets
// above were chosen to carry tunes, and a tune's voice is a poor fit for a
// blip: on hardware the first thing anyone noticed was that picking up an item
// "triggers a pipe organ note", which is preset 76 doing exactly what it was
// picked to do, in the wrong place.
//
// Program 10 is the obvious candidate. It is not an instrument: it is an
// eight-zone utility patch, 23 of its 61 notes unpitched, reaching samples of
// eleven to two hundred and forty-eight bytes -- clicks and ticks. Four of the
// five commercial Loopy titles that have been examined use it for exactly this,
// and it accounts for two thirds of all their effect firings.
//
// It is on, and a console decided that. Asked to compare four builds -- effects
// left on the music's voices, and effects moved to presets with releases of 10
// ms, 32 ms and 595 ms -- the verdict was that "the opening theme and sound
// effects sound best" with this one.
//
// It is not free, which is worth remembering if it is ever reconsidered. A
// program change is destructive on this synth: it deactivates every voice on
// the channel and ramps them down over about six milliseconds, and this does one
// at each end of every effect. Effects already interrupt the music -- they take
// the channel, which is what the original did -- but switching the preset as
// well makes both the taking and the giving back audible.
//
// One known rough edge, from the same session: program 10 is an eight-zone
// patch and the note picks the zone. Its high notes are the clicks it was
// chosen for; its low notes are pitched samples, which is why a low effect can
// still arrive as a piano note. The commercial titles avoid that by putting
// their effects at notes 55-96 and using the patch as a sample selector rather
// than for pitch; this port plays whatever pitch the APU period maps to.
#ifndef LMSND_SFX_VOICE
#define LMSND_SFX_VOICE 10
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
