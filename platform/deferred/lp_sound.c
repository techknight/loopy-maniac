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
// Casio Loopy sound backend for Sopwith.
//
// Replaces src/sdl/pcsound.c.
//
// Sopwith's audio model is a PC speaker: swsound.c asks for a square wave at
// an arbitrary frequency, expressed as a divisor of the PC's 1.19MHz timer.
// The Loopy's sound hardware is a NEC uPD937 wavetable synth, and the only
// way to talk to it is MIDI: raw bytes clocked out of the SH-1's second
// serial port at 31250 baud. bios_initSoundTransmission() performs the
// handshake that wakes the synth up, and after that the port is ours.
// ref/LoopyDOOM/platform/i_music_loopy.c is the precedent for all of this.
//
// Three properties of that arrangement shape everything below.
//
// The synth *folds* out-of-range notes by octaves instead of clamping them:
// anything below MIDI 36 comes back up an octave at a time until it is in
// range. Sopwith's engine and hit sounds are 19-42Hz square waves, well below
// MIDI 36 (65Hz), so asking for them as notes would produce a cheerful tone
// two octaves up rather than a rumble. They are reproduced as a retriggered
// percussive pulse train at the same rate instead -- which is what a PC
// speaker at 20Hz actually is, and where Sopwith's engine putt-putt comes
// from in the first place. Everything from 65Hz up is a real note.
//
// Only MIDI channels 0-3 exist, and they are not interchangeable: channel 0
// is the only one the chip does not run through a volume slider, and channel
// 3 is the only one with a slider of its own (channels 1 and 2 share the
// other). That decides the allocation below.
//
// Transmission is paced by the ITU1 tick rather than by polling TDRE. Polling
// cannot work under emulation (LoopyMSE's SCI reads always return 0, so TDRE
// never appears set and an unbounded spin would hang), and it has no place in
// an interrupt handler regardless. At 2ms the tick is far longer than the
// 320us a byte takes to shift out, so the handler can simply write one byte
// per tick and know the previous one has gone. That is also what keeps the
// emulator alive: it asserts if a byte is written while another is still in
// flight.
//
// The division of labour follows from that. Speaker_Output() runs in the main
// line and does all the arithmetic, publishing the result as a single 32-bit
// word; the handler reads that word, runs a small state machine and pushes
// bytes. Nothing in the handler divides, loops over data, or waits.
//

#define SH7021_SCI_SHORT_NAMES
#include "loopy.h"

#include "lp_platform.h"
#include "lp_sound.h"
#include "pcsound.h"

// --------------------------------------------------------------------------
// Voice slots
// --------------------------------------------------------------------------

// Three voices, on three of the chip's four channels:
//
//   music  -> channel 0. The tunes and every pitched effect that is not the
//             machine gun. Channel 0 because it is the only one the synth
//             does not attenuate, and the one with the largest voice pool.
//   bullet -> channel 1. Gunfire, so it can be dialled in separately.
//   engine -> channel 3. The putt-putt and the hit rattle. Channel 3 because
//             it is the only channel with a volume slider to itself, which is
//             the sole way to make the engine quieter than everything else --
//             see the volume note in Speaker_Init().
//
// Channel 2 is left idle; it shares channel 1's slider, so it offers nothing
// channel 1 does not.
#define SLOT_MUSIC  0
#define SLOT_BULLET 1
#define SLOT_ENGINE 2
#define NUM_SLOTS   3

static const uint8_t slot_channel[NUM_SLOTS] = {0, 1, 3};

// The note the machine gun's pitched half lands on (0x1000 -> 291Hz). Its
// stuttering half has no pitch of its own, so it repeats this one.
#define SHOT_NOTE 62

// Fallback for a pulse voice that names no note of its own, i.e. a melodic
// instrument selected for the engine. Low, but inside the unfolded range.
#define ENGINE_NOTE 40

// --------------------------------------------------------------------------
// Voices
// --------------------------------------------------------------------------

