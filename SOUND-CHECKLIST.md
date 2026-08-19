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

It is ordered so each step gates the ones after it. If step 1 fails, nothing
below it means anything.

## The ROMs

In `G:\LoopyManiac\hw-sound\`, each with a byteswapped twin beside it:

| file | what it is |
|---|---|
| `01-game.bin` | what ships: pulse 76, triangle 106, drum kit 39 |
| `02-game-tri51.bin` | identical but triangle 51, for the A/B in step 4 |
| `03-audition-tri106.bin` | every piece of music replaced by song 71, triangle 106 |
| `04-audition-tri51.bin` | the same, triangle 51 |

The audition pair exists because song 71 spends 38% of its notes on the triangle
where the intro spends 3%, so it makes that one voice audible within seconds of
booting instead of needing the mansion path. They are ordinary game builds
otherwise -- the substitution happens inside `mm_sound_start`, so the driver, the
priorities and the effects are exactly as they ship.

## 1. Does it play, and does anything drone?

Boot `01-game.bin` and let the attract sequence run.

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

## 3. The drums, which have never been heard

This is the step most likely to turn something up, because until now the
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

## 4. The triangle: 106 or 51?

The one place the measurements disagreed, and the only question here that is
genuinely a matter of taste.

Across the whole replay suite the triangle channel carries more notes than
either pulse channel, so this voice matters more than any other. Rendering song
71 and comparing against the NES put preset **106** ahead on the fuller measure
(spectral distance 0.0680 against 51's 0.0761) while **51** matched the centre
of energy almost exactly (380 Hz against the original's 374) and is much the
more triangle-shaped preset on its own -- 63% of its harmonic energy is odd
where 106 has 49%, and a NES triangle is nearly all odd.

Boot `03-audition-tri106.bin`, listen to a minute of it, then boot
`04-audition-tri51.bin` and listen to the same minute.

**What a NES triangle sounds like:** soft, dark, hollow, sustained -- a flute or
a bass rather than a lead. It carries the bassline and the counter-melody.

**Report which one is closer.** If it is 51, change `LMSND_TRI_VOICE` in
`src/sound_programs.h`; the header already names it as the alternative.

## 5. Balance

With `01-game.bin`, are the drums too loud or too quiet against the melody?

There are two volume sliders and each has three settings, about four decibels
end to end, and channel 0 has no slider at all. So this is a nudge, not a mixer:
`LMSND_VOL_MELODY` and `LMSND_VOL_DRUMS` in `platform/lp_sound.c`, currently 100
and 60. If the balance is badly wrong, the lever that actually moves it is which
preset plays, not these.

## 6. The LOOPY CAM print

Start some music, then print a sticker.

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

Two known approximations, so they are not surprises:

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
