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

It was ordered so each step gates the ones after it. As of the third console
session, **2026-08-20, one step is still open: number 6, the LOOPY CAM print.**
Everything above it has been heard on hardware and settled; those steps are kept
below as a record of what was asked and what came back, because a regression in
one of them would otherwise be hard to recognise for what it is.

| step | verdict |
|---|---|
| 1. does it play, does it drone | passed twice, and the peril-music drone is gone |
| 2. tempo | 66.5 s, exactly what the song data says |
| 3. drums | fine in the opening song |
| 4. triangle, 106 or 51 | **51** -- and neither is close to a NES triangle |
| 4b. effects | program 10 |
| 5. balance | fine |
| 6. LOOPY CAM print | **not tested yet** |

## The ROM for step 6

`02-game-tri51.bin` in `G:\LoopyManiac\hw-sound\`, with its byteswapped twin
beside it, **is** the shipping build: now that the triangle has moved to 51, a
fresh `make` off the current tree is byte-identical to it (md5 `05a68328...`).
So the cart from the last session is the right one and nothing needs reflashing.
`01-game.bin` is the superseded triangle-106 build.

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

The rough edge: program 10 is an eight-zone patch and **the note picks the
zone**. Its high notes are the clicks it was chosen for; its low notes are
pitched samples, which is why a low effect can still arrive as a piano note. The
commercial titles avoid this by keeping their effects at notes 55-96 and using
the patch as a sample selector rather than for pitch. This port plays whatever
pitch the APU period gives it. If a particular effect still sounds like a piano
note, that is where it comes from, and transposing effect notes up into the
click zones is the fix to try.

## 5. Balance -- fine

**Console verdict, 2026-08-20: the balance is fine as it stands**, drums against
melody, so `LMSND_VOL_MELODY` 100 and `LMSND_VOL_DRUMS` 60 are what ship. Below
is what the levers are, for the day something needs nudging.

There are two volume sliders and each has three settings, about four decibels
end to end, and channel 0 has no slider at all. So this is a nudge, not a mixer:
`LMSND_VOL_MELODY` and `LMSND_VOL_DRUMS` in `platform/lp_sound.c`, currently 100
and 60. If the balance is badly wrong, the lever that actually moves it is which
preset plays, not these.

## 6. The LOOPY CAM print -- THE ONE STEP STILL OPEN

Start some music, then print a sticker. Every other step on this list has now
been heard on hardware; this is the last one, and it costs a sticker.

`bios_print8bpp` does not return for several seconds and the interpreter does not
run while it works, so nothing would ever decide that a sounding note should
end -- but the ITU1 tick keeps going, which is why the cursor glided through the
print in hardware test 2. Left alone, whatever was sounding when the shutter was
pressed would hold as a chord for the length of the print. `LP_PrintSticker` now
brackets the print with `LP_SoundEnable(0)` and `(1)`.

**Expect:** music stops cleanly as the print starts, silence throughout, music
back afterwards.

**Report:** a held chord through the print (the bracket did not work), music that
does not come back, or music that comes back wrong.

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
