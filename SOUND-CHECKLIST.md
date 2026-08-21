# Listening to it on the console

Everything about this port's sound that a desktop can settle has been settled.
The note events are a transcription of the same driver ScummVM runs and
`check-midi.sh` proves they are well formed; `compare_wire.py` proves they reach
the synth intact, 1155 of 1155 events on the last run; the song data's own
timing agrees with a recording of the NES to a sixteenth of a second; and the
presets were chosen by rendering the music and comparing its spectrum against
that recording.

What none of that can do is tell you it sounds right. LoopyMSE's synth is a
reverse engineering with acknowledged guesswork, its timbres are known to differ
from real hardware, and it runs the SH-1 about 7.5% slow, so it cannot settle
tempo either. Hence this list.

It was ordered so each step gates the ones after it. As of 2026-08-20 every step
below has been heard on hardware and settled, and the only thing left open is
step 8 -- the last rough edge, fixed after that session and so not yet heard. Step 6 is the odd
one out only in that the desktop found and fixed its bug first, and the console
then confirmed the fix -- see there. The steps are kept below as
a record of what was asked and what came back, because a regression in one of
them would otherwise be hard to recognise for what it is.

| step | verdict |
|---|---|
| 1. does it play, does it drone | passed twice, and the peril-music drone is gone |
| 2. tempo | 66.5 s, exactly what the song data says |
| 3. drums | fine in the opening song |
| 4. triangle, 106 or 51 | **51** -- and neither is close to a NES triangle |
| 4b. effects | program 10 |
| 5. balance | fine |
| 6. LOOPY CAM print | bug found and fixed on the desktop, then confirmed on the console |
| 8. effect zones | **the one thing not yet heard**: a fix made after the last session |

## The ROMs

