//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Maniac Mansion's music driver, translated to MIDI.
//
// ScummVM's players/player_nes.cpp is about 900 lines, of which roughly 520
// are a cycle-accurate NES APU emulator producing PCM samples. All of that is
// discarded here: the Loopy has no PCM path whatsoever, only a uPD937
// wavetable synth reachable as MIDI. What is kept is the layer *above* the
// APU -- the driver that reads the game's own sound resources and decides
// which channel plays what -- with the APU register writes replaced by note
// events.
//
// The interception point is exact. Where the original does
//
//     APU_writeChannel(x, 2, freqTable[pitch] & 0xFF);
//     APU_writeChannel(x, 3, freqTable[pitch] >> 8);
//
// it is writing a period derived from an index. That index is all we need: the
// period-to-note conversion happens at build time (see nes_pitch_to_midi in
// tools/extract_nes.py), so the runtime never divides or takes a logarithm --
// it indexes a table with the same value the original indexes freqTable with.
//
// What is approximate, and knowingly so: the uPD937 ignores note velocity and
// has no volume controller, so the driver's envelope -- volume, voldelta,
// envflags -- cannot be reproduced as amplitude. It is reproduced as
// articulation instead: a note is struck when the original's channel starts
// sounding, or sounds louder or at another pitch than it did, and released
// when it falls silent. Staccato versus sustained is most of what a listener
// hears in an envelope; the rest is not available on this hardware at any
// price.
//
// "When it falls silent" is the APU's answer, not the driver's. The driver
// only sets register 0 and pokes register 3; what ends a note is the chip's
// own counters -- the length counter, the pulse and noise envelope, the
// triangle's linear counter -- and the bass shows why that matters. Its
// instrument holds the triangle's counters while the note sounds; the release
// lets them go, and the note stops when the linear counter runs out about
// three frames later, not when a volume ramp passes a threshold (the triangle
// has no volume). So those counters are kept here (apu_*), and nothing else
// of the APU is.
//
// Sound effects are the same idea one step cruder, and they are a genuinely
// different encoding rather than another kind of tune. Where the music stream
// carries note indices, an effect stream carries four raw APU register bytes
// per event, so there is no table to look the pitch up in -- the eleven-bit
// period has to become a note directly, which is what the period tables in the
// archive are for. Of the sixty-one effect streams a third of all their writes
// are to the noise channel, and sixteen of them are nothing else; the uPD937
// has no noise voice, so those become drums. See sfx_write.
//

#include <string.h>

#include "lp_res.h"
#include "lp_sound.h"
#include "mm.h"
#include "vm/vars.h"

#define NUM_SLOTS 3
#define NUM_CHANS 4

// The music slot. Slots 0 and 1 are sound effects, which take priority over
// music on the same channels.
#define MUSIC_SLOT 2

//
// Which of the four driver channels each of the sixteen instruments plays on.
// From instChannel[] in player_nes.cpp.
//
static const uint8_t inst_channel[16] = {
	0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 1, 3, 3, 3
};

// The command an instrument starts and stops with.
static const uint8_t start_cmd[16] = {
	0x05, 0x03, 0x06, 0x08, 0x0B, 0x01, 0x01, 0x1A,
	0x16, 0x06, 0x04, 0x17, 0x02, 0x10, 0x0E, 0x0D
};
static const uint8_t release_cmd[16] = {
	0x0F, 0x00, 0x00, 0x09, 0x00, 0x14, 0x15, 0x00,
	0x00, 0x00, 0x1B, 0x1B, 0x0F, 0x0F, 0x0F, 0x0F
};

// Command chaining: after a command runs, it may schedule another.
static const uint8_t next_cmd[28] = {
	0xFF, 0xFF, 0xFF, 0xFF, 0x17, 0xFF, 0x07, 0xFF,
	0xFF, 0x0A, 0x09, 0x0C, 0x00, 0x00, 0x00, 0x00,
	0x11, 0x12, 0x11, 0x03, 0xFF, 0xFF, 0x18, 0x00,
	0x19, 0x00, 0x00, 0x00
};
static const uint8_t next_delay[28] = {
	0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00,
	0x00, 0x05, 0x08, 0x03, 0x00, 0x00, 0x00, 0x00,
	0x02, 0x02, 0x02, 0x00, 0x00, 0x00, 0x03, 0x00,
	0x03, 0x00, 0x00, 0x00
};

// Which preset each channel plays, and why. See sound_programs.h.
#include "sound_programs.h"

struct mm_sound_slot {
	const uint8_t *data;
	uint16_t offset;
	uint16_t frames_left;
	int16_t id;
	uint8_t type;
	uint8_t num_notes;
	const uint8_t *aux1;    // note -> instrument
	const uint8_t *aux2;    // note -> pitch index
};

struct mm_sound_chan {
	uint8_t command;
	uint8_t cmdlock;
	uint8_t framedelay;
	uint8_t pitch;
	uint8_t volume;
	int8_t voldelta;
	uint8_t envflags;
	uint8_t playing;        // MIDI note currently sounding, 0 = silent
	uint16_t sfxsrc;        // the APU register value that note came from

	// The music's view of the APU channel: what register 0 last held, and
	// the counters that decide whether the channel is making a sound.
	uint8_t apu_reg0;
	uint8_t apu_len;        // length counter, in half-frames
	uint8_t apu_env;        // pulse and noise: envelope level
	uint8_t apu_envdiv;
	uint8_t apu_envstart;
	uint8_t apu_lin;        // triangle: linear counter, in quarter-frames
	uint8_t apu_linclk;
};

