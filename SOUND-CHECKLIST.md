# Listening to it on the console

Everything about this port's sound that a desktop could settle was settled
before anyone switched a console on: the note events are a transcription of the
same driver ScummVM runs, `check-midi.sh` proves they are well formed,
`compare_wire.py` proves they reach the synth intact, the song data's own timing
agrees with a recording of the NES to a sixteenth of a second, and the presets
were chosen by rendering the music and comparing its spectrum against that
recording.

What none of that could do is say whether it sounds right. LoopyMSE's synth is a
reverse engineering with acknowledged guesswork, its timbres are known to differ
from hardware, and it runs the SH-1 about 7.5% slow, so it could not settle
tempo either. Hence this list.

**It is closed. Every question on it has been heard on a real console**, across
five sessions in August 2026, and this file is the record of what was asked and
what came back rather than a list of things to do.

## The verdicts

| | asked | answered |
|---|---|---|
| 1 | Does it play? Does anything drone? | Yes; no. Ten minutes of attract with nothing garbling, so the SCI margin is fine -- and **velocity-0 note-off is honoured**, which the whole 2-bytes-per-note bandwidth budget rests on |
| 2 | Is the tempo right? | **66.5 s** for the intro, against 66.48 s of song data and 66.54 s of NES recording. The clock and the tempo model are both right; LoopyMSE's 71.56 s was the emulator |
| 3 | The drums, never heard before | Fine in the opening song. Kit **39**, its sixteen zones ordered by measured brightness |
| 4 | Triangle 106 or 51? | **51** -- with the verdict that neither is close to a NES triangle, which is the honest ceiling of a Casio sample player |
| 4b | The effects preset | **10**, chosen over three alternatives including two much shorter releases |
| 5 | Balance | Fine as it stands: `LMSND_VOL_MELODY` 100, `LMSND_VOL_DRUMS` 60 |
| 6 | A sticker print with music playing | Music stops as the viewfinder opens, silence through the print, music back afterwards -- after the desktop found the bug this step was going to |
| 8 | The effect zones | Fine |
| 9 | The effect gate -- doors, switches, a third of every effect the game fires, all silent until someone asked why | "opening doors sounds great now", and the grandfather clock "nice and subtle" |

The voices those verdicts fixed are in `src/sound_programs.h`: **pulse 76,
triangle 51, noise 39, effects 10**, with the measurements that chose each of
them and the switches for changing one. All four were wrong before this pass --
the noise channel was on program 118, and the synth has 110 presets, which is
why the drums had never once been heard.

## The two bugs the console found, and the two the desktop found afterwards

Worth keeping because each was invisible to the checks that were supposed to
catch it.

- **Effects had no envelope at all** (console, session 1). Every blip was struck
  at full and held until its stream ended, and the pickup sound waits 126 frames
  -- "a pipe organ note". The driver had been dropping both fields the original
  uses: the pulse envelope in register 0, and the triangle's linear counter.
- **A tone that hung forever** after the peril theme stopped and the player
  switched kid (console, session 3). `run_command` chains, so a channel left
  mid-chain when the music stopped kept attacking by itself for the rest of the
  run. ScummVM's `playMusic` opens with a guard this port did not have.
  `check_midi.py` cannot see this: a note that simply never stops passes every
  rule it has.
- **The camera holds notes, and it is not the print that does it** (desktop).
  `mm_step_frame` returns the moment `mm_loopycam_active()` is true, so the
  sound driver stops when the viewfinder *opens*, and the synth does not stop
  with it. `mm_loopycam_enter`/`_exit` now release and restrike.
- **A release has to name the note** (desktop). `LP_SoundEnable(0)` sent
  note-off for note 0 on all four channels, and this synth matches note-off on
  the raw note number, so it silenced nothing at all.
- **A third of the game's effects never played** (desktop, prompted by someone
  asking why doors are quiet). The APU's register 0 holds a volume only when its
  constant-volume bit is set; with that bit clear the same nibble is the
  *envelope period*, and the envelope starts at full. The port read it as a
  volume either way, so every effect built out of a fast envelope -- a nibble of
  zero, which is the chip's shortest click -- was dropped before it reached the
  synth. See below.

## Not faults

Three things that are faithful rather than broken, so they are not worth
chasing:

- **The grandfather clock is silent while music is playing.** Sound 38 is a
  "slot 4" sound, and both this driver and ScummVM's return early from
  `startSound` when the music slot is busy. Whether you hear it depends on what
  else is going on, which is why it can be absent for one kid and present for
  the next.
- **Some ambience sustains on purpose.** The outdoor effect's triangle writes
  set the linear counter's halt bit, which on the original means the note is not
  taken away. It should be a continuous two-tone warble, not a series of blips.