In `G:\LoopyManiac\hw-sound\`, each with a byteswapped twin beside it:

| file | what it is |
|---|---|
| `04-sfx-zones.bin` | what ships now: effect notes steered off program 10's two bad zones, noise effects left on the drum kit -- **step 8** |
| `03-game-camsound.bin` | the build the console signed off: triangle 51, camera silence fixed, effects as they were |
| `02-game-tri51.bin` | the triangle-51 A/B build, and what the console heard |
| `01-game.bin` | the triangle-106 A/B build, superseded |

`02` was the shipping build for about an hour -- with the triangle moved to 51 a
fresh `make` came out byte-identical to it -- and then step 6 turned up a bug,
so `03` is the one to flash next time there is a reason to.

## 1. Does it play, and does anything drone?

**Both halves of this came back clean on the first console session**, so this
step is now a regression check rather than an open question: it played, nothing
droned, and nothing garbled over a long listen. That confirmed velocity-0
note-off is honoured on hardware, which the whole bandwidth budget rests on.

There *was* a drone, but not this one and not on this channel: a tone that hung
forever after the peril theme stopped and the player switched kid. That was the
music driver running with no music -- its channel commands chain, so a channel
left mid-chain kept attacking by itself. **The fix was re-tested on the console
on 2026-08-20, in the same place -- peril music, then switch kid -- and the drone
is gone.** So this whole step is now closed, and what follows is how to re-open it
if a change ever makes something hang again.

Boot the ROM and let the attract sequence run.

**Listen for one thing above all: notes that never stop.** The driver sends a
note-off as a note-on with velocity zero, because that keeps MIDI running status
and costs two bytes instead of three, and the whole bandwidth budget is built on
it. LoopyMSE honours that. If real hardware does not, every note ever played
hangs and the game turns into a growing chord within about ten seconds. It will
not be subtle.

- **If it drones:** stop there and say so. The fix is a real `0x80` note-off in
  `LP_MidiNoteOff` (`platform/lp_sound.c`), which is a one-line change that costs
  running status and so raises the byte rate by about a third.
- **If it plays:** leave the attract loop running ten minutes or so and listen
  for anything progressively garbling. That is the SCI timing margin, and ten
  minutes of clean playback retires the question.

## 2. Is the tempo right?

Time the intro music with a stopwatch, from the first note to the silence at the
end. **It should be 66.5 seconds.**

That number is not a guess from either side: the NES original measures 66.54 s
between silences, and this port's copy of the same song sums to 3989 stream
frames, which is 66.48 s at 60 Hz. They already agree. This step is asking
whether the console's clock delivers what the data says.

Under LoopyMSE the same music takes 71.56 s. That is the emulator running slow,
not the port -- while it plays, the cartridge's own serial report holds a steady
15-16 interpreter steps a second against its own ITU clock, which is the rate it
is aiming for. So do not be alarmed by that figure; this measurement replaces it.

- **66.5 s, near enough:** the clock and the tempo model are both right, and
  that closes the last thing the desktop could not check.
- **Anything else:** the number itself is the useful thing to report.

## 3. The drums -- heard, and fine

**Console verdict, 2026-08-20: the drums are fine in the opening song.** Program
39 with the sixteen-zone map is what ships. The rest of this section is why, and
what to reach for first if a later listen disagrees.

This was the step most likely to turn something up, because until then the
percussion channel was pointed at a preset that does not exist.

The synth has 110 presets, 0 to 109. The noise channel shipped on **118**, and
there is no bounds check in the synth: a program change of 110 or more runs its
silencing loop and *then* fails the range test, so the channel went quiet and
kept whatever preset it happened to have. It is now on program 39, the drum kit.
Separately, the sixteen noise periods used to map to General MIDI drum numbers,
which meant nothing here and all landed in four of the kit's sixteen zones; they
now spread across all sixteen.

The intro has 205 notes on this channel, so there is plenty to hear.

**Listen for:** distinguishable percussion. Bright ticks *and* low hits, not one
repeated thud, and not something tonal. If a particular hit sounds absurd -- a
melodic note where a hat belongs -- note roughly where in the music it happens.

One thing narrows this a lot if it does sound wrong. The music barely uses the
noise channel's range: 84% of the intro's noise notes are periods 12 and 15, and
song 71 puts 97% of its there, both at the low end. So almost everything anyone
will ever hear comes from the last two entries of `NOISE_KIT` in
`tools/extract_nes.py` -- currently kit notes 81 and 71, the two darkest slots.
Those are the two to move first.

## 4. The triangle: 51, and neither is close

**Console verdict, 2026-08-20: neither preset is close to a NES triangle, and of
the two, 51.** `LMSND_TRI_VOICE` is now 51. Take "neither is close" at face
value rather than running the A/B again -- the synth is a Casio sample player and
none of its 110 presets is a filtered-down triangle wave, so beating 51 means
finding a preset by some property nobody has measured yet, not another pair of
builds an hour apart.

The rest of this section is the reasoning that produced the two candidates. It
was the one place the measurements disagreed, and the only question here that was
genuinely a matter of taste.

Across the whole replay suite the triangle channel carries more notes than
either pulse channel, so this voice matters more than any other. Rendering song
71 and comparing against the NES put preset **106** ahead on the fuller measure
(spectral distance 0.0680 against 51's 0.0761) while **51** matched the centre
of energy almost exactly (380 Hz against the original's 374) and is much the
more triangle-shaped preset on its own -- 63% of its harmonic energy is odd
where 106 has 49%, and a NES triangle is nearly all odd.

The A/B was `01-game.bin` against `02-game-tri51.bin`, which differ in nothing
else; the triangle carries the bassline, so anywhere with music does.

**What a NES triangle sounds like:** soft, dark, hollow, sustained -- a flute or
a bass rather than a lead. It carries the bassline and the counter-melody.

51 came back closer, and `src/sound_programs.h` now carries it along with the
measurements that agree and disagree with the ear.

## 4b. Effects -- settled, with one rough edge left

The second session settled this: effects now play on **program 10**, which was
preferred over leaving them on the music's voices and over presets with 10 ms
and 32 ms releases.

Two things were learned getting there and are worth not re-deriving. The length
of an effect note is not what made everything sound like an organ -- the driver
had been ignoring the original's envelope and linear counter, that is fixed, and
it made almost no audible difference because most effect streams rewrite a
channel every sixteen frames anyway. What makes an effect ring is the *preset's
release*, which outlives the note; the triangle voice rings for 1.39 seconds.

The rough edge that was left here -- program 10 is an eight-zone patch and the
note picks the zone, so an effect could arrive as a piano note -- has since been
fixed. It is **step 8**.

## 5. Balance -- fine

**Console verdict, 2026-08-20: the balance is fine as it stands**, drums against
melody, so `LMSND_VOL_MELODY` 100 and `LMSND_VOL_DRUMS` 60 are what ship. Below
is what the levers are, for the day something needs nudging.

There are two volume sliders and each has three settings, about four decibels
end to end, and channel 0 has no slider at all. So this is a nudge, not a mixer:
`LMSND_VOL_MELODY` and `LMSND_VOL_DRUMS` in `platform/lp_sound.c`, currently 100
and 60. If the balance is badly wrong, the lever that actually moves it is which
preset plays, not these.

## 6. The LOOPY CAM print -- a bug the desktop found first

**Confirmed on the console, 2026-08-20**, with `03-game-camsound.bin`: music
stops as the viewfinder opens, silence through composing and the print, music
back when the camera is put away.

The reason it was worth reading before listening: reading found the bug that
listening was going to. Two of them, in fact, and the second is the one that
mattered.

**The bug that mattered: it is not the print that silences the game, it is the
camera.** `mm_step_frame` returns the moment `mm_loopycam_active()` is true --
no script runs, no timer ages, `mm_sound_frame` never ticks -- so the driver
stops when the viewfinder *opens*, not when the shutter is pressed. The synth is
a separate chip at the end of a serial wire and does not stop with it. Whatever
was sounding when the player pressed USE would hold for as long as they spent
composing the shot, which is unbounded, with the seconds of the print merely
added to the end. Bracketing the print, which is what this port did, would have
covered the small part of that.

Fixed by moving the bracket out to the mode: `mm_loopycam_enter` calls
`mm_sound_suspend`, `mm_loopycam_exit` calls `mm_sound_resume`. The channel
state is untouched, so the music resumes mid-phrase and a cue that sustains by
design comes back rather than being lost.

**The bug underneath it: the release named the wrong note.** `LP_SoundEnable(0)`
sent `LP_MidiNoteOff(ch, 0)` on all four channels, and this synth's note-off
scans the channel for a voice whose *raw* note number matches and does nothing
if none does -- loopy-soundlib's `docs/hardware.md`, and `UPD937_Core::note_off`
in LoopyMSE agrees, `vo->note == note`. Note 0 is never sounding, so that
released nothing at all. A release has to name the note, which is why the
silence now comes from the driver, the layer that knows what it is playing
(`chans[x].playing`). `LP_SoundEnable` still refuses new note-ons for the length
of the print, and now tracks what it has on each channel so its own release
works too.

**This is the arrangement loopy-sopwith already uses for the same BIOS call**,
and comparing the two is what turned this up: `hiscore.c` calls `soundoff()`
before `LP_PrintSticker`, which releases the note its speaker layer knows is
sounding (`cur_note`). The port had the shape of that and not the substance.

**How it was proved without a console.** `test/inputs/cam-sound.txt` is
loopy-cam's route with the title music started before the viewfinder opens, and
`--midilog` shows the whole thing: with the fix, a note-off for each sounding
channel on the frame the camera opens, silence across the print, and those same
notes struck again on the frame B closes it. With the two calls commented out,
the same notes stay on from before the camera opened until after it closed. The
`sound <n>` replay step and the `# <frame> print begin/end` markers in the note
log exist for this test.