//
// What sfxsrc holds, and why the note is not enough.
//
// An effect asks for a pitch by APU period, and two periods that are audibly
// different on the NES can land on the same MIDI note here: the synth's range
// is 36 to 96, everything above folds back into it, and program 10's zones are
// coarser still. A stream that walks a period downwards -- a warble, a siren,
// a bouncing ball -- would then look to the driver like the same note struck
// over and over, and the "already sounding" test would swallow every strike
// after the first. Across the game's 61 effect streams that is 156 of 540
// note-producing writes.
//
// So the test is on what the stream asked for rather than on what came out.
// Same period twice means the original did not re-attack either; a different
// period means it did, whether or not the note number moved.
//
#define SFX_SRC_NONE 0xFFFFu

static struct mm_sound_slot slots[NUM_SLOTS];
static struct mm_sound_chan chans[NUM_CHANS];

// Frames an effect note has left, per channel. Zero means "sustains".
//
// This is a countdown of its own rather than the music's volume ramp, and it
// has to be: the frame loop in mm_sound_frame deliberately zeroes
// chans[].volume for every channel while an effect slot is running, so anything
// expressed as a decay rate there is discarded on the same frame it is set.
// That is exactly how the first attempt at this failed -- the rates were
// computed correctly, thrown away immediately, and a console reported no change
// whatsoever.
static uint16_t sfx_hold[NUM_CHANS];
static const uint8_t *pitch_pulse;
static const uint8_t *pitch_tri;
static const uint8_t *noise_kit;
static const uint8_t *period_pulse;
static const uint8_t *period_tri;
static int sound_started;

// What each channel's preset currently is, so a program change is only sent
// when it would actually change something. 0xFF is "unknown", which forces the
// first send.
static uint8_t chan_program[NUM_CHANS];

static const uint8_t default_programs[NUM_CHANS] = {
	LMSND_PULSE_VOICE, LMSND_PULSE_VOICE, LMSND_TRI_VOICE, LMSND_NOISE_VOICE
};

// Whether an effect is making sound, and whether it was on the previous frame.
// ScummVM's isSFXplaying/wasSFXplaying: set by the first register write of a
// stream and cleared by its terminator, which is not the same as the slot
// having frames left -- a slot with a pending delay and nothing written yet is
// not yet holding the voices.
static int sfx_playing;
static int was_sfx_playing;

//
// The pitch tables live in the archive's tables block, straight after the
// 64 RGB555 palette entries. The last two are indexed by a raw eleven-bit APU
// period rather than by a freqTable index, which is what the effect streams
// carry; see nes_period_to_midi in tools/extract_nes.py.
//
#define TABLES_PITCH_PULSE  (64 * 2)
#define TABLES_PITCH_TRI    (TABLES_PITCH_PULSE + 64)
#define TABLES_NOISE_KIT    (TABLES_PITCH_TRI + 64)
#define TABLES_PERIOD_PULSE (TABLES_NOISE_KIT + 16)
#define TABLES_PERIOD_TRI   (TABLES_PERIOD_PULSE + 2048)

//
// Point the four channels at the presets this song wants.
//
// Only the channels that actually change are sent, and that is not tidiness: a
// program change on this synth is destructive. It deactivates every voice on
// the channel and ramps them to zero over about six milliseconds, so re-sending
// the preset a channel is already on would cut whatever it is playing for no
// reason at all. Song -1 means "the defaults", which is what the driver starts
// on.
//
static void apply_programs(int song)
{
	const uint8_t *want = default_programs;
	int i;

	for (i = 0; i < MM_NUM_SONG_VOICES; i++) {
		if (mm_song_voices[i].song == song) {
			want = mm_song_voices[i].prog;
			break;
		}
	}

	for (i = 0; i < NUM_CHANS; i++) {
		if (chan_program[i] == want[i])
			continue;
		chan_program[i] = want[i];
		LP_MidiProgram(i, want[i]);
	}
}

void mm_sound_init(void)
{
	const uint8_t *tables = LP_ResPaletteTable();

	memset(slots, 0, sizeof slots);
	memset(chans, 0, sizeof chans);
	memset(sfx_hold, 0, sizeof sfx_hold);

	if (tables) {
		pitch_pulse = tables + TABLES_PITCH_PULSE;
		pitch_tri = tables + TABLES_PITCH_TRI;
		noise_kit = tables + TABLES_NOISE_KIT;
		period_pulse = tables + TABLES_PERIOD_PULSE;
		period_tri = tables + TABLES_PERIOD_TRI;
	}

	// Channel 3 is the only one with its own volume slider, which is why
	// the noise/percussion channel goes there -- it is the one that most
	// wants turning down relative to the rest.
	chan_program[0] = chan_program[1] = 0xFF;
	chan_program[2] = chan_program[3] = 0xFF;
	apply_programs(-1);

	sound_started = 1;
}

//
// Convert a driver channel's pitch index to a MIDI note.
//
// Channels 0 and 1 are the pulse voices, 2 the triangle (an octave lower for
// the same period, which the build-time table already accounts for), 3 the
// noise channel mapped onto a drum kit.
//
//
// The pitch is a freqTable index after the commands' octave shifts, so it can
// run past the table's 64 entries: the bass instrument adds twelve and reaches
// 66. ScummVM reads past the end of freqTable there; the table is chromatic,
// so this looks an octave down and puts the octave back. The tables are folded
// into the synth's 36-96 at build time, and a note pushed past 96 here is
// folded the same way, as the synth itself would.
//
static int note_for(int chan, int pitch)
{
	int up = 0, note;

	if (!pitch_pulse)
		return 0;

	if (chan == 3)
		return noise_kit[pitch & 0x0F];

	while (pitch > 63) {
		pitch -= 12;
		up += 12;
	}
	while (pitch < 0) {
		pitch += 12;
		up -= 12;
	}

	note = ((chan == 2) ? pitch_tri[pitch] : pitch_pulse[pitch]) + up;
	while (note > 96)
		note -= 12;
	while (note < 36)
		note += 12;
	return note;
}