- **Ordinary rooms are quiet.** That is how Maniac Mansion has always sounded;
  the CD player that used to loop a character theme over everything has been
  removed on purpose.

And two approximations that are known and accepted:

- The synth ignores velocity and has no volume controller, so the NES driver's
  envelopes become *articulation* -- a note is struck when the envelope rises
  and released when it decays past a threshold. Dynamics are coarser than the
  NES's.
- Under sustained density the transmit queue drops note-ons rather than
  note-offs: the music asks for up to 581 bytes a second against a 500 byte/s
  wire. Measured across all replays with `MIDI_ON_RESERVE` at 12, that is about
  two lost notes a playthrough and no lost note-offs, which is what stops a drop
  becoming a drone.

## If any of it ever needs re-opening

Build a cartridge with `make NESROM='<path to the NES ROM>'`; the byteswapped
twin is written beside it. Everything a listening test would want to vary is a
compile-time switch, and `src/sound_programs.h` documents each with the
measurement behind it:

| | |
|---|---|
| `LMSND_PULSE_VOICE` / `LMSND_TRI_VOICE` / `LMSND_NOISE_VOICE` / `LMSND_SFX_VOICE` | the four presets |
| `LMSND_SFX_ZONES` | keep effect notes off program 10's two bad zones |
| `LMSND_SFX_NOISE_KIT` | leave noise effects on the drum kit |
| `LMSND_VOL_MELODY` / `LMSND_VOL_DRUMS` (`platform/lp_sound.c`) | the two volume sliders, about 4 dB end to end |
| `LMSND_TEST_SONG` | play one song in place of all music -- 71 is the one that exercises the triangle |

Editing the header rebuilds only what includes it; the same names passed as
`SNDDEFS` need a `make clean`, because the Makefile compares timestamps rather
than flags.

A build goes where `make` puts it -- `LoopyManiac.bin` and its byteswapped twin
in the repo root -- and each one overwrites the last. Nothing is kept beside it
and nothing is copied elsewhere, because an older build is a `git checkout` and
a `make` away and this file says which commit is which: `15e7840` is the
triangle-51 build, `aa84423` adds the camera fix, `a95695f` adds the effect
zones, `0817f41` adds the effect gate, and triangle 106 is
`make clean && make SNDDEFS='-DLMSND_TRI_VOICE=106'`.

Two tools do the measuring, and both work entirely on the desktop:
`tools/audition_scan.py` records every preset from an audition sweep and
measures its harmonic shape, decay and brightness; `tools/compare_audio.py`
renders a passage and compares its tonal balance and its duration against a
recording of the NES playing the same music. `./mmhost build/mmres.bin
--playmusic <n> --midilog <file>` plays a single sound resource straight into
the driver, which is how every effect's note range was catalogued.

## 9. The effect gate

**Confirmed on the console, 2026-08-20**: doors sound right, and the grandfather
clock -- which had been one of the few effects that did play -- reads as subtle
rather than lost among the ones that had been missing.

This one was not on the list. It came from the question "why doesn't opening a
door produce any sound effect?", and the answer was not "it never did". An effect hands the driver four
raw APU registers, and register 0 of a pulse or noise channel means one of two
things depending on **bit 4, constant volume**: with it set the low nibble is a
literal volume, and zero there is silence; with it clear the same nibble is the
*envelope period*, the envelope starts at 15, and zero is the fastest decay the
chip has -- a click. This port tested the nibble and silenced the channel either
way.

Opening a door (sound 8) is two noise writes with register 0 = 0x00 and nothing
else, so it never made a sound. Nor did closing one (9), nor the switch-and-lever
sound (12), which is **the single most-used sound in the game**:

| sound | call sites | what it is |
|---|---|---|
| 12 | 35 | switches, levers, anything pushed or pulled |
| 9 | 19 | a door closing |
| 8 | 17 | a door opening |
| 28 | 2 | |
| 23, 24 | 1 each | |
| 52 | 0 | never called |

Seven sound resources made no sound at all and now do; eleven more gained notes
they had been losing partway through; none lost any. Playing every resource
through `--playmusic` and counting note-ons, the sweep goes from 5,467 to 5,640,
and the replay suite from 131,856 note events to 141,693.

`sfx_hold_frames` three lines below the gate had been reading the same nibble
correctly as a decay period the whole time, which is what made the
inconsistency findable from the code once the question was asked.

Worth keeping for the pattern: nothing in the suite could have caught this.
`check_midi.py` validates the notes that are sent, and a note never sent breaks
no rule; the replays passed, the wire matched, the goldens held. What found it
was somebody noticing that a door was quiet.