// The uPD937's instrument list is not General MIDI and is not documented; the
// numbers here were arrived at by ear on real hardware, the same way
// LoopyDOOM's were (see its tools/bake_music.py). Program 39 is a drum kit,
// where the note selects the kit slot rather than a pitch.
//
// Entry 0 of each table is the settled choice. The alternatives are kept so
// the comparison can be redone without hunting for the numbers again:
//
//   make SNDDEFS='-DLPSND_TONE_VOICE=1 -DLPSND_BULLET_VOICE=3'
//
// Note that make compares timestamps and not CFLAGS, so touch this file (or
// run `make clean`) when changing one.
#ifndef LPSND_TONE_VOICE
#define LPSND_TONE_VOICE 0
#endif
#ifndef LPSND_BULLET_VOICE
#define LPSND_BULLET_VOICE 0
#endif
#ifndef LPSND_PULSE_VOICE
#define LPSND_PULSE_VOICE 0
#endif
#ifndef LPSND_ENGINE_LEVEL
#define LPSND_ENGINE_LEVEL 0
#endif

// Use MIDI running status: omit the status byte when it has not changed since
// the last message. That halves the traffic for the pulse train, which is the
// only thing here that sends at any rate. Build with -DLPSND_RUNNING_STATUS=0
// to fall back to a status byte on every message if the real chip's parser
// turns out not to honour it.
#ifndef LPSND_RUNNING_STATUS
#define LPSND_RUNNING_STATUS 1
#endif

#define KIT 39 // drum kit program; the note is a slot, not a pitch

// A voice: `note` is zero for a melodic instrument, where the pitch comes
// from the frequency the game asked for; non-zero picks a fixed note, which
// for the kit program means a slot.
struct sndvoice {
	const char *name;
	uint8_t prog;
	uint8_t note;
};

// The melodic voice stands in for a square wave, so what it needs is a fast
// attack and no decay. That rules out the plucked and struck timbres.
static const struct sndvoice tone_voices[] = {
    {"Synth", 108, 0},
    {"Brass", 64, 0},
    {"Synth 2", 105, 0},
    {"Organ", 16, 0},
    {"Bass", 87, 0},
    {"Guitar", 4, 0},
};

// Gunfire wants the opposite: a hard attack that dies immediately, which a
// kit slot turns out to do better than any of the pitched voices.
static const struct sndvoice bullet_voices[] = {
    {"Snare", KIT, 40},
    {"Hihat", KIT, 42},
    {"Guitar", 4, 0},
    {"Kalimba", 96, 0},
    {"Piano", 1, 0},
    {"Synth", 108, 0},
};

// The engine is always a kit slot: it is a rate, not a pitch.
//
// Slots below 36 are folded up an octave like any other note, so 35 is the
// same drum as 47 would be. It is spelled 35 because that is the number the
// voice was auditioned under; the two are interchangeable, not a mistake.
static const struct sndvoice pulse_voices[] = {
    {"Block", KIT, 48},
    {"Rim", KIT, 35},
    {"Kick", KIT, 36},
    {"Tom", KIT, 43},
    {"Hihat", KIT, 42},
    {"Snare", KIT, 40},
};

// How loud the engine is, which takes some explaining because the chip has no
// volume control worth the name -- see the note in Speaker_Init().
//
// Only `gate` is guaranteed to do anything. It is how many ticks a strike is
// held before it is released, and releasing early cuts into the volume
// envelope before it has finished rising, so a shorter gate is genuinely a
// quieter hit. Zero means hold until the next strike lands.
//
// `vel` and `cc7` are speculative. The emulator's synth ignores both -- it
// treats note-on velocity as nothing more than on-or-off, and logs any
// controller other than sustain as unhandled -- but the real uPD937 may
// honour them, and sending them costs one byte and three bytes respectively.
//
// Loudest first.
struct sndlevel {
	const char *name;
	uint8_t gate;
	uint8_t vel;
	uint8_t cc7;
};

static const struct sndlevel engine_levels[] = {
    {"Full", 0, 0x40, 127},
    {"Loud", 8, 0x40, 100},
    {"Mid", 5, 0x20, 72},
    {"Quiet", 3, 0x10, 40},
    {"Faint", 2, 0x08, 24},
};