//
// Release every sounding note, and strike them again afterwards.
//
// For the seconds the BIOS spends printing a sticker: it does not return, so
// the interpreter does not run and mm_sound_frame is never called, and nothing
// decides that a note should end. The ITU1 tick keeps going regardless
// (hardware test 2: the cursor glided all the way through a print), so the
// transmitter is alive and whatever was sounding at the shutter would hold, as
// a chord, for the length of the print.
//
// This is the arrangement loopy-sopwith arrived at for the same BIOS call --
// hiscore.c calls soundoff() before LP_PrintSticker, which releases the note
// its speaker layer knows is sounding -- and the "knows" is the load-bearing
// word. The synth's note-off looks for a voice whose raw note number matches
// and does nothing if none does, so a release has to name the note. Here that
// is chans[x].playing, which is why this lives with the driver rather than in
// the platform layer.
//
// The channel state is left exactly as it was, so the resume restores the
// music mid-phrase rather than restarting it, and a cue that sustains by
// design -- the pool radio, the outdoor ambience -- comes back instead of
// being lost for the rest of the scene.
//
void mm_sound_suspend(void)
{
	int x;

	for (x = 0; x < 4; x++)
		if (chans[x].playing)
			LP_MidiNoteOff(x, chans[x].playing);
}

void mm_sound_resume(void)
{
	int x;

	for (x = 0; x < 4; x++)
		if (chans[x].playing)
			LP_MidiNoteOn(x, chans[x].playing, 0x40);
}

static void channel_silence(int x)
{
	if (chans[x].playing) {
		LP_MidiNoteOff(x, chans[x].playing);
		chans[x].playing = 0;
	}
	chans[x].sfxsrc = SFX_SRC_NONE;
	chans[x].volume = 0;
	chans[x].voldelta = 0;
	sfx_hold[x] = 0;

	// And the music's picture of the channel is of a silent one, or a
	// pitch write after an effect would read the counters it left behind
	// as a note still sounding.
	chans[x].apu_len = 0;
	chans[x].apu_env = 0;
	chans[x].apu_envstart = 0;
	chans[x].apu_lin = 0;
	chans[x].apu_linclk = 0;
}

//
// One APU register write from an effect stream, as a note event.
//
// This is the interception point for effects, and it is a cruder one than the
// music driver's. There the original hands over an *index* and the note falls
// out of a table; here it hands over four raw APU register bytes, of which the
// two that matter are the eleven-bit period and the four-bit volume.
//
// What each channel keeps and what it loses:
//
// - **Pulse**: period becomes a note, volume becomes on-or-off. Duty cycle and
//   the sweep unit in register 1 are dropped -- a swept pulse is a slide, and
//   the synth has no way to bend a sounding note.
// - **Triangle**: the same, with the linear counter in register 0 standing in
//   for volume, because that is what silences a triangle channel.
// - **Noise**: no pitch to keep at all. The four-bit period index picks a drum
//   from the same kit the music driver's percussion uses.
//
// A volume of zero is a rest rather than a quiet note, and has to be, because
// it is how every one of these streams ends a sound: sixteen of the sixty-one
// effects are nothing but a noise hit and a zero-volume write six frames later.
//
//
// How fast the original would have taken this note away again.
//
// Effects hand over raw APU registers, and two fields in them decide how long a
// note lasts. Dropping both -- which this did until a console pointed it out --
// turns every short blip into a note held at full until the stream ends, and
// the streams are in no hurry: the pickup sound writes one note per pulse
// channel and then waits 126 frames before terminating. On hardware that was
// "picking up any item plays a pipe organ note", and the outdoor ambience,
// whose chirps are triangle notes with a linear counter reload of 7, became a
// drone.
//
//   - **Pulse and noise** carry an envelope in register 0. Bit 4 set means
//     constant volume and the note holds; bit 5 set means the envelope loops,
//     which also holds. Otherwise the low nibble is a decay *period*, not a
//     volume, and the envelope walks its fifteen steps one per (period + 1)
//     quarter-frames -- 240 Hz, so four to a frame.
//   - **Triangle** carries the linear counter. Bit 7 set halts it and the note
//     sustains; otherwise the low seven bits are a reload counted down at the
//     same 240 Hz, and the channel stops when it reaches zero. Reloads here run
//     from 7 to 16, which is a chirp: under a tenth of a second.
//
// The result is a number of frames, which sfx_hold[] counts down to the
// release (see mm_sound_frame).
//
//
// The APU's length counter table, from register 3's top five bits.
//
// The second of the two clocks that can end a note, and the one this port
// ignored until the effect audit: an effect that sets constant volume has no
// envelope to decay, so the length counter is the *only* thing that stops it,
// and forty of the game's effect writes are in that state. They used to
// sustain until the stream happened to rewrite the channel.
//
static const uint8_t apu_length[32] = {
	 10, 254,  20,   2,  40,   4,  80,   6,
	160,   8,  60,  10,  14,  12,  26,  14,
	 12,  16,  24,  18,  48,  20,  96,  22,
	192,  24,  72,  26,  16,  28,  32,  30
};