Moving the bracket out to the mode also retires the one timing worry the print
version had. The release is queued when the viewfinder opens, not when the BIOS
is called, so its eight bytes drain over the next 16 ms of ordinary running --
one per 2 ms ITU1 tick -- and the print, which comes later and by then has
nothing to silence, no longer has to be the thing that carries them out.

**Expect:** music stops as the viewfinder opens, silence through composing and
the print, music back when B puts the camera away.

## 7. Anything else that sounds wrong

Three things that are faithful rather than broken, so they are not worth
chasing:

- **The grandfather clock is silent while music is playing.** Sound 38 is a
  "slot 4" sound, and both this driver and ScummVM's return early from
  startSound when the music slot is busy. Whether you hear it depends on what
  else is going on, which is why it can be absent for one kid and present for
  the next.
- **Some ambience sustains on purpose.** The outdoor effect's triangle writes
  set the linear counter's halt bit, which on the original means the note is not
  taken away. It should be a continuous two-tone warble, not a series of blips.
- Two known approximations:

- The synth ignores velocity and has no volume controller, so the NES driver's
  envelopes become *articulation* -- a note is struck when the envelope rises and
  released when it decays past a threshold. Dynamics are therefore coarser than
  the NES's.
- Under sustained density the transmit queue drops note-ons rather than
  note-offs. Measured against all 31 replays that is about two lost notes per
  playthrough, which should be inaudible; a note-off is never dropped, which is
  what stops it turning into a drone.