#define ENGINE_LEVEL (&engine_levels[LPSND_ENGINE_LEVEL])

static const struct sndvoice *SlotVoice(int slot)
{
	switch (slot) {
	case SLOT_BULLET:
		return &bullet_voices[LPSND_BULLET_VOICE];
	case SLOT_ENGINE:
		return &pulse_voices[LPSND_PULSE_VOICE];
	default:
		return &tone_voices[LPSND_TONE_VOICE];
	}
}

// --------------------------------------------------------------------------
// count -> MIDI note
// --------------------------------------------------------------------------

// Sopwith speaks in divisors of the PC's timer: freq = PIT_HZ / count. This
// is the same constant the SDL backend uses (sdl-sopwith/src/sdl/pcsound.c),
// so the pitches here come out identical to the desktop game -- including the
// tune player's deliberately skewed 1331000 divisor, which makes the anthem
// play about two semitones flat. That is Sopwith, not a bug to fix.
#define PIT_HZ 1193280u

// The largest count belonging to each MIDI note from 36 to 96, which is the
// span the synth plays at true pitch. Entry i is
// floor(PIT_HZ / (440 * 2^((36 + i - 69.5) / 12))), i.e. the count at the
// boundary half a semitone below the note.
//
// A table rather than arithmetic because the SH-1 has no divide instruction,
// and a full table rather than one octave plus shifting because the octaves
// are not exact multiples of one another once floored -- halving a count to
// fold it into a reference octave lands notes on the wrong side of a boundary
// about a third of the time. 122 bytes of ROM buys exactness and a six-step
// search.
static const uint16_t note_count[61] = {
	18778, 17724, 16729, 15790, 14904, 14068, /* 36-41 */
	13278, 12533, 11829, 11165, 10539,  9947, /* 42-47 */
	 9389,  8862,  8364,  7895,  7452,  7034, /* 48-53 */
	 6639,  6266,  5914,  5582,  5269,  4973, /* 54-59 */
	 4694,  4431,  4182,  3947,  3726,  3517, /* 60-65 */
	 3319,  3133,  2957,  2791,  2634,  2486, /* 66-71 */
	 2347,  2215,  2091,  1973,  1863,  1758, /* 72-77 */
	 1659,  1566,  1478,  1395,  1317,  1243, /* 78-83 */
	 1173,  1107,  1045,   986,   931,   879, /* 84-89 */
	  829,   783,   739,   697,   658,   621, /* 90-95 */
	  586,                                    /* 96    */
};

#define NOTE_LO 36
#define NOTE_HI 96

// Above this count the note would fall below MIDI 36 and the synth would fold
// it up an octave, so counts above it become a pulse train instead. 0x4800 is
// about 65Hz; it sits between plane speed 10 (0x5000) and speed 11 (0x4000)
// rather than splitting either of them, and it meets the fastest pulse rate
// (62.5Hz, the eight-tick floor below) near enough that the throttle sweeps
// through the changeover without a step in it.
#define C_PITCH_MAX 0x4800u

static uint8_t NoteForCount(uint16_t count)
{
	int lo = 0, hi = NOTE_HI - NOTE_LO;

	// Clamping is not optional: out of range the synth folds rather than
	// limits, so a stray count would play at a wildly wrong pitch instead
	// of merely at the edge of the range.
	if (count > note_count[0]) {
		count = note_count[0];
	}

	// note_count[] descends, so the entries at or above count form a
	// prefix; find where it ends.
	while (lo < hi) {
		int mid = (lo + hi + 1) >> 1;

		if (count <= note_count[mid]) {
			lo = mid;
		} else {
			hi = mid - 1;
		}
	}

	return (uint8_t) (NOTE_LO + lo);
}

// A voice that names a note uses it as-is -- for the kit program that note is
// a slot, and transposing a slot picks a different drum. Only a melodic voice
// takes the pitch the game asked for.
static uint8_t VoiceNote(const struct sndvoice *v, uint16_t count,
                         uint8_t fallback)
{
	if (v->note != 0) {
		return v->note;
	}
	if (count != 0) {
		return NoteForCount(count);
	}
	return fallback;
}