static uint16_t sfx_hold_frames(int ch, const uint8_t *regs)
{
	int frames, length;

	if (ch == 2) {
		if (regs[0] & 0x80)
			return 0;         // counter halted: sustain
		frames = (regs[0] & 0x7F) / 4;
		return (uint16_t) (frames < 1 ? 1 : frames);
	}

	// Bit 5 halts the length counter and loops the envelope: nothing is
	// left to take the note away, which is the one case that really does
	// sustain.
	if (regs[0] & 0x20)
		return 0;

	// The length counter is clocked twice a frame, so a note lasts half
	// its table entry in frames.
	length = (apu_length[regs[3] >> 3] + 1) / 2;

	if (regs[0] & 0x10) {
		// Constant volume: the envelope never falls, so the length
		// counter is what ends this.
		frames = length;
	} else {
		// An envelope decay of fifteen steps, one per (period + 1)
		// quarter-frames -- but the length counter can still get there
		// first.
		frames = (15 * ((regs[0] & 0x0F) + 1)) / 4;
		if (length < frames)
			frames = length;
	}

	return (uint16_t) (frames < 1 ? 1 : frames);
}

//
// Where an effect note actually lands in the effects preset.
//
// The note an effect plays is whatever its APU period maps to, and on a
// multi-zone patch that number picks a sample as much as a pitch. Two of
// program 10's eight zones are worth steering around; the table and the
// reasoning are in sound_programs.h, next to LMSND_SFX_ZONES. Music notes are
// not touched -- there the pitch is the point.
//
//
// Does this register write make a sound at all?
//
// The rule is the APU's, and getting it wrong is the difference between a door
// that creaks and a door that does not. On the pulse and noise channels the low
// nibble of register 0 is only a volume when **bit 4, constant volume, is set**;
// with that bit clear the same nibble is the *envelope period*, and the envelope
// always starts at 15 -- so a nibble of zero there is not silence, it is the
// fastest decay the chip has, which is a click.
//
// This port read the nibble as a volume either way, so every effect built out
// of a fast envelope was thrown away before it reached the synth. Opening and
// closing a door (sounds 8 and 9) is exactly that: two noise writes, register 0
// = 0x00, nothing else -- and it is a third of the game's effects.
//
// sfx_hold_frames, three lines further down, already reads the same nibble
// correctly as a decay period, which is how the inconsistency was visible from
// the code alone once someone asked why doors are quiet.
//
// The triangle has no envelope. Its register 0 is the linear counter reload,
// and zero there really does mean the channel produces nothing.
//
static int sfx_gate_open(int ch, const uint8_t *regs)
{
	if (ch == 2)
		return (regs[0] & 0x7F) != 0;
	if (regs[0] & 0x10)
		return (regs[0] & 0x0F) != 0;
	return 1;
}

static int sfx_note_for_voice(int note)
{
#if LMSND_SFX_VOICE == 10 && LMSND_SFX_ZONES
	// Zone 0 is one unpitched sample for all of 36-54. Fold up an octave
	// at a time, which is what the synth does to a note outside 36-96.
	while (note < 55)
		note += 12;

	// Zone 2, 76-79, is the patch's only long looped sample: a sustained
	// tone where every other zone is a click. Four semitones up is zone 3.
	if (note >= 76 && note <= 79)
		note += 4;

	if (note > 96)
		note -= 12;   // the folding never gets here; the guard is free
#endif
	return note;
}

static void sfx_write(int ch, const uint8_t *regs)
{
	int period = 0, note;
	uint16_t src;

	if (!period_pulse)
		return;

	if (ch == 3) {
		if (!sfx_gate_open(ch, regs)) {
			channel_silence(ch);
			return;
		}
		//
		// Bit 7 of this register switches the noise generator's shift
		// register to its 93-step mode, and it is deliberately ignored.
		//
		// The obvious guess -- short mode is brighter, so pick a
		// brighter kit slot -- does not survive the arithmetic. At
		// period 11, the one the game uses most here, the timer is 508
		// CPU cycles, so the sequence repeats at about 38 Hz with its
		// harmonics reaching the same 3.5 kHz the long sequence
		// scatters energy across. Short mode is not brighter; it is
		// *tonal* at the same brightness, which is a property the
		// sixteen kit slots have never been measured for. NOISE_KIT is
		// ordered by measured spectral centroid, so there is nothing in
		// it to sort on.
		//
		// Fifteen writes in seven effects use the bit (35, 60, 62, 27,
		// 32, 33 and 59). Rendering them as the ordinary hiss of the
		// same period is wrong in a known way; rendering them on a slot
		// chosen by guesswork would be wrong in an unknown one. The
		// audition ROM can settle it -- sweep the kit and note which
		// slots sound pitched -- and until it does, this stays.
		//
		note = noise_kit[regs[2] & 0x0F];
	} else {
		period = ((regs[3] & 0x07) << 8) | regs[2];
		if (!sfx_gate_open(ch, regs) || period == 0) {
			channel_silence(ch);
			return;
		}
		note = sfx_note_for_voice((ch == 2) ? period_tri[period]
		                                    : period_pulse[period]);
	}

	// The noise channel's "period" is the register itself: four bits of
	// period and the mode bit above them.
	src = (ch == 3) ? regs[2] : (uint16_t) period;

	if (chans[ch].playing && chans[ch].sfxsrc == src)
		return;   // the same request again; the original did not re-attack

	if (chans[ch].playing)
		LP_MidiNoteOff(ch, chans[ch].playing);

#if LMSND_SFX_VOICE
	// Hand the channel to the effects preset. Only on the way in; the music
	// takes it back when the effect is done (see mm_sound_frame).
	//
	// Except the noise channel, which is already where it wants to be: its
	// music voice is the drum kit, its notes are kit slot numbers picked by
	// measured brightness for exactly these noise periods, and the effects
	// preset would read those numbers against a completely different zone
	// map -- six of the sixteen slots land on program 10's one unpitched
	// low sample, which over the replay suite is every effect note this
	// port still plays below the range the retail titles use. A percussive
	// stream belongs on the percussion patch. It also saves the two program
	// changes, and a program change is audible on this synth.
	if (!(LMSND_SFX_NOISE_KIT && ch == 3) &&
	    chan_program[ch] != LMSND_SFX_VOICE) {
		chan_program[ch] = LMSND_SFX_VOICE;
		LP_MidiProgram(ch, LMSND_SFX_VOICE);
	}
#endif

	chans[ch].playing = (uint8_t) note;
	chans[ch].sfxsrc = src;
	chans[ch].volume = 0x6F;
	chans[ch].voldelta = 0;
	sfx_hold[ch] = sfx_hold_frames(ch, regs);
	LP_MidiNoteOn(ch, note, 0x40);
}

