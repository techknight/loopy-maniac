# LoopyManiac: development notes

This was the README until November 2026, and it is kept whole: how the port
was built and verified, the replay suite, the sound work, and what the
emulator and the console found. The short version, for building and playing,
is the [README](../README.md). Some figures below are of their time; the
commit history has the dates.

A native SCUMM v1 interpreter for a 16 MHz SH-1 with no cache, no MMU, no
filesystem and no PCM audio path — playable with either the standard gamepad or
the Casio XN-110 mouse.

This is not a port of ScummVM. ScummVM's smallest useful subset is ~57k lines of
engine plus 100k+ lines of framework, and it assumes a host that can open files
and mix PCM. Instead the game logic is transcribed from ScummVM's NES-specific
code paths onto a thin Loopy backend, in the same spirit as GBAGI and
SNES-SuperMonkeyIsland. That is tractable because the genuinely NES-specific
logic in ScummVM is only ~3,600 lines and the v1/v2 virtual machine another
~4–5k.

Fidelity to the NES original is the default; every place the port deliberately
behaves differently is recorded in [NES-CHANGES.md](../NES-CHANGES.md). The sound
went as far as a desktop could take it and then to a console, and what that
settled is under [Listening to it](#listening-to-it).

Two things make the target unusually well suited to this game:

- **The video model matches almost exactly.** ScummVM renders Maniac Mansion NES
  at 256×240 into an 8-bit paletted framebuffer; the Loopy displays 256×240 8bpp
  with a 256-entry palette. No scaling, no letterboxing, no aspect correction.
- **Cartridge ROM is memory-mapped.** Every read-only resource is addressed in
  place at `0x0E000000`, so ScummVM's entire resource manager — load, decode,
  cache, expire — disappears, and with it most of the RAM a desktop SCUMM
  interpreter needs.

## Status

**Completable.** The console boots, runs the SCUMM interpreter, plays Maniac
Mansion's intro, title and character-select screens at 37-60 fps, and enters
the game proper -- three kids on the mansion path, with the sentence line,
twelve-verb grid and inventory all live. The game can be played from the title
screen to the credits: all four of the published per-kid walkthroughs are driven
end to end in the host harness, and all four of the game's endings are driven. The interpreter is verified opcode-for-opcode against ScummVM
running the same ROM for the whole of the deterministic prefix, and the renderer
pixel-for-pixel against a Python reference.

| Milestone | State |
|---|---|
| M0 — asset pipeline, boot, 240p video | done |
| M1 — opcode audit, host harness, VM core | done (107/107 handlers; trace-verified against ScummVM) |
| M2 — background renderer | done (all 54 rooms pixel-identical to the reference; dark rooms and the flashlight verified on screen) |
| M3 — actors, costumes, text | done (z-masking verified on hardware) |
| M4 — input, verbs, cursor, walkboxes | done (box routing and walk speed match ScummVM) |
| M5 — sound | done: music and all 61 effect streams, on four MIDI voices |
| M6 — performance | done: 10-11 fps -> 37-60 fps on hardware |
| M6 — save/load | done (see below) |
| M7 — completion pass | **done for coverage.** Thirty-two replays cover fifty-three of the fifty-four rooms and all four of the game's endings, end to end from the title screen. All four of GameFAQS user Geluf's walkthroughs are driven verbatim, and with them all four ways past the Purple Tentacle; every room a player can walk into has been walked into, and both the script that loses a kid and the one that loses the game are driven |

### Picking M7 up

Five checks, and all five pass at the time of writing. Run them before changing
anything, so a later failure means what you did rather than what you inherited:

```sh
make -f Makefile.host && ./scripts/check-gfx.sh   # 54/54 rooms identical
./mmhost build/mmres.bin --frames 9000 --sram build/sram.bin --savetest
./scripts/replay.sh                              # 32 replays, 768 checkpoints
./scripts/check-midi.sh                          # 139,740 note events, all paired
./scripts/regress.sh 40000                        # ~6 min: ScummVM runs live
```

**Every golden file was re-recorded when message paging landed**, and the four
digits `arcade.txt` and `room39.txt` assert changed with them. Nothing about
the game moved: a printed line is not one screenful of text but a sequence of
them, separated by control code 3, and showing them one at a time means a
speech takes longer to read than it used to. Everything waiting on
`o2_waitForMessage` therefore resumes a few frames later, `getRandomNr` lands
somewhere else in its sequence, and the arcade machine rolls a different one of
its four combinations. The evidence that this is drift rather than damage is
that all twenty-nine replays still run to their ends, including the four that
finish the game four different ways. `git diff f8dd5d6 -- test/golden` is the
whole of what moved.

**`replay.sh` takes about two seconds for the whole suite**, and an earlier
version of this paragraph claimed ten minutes. It does not: the long waits in
these files are jiffies of *game* time, and `mmhost` steps the VM with nothing
to render, at a few hundred thousand frames a second. Only `regress.sh` is slow
enough to be worth backgrounding, because ScummVM runs in real time. Do not
plan around the old number.

The waits are real in game time, though, and they are what the caps are sized
for. The Meteor Police take 18,000 jiffies to arrive and `win-bernard.txt`
spends every one of them waiting; `win-wendy.txt` then spends twice that
between a doorbell it cannot hurry and a publisher reading a manuscript. The
default frame cap went from 40,000 to 160,000 for that reason, and
`MM_REPLAY_MAX_STEPS` in `host/hp_replay.h` from 2,048 to 4,096.

**That step cap is now the nearest thing to a wall.** `gulp.txt` is 3,206 steps
and `win-syd.txt` 3,085, so a file that finishes the game with much prepended
to it will not fit. The next playthrough of that size should raise the cap
first rather than discover it at step 4,096.

`regress.sh` reports control flow diverging somewhere past opcode 1000, and the
*variables* bucket at 155. Both are expected and neither is a defect.

The opcode number is not the thing to check, because it moves -- 1010, 1030 and
1060 in three runs of the same build, since ScummVM is running in real time and
its own timing shifts. What to check is the **ScummVM side of the printed
divergence**: if its first differing line is `177 ... o5_getRandomNr`, that is
the documented ceiling described below and nothing is wrong. Ours carries on in
script 7, the input loop, because ScummVM got to script 177 a few frames
earlier or later than we did. A divergence anywhere *else*, or in a different
script, is a real one.

155 is the first tick of a timer variable, which the variable hash covers
because it hashes all 800 of them. The bucket that means the most, inventory
and room, matches over the whole run -- about 34,700 opcodes.

**Four replays were added in the most recent pass**, and the shortest way to
pick the state up is to read them in this order:

| file | what it is for |
|---|---|
| `arcade.txt` | the laboratory combination stops being 0000 |
| `tombstone.txt` | script 61 — losing a kid without losing the game |
| `room39.txt` | the arcade screen, and the fiftieth room |
| `gulp.txt` | the fourth ending: the meteor is eaten |

`arcade.txt` is the one to read first, because it is the only file here written
to check a claim in these notes rather than to cover a room. The claim was that
the laboratory's keypad is always 0000 because nothing writes VAR[59..62]. Script
102 writes it, to one of four numbers, whenever Dr Fred plays a repaired arcade
machine — so the shortcut every other replay takes to the endgame is one errand
away from being wrong. Fixing the machines needs the tools, the power off, and
a flashlight lit less than a second earlier, and then it needs nothing to visit
room 31 for the next two minutes, because room 31's entry code is `stopScript
101`. `test/inputs/README.md` has the whole of it under "The arcade machines,
and the end of 0000"; it is the best example in the project of a defect that is
neither in the engine nor in the game, but in a note nobody had run.

`tombstone.txt` fills the last obvious hole in
script coverage. `poolside.txt` loses the *game* -- script 62 -- and looked as
though it covered dying; it does not. Script 61 is what nine of Geluf's ten
ways to die actually reach, and nothing ran a line of it. Reaching it turned
out to be twenty steps: Wendy's publishing contract is made out to the meteor,
and showing that to the Green Tentacle rather than to the meteor is "You're on
IT'S side! GRRRR." She is stripped of everything she owns, struck out of the
New Kid menu, and given one of the three **tombstones** that have been standing
in the front yard at state 10 since the first frame of every replay here. The
game carries on: script 61 only ends it when the third one goes up.

`room39.txt` and `gulp.txt` are the two that had to fight the game's own
geometry, and both are written up in `test/inputs/README.md` at length because
the obstacles are reusable rather than incidental. The short forms: room 39
needs a quarter, and the quarter comes from **Open on the microwaved envelope**
(script 85) rather than from the coin boxes, which are a deadlock; and the
whole endgame is sealed — the dungeon's inner door disables the New Kid menu
via VAR[175], script 147 shuts *and locks* the garage gate, and room 51's only
other exit needs the rocket. `gulp.txt` gets the meteor out by launching the
rocket **empty**, which drops the ego in room 52, whose side of that same gate
script 147 never touched.

**`fourth-view.txt` is the newest replay, and it found the seventh engine
defect -- the largest one yet.** The file itself is the last telescope
setting: VAR[164] == 3 with the painting in room 9 pulled aside, which is
the eyepiece showing the wall safe's combination -- the four digits script 1
rolled at boot, on Mrs. Pelligrini's window next to her spider. Paying for
it takes the union of two trunks (the plant grown for room 28, the whole
telephone chain for the painting) plus two slot credits: dime 211 from Dr
Fred's own room, and one bank dime robbed during the doorbell the way
`hamster.txt` taught. Nobody is spent; Bernard fixes the phone from the
living room this file parks him in.

The defect is why the view showed a spider and no digits on the first
working run. The engine had a complete object-image pipeline -- a draw
queue, an RLE decoder, and a *composed* copy of the NES nametable that
every drawn object is patched into -- **and no code path that ever rendered
the composed copy.** The room renderer read the pristine table; nothing
swept intrinsic-state objects into the queue at room load (ScummVM's
`drawRoomObjects()`); the headless host never consumed the queue at all;
and a save's load cleared the queue after the room setup that should have
filled it. Four fixes, all small: the renderer now presents the composed
tables, `mm_setup_room_resource` queues every state-8 object behind the
same parent-chain test the hit test uses, the host consumes the queue once
per frame the way the cartridge does, and the load's clear moved above the
setup. **No object image had ever actually been drawn** -- every open door
and revealed object that looked right on screen was background art or a
costume, and no check could see the gap: `check-gfx.sh` compares
backgrounds, the state hashes cover variables and objects, the trace
compares instructions. The combination in room 34 is the one image in the
game with no background twin, and the two dimes that paid to look at it are
what finally made the gap visible. The fix also un-broke the other
direction: the front yard's three tombstone *covers* -- state 10 from boot,
"untouchable and not drawn" -- now actually draw, so the yard shows one
tombstone after one death instead of the whole family plot from frame one.
`test/inputs/README.md` has the file's own story under "The fourth view".

**`alarm.txt` came just before** and is the shortest way to lose the game:
the security keypad beside the steel door, used four times, which Geluf
lists among the ways to die and which turned out to be the strangest
machine in the mansion. Each use with the door shut -- and it shuts itself
behind you -- bumps VAR[192] and runs script 167, which rolls a fresh
random code into VAR[63..66] and puts the room 43 number pad on screen: a
security challenge nobody can pass, because the code was invented that
instant and shown to no one. Failing it is free; using the pad a fourth
time is script 62 -- the same all-actors-to-room-0, strip-every-owner
losing screen `poolside.txt` reaches by nuclear meltdown, by the only
other road that leads there. The whole file is 224 steps and loses the
game by frame 7,500. One engine-flavored find came with it: the room 11
face of the keypad, object 500, sits entirely inside the steel door's hit
rectangle and behind it in the object table, so it cannot be clicked at
all -- which is why the FAQ tells you to go *through* the door and hunt
"along the left side" for the room 13 twin.

**`steam.txt` and `hamster.txt` came just before**, and they drive
the two deaths whose setups nothing covered -- the only items left on the
ways-to-die list with new mechanism in them. `steam.txt` is
`mutant-plant.txt` to the kitchen re-entry and then the same oven
`microwave.txt` has been running for months, with the one difference that
kills: the jar was filled at the pool (VAR[166] == 2) rather than the
faucet (1), and object 85's Open, with that value and script 60 still
counting its cooling minute, is radioactive steam -- VAR[95] = 1, script
61, and Razor's tombstone in the front yard. `hamster.txt` found that the
hamster's Get is the meanest script in the game -- it forces VAR[106] to 0
before calling script 116, so Weird Ed's plans-window never applies to his
hamster and only his absence works. Its first version borrowed
`telescope.txt`'s escort window and lost the thief to it: without the
package handed over, the patrol is still on, and Ed's walk back from the
dungeon finds any kid it passes, including one standing politely in his
room. The version that works sacrifices nobody -- Razor waits out the
doorbell in room 21, robs the empty room while Ed answers it, hides again
while Ed carries his own package home (shutting his door behind him, which
is the third door this project has now watched him shut), microwaves the
hamster -- VAR[85] == 1 is the one value script 74 hands to script 17, the
swap to "exploded hamster" -- and gives it back. Object 87's Give tests
the recipient against actor 11 and answers with VAR[95] = 3 and script 61.
Both files end at a tombstone with two kids still alive, because one death
is not the game.

**`saveload.txt` came just before**, and it settles the last two rooms
on the map. Room 50 turned out to be the game's own save screen -- "Be sure
to hold the reset button down while turning off the power..." -- run by
script 163, which no script in the game starts. What starts it is a key:
Start posts **key 16** into script 4, the game's own dispatcher, and the
cartridge's Start button and the harness's new `start` replay step both do
exactly that -- write VAR[39], run the input script with click area 4. The
replay then drives the menu itself: Back to the Mansion, Save game, a pull
of the door mat, and Restore saved game, whose checkpoint can only match if
the load really put the mat back down, because object states are in the
state hash. That is a different claim from `--savetest`'s, which drives the
opcode cold; this is the screen, the menu objects and the script a player
actually saves through. Room 53 is the other one, and it closes the question
rather than the gap: an alternate title screen -- the logo over seven kid
portraits -- that nothing in the game loads. Fifty-three of fifty-four is
the ceiling.

Going through script 4 rather than around it matters, because the key path
has two guards the screen itself does not. VAR[175] set -- the endgame lock
-- answers "The Meteor has control, and he says, `No saved games!`", a
message that is in the shipped ROM precisely because this is the only path
that ever reached it. And the key is ignored outright unless VAR[21], the
cursor state, is 1 -- which script 164 sets when it builds the verb grid, so
the original never offered saving during the intro or out on the mansion
path, and `saveload.txt` has to walk through the gate before pressing
anything. ScummVM's own MANIAC NES binding, Alt-F5, does `runScript(163)`
directly and skips both checks; the first version of the cartridge's Start
button was transcribed from it before anyone read script 4. The cartridge
now behaves like the NES here rather than like ScummVM.

**`telescope.txt` came just before**, and it took the room count to
fifty-two: the two views the piggy bank pays for, rooms 35 and 54, through
the coin slot in room 28. It is `mutant-plant.txt`'s trunk with
`win-wendy.txt`'s package chain grafted on for the dimes, and it corrected
three things this documentation believed. Script 96's window -- the one the
notes said the dimes wanted -- holds VAR[106] at 1 for a measured **479
frames**, not long enough for four clicks with a walk in them; the window
that works is the hamster escort, with the dime kid stationed at the bank
before the hamster is touched. Script 151, Weird Ed's snack, opens the
kitchen's two hall doors for his entrance and **shuts them both on his way
out**, which nothing had ever met because every earlier replay left the
kitchen before his scene ended. And `mutant-plant.txt` has been quietly
losing Bernard to the dungeon mid-file since it was written -- Ed's snack
walk crosses the entry hall where that file leaves him standing at the
gargoyle -- and no checkpoint noticed, because actor rooms are not in the
state hash and that file never needs him again. A note nobody has run is a
hypothesis; so, it turns out, is a kid nobody has looked at.
`test/inputs/README.md` has the whole of it under "The telescope paid for".

**`talkshow.txt` came the pass before**, and it drives what this paragraph
used to call the cheapest real work left: script 124, the talk show, has a
second version. It branches on VAR[75], which only the Meteor Police radio
sets, and if the police have ever been called they walk into the meteor's
television interview and arrest it mid-answer. The file is `win-wendy.txt`
with `win-bernard.txt`'s call spliced into Bernard's last two walks — the
tube in passing through the living room, the radio and the call one door from
where the hamster leg already passes — so nothing before the first splice
moves, and the contract beats script 136's 18,000-jiffy fuse with half of it
to spare. What it found was a third appearance of the 28-versus-32-column
difference, and the first harmless one: the arrest scene's `panCameraTo 45`
tops out at 44 on a 32-column screen, and no byte patch is needed because
nothing in the game waits on that pan — the only thing that ever cared about
its final value is the replay asserting the arrest happened.
`test/inputs/README.md` has the whole of it under "The talk show has two
versions".

**To write another playthrough, start at "Building a whole playthrough" in
`test/inputs/README.md`.** It is the method the four `win-` files were built by,
a table of every reusable leg with the `log` line to splice it at, the portrait
coordinates and kid ids for choosing a party, and a catalogue of the ten things
that went wrong repeatedly -- each of which costs half an hour the first time
and is recognisable on sight afterwards. The rest of that file is the reference
the method assumes: the object dump, the room map, the rules about clicking, and
the list of rooms already reached.

Every engine defect found in M7 was found by playing or by reading the game's
own scripts, not by diffing: the trace comparison stops being able to say
anything after about a thousand opcodes, because that is where the game first
consults the random number generator and ScummVM seeds its own from the clock.
The sixth and most recent was found by following a published walkthrough to the
end, in a script nothing reaches without winning.

Three habits that this milestone kept rewarding, before the specifics:

- **Assert what the notes claim, not what you assume.** Three written-down
  facts turned out to be wrong this way -- the grating waiting on tools, VAR[105]
  meaning the monster had a friend, room 23 being free -- and each one failed
  the moment a replay asserted it. A note nobody has run is a hypothesis.
- **`--map` lists doors that exist, not doors that can be clicked.** Three
  different things break that: something standing in front (room 23), the door
  not yet revealed (room 15), a gate in another room (room 28). Run `--map` for
  the doors and `--objects` in the room for which of them answer.
- **Look at the screen.** Two of the six engine defects changed no state at
  all, so no hash, no trace and no replay could see them. `--screenshot` is
  cheap.
- **Play it the way the box tells you to.** The sixth defect was found by
  following a published walkthrough rather than by deciding a route, and it was
  in a script that only a completed game reaches. See below.

### Following the game's own walkthroughs

The chain the previous version of this section called "the next replay" is
driven, and it turned out to be the last third of two complete playthroughs
rather than one file of its own. `nes/walkthrough-faq.txt` is Geluf's FAQ, which
gives a route per kid to one of the game's endings, and `win-bernard.txt`
and `win-michael.txt` follow two of them verbatim from the title screen to the
credits.

That is a different kind of test from the thirteen before them. Those were
written by reading the bytecode and asking what had not been driven yet, which
finds mechanisms reliably and misses **order** entirely. A walkthrough written
by somebody playing on a television asks for things in a sequence no reading of
the scripts would have chosen, and every dead end in building these two was a
sequencing problem: Weird Ed locks the front door behind him when he answers his
own doorbell, so the kid holding his package has to already be inside; script 77
shuts the darkroom door itself before it will develop anything; taking the
hamster while Ed is watching does not pick it up, so the card key behind it
still has to be taken afterwards, in the twenty-five seconds his room is empty.

It also found the sixth engine defect, and this one ScummVM still has. Script
42 -- the Meteor Police answering the radio -- pans the camera in room 32 and
then waits for VAR[2] to reach 45, which a 256-pixel-wide view cannot produce in
a 480-pixel room. The loop's body is a `breakHere` and a jump back to it, so
nothing else in the game runs either. It is the same 28-versus-32-column
difference as the title sequence's hang, described under *Building* below, and
ScummVM patches script 120 for that one and not this one -- so the shortest of
the four endings hangs there upstream too. ScummVM did once have the general
fix, publishing VAR[2] two columns high while panning right; it is still in
`scumm.cpp` under `#if 0`, disabled because script 95 does `setCameraAt 16` and
then waits for VAR[2] to *equal* 16, and adding two makes the doorbell wait
forever instead. One threshold cannot be both raised and left alone, which is
why `SCRIPT_PATCHES` has two entries and the camera has none.

What the two files prove, which nothing before them could:

- **The 0000 keypad.** Script 46 is script 44 a third time, with the
  combination in VAR[59..62]. Those four are zero at boot, which is why 0000
  opens the laboratory, and the note here used to add that no script in the
  game ever writes them. That part was wrong, and it was wrong because of the
  search rather than the reading: `setVarRange` rendered as `VAR[59..62] =`,
  which does not contain `VAR[59]`, so the one opcode that sets the code was
  invisible to the only question anybody asks about a variable. Script 102
  rolls a new combination every time Dr Fred plays a repaired arcade machine.
  `test/inputs/README.md` records the correction under the dungeon's inner
  door; `disasm.py` now names each variable a range assigns.
- **Rooms 30 and 51**, the big laboratory and the meteor's room, by walking
  rather than by cutscene. With them the ego has stood in forty-five of the
  fifty-four rooms.
- **Both halves of `poolside.txt`'s trap.** Refilling the pool stops the
  meltdown, and it works because there is a second kid at the top of the ladder
  rather than the same kid running six rooms.
- **That the two endings are one variable apart.** Both files end on Turn Off
  applied to the same switch in room 51. Script 126 branches on VAR[162]: at 3,
  which is what the Meteor Police wrote on their way out, Dr Fred says "I did
  it!" and the game is won. At 0 he says "I can't disable it! The meteor must
  have control of the entire system!" -- and what that click actually bought was
  VAR[108], which is the thing object 45's Get tests before it will let go of
  the meteor so it can be driven into space.

Wendy's ending is driven too, and it is the one that goes somewhere the other
two never do. `win-wendy.txt` is `telephone.txt` with Wendy in Razor's place --
the substitution is mechanical, a different portrait and actor 6 instead of
actor 2 -- and then eight hundred steps of writing: the envelope out of the
oven, a race with Weird Ed for the stamps off his own commando package, the
manuscript from room 22, the typewriter, and the post. Then twenty thousand
frames of waiting while a publisher reads it, and a contract comes back that is
both the way past the Purple Tentacle and the end of the game. The meteor gives
up crime for a career as an author and is interviewed about it in room 42.

Two of its requirements are the kind nothing in the room they are enforced in
mentions. The typewriter will not address an envelope until the ego has watched
Mark Eteer's infomercial on the television three floors away -- script 112 is
the only instruction in the game that sets the bit it reads, and `upstairs.txt`
has been running that cutscene for years for a different reason. And posting a
letter is three clicks and then *leaving the room*: room 1's exit code is what
starts the postal service.

Syd/Razor's is the fourth and it is driven too. It reaches `win-michael.txt`'s
ending by a completely different road: `win-wendy.txt`'s post with a demo tape
where the manuscript goes -- the cassette from room 5, the recorder and the
piano in the music room, and the mondo stereo in the Green Tentacle's own room,
which is where he decides he could use somebody like you in his band. What that
buys is the fourth and last of the scripts that get a kid past the Purple
Tentacle.

There is exactly one variable in the way of the laboratory, VAR[151], and four
scripts that set it -- 157, 99, 119 and 115 -- one for each kid the game will
let you bring who is any use. Geluf's fifth walkthrough is Jeff's, and his own
note on it is that there is not one: Jeff and Dave are the two with no way past
that door at all. All four of the others are now replays, and between them they
are the closest thing this project has to an end-to-end acceptance test.

The last of them also cost the one lesson worth repeating about long replays.
Three separate timed scripts move the camera without being asked -- 101 to Dr
Fred's arcade machines, 142 to Edna's room for his telephone call, 87 to Weird
Ed's -- and script 101 calls `o2_cutscene` two instructions before it loads the
room, so a `wait iface` immediately in front of a click can be satisfied and
then overtaken. In a three-thousand-step file that collides. The failure reads
as "object 135 is not in room 18": a door that exists, in a room nobody asked to
be in. The fix is to move the leg, not to guard it harder.

Every room a player can walk into has now been walked into, and so have the
telescope's two paid views and the save screen. `MM_WATCH_VAR=4` over the
whole suite reports rooms 1 to 52 without a gap, plus 54 -- **fifty-three of
the fifty-four**, which is the map's own ceiling: room 53 is an alternate
title screen -- the logo over seven kid portraits -- that no script in the
game loads. It is data nothing can reach, not coverage anything is missing.

`room39.txt` took the most recent one, and it is the longest file here for a
reason worth knowing: the arcade repair adds about thirteen thousand frames
wherever it is put, and that is enough to push whatever follows it past Weird
Ed's doorbell, after which script 91 answers finding any kid with "Intruder,
halt!" and the dungeon. The first build of it was on `telephone.txt` and lost
Bernard to exactly that, two steps later, as "object 136 is not in room 4" -- a
telephone, in a room nobody asked to be in. The fix is not ordering. It is to
start from a trunk that has already handed Weird Ed his commando package, which
sets VAR[92] and calls off the patrol; `win-wendy.txt` does that and also
happens to be the only file that opens the envelope, which is where the quarter
comes from. The same leg is what rooms 35 and 54 want, because script 92 starts
script 96, and script 96 holding VAR[106] at 1 is the only window in which the
piggy bank will part with a dime. That paragraph also gives the loop for
re-measuring this rather than trusting it, which is worth doing, because the
count it replaced had been wrong in both directions: it claimed forty-seven and
listed 41 and 42 as unreached when the winning replays had been entering them
for some time.

The longest chain in the game is now driven end to end. `telephone.txt` carries
the envelope from the wall safe in room 9 back down to the microwave and cooks
it, which is **VAR[85] == 6** -- the one value script 58 does anything with, and
the thing `microwave.txt` has been four short of since it was written.

The telephone was the last thing that could not be reached at all. It cost one
engine defect -- the camera, recorded below -- and one thing the map had simply
never been read closely enough to know: the garage door tests a strength bit
that only the Hunk-O-Matic in room 25 sets, and the front yard's grating tests
the same bit. `front-yard.txt` had asserted that refusal since it was written
without anyone knowing what it was waiting for; `poolside.txt` is the same
click by a kid who has been to room 25, and it opens.

Under the grating is the valve for the swimming pool, and turning it is the
loudest thing anything in these replays does. Two cutscenes fire from the one
click -- Dr Fred in room 31, then the Purple Tentacle in the basement, neither
requested and neither anywhere near the ego -- and script 12 starts counting
7200 jiffies to script 62, the nuclear meltdown. That fuse is why the pool is
not simply another leg of `telephone.txt`: the microwave chain is an order of
magnitude longer than two minutes.

What does fit inside two minutes is the run the pool was hiding. Emptying it
uncovers the ladder to room 2, which has both the glowing key the dungeon's
padlocks want and the radio -- the same radio object 140 shows you from the
poolside and answers "I can't reach it." about, on screen exactly while the
water is in the way. Six rooms out through the pantry and back takes about
sixty seconds. Then `poolside.txt` loses the game on purpose, because the only way to
stop script 12 is to refill the pool and refilling it takes the ladder away
again. That is worth doing rather than stopping short: script 62 is 579 bytes
nothing else here runs a line of -- every actor into room 0, the whole 255-entry
object table stripped of owners, and room 47 with the losing screen.

The dark rooms are done and were the same story a second time. Script 55 runs
on entry to every indoor room and picks one of three values for VAR[12] -- 11
lit, 0 dark, 12 dark with a lit flashlight in the room -- and all three occur
in ordinary play: `dungeon.txt` had been crossing a pitch-black room 8 three
times per run since it was written. What was missing was the rendering. With
the lights off the original draws the room into the back buffer and clears the
front one, so a dark room is solid black rather than a dimmed picture, and
`drawFlashlight` is the only thing that ever brings any of it forward. This
engine painted the dimmed picture over the whole screen instead and never read
`flashlight_x_strips` at all, so the flashlight had no effect on anything. Both
halves are `apply_darkness` in `src/gfx.c` now, and the last three checkpoints
of `dungeon.txt` assert all three values in the room the flashlight was always
for.

Sound effects are done too, which takes the last item off the milestone list.
They are a different encoding from the music and a much cruder one to
translate: where the music driver hands over a note index, an effect hands over
four raw APU register bytes, so the period becomes a note through a build-time
table, the volume nibble becomes on-or-off, and the noise channel -- a third of
all the writes, and the whole of sixteen of the sixty-one effects -- becomes a
drum kit, because a wavetable synth has no noise voice at any price. Duty
cycle, the sweep unit and the envelope are simply gone. What survives is the
rhythm and the pitch, which is what a door slam or a doorbell mostly is.
`scripts/check-midi.sh` is new and is the automated half of this: it cannot say
a sound is right, but it says every note the driver starts is stopped and no
channel is ever allocated twice, which is the failure a second writer on the
same four voices actually produces.

Seven defects have been fixed this way now, and none of them were visible
from the trace: four were in code the intro never reaches, one ran on every
frame of every room without changing a single pixel, one changed every pixel
of three rooms without changing any state at all -- and the seventh, found
by the last replay of M7, was the renderer never reading the table object
images are composited into, so that in every room of every run no object
image had ever been drawn. That is the shape of what is left.
The remaining bugs are in the part of the game no replay has walked into yet,
and each new room tends to find one -- the camera turned up because room 16 is
the first 28-tile room any replay had to *do* anything in, seven replays after
the first one crossed a narrow room without noticing, and the sixth turned up
in room 32 because room 32 is only reached by winning.

The newest coverage found nothing wrong with the engine and two things wrong
with the map, both of the same shape: `--map` is derived from the bytecode, so
it lists doors that exist rather than doors that can be clicked. Room 12's door
to room 23 has no lock, no state test and no condition at all, and no replay
could open it, because the Green Tentacle stands in front of it -- the walk
never finishes, and the sentence waiting at the end of that walk never runs. No
message, no refusal, nothing to read. Room 27's door to room 15 is worse: it is
a child of the paint blotch, so until the blotch comes off the door is not in
the hit test at all and a click aimed at it answers as the blotch.

Neither is visible from a listing and both look exactly like a broken exit.
`security-wing.txt` asserts the failing case for room 23 and `tentacle.txt` the
working one; the paint remover is now picked up two hundred steps before it is
wanted, which is itself the sort of thing only a full playthrough finds.

The dark rooms are the warning about the other direction. Rooms 4, 5 and 8 were
rendering wrongly from the day the renderer was written, in replays that ran
every time, and no check could see it: the state hashes cover variables and
objects, `check-gfx.sh` renders rooms lit, and the trace compares instructions.
A defect that is only ever visible on screen needs someone to look at the
screen. `--screenshot` is cheap and worth spending on any room whose lighting,
masking or palette is not the ordinary case.

Reading the scripts is now the cheaper half. `tools/disasm.py --room <n>`
lists a whole room -- entry code, exit code and every object's verb scripts --
and it is how three of the five were found rather than stumbled on. Two were
latent: `o5_setObjectName` did not step over the
replacement name that follows it inline, so the first of the game's twenty-four
renames would have executed the text as bytecode, and `setOwnerOf` never
dropped an object out of the inventory, so anything used up or given away
stayed in the list for good. Both are now covered at run time as well, by the
last four steps of `dungeon.txt` -- which take four hundred steps and all three
kids to reach, because the first object the game renames is behind the puzzle
that opens the dungeon.

The third was found the same way and is the largest of them. `getActorFromPos`
compared the room pixels it is handed against the eight- and two-pixel units an
actor's position is stored in, so past the seventh strip it could never match:
no actor was ever under the cursor. Give is the only verb whose second half is
a person -- script 7 consults `o2_actorFromPos` for verb 3 and nothing else --
so giving anything to anybody had never worked, which is most of the middle of
this game. `tentacle.txt` is the regression test.

That one is also the place to look first if an actor is ever selectable when it
should not be, or the reverse. ScummVM stores a v1/v2 actor's position in
script units and `getPos()` scales it up, so the renderer and the hit test
apply the elevation on opposite sides of that scaling — the sprite is lifted
two pixels per unit and the selection box one. The asymmetry is upstream's and
is transcribed rather than repaired; `src/object.c` says why at the point where
it would be tempting to tidy. It is invisible today because every actor's
elevation is zero.

Two habits that paid for themselves repeatedly. **Read the ScummVM source for
the exact version and platform**, not the general case -- `Actor_v2` overrides
`adjustXYToBeInBox` completely, `o2_findObject` has a NES-only tail,
`getObjectXYPos` shifts x by three and y by *one*, and `setupRoomSubBlocks` has
a four-line NES branch that widens any room narrower than the screen; each of
those was a real bug here and each looked settled until the version-specific
branch turned up. The last of them is the clearest case of the whole pattern:
it is a *hack*, commented as one, that exists to keep `cameraMoved`'s two
clamps from contradicting each other. Skip it and the camera in a 28-tile room
lands on one bound, then the other, then the first again, forever. Nothing
looks wrong -- the visible strips are identical either way, which is why
`check-gfx.sh` passed throughout -- but VAR[2] is published from it once a
frame. Five scripts read it. Four compare it against a constant and come free
eventually, a frame late or not; script 14 compares it against its own value
from the previous frame, which is how the original waits for the view to stop
scrolling, and that one waits for good. Script 14 opens the garage door, the
garage holds the tools, and the tools are the only thing that fixes the
telephone -- so a variable nothing appeared to care about was the whole of the
last unreachable third of the map.

**When behaviour is wrong but the trace agrees, instrument state rather than
control flow**: `MM_TRACE_ACTOR` and `MM_WATCH_VAR` exist because "the same
instructions ran and the result differs" is the shape most of these bugs took.
`MM_WATCH_VAR` is also what identifies a script that is stuck rather than
merely slow -- the camera bug presented as a click with no message and no
effect, and `MM_WATCH_VAR=110` showing script 14 rewriting the same variable
every frame forever is what turned "the door does not open" into a defect with
an address.

### Verifying against upstream

Where this engine implements something ScummVM also implements, the constants
and the control flow are checked line by line against ScummVM's source rather
than reconstructed from behaviour. That is not pedantry — `VAR_CLICK_AREA`'s
five values are an interface to code inside the game, and three of ours were
wrong for months without any visible symptom, because the two that happened to
be right (scene and sentence) are the two the intro uses.

The comparison has a ceiling: scripts 177 and 178, the title screen's
background animations, reach `o5_getRandomNr` at about opcode 1010 and branch
on the answer. ScummVM seeds its RNG from the clock, so two *ScummVM* runs
diverge from each other there too. A full match of the deterministic prefix is
therefore the best result the tool can report, and that is what it reports.

`MM_TRACE_ACTOR=<n> ./scummvm ...` and the same on our side adds one actor's
position, facing, movement flags and walkbox to every trace line. The state
hashes leave actor positions out on purpose — they change every frame and would
make every trace differ — but "the same instructions ran and the actor ended up
somewhere else" is exactly what a walking bug looks like, and it is what
found `Actor_v2::adjustXYToBeInBox` being a *v2 override* rather than the
three-threshold search in the base `Actor`. The two pick different boxes, and
only the override's coarse metric — which divides y by four, because actor
coordinates are 8×2 pixel units — puts the kids where the original puts them.

`tools/disasm.py` lists bytecode with operands resolved. The opcode trace says
*which* instruction ran; this says what that instruction actually does, which
is what you need once the two traces agree and the game still misbehaves.

```sh
tools/disasm.py 7 [start] [limit]     # a global script
tools/disasm.py --room 3              # a room: entry, exit and every object
tools/disasm.py --object 452          # one object's verb scripts, room found
tools/disasm.py --map                 # every exit from every room
tools/disasm.py --grep "VAR[85] ="    # game-wide, every matching instruction
```

`--grep` disassembles all 200 scripts and 54 rooms and prints every line that
matches, which is how each of the last three defects was actually found. The
questions it answers are all the same shape and none of them can be answered
by reading one script: *who writes this variable, who calls this script, who
renames this object, what opens that door*. Match on the listing's own text —
`"VAR[85] ="` for a write, `setObjectName` for every rename in the game — and
it reports separately anywhere the listing could not get past, because a
search that silently covered less than the whole game would be worse than no
search at all.

`--map` is the one to run first. There is no table of exits anywhere in the
game — an exit is an `o2_loadRoomWithEgo` inside some object's verb script —
so the only way to know that the entry hall's middle door leads to room 8, or
that the front yard has a second way out through a grating, is to disassemble
everything and look. It prints the destination, the verb, and the object to
click, for all 54 rooms.

Object code lives inside the room resource, and the offsets the trace prints
for it are offsets into that resource — so `--room` is what makes a line like
`script 452 @ 0x0815` readable. Every offset in a listing is the one the trace
prints, which is one past the opcode byte, because the interpreter fetches the
opcode before recording where it was.

An opcode whose operand shape is not known stops the listing rather than
guessing: a wrong length would silently desynchronise everything after it, and
a listing that is confidently wrong is worse than one that stops. The shapes
are transcribed from the handlers in `src/vm/`, and the whole game — 200
scripts and 54 rooms — decodes without one.

That care about *stopping* loudly hid two ways of covering less than the whole
game quietly, and M7 found both of them the same way — by the game doing
something the listing could not explain. Both are fixed:

- **A range assignment named no variable.** `o5_setVarRange` rendered as
  `VAR[59..62] = 7 5 7 2`, and `"VAR[59..62]"` does not contain `"VAR[59]"`.
  So the only question anybody asks about a variable — who writes it — could
  not find the one opcode in the game that writes four at once, by `--grep` or
  by a plain `grep -rn` over `build/dis`. All five uses are four-digit keypad
  codes, and one of them is the laboratory door's, which this README recorded
  for months as a code no script ever sets. A range now prints one
  `VAR[n] = v` per variable.
- **The listing stopped at the first terminator.** A script can end in the
  middle of itself and carry on at a label below the `stopObjectCode`, and the
  walk was linear, so everything past that point simply never appeared — with
  no gap, no marker and no count to notice. Script 150 is 124 bytes and printed
  80 of them; the 44 it did not print are the half that turns the flashlight
  off, which is why a lit flashlight kept going out in room 15 for no reason
  the listing could show. The walk now resumes at branch destinations it has
  already been given, which is safe in the way running on blindly is not: a
  jump target is somewhere the game itself goes, so it is code by construction.

The general shape is worth more than either fix. Neither tool was ever wrong;
both were incomplete, and both reported success. **A search that returns
something reads as a search that worked**, and one hit for "who writes this
variable" should have been the suspicious answer rather than the convincing
one. When a listing and the running game disagree, suspect the listing's
coverage before its correctness — and `MM_WATCH_VAR` settles it in one line,
because it names the script and the offset that actually did the writing.

There is a corollary, and it cost a wrong entry in this README before it was
learned. **After repairing a search, re-run the conclusions drawn with the
broken one.** Geluf's FAQ lists four endings; this project spent a while
confident the fourth did not exist in the NES ROM, on the strength of a
`--grep` showing script 63 — the credits — with exactly three callers. There
are four. The fourth is in script 2, the sentence dispatcher, past a
`stopScript 0`, in precisely the kind of tail the old linear walk dropped. The
walk had already been fixed by then; the query was simply never asked again.
Feeding the meteor to the mutant plant is real, it is seven instructions, and
`test/inputs/README.md` has both the code and the reason it is still awkward to
drive under "What is left".

`MM_WATCH_VAR=27 ./mmhost ...` reports every write to one variable with the
script and offset responsible — the trace records that an instruction ran, not
what it wrote, and "who cleared this?" is the question that actually comes up.

### Saved games

The game saves and loads from its own scripts — Maniac Mansion's v1 save screen
offers Load and Save and no slot number — so the whole feature is one opcode,
`o4_saveLoadGame`, plus `src/saveload.c`.

Serialized state is 19,781 bytes: 800 variables, three 775-entry object tables,
25 actors, 80 script slots with their locals, the script-created verb table, the
sentence queue, the fifty-entry rename table `o5_setObjectName` writes, and the
box flags (the one thing in the game that writes room data, which is otherwise
read-only in cartridge ROM). Byte-RLE takes that to **1,321 bytes — 6.7%** —
against 7,930 available in one SRAM slot. Everything else the engine needs is
derived from the room number on load, because it lives in ROM.

Verified four ways in the host harness, all under ASan:

```sh
./mmhost build/mmres.bin --frames 9000 --sram build/sram.bin --savetest
```

- **Round trip.** Save, scribble over every restored field, load, compare the
  same FNV-1a state hash the opcode trace uses. Exact match. The rename table
  is compared separately, because the state hash cannot cover it: the ScummVM
  side of the opcode trace computes the same three hashes and knows nothing
  about that table, so including it would report a divergence that is only the
  instrumentation.
- **Cross-process.** `--saveonly` in one process, `--loadonly` in a second with
  a cold VM and zero frames run. Same hash — which is the "kill the emulator and
  relaunch" test with nothing left in RAM to cheat with.
- **Corruption.** Flip one payload byte; the CRC-16 refuses the save rather than
  loading a plausible-but-wrong state.
- **Through the game's own menu.** `test/inputs/saveload.txt` presses Start
  -- key 16 through script 4, the way the NES did -- clicks Save game on the
  room 50 screen, pulls up the door mat, and clicks Restore saved game:
  script 163 end to end, the path a player actually uses, with the rewind
  proven by the mat lying flat again in the state hash.

Saves are versioned and a mismatched version is refused, not guessed at.

## Controls

One controller port, two peripherals, no mode switch: gamepad and XN-110 mouse
drive the same cursor and the same clicks, and whichever moved last owns it.
The mouse is detected automatically, unplugging and swapping mid-game included.

| Gamepad | Action |
|---|---|
| D-pad | Move the cursor — a tap is exactly 1 px, a hold runs at 25 px/s and triples after one second |
| R + D-pad | 150 px/s from the first moment |
| A | Click |
| B | Skip a skippable cutscene |
| C | Cycle verbs — starts at Push, each press advances, wrapping; keeps the pointed-at object; New Kid stays click-only |
| D | Next inventory page (four items), wrapping |
| L + Left / L + Right | Quicksave / quickload |
| Start | The game's own pause and save menu |

| XN-110 mouse | Action |
|---|---|
| Move | Cursor. Raw deltas are halved; `MM_MOUSE_X_SIGN` / `MM_MOUSE_Y_SIGN` / `MM_MOUSE_DIV` override sign and scale at build time |
| Left button | Click — and in the top-right corner of the screen (16×8 px), the pause menu |
| Right button | Skip a skippable cutscene |

A mouse player has no pad — it is the same port — so everything is reachable by
pointer: the inventory scroll arrows are clickable, and the corner hotspot
opens the same menu Start would, which is also where saving lives. Only the
quicksave gestures stay pad-only.

While the LOOPY CAM's viewfinder is up (see below), the map changes: the
cursor aims the reticle, **R**/**L** zoom it (or click **ZOOM IN** /
**ZOOM OUT** where Turn On / Turn Off normally sit), **A** or a click in the
scene prints, **B** or a right click resumes the game. Everything else is
disconnected until the camera is put away. The on-screen instructions follow
the plugged-in device — the pad band lists the buttons and draws nothing
clickable, the mouse band names the two mouse buttons and keeps the ZOOM
labels clickable — and flip live if the device is swapped mid-viewfinder.

## Printing stickers

Jeff carries a **LOOPY CAM** — the one object in the game the NES ROM knows
nothing about, and the reason a Loopy port of an adventure game gets to use
the console's defining peripheral. USE it and the world freezes under a
viewfinder; frame anything on screen and print it to the sticker printer.
The engine answers READ with a different line depending on who is asking —
ask Michael, the college paper's ace photographer, for his review — and the
cam can be handed between kids with GIVE like any other object.

The print window is the BIOS's 256×241 dots through the standard **XS-11**
cassette (40×30 mm, the one this was tested against). The **XS-14** four-up
cassette prints the same window as four small stickers. The **XS-31** VHS
spine cassette is refused with a status message — its long format is
undocumented and untestable from here. No cassette at all is reported the
moment the viewfinder opens.

The whole path works in LoopyMSE 0.5.3, which hooks the BIOS print call and
writes `print_YYYYMMDD_*.png` beside the ROM (see the `[printer]` section of
`loopymse.ini`); `test/emu/loopy-cam.txt` is an autopilot route that proves
it end to end. On the desktop harness a print lands as `build/print-NNN.png`,
and two environment knobs stand in for hardware: `MM_PRINT_SEAL` overrides
the cassette answer (0 none, 3 VHS) and `MM_PRINT_STATUS` forces the BIOS
status code (say, 4 for a jam). `test/inputs/loopy-cam.txt` drives the item,
the viewfinder and a print in the replay suite.

And the camera is not only a toy: **it is Jeff's way past the Purple
Tentacle** — the door that Geluf's FAQ flatly says Jeff has no way through.
Photograph the monster, print (the sticker the route costs is a real one, on
real hardware), and give him his own portrait; vanity does the rest, with a
thought he will not finish having for another five years. The scene is
script 199, the first script the NES ROM never shipped: custom SCUMM
bytecode assembled by `tools/asm_script.py` from `gamescripts/199.txt` into
an empty slot of the archive's script directory — a pipeline any future
scene can reuse. `test/inputs/win-jeff.txt` finishes the game this way, and
it is the shortest win in the suite.

## Building

Requires an `sh-elf` GCC from the [Wonderful Toolchain](https://wonderful.asie.pl/)
(Linux, or WSL2 on Windows), plus `python3` and `dd`. A Dreamcast SH-4 toolchain
will *not* work — it is little-endian and rejects `-m1`.

```sh
./scripts/setup-toolchain.sh          # once
make NESROM="/path/to/Maniac Mansion (USA).unh"
```

Supply your own ROM: a **headerless 256 KB PRG** image. An iNES `.nes` file has
a 16-byte header that must be stripped. The build checks both MD5 and CRC32 and
stops if they do not match. See `NOTICE.md`.

Two bytes of the game's own script data are changed on the way into the archive,
and they are the only two. The NES draws rooms into 28 of the screen's 32 tile
columns and leaves a two-column border; this engine draws all 32, as ScummVM
does, so the camera cannot travel as far as the original's could. A script that
waits for VAR[2] to reach a column only the original's wider travel could
produce waits forever, and the wait loops are a `breakHere` and a jump back to
it with nothing else in the body, so nothing else in the game runs either.

Script 120 is the title sequence, and it is the one ScummVM knows about: it
patches the same byte in memory after loading. Script 42 is the Meteor Police
answering the radio, and ScummVM does *not* patch it, so the shortest of the
game's four endings hangs there upstream as well. Patching in memory is not
possible here, because resources are used in place in cartridge ROM, so both
happen at build time instead. `SCRIPT_PATCHES` in `tools/extract_nes.py` matches
eleven bytes of context around each and refuses to guess.

Both bytes are thresholds on VAR[2], the same camera variable script 14 waits on
in the garage, and all three are the 28-versus-32 column difference showing
through. The reason this is two targeted byte patches rather than a change to
the camera is in that file's comment: ScummVM's general fix -- publish VAR[2]
two columns high while panning right -- is still in `scumm.cpp` under `#if 0`,
disabled because script 95 does `setCameraAt 16` and then waits for VAR[2] to
*equal* 16, and adding two makes the doorbell wait forever instead. One
threshold cannot be both raised and left alone.

Two images are produced. `LoopyManiac.bin` is native big-endian — what LoopyMSE
and the Floopy Drive want. `LoopyManiac-little-endian.bin` (until November 2026
`LoopyManiac-byteswapped.bin`) is for MAME and some
flashers.

Useful build flags (`make clean` after changing any of them — make compares
timestamps, not flags):

| Flag | Effect |
|---|---|
| `TRACE=1` | Boot checkpoints via a scratch VDP register, which survives a hang |
| `PROFILE=1` | On-screen frame-time breakdown |
| `LP_BLIT_CPU=1` | Present with the CPU instead of the DMAC |
| `MOUSE_FORCE=1` | Skip mouse presence detection, for probing hardware |
| `SNDDEFS=...` | Override synth voice choices |
| `MOUSEDEFS=...` | Mouse axis signs and divisor — the defaults were confirmed against a real XN-110 (~145 counts/cm, ÷2 ≈ 70 px/cm); `MOUSEDEFS='-DMM_MOUSE_DIV=4'` for a gentler cursor |

`make mouseprobe` builds a separate 11 KB ROM (no NESROM needed) that measures
the XN-110 itself on real hardware — see "the whole mouse path" in the hardware
notes below.

## Tools

```sh
python3 tools/extract_nes.py <rom> --archive build/mmres.bin   # cartridge archive
python3 tools/extract_nes.py <rom> --dump build/dmp            # one file per resource
python3 tools/dump_rooms.py  <rom> build/rooms                 # render all 54 rooms to PNG
python3 tools/dump_rooms.py  --archive build/mmres.bin build/rooms   # same, from the archive
python3 tools/gen_tables.py  <extract_mm_nes.cpp> tools/nesrom_tables.py

python3 tools/export_room.py build/mmres.bin 50 --psd --out art/  # a room as a layered PSD
python3 tools/export_room.py build/mmres.bin 50 --out art/     # ...or as flat PNGs
python3 tools/import_room.py build/mmres.bin --art-dir art     # validate + preview edits
# ...then plain `make` splices art/ overrides in; see art/README.md

make -f Makefile.host                     # desktop build of the same src/
./scripts/check-gfx.sh                    # renderer vs the Python reference
./scripts/check-art.sh                    # art pipeline round-trips all 54 rooms
./scripts/check-midi.sh [name]            # note events stopped, and every sound audible
python3 tools/sound_census.py             # what each sound resource would play
python3 tools/queue_model.py build/midi   # what the 500 byte/s wire drops
./scripts/regress.sh [n]                  # VM vs ScummVM, opcode by opcode
./scripts/replay.sh [name]                # scripted playthroughs vs golden state
./mmhost build/mmres.bin --objects        # names, walk points and verb tables
python3 tools/disasm.py --room 3          # a room's scripts, operands resolved

make AUTOPILOT=test/emu/to-the-dungeon.txt   # a cartridge that plays itself
python3 tools/decode_serial.py cap_out.txt   # its debug channel, from LoopyMSE
python3 tools/compare_wire.py cap_out.txt build/midi/opening.txt  # MIDI as sent vs as meant
```

`--objects` also names each object's parent and the state that parent has to be
in. That one line answers the most common dead end in writing a replay: an
object listed in the room, listing the verb you are clicking, that answers "I
can't pick that up" anyway — because it is inside something closed, and the hit
test never reached it.

`replay.sh` runs the scripts in `test/inputs/` and compares the state hash at
each checkpoint against `test/golden/`. A replay drives the game through the
interface a player uses -- clicking verbs and objects, waiting for rooms to
load and actors to stop -- and asserts where it ends up, which is the only
evidence available past the point where the opcode trace stops being
comparable with ScummVM's. The language is documented at the top of
`host/hp_replay.c`; `test/inputs/README.md` explains what it is for and records
how the front-door puzzle was traced to two defects that between them left
every carried object in the game without working scripts.

`dungeon.txt` needs all three kids: Dave is thrown in the dungeon by Edna, and
getting him out means Bernard holding the entry hall's gargoyle down so Razor
can reach the basement, and Razor working the loose brick so the door will let
Dave through. Both of those are the same mechanism -- an object that holds a
door open only while the kid who touched it stays still -- and neither is any
use to the kid operating it, which is why one kid cannot escape alone.

It is also the lighting replay, which is not a coincidence: the whole escape
happens in the dark. Rooms 4 and 8 have no lights, so every one of those three
crossings is a black screen, and the flashlight it assembles from the batteries
in the refrigerator is what the last three checkpoints take back down there and
turn on. They assert the three values of VAR[12] that script 55 chooses
between -- 11, 0 and 12 -- and 12 is the only one that reaches the flashlight
path at all.

`tentacle.txt` is the only one whose puzzle is a person: the Green Tentacle on
the stairs wants feeding and then a drink, and both are `Give` -- the one verb
in the grid whose second half is an actor rather than an object. What feeding it
opens is a floor rather than a room. Room 23 comes free immediately, and it was
never locked -- the tentacle was standing in front of it. The stairs lead to
room 38, which has six doors, and 24, 27 and 15 are all off it and had never
been entered by anything. Room 15 needs the paint remover from the art studio,
because its door has been painted over; room 28 stays refused, because its hatch
wants a plant nobody has watered. The replay stops at room 19, because that is
where Edna went and she is at the top of the ladder before the kid is through
the door.

`security-wing.txt` is the plainest thing here and deliberately so: one kid, no
puzzles, no timing, two rooms nobody had opened because every route past them
was going somewhere else. If it ever fails, the cause is the door machinery or
the walk model rather than anything about those rooms.

`poolside.txt` is the opposite: it exists to make one click, and the click has
consequences the rest of the game cannot survive. It follows `telephone.txt` as
far as the Hunk-O-Matic, comes straight back down, opens the front yard's
grating -- which no replay had ever managed -- and turns the valve under it.
That empties the swimming pool, which uncovers a ladder into room 2 and starts a
two-minute countdown to a nuclear meltdown. It spends the two minutes fetching
the glowing key and the radio from the bottom of the pool, and then it does not
get out in time, which is the only replay here that ends with a losing screen
and the only one that runs script 62 at all.

`telephone.txt` is what goes past her, and at 1,221 steps it is three times the
length of anything else here. It is a single errand that crosses the whole map
and comes back: the door into room 19 is opened by putting Edna on the telephone
in room 5, the telephone is broken, the tools that fix it are locked in the
trunk of a car in the garage, the trunk wants a key that is two doors *past*
room 38, and the garage door itself will not open for a kid who has not lifted
weights. Three kids each do something only they can do -- Dave is spent on Edna,
only Bernard can fix electronics, and only whoever used the Hunk-O-Matic can
lift the door. It ends where it started, in the kitchen, having taken the
envelope out of the wall safe four rooms above and cooked it.

Three things in it are exercised nowhere else. **Verb 6, Fix, is not in the verb
grid at all**: the player builds "Use tools on phone" and object 152's own Use
script turns that into `doSentence 6 136 152`, a verb the interface cannot
express. **The keypad is a close-up room with its own input loop** -- script 44
loads room 43, starts script 7 inside it and reads four digits back out of
VAR[68] -- which both the telephone and the safe use, with the answer in
different variables; both numbers are chosen by a `getRandomNr` at boot and are
asserted at the top of the file rather than assumed at the keypad. And **the
phone is rung twice**, because opening the safe takes longer than one call
leaves. That works for the same reason the gargoyle and the loose brick do:
script 34 watches the actor who dialled rather than the current ego, so Bernard
holds the receiver through four rooms of somebody else's walking.

`microwave.txt` is the other side of the same coin: it spends a kid rather
than rescuing one. Edna guards the kitchen's far door, only one kid can ever
be caught, and so walking Dave into her is what opens the dining room and the
pantry for Razor. Fetching the glass jar, filling it at the faucet and running
the oven is then four sentences, two of which rename an object and one of
which is refused for a full minute afterwards because the script that cooks
it is still counting down. It stops with VAR[85] at four; `telephone.txt` is
what brings the other two.

`win-bernard.txt`, `win-michael.txt`, `win-wendy.txt` and `win-syd.txt` finish
the game, and they are the only four files here that follow a route somebody
else wrote -- Geluf's per-kid
walkthroughs in `nes/walkthrough-faq.txt`. Bernard's puts a vacuum tube in Dr
Fred's radio and calls the Meteor Police, who arrive five minutes later, check
that both laboratory doors are open, take the meteor away and drop a badge on
the dungeon floor. Michael's develops a roll of film in the darkroom in room
23, which buys Weird Ed as an ally, and Weird Ed is what stands between the
Purple Tentacle and the dungeon for a kid with no badge and no contract; the
meteor then leaves the planet in the boot of the Weird Edsel. Wendy's gets it a
publishing contract, and Syd's gets one for the Green Tentacle instead and
reaches the same car by a road that shares only its last two hundred steps. Between them they drive the last two real rooms on the map,
the dungeon's 0000 keypad, the inventory scroll arrow and the refill that stops
the meltdown -- and they found the camera wait in script 42, which is the one
defect in this list that ScummVM still has. Each is described at the top of its
own file and in `test/inputs/README.md` under "Following a walkthrough".

`mutant-plant.txt` is the shortest of the three files added with the
walkthroughs and the one that will be needed most: it grows the mutant plant in
room 27 and climbs the hatch above it into room 28, which was the last room on
the map nothing had ever entered. It is the prerequisite both remaining
walkthroughs share -- the telescope in there is where the wall safe's
combination is read -- and it costs one reordering of a prefix five other
replays copy, because the plant wants the can of Pepsi that every one of them
has been feeding to the Green Tentacle.

`check-midi.sh` replays everything with `--midilog` and checks what came out.
It cannot tell you a sound is right: the uPD937's instrument list is
undocumented, so the voices in `src/sound.c` are informed guesses and `SNDDEFS`
exists to change them. What it
can tell you is that every note the driver started was stopped and no channel
was ever allocated twice -- which is not a formality now that two independent
writers share the same four voices. A note-on the driver forgets is a drone
that lasts until something else happens to take the channel, and it is exactly
what an effect firing over a sustained music note produces if the bookkeeping
is wrong. Deleting one line of `sfx_write` makes it fail on eight replays.

Its blind spot is the note that is never sent, and that is not a hypothetical.
`tools/sound_census.py` is the answer to it and now runs alongside, from the
other end: it walks every sound resource in the archive through the same rules
`sfx_write` applies and fails if any of them would produce no note at all. No
replay, no emulator, no console -- an effect stream is static data. Restoring
the bug below makes it fail on eight resources by name.
`sfx_write` used to read the low nibble of an effect's first APU register as a
volume, when on the pulse and noise channels that is only what it means if the
constant-volume bit is set -- otherwise it is the envelope's period, and zero
there is the chip's fastest decay rather than silence. So every effect built out
of a short click was dropped before it reached the synth: doors opening and
closing, and the switch-and-lever sound, which is the most-used sound in the
game. Seven resources made no sound at all. Every check in the suite passed
throughout, because a note that is never sent breaks none of their rules; what
found it was somebody asking why opening a door was quiet. When something sounds
*absent* rather than wrong, suspect the gate that decides whether to emit.

What `check-midi.sh` cannot see is everything between the driver and the synth:
the 64-byte queue, running status, and a transmitter that clocks out one byte
every 2 ms. Those can damage a stream that was correct when it was emitted, and
a lost status byte does not lose one note -- it re-channels every note after it
until the next program change. `tools/compare_wire.py` closes that gap by
comparing the two ends against each other: LoopyMSE's `--verbose` log prints
every byte the SH-1 clocks out of SCI1 as `[Serial] port1 tx XX`, and a
`--midilog` from `mmhost` is what the driver asked for before any of that layer
exists.

```
python3 tools/compare_wire.py <dir>/cap_out.txt build/midi/opening.txt
```

Timestamps are thrown away -- the host log is stamped in sound frames and the
emulator has its own boot timing, so the two agree only on order, which is
precisely what the queue can damage. Drops are the one legitimate difference,
since both emitters bail when the queue is nearly full; a dropped note-on is
the driver working as designed, while a dropped note-off is a note that drones
and fails the check.

### Listening to it

The uPD937's output *is* capturable from a desktop, which an earlier version of
this file said it was not. The SDL2 beside LoopyMSE has the disk audio driver
compiled in, so `SDL_AUDIODRIVER=disk` with `SDL_DISKAUDIOFILE` writes the
mixer's exact pre-DAC output to a file -- no device, no resampler, nothing in
the way. `scripts/capture-audio.ps1` wraps it. The other side,
`scripts/capture-nes.ps1`, records the original from the NES ROM through
BizHawk's NesHawk core, which is what there is to compare against.
`ref/audio/README.md` says what has been recorded and what the first comparison
found.

The headline from that comparison is worth having here too. The intro music
lasts 66.54 s on the NES; the same song's stream in `build/mmres.bin` sums to
3989 frames, which is 66.48 s at 60 Hz. The data and the original agree to a
sixteenth of a second. Under LoopyMSE it takes 71.56 s -- and that is the
emulator running slow, not the port running slow, because while it plays the
cartridge's own serial report holds a steady 15-16 steps a second against its
ITU clock. **Do not judge tempo from an emulator recording.** The console's
clock is the one that was stopwatch-verified.

### What the console settled, and what only sounds wrong

Five console sessions in August 2026 answered everything a desktop could not,
and the ones worth carrying are here; the rest is in the commit history.

It plays with **nothing droning**, which matters more than it sounds: the driver
sends a note-off as a note-on with velocity zero, because that keeps MIDI
running status and costs two bytes instead of three, and the whole bandwidth
budget rests on the synth honouring it. It does. Ten minutes of attract with
nothing progressively garbling retired the SCI timing margin as a question, and
the intro **stopwatched at 66.5 s**, which is the tempo paragraph above
confirmed at the only end that counts. The drums, the melody-against-drums
balance, the camera's silence and the effects all came back approved.

Three of the four gaps a later audit found were the same shape as the gate
bug -- the driver reading one thing where the APU meant another -- and are fixed:
an effect's re-strike is now tested on the period it asked for rather than on
the note that came out, because two periods routinely map to one note and a
warble was arriving as a single held tone; out-of-range notes fold by octaves as
the synth itself does rather than clamping, which had piled a quarter of all
pitched effect notes onto one sample; and a note whose envelope is held at
constant volume now ends when the length counter says so instead of running
until the stream happens to rewrite the channel. The fourth, the noise
generator's short-mode bit, is deliberately left alone: at the periods this game
uses it is not brighter but *tonal* at the same brightness, and the kit slots
have never been measured for that.

Two things sound wrong to somebody who does not know the original, and are
faithful:

- **Some effects sustain on purpose.** Eight of them, the meltdown siren and
  the record players among them, write the triangle with its linear counter's
  halt bit set, which on the original means the note is never taken away.
  They are meant to hold, not to blip.
- **Ordinary rooms are quiet.** That is how Maniac Mansion has always sounded.
  The CD player that used to loop a character theme over everything is removed
  on purpose (see NES-CHANGES.md), and roughly 700,000 note events went with it.
  So are the crickets outdoors, which were not a grandfather clock, whatever
  earlier notes here said: sound 38 is script 57's chirp in the front yard and
  on the path, and the intro's sound 56 is the same data.

And two approximations that are known, measured and accepted:

- The synth ignores velocity and has no volume controller, so the NES driver's
  envelopes become *articulation*: a note is struck when the original's channel
  starts sounding, gets louder or changes pitch, and released when it falls
  silent. Dynamics are coarser than the NES's.
- The wire carries 500 bytes a second and the busiest second of the replay
  suite asks for about 156. What can fill the 64-byte queue is a burst -- a
  step's notes queued at once, or two or three steps' after a slow frame -- and
  then the queue drops note-ons, never note-offs, which is what stops a drop
  becoming a drone. `tools/queue_model.py` is that measurement and where
  `MIDI_ON_RESERVE` (12) comes from; with bursts modelled, the suite loses two
  note-ons in all. (Until 2026-11-22 the tool read each log stamp as a 60 Hz
  frame instead of an interpreter step and reported four times the demand --
  "529 bytes against 500" -- and lost notes that were its own.) Re-run it after
  anything that makes the driver emit more notes.

### The music player, read again (2026-11-22)

A pass prompted by loopy-shamus, whose console listening found two things --
notes a tick too long, and a repeated note fused into one held note -- asked
whether this player had either. The tempo was already right: the intro is
66.54 s on the NES, 66.48 s from the song data and 66.5 s on a console stopwatch,
and the frame counting is ScummVM's line for line. The rest was not, because
`src/sound.c` had reduced `Player_NES::playMusic`'s 28-case switch to a table of
"attack" and "release" and lost what the switch does besides:

- **The bass was an octave low.** Instrument 11, the triangle's -- 3,286 notes
  across the songs, almost every bass note in the game -- starts with command
  0x17, which adds twelve to the pitch. The table struck the unshifted pitch.
  The NES recording of Dave's theme (song 71) has about four times the energy
  at the shifted pitches as at the port's, which score below a control set half
  a semitone off. Commands 0x06 (+24, then 0x07 drops one octave back three
  frames later) and 0x04's chain into 0x17 shift too.
- **Repeated notes fused.** An attack on the note already sounding was skipped,
  and if that note was decaying, the decay went on and cut it short. The
  original re-attacks at full volume. Half the drum hits and a fifth of the
  second pulse channel's notes were never struck; song 75 played one of its 344
  drum hits.
- **Each instrument's own decay was ignored.** Instrument 0 is a pluck that is
  gone in seven frames (0x05, voldelta -15); the drums die by themselves (0x0D
  -22, 0x0E/0x10 -6); 0x09 fades slowly (-2). All were held until a release.
- **Low notes were clamped onto 36**, as the effects' were before the audit
  above: 99 triangle notes, which then merged with each other. The tables fold.

The player now runs every case of the switch and keeps the three APU counters
that decide when a channel stops sounding -- the length counter, the pulse and
noise envelope, the triangle's linear counter -- and strikes a note when the
channel is heard after a pitch write and was silent, moved note, or got louder.
Across the suite that is 162,644 note events, from 139,740. A scratch model of
both players over every song is what found it; nothing in the suite could,
since a note never struck breaks no rule `check_midi.py` knows. Heard on a
console the same day, with the effect audit below it, and approved: "that
sounds great".

### Choosing the voices

The uPD937's 110 presets are Casio's own, numbered 0 to 109, with no name table
in the ROM and no relationship to General MIDI. `src/sound_programs.h` is where
the four channels' presets live, and it is a header rather than a table in
`sound.c` so that changing one rebuilds a single object -- the Makefile compares
timestamps, so the older `SNDDEFS` route needs a `make clean` to take effect at
all.

Two of the three voices that shipped were wrong, and both were found by
measurement rather than by ear:

- The noise channel was on **program 118, which does not exist**. There is no
  bounds check in the synth: a program change of 110 or more runs its silencing
  loop and *then* fails the range test, so the channel goes quiet and keeps
  whatever preset it had. The drums had never been heard. The kit is program 39,
  identifiable as the only preset in the ROM with sixteen keymap zones where 70
  of the other 109 have five.
- `NOISE_KIT` in `tools/extract_nes.py` mapped the sixteen noise periods to
  General MIDI drum numbers, all of which fall between 36 and 46 -- four of this
  kit's sixteen zones. The whole noise channel was playing four low samples with
  no bright hits available at all.

`tools/audition_scan.py` records every preset from an audition sweep and
measures its harmonic shape -- the sweep is loopy-soundlib's audition ROM
(`tools/audition` there; it plays every preset in turn, and its drum-kit
sweep on B), captured through `scripts/capture-audio.ps1`; `tools/compare_audio.py` renders a passage and
compares its tonal balance against a recording of the NES playing the same
music. Together they took the intro's spectral distance from **0.0945 to
0.0130**, and its centre of energy from 217 Hz to 333 Hz against the original's
393 Hz.

One caveat is worth carrying. The intro is pulse music -- 274 of its 360 notes
are on channels 0 and 1 -- so it settles the pulse voice well and says nothing
about the triangle, where swapping the preset moved the spectrum by 0.0000.
Across the whole replay suite channel 2 carries more notes than either pulse
channel, so the triangle is the voice most worth listening to on a console --
and a console duly settled it, choosing preset 51 over 106 while reporting that
neither is close to a NES triangle. That is the honest ceiling here: the synth
is a sample player and has no filtered-down triangle wave to offer.

`dump_rooms.py` is the reference implementation of the graphics path -- a direct
transcription of `decodeNESGfx` and `drawStripNES`. Getting the format right
there, where a wrong tile is visible rather than merely wrong, is much cheaper
than getting it wrong behind a DMA blit on an SH-1. `src/gfx_nes.c` produces
identical output for all 54 rooms; `./scripts/check-gfx.sh` proves it, entirely
on the desktop.

## Notes for anyone doing this on a Loopy

### Playing it in the emulator

Two things can only be seen in LoopyMSE: the OAM cursor sprite, which `mmhost`
deliberately never composites, and anything else that depends on VDP
*semantics* rather than on a palette lookup. The replay suite proves neither.
Getting there is the problem -- the emulator has to be *played*, and playing it
by synthesising keystrokes does not work well enough to reach the mansion.

A held key only reaches the game on a fraction of the frames it covers, and the
fraction is not stable: 27-53% across runs on identical input. So a relative
cursor move cannot be calibrated, only clamped -- `LEFT:3000,UP:3000` parks the
cursor at exactly (0,0) because `mm_set_cursor` clamps, and that is a known
origin for one measured move. That is enough to pick a kid off the title
screen, which is how the A-button fix above was verified, and it is nowhere
near enough to pull up a door mat twenty steps into a route where every run
restarts from power-on.

The route through the mansion is already written down, though, in the same
replays the desktop suite runs, and those aim at objects by number rather than
at pixels by coordinate. So the cartridge can carry one:

```sh
make -f Makefile.host                             # the replay compiler
make AUTOPILOT=test/emu/to-the-dungeon.txt        # a cartridge that plays itself
```

`mmhost --emit-steps` compiles the script with `hp_replay.c`'s own parser into
a C table in cartridge ROM, and the same driver the suite runs steps through it
one step per frame. There is exactly one parser and one driver, so the
autopilot cannot drift from the replay it was cut from, and a mistyped step
fails the build rather than becoming a mystery in the emulator. What it leaves
untested is the pad decode and the cursor, and only those: everything past
`mm_handle_click()` is the code path a player's click takes.

Then watch it, which is the other half:

```sh
./scripts/capture.ps1 -EmuDir <dir> -Shots 60 -ShotIntervalMs 8000
python3 tools/decode_serial.py <dir>/cap_out.txt
```

LoopyMSE logs every byte clocked out of SCI0 as `[Serial] port0 tx 4C`, so the
whole of the cartridge's debug channel -- the boot report, the frame counter,
the `[debug]` script events, the replay's own narration -- is recoverable from
the emulator's stdout, which `capture.ps1` already redirects to `cap_out.txt`.
It is the only way to see what the cartridge thinks it is doing while it runs;
the alternative is reading screenshots.

The mouse plays in the emulator too: the LoopyMSE 0.5.3 fork at
github.com/techknight/LoopyMSE emulates the XN-110 natively (F2 plugs it
in, click captures, F1 restores the gamepad), with the register bits and
the scan-mode gating carried over from the hardware probe sessions -- the
delta counters only accumulate under mouse-only scan, so the
frozen-cursor bug that gating causes is catchable under emulation. The
fork's `--autodrive` flag additionally lets an `AUTOPILOT_MOUSE` cartridge
steer the emulated mouse itself (see `platform/lp_apmouse.c`). What
emulation still cannot prove is axis polarity and counts-per-cm: those
numbers are whatever the host mouse feeds it, which is why the calibration
phase needed real hardware. (The fork supersedes the Rupi-era
`emu/loopymse-mouse.patch`, retired 2026-08-17.)

Two things this measured that nothing else had. The frame numbers the autopilot
narrates matched the desktop harness's step for step through the whole route --
1386 for the first kid picked on both -- which said the cartridge and `mmhost`
were running the same game and not merely arriving at the same place. (A
historical measurement now: the autopilot runs in interpreter step-space, but
the cartridge deals `o2_delay` 60 jiffies a second across 35 steps where the
host deals 1 per step, so delay sections span fewer cartridge steps and the
narrated numbers no longer match the host's. The route still completes -- the
autopilot waits on state, not on frame numbers.) And the
frame rate is not the 37-60 fps the title screens gave: room 44 with three kids
on it runs at 30 fps and room 1 at 20, which is the costume renderer's cost and
had never been measured, because until there was a way to *play* the emulator
there was no way to be in those rooms.

### What playing it found

Five engine defects, every one invisible to every automated check this project
has, and every one found by *watching* rather than by asserting. Worth
recording together, because they share a blind spot: the replays check where
the game got to and the graphics check compares rooms with no actors or objects
in them, so nothing anywhere was looking at an actor on a background, or at a
line of text after the frame it appeared on. The puzzles all worked. It was
only ever the picture that was wrong, which is precisely what a state hash
cannot see.

- **Nobody's mouth moved.** `MM_ACTOR_TALK_START_FRAME` was defined and never
  once referenced, so every line in the game was delivered by an actor standing
  perfectly still. There is very little to the fix -- v1 and v2 have no talk
  *script*, so `runActorTalkScript` reduces to `startAnimActor` on chore 5 to
  start and chore 4 to stop, and the costume data does the rest, because chore
  5 *is* the mouth cycling and `mm_costume_increase_anim()` already loops
  whatever is selected. `mm_show_actor()` has always run the *stop* frame,
  which is the closed mouth, and that is what everyone wore. Six frames of
  animation, of which the only pixels that ever change are a 2x2 block: on NES
  the talking chore is the mouth alone, no gesturing.
- **Every actor in every narrow room stood sixteen pixels to the left of the
  world.** A room narrower than the screen is padded and centred, and
  `mm_draw_room()` offsets every strip it blits by `mm_gfx.start_strip` -- two,
  for the twenty-eight-strip rooms this game is mostly built from. Actor
  positions are in room space exactly as the scenery's are and were getting no
  such offset. Sixteen pixels is just over a kid's width, which is why it
  survived a full playthrough: on an open floor the actor is merely somewhere
  slightly different on a wide expanse of the same floor. It is unmistakable
  the moment an actor has to line up with something narrow and vertical, which
  is why the report that found it was about a ladder and a staircase.

  The engine already knew about that border at the other end of the same
  journey -- `mm_update_virtual_mouse()` takes it off every click, with a
  comment saying so, because the click path could not work at all without it.
  So a kid had to be clicked sixteen pixels to the right of where he was drawn,
  and the z-plane, which is indexed by screen strip, was occluding actors
  against the scenery two strips away from the scenery they were behind. All
  three were one missing term. The literal `2` that the compensating code used
  is now `mm_gfx.start_strip` everywhere, which is the same number by arithmetic
  and much harder to leave out of a fourth place.
- **Objects never changed when their state did.** An object is on screen if its
  intrinsic-state bit is set, and that bit is almost always set by
  `o2_setStateIntrinsicOn`, which is a *state* opcode and draws nothing: the
  drawing is meant to come from a sweep over every intrinsic-state object, which
  ScummVM runs every frame from `redrawBGAreas()`. This had that sweep at room
  load and nowhere else, and otherwise drew only what `o2_drawObject` explicitly
  asked for. So the door mat's lifted corner, the bushes pulled aside from the
  grate, and the Hunk-O-Matic's animation -- which is literally `setState` on,
  delay, `setState` off -- all did nothing, while the puzzles behind them worked
  perfectly: the key under the mat became takeable and stayed invisible. Because
  the room-load sweep *did* work, leaving the room and coming back showed the
  change, which is a good description of the bug: the picture was composed once,
  on entry, and everything that happened while the player stood there went
  unpainted. `mm_draw_room_objects()` now runs whenever the set changes -- a
  dirty flag rather than every frame, because a full sweep is a restore of the
  tile tables plus a decode of every object on screen, and that is most of a
  frame on an SH-1. The draw queue is gone; it was the wrong mechanism rather
  than an incomplete one.
- **The mansion had no address.** Control code 4 inserts a variable's value into
  a string, and it was being dropped: room 1's sign read " cemetery lane." with
  the house number missing. It is the only one of codes 4 to 7 this game uses --
  there is no verb, actor-name or string insertion anywhere in Maniac Mansion --
  and it appears exactly four times, all in that one sign, whose script rolls
  three random digits and derives the fourth as a checksum. Expanded at decode
  time, where ScummVM's `convertIntMessage` sits.
- **The wanted poster's telephone number flashed and vanished.** Control code 2
  is *keep text*: the message ends the instant it is laid out, with no reading
  pause, and stays on screen for the next print to continue. Script 53 needs
  that -- it prints `"If found, call {2}"` and then, with no `waitForMessage`
  between them, one of five numbers chosen by VAR[76] -- so the line the player
  reads is composed from two prints and only looks like one. Treating the code
  as an ordinary page break gave the first half its own timed page and then let
  the number arrive as a fresh message that overwrote it, five characters long
  and so held for the minimum. `mm.keep_text` is ScummVM's `_keepText`: the
  continuation is appended to the buffer rather than replacing it, the page is
  re-timed rather than reset, and the text band keeps drawing while no message
  is outstanding. A message that *ends* with a page break also no longer reports
  a page after it, which had been putting an empty band on screen for a second.

  This one moves state, and so moved the goldens:
 `VAR_HAVE_MSG` now clears
  immediately for a kept message instead of after a reading pause, which shifts
  every script waiting behind it. Eleven golden files and forty-three
  checkpoints changed; all twenty-nine replays still run to their ends, and the
  arcade machine's combination did not move this time.

And one report that turned out not to be a defect at all: **the room-entry
screen wipe**. There is no transition opcode anywhere in SCUMM v2 --
`_switchRoomEffect` is only ever written by v4-and-later opcodes, and ScummVM
plays this game with no room transition whatsoever -- so there was nothing to
have dropped. The wipe is the NES engine's VRAM budget showing through. Every
video update there goes through a sixteen-entry job queue drained one job per
frame, and callers enqueue a job and then block until it completes, so the
full-screen redraw a room change triggers walks the room two columns at a time,
waiting a frame for each: about a quarter of a second, over a screen blanked to
`$1D` first. The 6502 is quoted in `src/gfx.h`.

It is implemented, stall included -- the interpreter really does stop, because
on the original it really does -- and then switched **off**, behind `WIPE=1` on
either target. Faithful is not the same as wanted: it costs a quarter-second of
frozen game on every room change for something that tells the player nothing,
and it is not obvious that a port which is not otherwise pretending to be an
NES should pay it. Enabling it moves every checkpoint, and it also breaks the
replays in a subtler way worth knowing about -- `wait iface` was being
satisfied *during* a freeze, so the replay clicked into a stopped game and the
click was lost. `wait iface` now waits for the sweep too, under the same
`#ifdef`, which is enough to drive a wipe build end to end.

### The first hardware report, and what it found

The first extended session on a real Loopy after M7 reported five symptoms,
and four of them were engine defects that emulation had been hiding -- every
one reproducible off-hardware once it was known what to look for:

- **The copyright screen was cut off on the right and off-centre.** The
  title sequence animates four full text lines through `o2_verbOps`, and its
  longest string is 30 characters; `MM_VERB_NAME_MAX` was 16, so every line
  lost its right half. The truncation was pixel-identical in LoopyMSE and
  mmhost -- nobody had looked at that screen. 16 became 32, and the save
  format versioned to 5 because the verb table is serialized.
- **The cursor never appeared, so the kid-select screen was a dead end.**
  Three independent faults, and any one of them was sufficient: the glyph
  was staged from the *current* costume set's pattern table, but the boot
  script has already switched to set 1 by then and set 1's slot 0xFA is
  empty (ScummVM grabs the glyph once at reset, while set 0 is loaded); the
  glyph was written to tile VRAM offset 0, but OBJ tile fetches start after
  the BG tilemaps -- 0x4000 with BG_CTRL = 0 -- so the sprite read zeroed
  VRAM; and the 4bpp expansion wrote both pixel pairs of each half-row to
  the same word, always in the high byte. The cursor had never rendered
  anywhere: mmhost deliberately does not composite the OAM sprite, and in
  LoopyMSE nobody had reached the title screen and looked. `BG_CTRL`,
  `OBJ_CTRL`, `OBJ_SUBPAL` and `CHARBASE` are now all written explicitly in
  `LP_VideoInit` -- every one of them changes where or how the cursor tile
  is fetched, and inheriting the BIOS's values means rendering on one
  machine and not another.
- **A sparse band of slowly flashing pixels over the intro** -- on hardware
  only. The engine wrote OAM slot 0 and nothing else; LoopyMSE's reset
  parks all 128 slots off-screen, real hardware powers up with OAM holding
  DRAM garbage, which is 127 sprites of random tiles at random positions,
  blinking as the intro cycles the palette. `LP_VideoInit` now parks every
  slot before the display is enabled.
- **A couple of notes at the start of the intro, then no music.** Not a
  hardware difference at all, though only hardware got listened to:
  `o5_startMusic` recorded the number and never called the driver, so the
  thunder (startSound, which was wired) played and the theme never made a
  note on any platform. Wiring it exposed two more stubs with the same
  history: `o5_stopSound` silenced everything rather than the one resource
  (room 33's exit stops its two ambients, which would now have cut the
  theme), and `o5_stopMusic` silenced nothing. All three now follow
  Player_NES. With the wiring live, `check-midi.sh` went from 72,413 note
  events to 207,258 -- the theme playing in every replay -- with every note
  still paired. The cartridge was then deliberately silent for a while --
  `LP_AUDIO_DISABLED` in `platform/lp_sound.c` left SCI1 unconfigured so no
  MIDI reached the uPD937 -- and the sound pass has since deleted that
  define. The engine above it never changed: `src/sound.c` runs the game's
  music driver and its effect priorities either way, because scripts read
  that state back, which is why the desktop harness kept hearing every note
  throughout the silent period. The count has since come *down*, to 143,434
  (139,740 today: a drone fix removed twelve thousand, then an effect gate and
  a length counter that had been ignored added thirty-four, and leaving the
  crickets out took twenty-six),
  and that is the CD player leaving: what those extra hundred thousand notes
  mostly were is a character theme looping under every replay from the
  mansion gate onwards.
- **The Jaleco and LucasFilm logo screens do not appear before the intro.**
  Correct, and not fixable from here: on the NES those are drawn by the
  cartridge's native 6502 front-end before the SCUMM interpreter starts.
  They are not in the SCUMM data this port runs, and ScummVM starts at
  "Twenty years ago today..." exactly as this port does.

Retesting after those fixes found two more, both invisible to every desktop
check because both live below the engine:

- **The A, B, C and D buttons had never worked.** `LP_PadSample` composed
  the pad word as `row0 & 0xFF` -- but controller 1 is not one contiguous
  byte: detect/Start/L/R sit in bits 0-3 and A/D/C/B in bits **8-11** of
  the same register, which is why the d-pad and Start responded (their bits
  were right) while "move the cursor and press A" did nothing, on hardware
  and in LoopyMSE alike. The replays never noticed because the host injects
  clicks below this layer; Sopwith never had the bug because it used the
  homebrew template's `READ_GAMEPAD1_RAW` instead of hand-rolling the
  merge. The kid-select screen is now driven to a successful pick in the
  emulator -- cursor to a portrait, A, selection box appears, banner
  advances -- which is the first time this port has been *played* anywhere
  but through the host harness.
- **Black slabs behind five of the seven kid-select portraits** -- the
  "slight distortion" in the hardware report, and absolutely not authentic.
  Palette index 0 is not a colour on the Loopy: the bitmap layer skips
  zero-valued pixels and the backdrop shows through, so every 16x16 cell
  whose attribute picked background sub-palette 0 rendered BACKDROP_A --
  black -- where the desktop renderers, which read PALETTE[0] like any
  other slot, showed the room's blue. Every renderer this project compares
  against (mmhost, the Python reference, ScummVM's own code) has the
  desktop semantics, so `check-gfx` could never see it; only the VDP could.
  The NES has the same rule from the other side -- colour 0 of every
  background sub-palette mirrors one universal backdrop -- so the fix is
  one line in `LP_SetNESPalette`: keep BACKDROP_A equal to the room's
  background colour 0, updated with every palette load, flashes included.

One symptom outlived both passes -- present, in hindsight, through the whole
of development: **a one-frame row of six to twelve random-coloured dots,
somewhere on screen, every few seconds, forever** -- every room, every scene,
hardware only, at two loosely fixed heights (near the top, and about two
thirds down). The diagnosis (2026-08) is recorded in full because the obvious
suspect turned out to be innocent:

- The build had exactly one VDP write inside the blanking window: the page
  flip. Everything else landed during active display -- the cursor's OAM
  entry, re-stored at every interpreter step even while parked and
  stationary, and the 32 palette writes plus BACKDROP_A that went out with
  every rendered frame whether anything changed or not. LoopyMSE applies
  stores atomically between scanline renders and models no bus contention,
  so none of this could ever show under emulation, which is how it survived
  every desktop check and every emulator session.
- An instrumented LoopyMSE (it logs every OAM, palette or VDP-register
  write that lands on a visible scanline, with the scanline and the
  writer's PC; deployed as the everyday `Rupi.exe`, stock preserved as
  `Rupi-stock.exe`) attributed every such write to those two functions,
  clustered at the top and the bottom of the frame. The loop is
  vsync-paced, so iterations that run an interpreter step land their
  writes later than iterations that don't -- the two bands, explained
  before a single hardware experiment ran.
- Two cartridge builds, one variable apiece, then settled it: guarding the
  OAM store behind a dirty check changed nothing; adding the same guard to
  the palette upload killed the noise completely. **The palette burst was
  the whole glitch.** Palette RAM is fetched for every visible pixel, so a
  CPU store colliding with that fetch garbles whatever the beam is drawing
  right then; the cursor's OAM entry is fetched briefly once per line, and
  its unlocked 32-bit store -- the theorised prime suspect, complete with a
  comment asserting its safety -- produces nothing visible at all.
- The fix, all in `lp_video.c`: `LP_SetNESPalette` only stages colours into
  a shadow, skipping the frames where nothing changed (almost all of them),
  and `LP_Present` writes the registers immediately after `bios_vsync()`,
  under the interrupt mask so the 2 ms ITU1 tick cannot push the tail of
  the burst back into active display -- at the same flip that reveals the
  frame composed with those colours, so a room's new palette and its first
  frame land together. The cursor keeps its direct dirty-checked store:
  hardware showed it harmless, and routing it through the flip would have
  dropped the 100 Hz glide to the render rate. Flashed and confirmed gone.
- The instrumented emulator (`Rupi.exe`) served as a regression canary for
  a while afterward -- a `[VDPW]` line in `cap_out.txt` meant a mid-display
  VDP write had been reintroduced -- and was retired with the rest of the
  Rupi-era tooling when the project moved to the LoopyMSE 0.5.3 fork
  (2026-08-17). The same check can be re-instrumented in the fork if the
  question ever reopens.

**Worth verifying on hardware, after the M7 completion pass** -- the first
two entries change what the cartridge does, not just what the tests prove.
Both were signed off on a console on 2026-11-22, in the same session that
approved the speed-ups, the splash, the no-cassette message, Jeff's sticker
route, a cold-head print, the controls after a print, and the new music
player (e9f19c6). The others are settled or are standing advice, and stay
for what they record:

- **Object images now render.** The renderer presents the composed
  nametable, the room load sweeps intrinsic-state objects into the draw
  queue, and a save's load redraws them -- see "the seventh engine defect"
  above. On screen that means doors that visibly open, the microwave's
  contents, the tombstone covers, and the wall safe's combination through
  the telescope. Cheap spot-checks: the front yard at boot should show *no*
  tombstones; open the front door and it should *look* open; the fastest
  deep check is a save in room 1, a mat pull, and a restore -- the mat
  should visibly lie flat again. Watch frame time too (`PROFILE=1`): the
  sweep is per room change and the decodes are small, but "measure before
  trusting" is this project's own rule. **Confirmed on a console
  (2026-11-22).**
- **Start posts key 16 now** rather than running script 163 directly. The
  save screen should refuse to open during the intro and out on the mansion
  path (the verb grid is not up, VAR[21] is not 1), open normally indoors,
  and answer with "The Meteor has control..." during the endgame.
  **Confirmed on a console (2026-11-22).**
- **The two byte patches and everything else are unchanged**, so a full
  `regress.sh` against ScummVM still ends at the documented RNG ceiling --
  run it after any hardware-motivated change, not to confirm the hardware,
  but to confirm the fix did not move the VM.
- **The whole mouse path.** The XN-110 driver was written from
  documentation, then fixed and exercised against
  `emu/loopymse-mouse.patch`'s model of that documentation, and finally
  measured against a real XN-110 across two probe sessions (2026-08-12/13).
  Session 1 settled the register bits (LB bit 12 and RB bit 14 active-low;
  bits 13/15 and all of Y's high bits idle LOW) and uncovered the
  scan-mode interference recorded below -- which also ate its own motion
  phases, since the probe of that day re-armed GAMEPAD|MOUSE after the
  first phase. Session 2, with the probe running its motion phases
  mouse-only, measured the rest: **+X is right and +Y is up** (the
  compiled-in signs
  were correct), **~145 counts/cm**, reads clear the counter (a second
  back-to-back read is always +0), and an unread counter **wraps** rather
  than saturates. The play-test that followed passed clicks, cutscene
  skip and the corner menu, and found two defects, both fixed: the
  cursor was choppy (it moved once per 20-30 fps game frame; the input
  ISR now glides the sprite between frames at sample rate), and
  plugging, unplugging or powering on with the mouse fired phantom
  inputs (the pad image is noise while a mouse is on the port, and the
  old presence debounce kept latching it -- all input is now blanked
  until the presence bit has been stable for the full window). Both
  fixes held on hardware in the next two play-tests. The probe session,
  for re-running on a future mouse question:

  1. `make mouseprobe`, flash `mouseprobe.bin` under its own filename (so
     the cart keeps a separate save), plug in the mouse.
  2. Follow the six on-screen phases; each ends in a result card to
     photograph. The calibration phase asks for 10 cm strokes -- use a
     ruler or a mousepad edge.
  3. Power off, recover the `.sav`, and run
     `python3 tools/decode_probe.py probe.sav --cm 10`. It prints every
     measurement and the `MM_MOUSE_*` flags to build the game with; if
     they differ from the defaults, `make clean && make MOUSEDEFS=...`.
  4. Then play the game build with the mouse: cursor direction and speed,
     single clicks (a held button must not machine-gun), right-button
     cutscene skip (the emulator could never test this -- it needs a real
     in-game cutscene), the top-right corner opening the pause menu, and
     a mid-game swap from mouse to pad and back (the presence hysteresis
     is 80 ms).

- **The interpreter runs at the SCUMM v2 engine's own 15 steps a second;
  the renderer free-runs.** The main loop used to weld them 1:1, so game
  speed *was* the render rate. An accumulator over `LP_ClockMS` now owes
  the interpreter one step per 1/15th of real time (up to 3 per rendered
  frame; a longer stall forfeits the debt and reads as a beat), and
  `o2_delay`'s jiffies are dealt out in step-space at exactly 4 per step --
  the engine's own quantum -- so if the renderer ever starves the rate,
  scripted delays dilate in lockstep with walking and animation, as the
  original's single clock did. The 15 is *measured*, and the calibration
  saga that produced it is worth its scars: the benchmark walk (left side
  of room 1's gate view to the right) is ~27.5 actor-steps, a real NES
  covers it in 1.83 s, and 27.5/1.83 = 15.0 -- which is ScummVM's v2 loop
  quantum (one iteration per 4 jiffies) arrived at from a stopwatch. An
  earlier estimate of 35 came from trusting a "60 fps" emulator
  measurement that was really rendering ~27. The desktop harness keeps
  its one-step-per-frame timebase (the replay goldens never move), the
  serial report prints `fps` and `sps` (the latter should hold 15
  everywhere), and `MM_LOGIC_FPS` stays overridable with
  `make LOGICDEFS='-DMM_LOGIC_FPS=...'`. Also from the same change: the
  kid-select START answers within ~2 s at worst (script 1's own 120-jiffy
  prompt reprint delay -- authentic, as is B skipping the whole wait), and
  message/status timers count steps at the authentic 15 Hz.

- **The millisecond clock is corrected on real consoles, and the tick was
  never the length anyone thought.** The tick in `lp_clock.c` is computed
  from the template's `F_CPU = 16 MHz`; three stopwatch rounds against the
  NES-calibrated benchmark walk converged on the real rate being ~2.1x
  that -- no crystal-swap story fits, but a mis-assumed ITU prescaler on
  the 33.8688 MHz audio-crystal family does, and every emulator inherits
  the same assumption, which is how it survived. Two vsync-counting
  calibrations were tried first and both lied: ticks merge while blocked
  in the BIOS vblank wait (the compare flag is one bit), at a rate that
  made the fast clock coincidentally measure as correct. So the boot now
  probes the SCI transmit-empty flag instead -- real hardware raises TDRE
  in a character time, LoopyMSE's SCI reads return 0 forever (the same
  fact `serial.c` has always used to go blind) -- and applies a constant
  correction (`LP_CLOCK_REAL_HZ`, overridable) on consoles only. A
  `PROFILE=1` build draws the corrected clock on screen (`CLK`) so a
  stopwatch can measure any residual error to a fraction of a percent.
  Deliberately uncorrected: the raw tick and the ISR cadences hung off it
  (pad sampling, cursor glide feel) -- the hardware play-tests approved
  those as they actually behave.

Things that cost time here, recorded so they cost you less:

- **SCUMM data is little-endian; the SH-1 is big-endian and traps unaligned word
  loads.** A single `(uint16_t *)` cast over a resource pointer is a CPU address
  error, not merely wrong data. All resource reads go through the byte-wise
  `RES_LE16`/`RES_LE32` macros in `platform/lp_res.h`, and the fault vectors in
  `boot/fault.s` report the faulting PC instead of hanging silently.
- **`BM_SUBPAL` must be written explicitly.** It offsets every index the bitmap
  layer looks up, so leaving it at whatever the VDP powered up holding sends
  your palette slots somewhere else and you get a black screen.
- **`RGB555(r,g,b)` puts red in the high bits.** Packing blue there instead
  produces a picture that looks entirely plausible until you notice every blue
  is a red.
- **Do not enable the SCI receiver just to print debug output.** That means
  setting SCI0's interrupt priority, which lives in IPRD — and LoopyMSE's INTC
  implements only IPRC and asserts on everything else, so one read-modify-write
  of IPRD kills the emulator on your first debug message. `serial_begin_tx()`
  is transmit-only for this reason.
- **LoopyMSE's SCI register reads always return 0 — up to 0.3.** TDRE can
  never be observed there, and spinning on it costs ~30 ms per character,
  which during boot looks exactly like a hang. `serial_write()` gives up on
  TDRE once and then paces blind writes instead — the pacing is required,
  because writing a second byte while the first is still shifting trips an
  assert. LoopyMSE 0.5 implements TDRE, so under it the channel never goes
  blind and is paced by the real flag.
- **LoopyMSE 0.5 passes the SCI console probe but still reads ITU counters
  as 0**, and that combination froze the game solid at boot: TDRE rising made
  `LP_ClockCalibrate` pick the console clock, whose free-running `ITU_TCNT2`
  then never moved, so `LP_ClockMS()` stood still and the interpreter never
  accrued a step. Calibration is now two-stage — after TDRE, it starts ITU2
  and only trusts it once the counter has been seen to count; a counter that
  does not count is an emulator, which wants the interrupt-counted mode
  anyway. Symptom to remember it by: video init completes, the first frame
  appears, nothing ever animates.
- **Measure before optimising, even a well-reasoned plan.** The design here
  predicted the DMA blit would dominate the frame and that banded blitting
  would be the biggest win. It was wrong: at 10 fps the 61 KB blit was only
  ~8 ms of a 100 ms frame. The cost was the per-pixel inner loop and the fact
  that all code was being fetched over the cartridge bus. Replacing eight byte
  stores with two 32-bit stores, and moving four functions into `.ramtext`,
  took it to the 60 fps vsync ceiling -- and the dirty-rectangle machinery the
  plan called for turned out not to be needed at all.
- **Work RAM pays for every row change, and the emulator charges nothing for
  it.** LoopyAttorney measured the console (BENCH=mem, 2026-10-26): code in
  work RAM that touches work RAM runs at 6.65 cycles an instruction, against
  5.18 from the cartridge and 1.90 from the CPU's on-chip RAM. Two of its
  findings are used here. The cached room and z-plane are restored every
  frame by `LP_CopyRam` (`platform/lp_onchip.s`), which runs on-chip and
  moves twelve halfwords per row change: about 5.6 ms against 16.0 ms through
  `memcpy`, by its `tools/lp_cost.py`. And bitmap VRAM's fast memory mode
  (`0x0C05E000` bit 0, set in `LP_VideoScan` after every `bios_vdpMode`) takes
  the DMA blit from about 8.8 ms to about 6.9. Together they should take
  about 12 ms off the ~53 ms frame. The interpreter is capped at 15 steps a
  second, which rendering already beat, so this is headroom on busy screens,
  not faster play. `MM_HOT` (`.ramtext`) puts the drawing loops in work RAM,
  which by the same numbers could have been slower than the cartridge;
  `tools/mm_cost.py` (with `tools/lp_cost.py`, copied from LoopyAttorney)
  costed it on real frames and said otherwise, and b4069da moved the strip
  drawers on-chip besides: 27.5 ms to 19.1 a frame by the model, 64.7 to
  45.5 with the room redrawn. All three were approved on a console on
  2026-11-22; no frame time was taken there.
- **The BIOS accepts both controller scan bits at once, but the mouse does
  not work in that mode.** `bios_vdpMode(CONTROL_MODE_GAMEPAD |
  CONTROL_MODE_MOUSE, VIDEO_HEIGHT_240P)` yields `MODE: 001A` and the
  presence bit reads fine -- but measured on hardware (probe phase 6),
  most to all mouse motion is lost while the pad scan bit is also set:
  session 1 measured 0 counts against 2706 for the same motion under
  `MODE: 000A` (mouse alone), session 2 measured 995 against 2505 -- the
  loss varies but is never less than most of the motion. The pad registers
  also read noise whenever a mouse is on the port. So GAMEPAD|MOUSE is a
  *detection* mode only:
  `PollInput` demotes to mouse-only scan the moment a mouse reports
  present and re-arms the dual mode when it goes away, and the driver
  ignores the pad image entirely while a mouse is present. The emulator
  patch reproduces the gating, so a build that leaves both bits armed
  shows its frozen cursor under emulation too.

## Licence

GPL v2 or later — see `COPYING.md`. Attribution and the game-data policy are in
`NOTICE.md`.