// Pulse period in ticks: count / (PIT_HZ * 0.002) = count / 2386.56. The
// reciprocal scaled by 2^20 is 439.4, so this is one MULU.W and a shift with
// no call into __udivsi3, and it runs in the main line rather than the
// handler anyway. Adding half the divisor rounds to nearest.
//
// The floor of eight ticks bounds the transmit cost: a retrigger is four
// bytes with running status, against one byte per tick. C_PITCH_MAX already
// puts the real minimum there, so the floor never actually bites; the ceiling
// is only a guard on the field width.
static uint8_t TicksForCount(uint16_t count)
{
	uint32_t n = (((uint32_t) count * 439u) + (1u << 19)) >> 20;

	if (n < 8u) {
		n = 8u;
	}
	if (n > 63u) {
		n = 63u;
	}
	return (uint8_t) n;
}

// --------------------------------------------------------------------------
// The request word
// --------------------------------------------------------------------------

// Everything the handler needs, in one 32-bit word. A single MOV.L publishes
// it, and interrupts are only taken between instructions, so the handler can
// never see it half-written and no masking is needed. That is the reason for
// packing rather than keeping four variables.
//
// The sequence field exists for one specific case. titlnote() (swsound.c)
// calls soundoff() and then tone() microseconds apart, which is how the tune
// separates two identical consecutive notes. Without something changing in
// the word the handler would only ever see the second of those, find it equal
// to what is already sounding, and slur the pair into one note. Speaker_Off()
// bumps the counter; Speaker_Output() leaves it alone.
#define MODE_OFF   0u
#define MODE_TONE  1u
#define MODE_PULSE 2u

#define REQ_PACK(m, slot, note, per, seq)                                     \
	(((uint32_t) (m) << 28) | ((uint32_t) (slot) << 24) |                 \
	 ((uint32_t) (note) << 16) | ((uint32_t) (per) << 8) |                \
	 (uint32_t) (seq))
#define REQ_MODE(r)   ((uint8_t) (((r) >> 28) & 0xF))
#define REQ_SLOT(r)   ((uint8_t) (((r) >> 24) & 0xF))
#define REQ_NOTE(r)   ((uint8_t) ((r) >> 16))
#define REQ_PERIOD(r) ((uint8_t) ((r) >> 8))

static volatile uint32_t snd_req;     // written by the main line only
static volatile uint8_t snd_enabled;  // set last by Speaker_Init()
static uint8_t snd_seq;               // main line only
static int snd_class = SND_CLASS_TONE; // main line only

bool snd_tinnyfilter = false;

// --------------------------------------------------------------------------
// Transmit queue
// --------------------------------------------------------------------------

// Both ends of this queue live in the interrupt handler, so there is no
// concurrency in it at all -- the request word is the only thing crossing
// contexts.
//
// 32 bytes is far more than steady state needs (a note change is at most six)
// but the main line can hand over several changes in quick succession when a
// slow frame has left the sound engine with time to make up, and a message
// dropped for want of room is an audibly missing note.
#define QSIZE 32 // power of two

static uint8_t q_buf[QSIZE];
static uint8_t q_head, q_tail;
static uint8_t q_status; // status byte currently on the wire, 0 for none

static uint8_t QFree(void)
{
	return (uint8_t) ((QSIZE - 1) - ((q_head - q_tail) & (QSIZE - 1)));
}

static void QPut(uint8_t b)
{
	q_buf[q_head] = b;
	q_head = (uint8_t) ((q_head + 1) & (QSIZE - 1));
}

// Note on at velocity 0x40, or off at velocity 0. A message is dropped whole
// rather than truncated if there is no room: half a message would desync the
// synth's MIDI parser permanently, where a missing one costs a single click.
static void MidiNote(uint8_t ch, uint8_t note, uint8_t vel)
{
	uint8_t st = (uint8_t) (0x90 | ch);
	uint8_t need;

#if LPSND_RUNNING_STATUS
	need = (uint8_t) (st == q_status ? 2 : 3);
#else
	need = 3;
	q_status = 0;
#endif

	if (QFree() < need) {
		return;
	}
	if (need == 3) {
		QPut(st);
		q_status = st;
	}
	QPut(note);
	QPut(vel);
}