Ordinary rooms being quiet is not a fault -- that is how Maniac Mansion has
always sounded, and the CD player that used to loop a theme over everything has
been removed on purpose.

## 8. The effect zones, fixed but not yet heard

Everything above was settled by ear. This was fixed afterwards, so it is the one
thing on the list a console has not judged. `04-sfx-zones.bin` against
`03-game-camsound.bin` is the A/B, and they differ in nothing else.

**What was wrong.** Program 10 has eight keymap zones and the note picks which
one, so an effect's pitch is really a sample selector -- and this port was
sending whatever pitch the APU period happened to map to. Two of the eight zones
are bad places to land:

| zone | notes | sample | bytes | | |
|---|---|---|---|---|---|
| 0 | 36-54 | 378 | 71 | one-shot | one unpitched sample for all nineteen notes |
| 1 | 55-75 | 401 | 23 | one-shot | click |
| 2 | 76-79 | 113 | **1440** | **looped** | **the piano** |
| 3 | 80-83 | 137 | 23 | one-shot | click |
| 4 | 84-89 | 133 | 11 | one-shot | tick |
| 5 | 90-91 | 115 | 248 | looped | |
| 6 | 92-95 | 379 | 11 | one-shot | unpitched tick |
| 7 | 96 | 116 | 248 | looped | half of this port's effect notes |

Zone 2 is the only sample in the patch that is both looped and long, so a note
there is a sustained pitched tone rather than a click -- which is the "long
piano key press" heard under the pickup sound. Four effects reached it (29, 31,
35 and 51, the pickup), 3.5% of effect notes over the whole suite. They are now
shifted four semitones onto zone 3's click.

Zone 0 is one unpitched sample for nineteen notes, and the five retail titles
that use this patch never go near it -- they keep effects to 55-96, median 84.
12.3% of this port's effect notes were down there. They now fold up an octave at
a time until they are in range, which is what the synth itself does with notes
outside 36-96.

**And the noise channel now stays on the drum kit.** Its notes were never
pitches: they are the sixteen kit slots of `NOISE_KIT`, chosen by measured
brightness for the sixteen NES noise periods. Sending them to program 10 read
those numbers against a different zone map entirely, and six of the sixteen
landed on that one unpitched low sample. A percussive stream belongs on the
percussion patch, and it saves two program changes an effect, which are audible
on this synth.

Measured over the 32 replays, effect notes reaching program 10 now land: 57.3%
zone 7, 31.8% zone 1, 10.1% zone 3, 0.8% zones 4 and 6 -- **nothing in zone 2,
nothing below 55.**

**Listen for:** the pickup sound (any Get), which is where the piano note was.
It should be a click. Then anything percussive -- footsteps, the doorbell, the
meltdown -- which is where the noise channel moved.

**If it is worse**, both halves are switches in `src/sound_programs.h`:
`LMSND_SFX_ZONES 0` puts the pitched channels back on whatever note the APU
asks for, and `LMSND_SFX_NOISE_KIT 0` sends the noise channel to the effects
preset again. Both need a `make clean` if set from the Makefile instead.