//
// Advance one effect slot a frame, from Player_NES::playSFX.
//
// The stream is a flat list: a byte under 16 is an APU channel followed by its
// four registers, 0xFE rewinds to the start, 0xFF ends, and anything else is
// followed by a frame count to wait. The loop runs until it hits a wait or the
// end, so any number of register writes can land on the same frame -- which is
// how an effect strikes three channels at once.
//
static void sfx_frame(int nr)
{
	struct mm_sound_slot *s = &slots[nr];

	if (--s->frames_left)
		return;

	for (;;) {
		uint8_t a = s->data[s->offset++];

		if (a < 16) {
			const uint8_t *regs = s->data + s->offset;

			s->offset = (uint16_t) (s->offset + 4);
			sfx_playing = 1;
			sfx_write(a >> 2, regs);
			continue;
		}

		if (a == 0xFE) {
			s->offset = 2;
			continue;
		}

		if (a == 0xFF) {
			int x;

			s->id = -1;
			s->type = 0;
			s->frames_left = 0;
			sfx_playing = 0;
			for (x = 0; x < NUM_CHANS; x++)
				channel_silence(x);

			// Slot 0 masks slot 1 while it runs, so finishing is
			// what lets a queued effect start. One frame from now,
			// as the original does -- not this frame, which would
			// put both on the same one.
			if (nr == 0 && slots[1].frames_left) {
				slots[1].frames_left = 1;
				sfx_playing = 1;
			}
			return;
		}

		s->frames_left = s->data[s->offset++];
		return;
	}
}

//
// Run a command and chain to whatever follows it.
//
//
// The three APU counters that end a music note.
//
// Register 3 is written by every command that sets a pitch, and it reloads the
// length counter -- ten half-frames for the pitches this driver writes, thirty
// for the noise channel's 0xFF -- and restarts the envelope or the triangle's
// linear counter. Register 0 says whether they then run down: bit 5 holds the
// pulse and noise length counter (and loops the envelope), bit 4 makes the
// volume constant instead of the envelope's, and on the triangle bit 7 holds
// both its counters while the low seven bits are the linear counter's reload.
// All three are ScummVM's APU (Square, Triangle and Noise in player_nes.cpp),
// clocked four quarter-frames and two half-frames to a frame.
//
static void apu_reg3(int x, uint8_t val)
{
	chans[x].apu_len = apu_length[val >> 3];
	if (x == 2)
		chans[x].apu_linclk = 1;
	else
		chans[x].apu_envstart = 1;
}

static void apu_clock_frame(int x)
{
	struct mm_sound_chan *c = &chans[x];
	uint8_t r0 = c->apu_reg0;
	int q;

	for (q = 0; q < 4; q++) {
		if (x == 2) {
			if (c->apu_linclk)
				c->apu_lin = r0 & 0x7F;
			else if (c->apu_lin)
				c->apu_lin--;
			if (!(r0 & 0x80))
				c->apu_linclk = 0;
		} else if (c->apu_envstart) {
			c->apu_envstart = 0;
			c->apu_env = 15;
			c->apu_envdiv = r0 & 0x0F;
		} else if (c->apu_envdiv) {
			c->apu_envdiv--;
		} else {
			c->apu_envdiv = r0 & 0x0F;
			if (c->apu_env)
				c->apu_env--;
			else if (r0 & 0x20)
				c->apu_env = 15;
		}

		if (q & 1) {
			int halt = (x == 2) ? (r0 & 0x80) : (r0 & 0x20);

			if (c->apu_len && !halt)
				c->apu_len--;
		}
	}
}

// How loud the original's channel is now, 0-15. The triangle has no volume,
// only on or off.
static int apu_level(int x)
{
	const struct mm_sound_chan *c = &chans[x];

	if (!c->apu_len)
		return 0;
	if (x == 2)
		return c->apu_lin ? 15 : 0;
	return (c->apu_reg0 & 0x10) ? (c->apu_reg0 & 0x0F) : c->apu_env;
}

//
// Run a command and chain to whatever follows it.
//
// Player_NES::playMusic's switch, every case of it. The APU writes become the
// counters above, and the pitch a command writes is returned (or -1 for none)
// so the caller can decide what the listener hears -- which is the one thing
// the switch does not do. It used to be a table of "attack" and "release",
// and three things fell through it: the octave shifts (0x06 adds two octaves,
// 0x07 drops one of them back three frames later, 0x17 adds one -- the bass
// instrument starts with 0x17, so the whole bass line sat an octave low), the
// commands' own decays (0x05 is a pluck that is gone in seven frames, the
// drums die by themselves), and the re-attacks, which a "same note already
// sounding" test swallowed: half the drum hits and a fifth of the second pulse
// channel's notes.
//
#define PITCH_NONE (-1000)