// --------------------------------------------------------------------------
// The pcsound.h interface
// --------------------------------------------------------------------------

void Speaker_SetClass(int cls)
{
	snd_class = cls;
}

void Speaker_Output(unsigned short count)
{
	const struct sndvoice *v;
	uint32_t req;
	int slot;

	// A count of zero means the speaker is off, as in the SDL backend.
	if (count == 0) {
		req = REQ_PACK(MODE_OFF, 0, 0, 0, snd_seq);
	} else if (count <= C_PITCH_MAX) {
		slot = snd_class == SND_CLASS_SHOT ? SLOT_BULLET : SLOT_MUSIC;
		v = SlotVoice(slot);
		req = REQ_PACK(MODE_TONE, slot, VoiceNote(v, count, SHOT_NOTE),
		               0, snd_seq);
	} else {
		// Gunfire keeps its own voice through both halves of its
		// warble: swsound.c's adjshot alternates the 291Hz tone with a
		// 19Hz buzz, and switching timbre between the two would make
		// the machine gun sound like the engine every other tick.
		slot = snd_class == SND_CLASS_SHOT ? SLOT_BULLET : SLOT_ENGINE;
		v = SlotVoice(slot);
		req = REQ_PACK(MODE_PULSE, slot,
		               VoiceNote(v, 0,
		                         slot == SLOT_BULLET ? SHOT_NOTE
		                                             : ENGINE_NOTE),
		               TicksForCount(count), snd_seq);
	}

	snd_req = req;
}

void Speaker_Off(void)
{
	snd_seq = (uint8_t) (snd_seq + 1);
	snd_req = REQ_PACK(MODE_OFF, 0, 0, 0, snd_seq);
}

#define CC_VOLUME 7

void Speaker_Init(void)
{
	int i;

	if (snd_enabled) {
		return;
	}

	// Put the sound hardware into a known state. This matches what the
	// homebrew template does at startup and takes a few fields to settle,
	// which is fine during init. initSoundTransmission also presses the
	// synth's MIDI and channel buttons for us; until it has run, the chip
	// ignores everything arriving on the serial port.
	//
	// On volume: the chip has no per-note velocity and no volume
	// controller, only two sliders shared between the channels -- one for
	// channels 1 and 2, one for channel 3 -- with three settings each, of
	// which 60 is the quietest. Channel 0 bypasses both. So the engine
	// gets channel 3 and that slider turned down, which is as much
	// attenuation as the hardware offers on its own, and the engine level
	// table above trims the rest by cutting each hit short.
	bios_soundChannels(SOUND_CHANS_4CH);
	bios_soundVolume(SOUND_VOL_CH2_3, SOUND_VOL_100);
	bios_soundVolume(SOUND_VOL_CH4, SOUND_VOL_60);
	bios_initSoundTransmission();

	// Re-assert 31250 baud 8N1 with the transmitter on and both serial
	// interrupts off -- the handler transmits on a timer, not on TxI, so
	// the SCI1 vectors in boot/vectors.c stay unused. BRR1 = 15 gives
	// 16000000 / (32 * (15 + 1)) = 31250.
	SMR1 = 0x00;
	BRR1 = 15;
	SCR1 = 0x20;
	(void) SSR1;
	SSR1 = 0x80;

	q_head = q_tail = 0;
	q_status = 0;
	snd_req = REQ_PACK(MODE_OFF, 0, 0, 0, 0);

	// The voices never change after this, so the programs go out once,
	// here, and the handler only ever has notes to deal with afterwards.
	//
	// They are queued rather than written straight to the port. Sending
	// them here would mean waiting on TDRE for each byte, and that wait
	// cannot work under emulation -- LoopyMSE's SCI reads always return
	// zero, so a bounded poll always runs to its limit, and the emulator
	// logs a line for every read it serves. Nine bytes that way came to
	// some 36,000 lines of log before the game had drawn a frame, which
	// is slow enough to matter when the emulator has a console attached.
	// Letting the handler send them costs nothing, needs no poll, and is
	// the same path every later note takes.
	for (i = 0; i < NUM_SLOTS; ++i) {
		QPut((uint8_t) (0xC0 | slot_channel[i]));
		QPut(SlotVoice(i)->prog);
	}

	QPut((uint8_t) (0xB0 | slot_channel[SLOT_ENGINE]));
	QPut(CC_VOLUME);
	QPut(ENGINE_LEVEL->cc7);

	// Last: ITU1 is already running by now (Timer_Init precedes
	// Speaker_Init in swinit), and with -q this function is never called
	// at all, so the handler has to stay inert until everything above is
	// in place. From here it drains the queue at a byte a tick, so the
	// programs are on the wire within 18ms -- long before the title
	// screen asks for its first note.
	snd_enabled = 1;
}