static int run_command(int x)
{
	struct mm_sound_chan *c = &chans[x];
	uint8_t cmd = c->command;
	int pitch = PITCH_NONE;

	if (cmd >= 28)
		return PITCH_NONE;

	switch (cmd) {
	case 0x00:
	case 0x13:
	case 0x1B:
		if (cmd == 0x1B)
			c->envflags = 0x00;
		c->voldelta = -10;
		break;

	case 0x01: case 0x03: case 0x08: case 0x16:
	case 0x02: case 0x04: case 0x0B: case 0x1A:
	case 0x05: case 0x06: case 0x17:
		if (cmd == 0x06)
			c->pitch += 0x18;
		if (cmd == 0x17)
			c->pitch += 0x0C;
		c->envflags = (cmd == 0x02) ? 0xB0
		            : (cmd == 0x05) ? 0xF0
		            : (cmd == 0x04 || cmd == 0x06 || cmd == 0x17) ? 0x80
		            : (cmd == 0x0B || cmd == 0x1A) ? 0x70
		            : 0x30;
		c->volume = 0x6F;
		c->voldelta = (cmd == 0x05) ? -15 : 0;
		if (cmd != 0x05)
			c->apu_reg0 = 0x00;
		pitch = c->pitch;
		apu_reg3(x, 0);
		break;

	case 0x07:
		pitch = c->pitch - 0x0C;
		apu_reg3(x, 0);
		break;

	case 0x09:
		c->voldelta = -2;
		pitch = c->pitch;
		apu_reg3(x, 0);
		break;

	case 0x0A:
		pitch = c->pitch;
		apu_reg3(x, 0);
		break;

	case 0x0C:
	case 0x19:
		c->envflags = 0xB0;
		break;

	case 0x18:
		c->envflags = 0x70;
		break;

	case 0x0D:
	case 0x0E:
	case 0x10:
		c->envflags = 0x30;
		c->volume = 0x5F;
		c->voldelta = (cmd == 0x0D) ? -22 : -6;
		c->apu_reg0 = 0x00;
		pitch = c->pitch & 0x0F;
		apu_reg3(x, 0xFF);
		break;

	case 0x11:
		pitch = c->pitch & 0x0F;
		apu_reg3(x, 0xFF);
		break;

	case 0x12:
		pitch = (c->pitch + 3) & 0x0F;
		apu_reg3(x, 0xFF);
		break;

	case 0x14:
	case 0x15:
		c->voldelta = -12;
		break;

	default:   // 0x0F does nothing but chain
		break;
	}

	// Chaining: 0xFF means the chain ends here.
	if (next_cmd[cmd] != 0xFF) {
		c->command = next_cmd[cmd];
		c->framedelay = next_delay[cmd];
	}
	return pitch;
}

//
// One frame of one music channel: the command if one is due, the volume ramp,
// register 0 and the counters -- and then what that sounds like.
//
// A note is struck when the channel is heard after a pitch write and either
// was silent, moved to another note, or got louder: a re-attack is a re-attack
// even on the same note, which is the fused-notes lesson from loopy-shamus. A
// pitch write that changes nothing audible -- the same note at the same level
// -- strikes nothing, because on the NES it changes nothing either. And the
// noise channel's period flipping (0x11/0x12, every two frames under some
// drums) is one continuous hiss there, so on the drum kit only a louder hit
// counts.
//
static void music_channel_frame(int x, int run)
{
	struct mm_sound_chan *c = &chans[x];
	int before = apu_level(x);
	int pitch = PITCH_NONE;
	int v, after;

	if (run && c->framedelay && !--c->framedelay)
		pitch = run_command(x);

	v = c->volume + c->voldelta;
	c->volume = (uint8_t) (v < 0 ? 0 : v > 0x7F ? 0x7F : v);
	c->apu_reg0 = (uint8_t) ((c->volume >> 3) | c->envflags);
	apu_clock_frame(x);
	after = apu_level(x);

	if (pitch != PITCH_NONE && after) {
		int note = note_for(x, pitch);

		if (!c->playing || after > before ||
		    (x != 3 && note != c->playing)) {
			if (c->playing)
				LP_MidiNoteOff(x, c->playing);
			c->playing = (uint8_t) note;
			c->sfxsrc = SFX_SRC_NONE;   // the music owns it now
			LP_MidiNoteOn(x, note, 0x40);
		}
	}

	if (!after && c->playing) {
		LP_MidiNoteOff(x, c->playing);
		c->playing = 0;
	}
}

//
// Advance the music one NES frame.
//
// Transcribed from Player_NES::playMusic, minus the APU writes. The byte
// stream is the game's own: values below numNotes are notes, the next sixteen
// are instrument releases, and anything above that is a delay in frames.
//
void mm_sound_frame(void)
{
	struct mm_sound_slot *s = &slots[MUSIC_SLOT];
	int x;

	if (!sound_started)
		return;

	// Effects first, and only one of the two: Player_NES::sound_play runs
	// slot 0 or slot 1, never both, so slot 0 holds slot 1 off entirely
	// until it ends rather than the two interleaving.
	// Take away any effect note whose time is up, before the stream gets a
	// chance to write more. This is where the original's envelope and linear
	// counter end up: without it a blip is struck at full and held until its
	// stream happens to write over it, which for the grandfather clock is
	// forty frames later and sounds like a piano rather than a tick.
	if (slots[0].frames_left || slots[1].frames_left) {
		for (x = 0; x < NUM_CHANS; x++)
			if (sfx_hold[x] && !--sfx_hold[x])
				channel_silence(x);
	}

	if (slots[0].frames_left)
		sfx_frame(0);
	else if (slots[1].frames_left)
		sfx_frame(1);

	//
	// Everything below here is Player_NES::playMusic, and this is the line
	// it opens with. It is not a shortcut.
	//
	// The channel commands below chain: run_command ends by writing the
	// next command and its delay back into the channel, and the chain only
	// stops where next_cmd says 0xFF. So a channel left mid-chain when the
	// music stops keeps attacking and releasing on its own, for as long as
	// the game runs, with nothing left to ever take it away -- and an attack
	// is a note-on. That is a drone that outlives the tune that started it.
	//
	// Which is exactly what a console reported: stop the peril music, switch
	// kid, and a tone hangs there forever. It seemed to be a fault in the
	// effects, because an effect interrupts it -- an effect claims the
	// channels and the loop below stops running commands while it does --
	// and then the chain picks up again when the effect ends.
	//
	if (!s->frames_left) {
		// No commands and no volume ramp -- but the APU does not stop
		// with the driver, and a note the tune left sounding still ends
		// when its counters say so. Only the music's own notes: an
		// effect's are sfx_hold's business.
		if (!slots[0].frames_left && !slots[1].frames_left) {
			for (x = 0; x < NUM_CHANS; x++) {
				if (!chans[x].playing ||
				    chans[x].sfxsrc != SFX_SRC_NONE)
					continue;
				apu_clock_frame(x);
				if (!apu_level(x)) {
					LP_MidiNoteOff(x, chans[x].playing);
					chans[x].playing = 0;
				}
			}
		}
		return;
	}

	// An effect leaves the music's channels stopped mid-phrase, because
	// while it ran the loop below was zeroing their envelopes instead of
	// running their commands. cmdlock is the note each channel was holding
	// when it was interrupted; re-issuing it is what makes the music resume
	// rather than wait for its next event, which can be seconds away.
	if (was_sfx_playing && !sfx_playing) {
#if LMSND_SFX_VOICE
		// Give the channels back to the music's presets before it
		// reissues its held notes, so the first note after an effect is
		// not still wearing the effect's voice.
		apply_programs(slots[MUSIC_SLOT].id);
#endif
		for (x = 1; x >= 0; x--) {
			if (chans[x].cmdlock) {
				chans[x].command = chans[x].cmdlock;
				chans[x].framedelay = 1;
			}
		}
	}
	was_sfx_playing = sfx_playing;

	if (s->frames_left && !--s->frames_left) {
		for (;;) {
			uint8_t b;

			if (!s->data)
				break;

			b = s->data[s->offset++];

			if (b == 0xFF) {
				// End of track.
				s->id = -1;
				s->type = 0;
				s->frames_left = 0;
				break;
			}
			if (b == 0xFE) {
				// Loop back to the start.
				s->offset = 0;
				continue;
			}

			if (b < s->num_notes) {
				int inst = s->aux1[b];
				int ch = inst_channel[inst & 0x0F];

				chans[ch].pitch = s->aux2[b];
				chans[ch].cmdlock = start_cmd[inst & 0x0F];
				chans[ch].command = start_cmd[inst & 0x0F];
				chans[ch].framedelay = 1;
				continue;
			}

			b = (uint8_t) (b - s->num_notes);
			if (b < 16) {
				int ch = inst_channel[b];

				chans[ch].cmdlock = 0;
				chans[ch].command = release_cmd[b];
				chans[ch].framedelay = 1;
				continue;
			}

			s->frames_left = (uint16_t) (b - 16);
			break;
		}
	}

	for (x = NUM_CHANS - 1; x >= 0; x--) {
		// Sound effects take the channel away from the music. Zero the
		// envelope so the music stops driving the voice, but do not
		// silence it: whatever is sounding belongs to sfx_write now,
		// and a note-off here would cut the effect off mid-way. The
		// music's own notes were stopped once, when the effect claimed
		// the slot -- that is what sfx_claim_channels is for.
		if (slots[0].frames_left || slots[1].frames_left) {
			chans[x].volume = 0;
			chans[x].framedelay = 0;
			continue;
		}

		music_channel_frame(x, 1);
	}
}

//
// Silence everything, unless a higher-priority slot is still using it.
//
// Player_NES::checkSilenceChannels. A slot below the one being claimed is an
// effect already sounding, and it keeps the voices; otherwise this is the point
// at which the music's notes stop, once, rather than being cut every frame.
//
static void sfx_claim_channels(int chan)
{
	int x;

	for (chan--; chan >= 0; chan--) {
		if (slots[chan].frames_left)
			return;
	}

	for (x = 0; x < NUM_CHANS; x++)
		channel_silence(x);
}

//
// Sounds the port leaves out (NES-CHANGES.md): the crickets. Sound 38 is what
// script 57 repeats every two or three seconds for as long as a kid stands in
// the front yard (room 1) or on the path (room 44), and sound 56 is the same
// six chirps, byte for byte, under "Twenty years ago today...". Each chirp is
// two pulse tones near 3.2 kHz, three frames apart, and no voice the synth has
// plays them softly enough to keep. Refused here rather than cut from the
// scripts: those still run and still record the number, so nothing the game
// can see changes.
//
static int sound_left_out(int nr)
{
	return nr == 38 || nr == 56;
}