// --------------------------------------------------------------------------
// The tick handler
// --------------------------------------------------------------------------

static uint32_t snd_cur;   // the handler's copy of the last request it applied
static uint8_t cur_note;   // note currently sounding, 0 for none
static uint8_t cur_ch;
static uint8_t pulse_ctr;  // ticks until the next retrigger
static uint8_t gate_ctr;   // ticks until the current strike is released

static void ReleaseNote(void)
{
	if (cur_note) {
		MidiNote(cur_ch, cur_note, 0x00);
		cur_note = 0;
	}
}

// Called from the timer interrupt every 2ms; see lp_clock.c.
//
// One MIDI byte per call and no wait on TDRE. At 31250 baud a byte occupies
// 320us, so whatever was written on the previous tick left the shift register
// long ago. This is the whole reason the tick is 2ms.
void LP_SoundTick(void)
{
	uint32_t req;

	if (!snd_enabled) {
		return;
	}

	req = snd_req;
	if (req != snd_cur) {
		snd_cur = req;
		ReleaseNote();
		cur_ch = slot_channel[REQ_SLOT(req) < NUM_SLOTS
		                          ? REQ_SLOT(req)
		                          : SLOT_MUSIC];

		switch (REQ_MODE(req)) {
		case MODE_TONE:
			cur_note = REQ_NOTE(req);
			gate_ctr = 0; // held until the tone changes
			MidiNote(cur_ch, cur_note, 0x40);
			break;

		case MODE_PULSE:
			pulse_ctr = 0; // strike on this tick
			break;

		default:
			break;
		}
	}

	if (REQ_MODE(snd_cur) == MODE_PULSE) {
		if (pulse_ctr == 0) {
			// A strike costs one note-off and one note-on: four
			// bytes with running status, against a budget of at
			// least eight ticks.
			//
			// Only the engine takes its velocity from the level
			// table; gunfire is not the thing that is too loud.
			ReleaseNote();
			cur_note = REQ_NOTE(snd_cur);
			MidiNote(cur_ch, cur_note,
			         REQ_SLOT(snd_cur) == SLOT_ENGINE
			             ? ENGINE_LEVEL->vel
			             : 0x40);
			pulse_ctr = REQ_PERIOD(snd_cur);
			gate_ctr = REQ_SLOT(snd_cur) == SLOT_ENGINE
			               ? ENGINE_LEVEL->gate
			               : 0;
		}
		--pulse_ctr;
	}

	// Release a gated strike early. Without this each hit rings until the
	// next one lands, and at 20Hz that is 50ms of decay per strike; the
	// engine ends up both louder and muddier than a putt-putt should be.
	// It is also the only volume control the chip reliably gives us.
	if (gate_ctr != 0 && --gate_ctr == 0) {
		ReleaseNote();
	}

	if (q_tail != q_head) {
		TDR1 = q_buf[q_tail];
		SSR1 &= 0x7F;
		q_tail = (uint8_t) ((q_tail + 1) & (QSIZE - 1));
	}
}