//
// Start a sound resource, from Player_NES::startSound.
//
// The first two bytes say which slot it wants and how loudly it insists. Slots
// 0 and 1 are effects and slot 2 is music; a resource asking for slot 4 is an
// effect that will not interrupt music at all, and becomes slot 0 when the
// music is idle. The type is a priority: a request cannot displace something
// already in the slot with a higher one.
//
void mm_sound_start(int nr)
{
	const uint8_t *res;
	struct mm_sound_slot *s;
	const uint8_t *p;
	int chan, type;

#ifdef LMSND_TEST_SONG
	//
	// Audition build: every piece of music the game asks for is replaced by
	// one chosen song, so a voice can be judged on the tune that actually
	// uses the channel in question.
	//
	// This exists because the intro cannot settle the triangle. It spends
	// 13 of its 360 notes on channel 2, and swapping that preset moves the
	// spectrum by nothing at all -- while across the whole game channel 2
	// carries more notes than either pulse channel. Song 71 is the other
	// end of that scale at 38% channel 2, and it is also one of the few
	// songs there is a recording of the NES playing.
	//
	// Substituting here rather than suppressing the game's own calls keeps
	// the driver, the priorities and the effects exactly as they ship; the
	// only thing that changes is which stream the music slot is pointed at.
	//
	//   make clean && make SNDDEFS=-DLMSND_TEST_SONG=71 NESROM=...
	//
	{
		const uint8_t *probe = LP_ResSound(nr);

		if (probe && probe[3] == 100)
			nr = LMSND_TEST_SONG;
	}
#endif

	if (sound_left_out(nr))
		return;

	res = LP_ResSound(nr);

	if (!sound_started || !res) {
		mm_debug("sound %d: %s", nr,
		         sound_started ? "no resource" : "driver not started");
		return;
	}

	// Every extracted resource begins with its 2-byte length.
	p = res + 2;
	chan = p[0];
	type = p[1];

	if (chan == 4) {
		if (slots[MUSIC_SLOT].frames_left) {
			mm_debug("sound %d yields to the music", nr);
			return;
		}
		chan = 0;
	}

	if (chan >= NUM_SLOTS) {
		mm_debug("sound %d wants slot %d, which does not exist",
		         nr, chan);
		return;
	}

	if (type < slots[chan].type) {
		mm_debug("sound %d (priority %d) loses to sound %d (%d)",
		         nr, type, slots[chan].id, slots[chan].type);
		return;
	}

	s = &slots[chan];
	s->type = (uint8_t) type;
	s->id = (int16_t) nr;
	s->data = p;
	s->offset = 2;
	s->frames_left = 1;   // start on the next frame
	sfx_claim_channels(chan);

	if (chan == MUSIC_SLOT) {
		uint8_t n = p[2];

		if (type != 100) {
			mm_debug("sound %d is slot 2 but type %d, not music",
			         nr, type);
			s->frames_left = 0;
			return;
		}

		s->num_notes = n;
		s->aux1 = p + 3;
		s->aux2 = p + 3 + n;
		s->data = p + 3 + 2 * n;
		s->offset = 0;
		for (chan = 0; chan < NUM_CHANS; chan++)
			chans[chan].cmdlock = 0;
		// Between songs is the one safe moment to change preset: the
		// channels have just been released and nothing is sounding for
		// the change to cut off.
		apply_programs(nr);
		mm_debug("music %d started: %d notes", nr, n);
		return;
	}

	mm_debug("effect %d started in slot %d (priority %d)", nr, chan, type);
}

void mm_sound_stop(void)
{
	int x;

	for (x = 0; x < NUM_CHANS; x++)
		channel_silence(x);

	memset(slots, 0, sizeof slots);
	sfx_playing = 0;
	was_sfx_playing = 0;
}

//
// Stop one sound by number, from Player_NES::stopSound.
//
// Only the slots holding this resource are cleared -- o5_stopSound used to
// route here through mm_sound_stop, which silences everything, and the
// difference was inaudible only because o5_startMusic was not wired to the
// driver at all: the moment the title theme actually plays, room 33's exit
// code (stopSound 56, stopSound 57) would cut it off mid-phrase.
//
// sfx_claim_channels(i) is checkSilenceChannels(i): the channels are only
// silenced when no lower-numbered slot is still sounding, so stopping an
// ambient does not clip an effect that is mid-way through.
//
void mm_sound_stop_id(int nr)
{
	int i;

	if (nr <= 0)
		return;

	for (i = 0; i < NUM_SLOTS; i++) {
		if (slots[i].id != nr)
			continue;

		sfx_playing = 0;
		slots[i].frames_left = 0;
		slots[i].type = 0;
		slots[i].id = -1;
		sfx_claim_channels(i);
	}
}

//
// Whether a resource is still loaded in a slot, from
// Player_NES::getSoundStatus().
//
// Deliberately the slot's id and nothing else -- not frames_left, not whether
// any note is sounding this instant. A stream between phrases still holds its
// slot and still counts as running, which is what the scripts that wait on one
// are asking about.
//
// The empty marker is not consistent underneath: a slot cleared by
// mm_sound_stop_id holds -1, while mm_sound_stop memsets the whole table to
// zero. Neither is a resource number, so refusing anything below 1 covers both
// without having to pick one.
//
int mm_sound_is_running(int nr)
{
	int i;

	if (nr <= 0)
		return 0;

	for (i = 0; i < NUM_SLOTS; i++)
		if (slots[i].id == nr)
			return 1;

	return 0;
}
