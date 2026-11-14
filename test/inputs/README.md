# Scripted playthroughs

Each `.txt` here is a replay: a small program that drives the game through the
same interface a player uses and asserts where it ends up. The language is
documented at the top of `host/hp_replay.c`.

```sh
./scripts/replay.sh                       # run them all against test/golden
./scripts/check-midi.sh                   # the same runs, checked for stuck notes
./mmhost build/mmres.bin --frames 40000 \
    --replay test/inputs/opening.txt      # one, printing its checkpoints
```

These replays are also the only thing that exercises the sound driver, which is
worth knowing before deleting one: between them they start 46 of the game's 61
effect streams, and `check-midi.sh` is the check that the driver's note events
are well-formed. A replay that visits a new room usually plays a new sound as
a side effect of getting there.

A replay waits for *conditions* -- a room to load, an actor to stop, the
interface to come back -- rather than counting frames, so it survives changes
to walk speed and message timing. It clicks verbs and objects by identity
rather than by coordinate, for the same reason: the verb grid is built by
script 164 and the camera scrolls, so a pixel position is a fact about one
moment.

`--golden test/golden/<name>.txt` compares the state hash at each `hash`
checkpoint against a recorded one, and writes the file if it is missing. The
hash is the same FNV-1a over variables, object tables and inventory that the
opcode trace uses, so "the replay still finishes" and "it finishes in the same
state" are separate claims.

A replay may be up to 4096 steps, which `win-michael.txt` uses 1862 of. That
ceiling has been raised three times -- most recently when a replay stopped being
one puzzle and became a whole playthrough -- and `MM_REPLAY_MAX_STEPS` in
`host/hp_replay.h` is where to raise it again.

`test/emu/` holds replays meant for the cartridge rather than for this suite:
`make AUTOPILOT=<file>` compiles one into the ROM so that LoopyMSE can be
driven somewhere the emulator could not otherwise be got to. They are kept out
of this directory because `replay.sh` globs it, and an autopilot script is
normally a prefix of a replay that already runs here.

The frame cap moved with it. `replay.sh` and `check-midi.sh` default to 80,000
rather than 40,000, because the Meteor Police take 18,000 jiffies to arrive and
`win-bernard.txt` spends every one of them in a single `wait frames` -- which is
the only wait with no timeout, and the reason those three 5,000-frame waits
before `wait var 162 == 3` are written out longhand.

## What each one is for

Read this before writing a new one -- most of what a new replay needs already
exists in an old one, and the prefixes are long.

| File | Steps | What it is for |
|---|---|---|
| `opening.txt` | 32 | boot, kid select, the intro cutscene |
| `front-door.txt` | 88 | the key under the mat, Use on a door, the two defects behind it |
| `front-yard.txt` | 94 | four objects, four different refusals |
| `upstairs.txt` | 177 | seven carried objects, a re-entered room, a cutscene |
| `new-kid.txt` | 104 | switching ego, separate inventories, the camera following |
| `kitchen.txt` | 189 | Edna catching someone: the only room change no click causes |
| `living-room.txt` | 271 | the cassette puzzle, and three refusals that must stay refusals |
| `security-wing.txt` | 185 | rooms 18 and 22, and the tentacle blocking room 23 |
| `microwave.txt` | 307 | the pantry, the jar, VAR[85] to 4 |
| `tentacle.txt` | 491 | Give to a person; rooms 23, 24, 27, 15; the paint blotch |
| `dungeon.txt` | 457 | three kids, two held doors, and all three lighting states |
| `poolside.txt` | 748 | the grating, the pool, room 2 and its radio, losing the game |
| `telephone.txt` | 1221 | the whole map: verb 6, two keypads, room 9, VAR[85] to 6 |
| `win-bernard.txt` | 1418 | **finishes the game**: the radio, the Meteor Police, rooms 30 and 51 |
| `win-michael.txt` | 1862 | **finishes the game**: the darkroom, Weird Ed, the meteor in a car |
| `mutant-plant.txt` | 616 | the plant, the hatch and room 28: the last room on the map |
| `win-wendy.txt` | 2643 | **finishes the game**: the typewriter, the post, the meteor as an author |
| `win-syd.txt` | 3085 | **finishes the game**: the demo tape, and the Green Tentacle's band |
| `arcade.txt` | 1072 | the wires, the breakers, and the combination that stops being 0000 |
| `tombstone.txt` | 2016 | losing a kid without losing the game: script 61, and a tombstone |
| `room39.txt` | 2037 | the quarter, the arcade screen, and room 39 |
| `gulp.txt` | 3206 | **finishes the game** a fourth way: the meteor is eaten |
| `talkshow.txt` | 2751 | **finishes the game** with the ending crashed: the police arrest the meteor mid-interview |
| `telescope.txt` | 1195 | rooms 35 and 54: the piggy bank, the coin slot, and the two views it pays for |
| `saveload.txt` | 89 | room 50: the save screen through its own menu -- save, restore, and back |
| `steam.txt` | 450 | the pool-water jar in the oven: VAR[95] = 1, and Razor's tombstone |
| `hamster.txt` | 663 | the hamster microwaved and returned: VAR[95] = 3, and nobody sacrificed for it |
| `alarm.txt` | 224 | the security keypad used four times: script 62 by the only road that is not the meltdown |
| `fourth-view.txt` | 1409 | the wall safe's combination through the eyepiece, and the renderer defect it flushed out |
| `loopy-cam.txt` | 120 | the synthetic item: Jeff's camera seeded, read three ways, a sticker printed, given twice |
| `cam-sound.txt` | 66 | a print with the music playing: what the camera's modal pause does to the synth |
| `win-jeff.txt` | 1615 | **finishes the game** a fifth way past the tentacle: his own sticker, printed by the LOOPY CAM -- the shortest win in the suite |

`telephone.txt` is the trunk: `poolside.txt` is its first six hundred steps with
a different ending. That was assembled with a throwaway Python script rather
than by hand, and the one thing worth copying from it is that the splice point
was found by a string anchor with `assert s.count(anchor) == 1` around it. Two
edits went into the wrong copy of an identical block before that assertion
existed -- the intro and the mid-file walk to the front door are the same eight
lines, and `replace(..., 1)` silently took the first.

The four `win-` files are a different kind of thing from the eleven above them
and it is worth saying why. Everything else here was written by reading the
bytecode and asking what had not been driven yet, which reliably finds the
mechanism and reliably misses the *order*. These four follow Geluf's walkthroughs
in `nes/walkthrough-faq.txt` -- written by somebody playing the game on a
television -- and between them they ask for things in an order no reading of the
scripts would have chosen. That is where the engine defect they found was: the
Meteor Police answering the radio hangs on a camera wait that only a full
playthrough ever reaches. See "Following a walkthrough" below.

## Writing a new one

The loop is: find out what is in the room, aim at it by number, watch what the
game says.

```sh
# What is here, where an actor has to stand to use it, and which verbs it
# answers to -- plus the room's walkboxes.
./mmhost build/mmres.bin --frames 60000 --replay test/inputs/kitchen.txt --objects

# Probe interactively by appending steps to a scratch copy and reading `dump`.
cp test/inputs/kitchen.txt test/inputs/.probe.txt
./mmhost build/mmres.bin --frames 60000 --replay test/inputs/.probe.txt --screenshot build/x.png
```

`--objects` is the single most useful thing here. `obj 278` tells you nothing;
`"sign" verbs: 12@17` tells you to click Read. A verb the object does not list
will fall through to the stock "I can't..." responses in scripts 3 and 67.

`dump` prints the ego's inventory as well as the room and the cursor, and that
is a different question from what the interface shows: the NES draws four
items back to front, so a screenshot answers "what is on screen" where the
dump answers "what does this kid own", and an `item` step is aimed at the
second. In the NES original it also explained the entry nobody put there --
each kid started with a CD player in their pocket -- but this port removes that
item, so a kid's list holds only what the route put in it.

When even that does not explain a refusal, `tools/disasm.py --room <n>` lists
every object's scripts with operands resolved, and answers the question
`--objects` cannot: what the script tests before it agrees to do anything. The
radio tube in the living room is the example worth having in mind -- its Get
script is `isEqual VAR[0] 5`, so only Bernard can take it, and every other kid
gets "I don't know how this stuff works!" with nothing else to go on.

`tools/disasm.py --grep <text>` searches the whole game's bytecode. Almost
every question that comes up while writing a replay is one of *who writes this
variable*, *who calls this script* or *what opens that door*, and none of them
can be answered by reading one script. `--grep "VAR[105] ="` is what tells you
the stairs in room 13 are gated on something that starts at zero; `--grep
"o2_startScript            30"` is what tells you the phone in room 5 is the
only thing that dials.

`tools/disasm.py --map` prints every exit from every room with the verb and
object that takes it. Run it before deciding where a new replay should go:
an exit is an `o2_loadRoomWithEgo` buried in some object's verb script and
there is no table of them anywhere, so "which rooms are one door away from
here" is not a question the game will answer any other way. It is how the
grating in the front yard turned up -- a second way out of the starting area
that four replays had walked past.

What `--map` cannot tell you is whether a door is *reachable*, and the two are
different in three separate ways that have all now come up:

- **Something is standing in front of it.** Room 12's door to room 23 has no
  lock, no state test and no condition of any kind, and it was still unopenable
  for every replay written before `tentacle.txt` fed the tentacle -- because the
  tentacle stands in front of it, the walk never finishes, and a sentence at the
  end of an unfinished walk never runs. There is no message. From the outside it
  is indistinguishable from a door that does not work, and the only way to tell
  is to look at where the actor stopped. `security-wing.txt` records the failing
  version deliberately.
- **The door is not there yet.** Room 27's door to room 15 is a child of the
  paint blotch at state 8, so until the blotch is removed the door does not
  exist for the hit test and a click aimed at it lands on the blotch. `--map`
  lists the exit because the bytecode has it; `--objects` is what says why it
  cannot be clicked.
- **It is gated on something in another room.** Room 27's hatch tests VAR[174],
  which is the lovely plant in room 12. Its refusals -- "there's nothing to
  climb on", "it's not big enough to climb yet" -- name the missing thing but
  not where it is.

The general lesson: run `--map` to find the doors, then `--objects` in the room
to find out which of them can actually be clicked, and expect the answer to be
different.

Six rules that are not obvious and cost an afternoon each:

- **Hover before clicking.** The game hit-tests the cursor from the *previous*
  frame -- script 7 only issues a sentence when the object under the cursor
  changes -- so `point` and `click` must be separate steps. `point`, `item` and
  `move` only move; `verb` and `click` click.
- **Shut doors need `Open` first.** `Go To` on a closed door walks the actor to
  it and stops, with no message. It looks exactly like a broken exit.
- **An object off the side of the screen cannot be pointed at**, and `point`
  fails rather than guessing. Walk the ego over with `move`/`click` on the
  scene first; the camera follows. The failure says which of the two it is:
  "not in room 3" means the number is wrong, "off the side of the screen"
  means the walk is missing.
- **"I can't pick that up" usually means the hit test never reached the
  object.** State bit 2 is *untouchable* and `findObject` skips those
  entirely, so the click lands on whatever is behind -- which then answers for
  it. `--objects` prints the state, so state 10 or 11 on the thing you are
  aiming at is the explanation. When there is nothing behind it either, the
  click produces no object, no sentence and no message at all: the roll of
  film in the front yard is that case, and from the outside it is
  indistinguishable from a click that never landed.
- **An object with a parent is invisible to the hit test until the parent's
  state matches.** That is how the game hides what is inside a closed
  container, and `--objects` now names it: `in obj 77 (state 8)` under the
  cassette tape means open the cabinet door first. Nothing about the refusal
  says so otherwise -- the tape is listed in the room and lists Get.
- **A parent that hides something is often scenery in front of it, not a lid
  over it**, and then the reveal has two halves. The bushes in the front yard
  are the clearest case: the grating names them as its parent at state 8, so
  while they are plain scenery the grating cannot be clicked *and* a click
  aimed at it lands on the bushes instead. Pulling them sets their intrinsic
  bit, which reveals the grating, and their untouchable bit, which stops them
  intercepting. Either half alone leaves the grating unclickable.
- **An object's own children can cover the point `point` aims at.** `point`
  goes to the middle of the rectangle, and the trunk of the Weird Edsel has
  its sign and its bumper sticker drawn across exactly that band -- both are
  listed before it, so both win. The trunk in `telephone.txt` is a coordinate
  for that reason and nothing else, and one step later, once opening it has
  swapped those two children out for the tools, `point` works again.

To walk the ego across a room, click on floor rather than on scenery: a click
anywhere on an object is a `Go To` aimed at *that object's* walk point, and if
the ego is already standing there the walk finishes instantly and the camera
never moves. The couch in the living room is 96 pixels of exactly that trap;
the floor below it starts at screen y 136.

The shape that works, one hop per screenful, is

```
move 250,150      # low, to miss the scenery; 8,150 to go the other way
wait frames 4
click
wait walk 3
```

`wait still 3` in that last position does not work, and the way it fails is
silent: a step runs per frame, so it is asked one frame after the click,
before the actor has begun moving, and an actor that has not started is
indistinguishable from one that has finished. `wait walk` waits to see the
actor move before it starts waiting for it to stop, gives up looking after 45
frames -- a walk to where the ego already stands really does finish without a
step -- and then lets the camera catch up before returning. A replay whose
ego "does not move" is almost always `wait still` in this position rather
than a bad target.

`front-door.txt`, `upstairs.txt`, `new-kid.txt` and `kitchen.txt` still spell
this out by hand, with explicit frame counts, because they were written before
`wait walk` existed and their recorded hashes are tied to the exact timing --
every one of the 800 variables is in the hash, including the timers, so a walk
that finishes forty frames earlier changes it without anything behaving
differently. That is worth knowing before editing a replay: the `expect` lines
are the contract, and a checkpoint that moves because you retimed a wait has
to be re-recorded rather than chased.

Verb ids, as script 164 installs them:

| | | | |
|---|---|---|---|
| 1 Open | 2 Close | 3 Give | 4 Turn On |
| 5 Turn Off | 7 New Kid | 9 Push | 10 Pull |
| 11 Use | 12 Read | 13 Go To | 14 Get |

20, 21 and 22 are the three kid names, which only exist while the New Kid menu
is up. Actors: 3 Dave, 5 Bernard, 2 Razor for the party these replays choose.

## Why these exist

`scripts/regress.sh` compares us against ScummVM opcode for opcode, but only
for about a thousand opcodes: the title screen's background animation scripts
reach `o5_getRandomNr` there, and ScummVM seeds its RNG from the clock, so two
*ScummVM* runs diverge from each other at the same instruction. Everything
after that -- which is to say the whole game -- needs evidence of a different
kind.

## How the front door was opened

Worth recording, because two engine defects hid behind one symptom and the
symptom looked like neither of them. The door reported "The door is locked" to
Open and did nothing at all for Use, and the key made no difference.

"Use" was not failing to dispatch -- there was nothing to dispatch. Script 4
special-cases verb 11 at offset 0x0195, reads a preposition from the object via
`o2_getObjPreposition`, and then correctly *withholds* the sentence until a
second object arrives. `runObjectScript` was never reached because no complete
sentence existed.

The second object could never arrive, for two separate reasons:

1. `o2_findObject` did not consult the inventory. On NES it answers with the
   carried item under the cursor when the room has nothing there, and script 7
   polls it every frame to build the sentence -- so that is the *only* route by
   which an inventory object joins one. Without it "Use key in front door"
   cannot be expressed at all.
2. `mm_inventory_address` was a stub returning NULL, so every script belonging
   to a carried object died silently in `get_script_base_address`. ScummVM
   copies an object's code block into an `rtInventory` resource on pickup;
   there is nothing to copy here because the source is in cartridge ROM, so the
   address is recorded at pickup instead. `getOBCDOffs` also returns zero for a
   carried object, which `mm_get_obcd_offset` now matches.

Both were general defects, not door-specific: between them, no carried object
in the game had working scripts.

## What the walkthrough exercises

`upstairs.txt` was written for coverage rather than for progress through the
puzzles, and each beat is there for a reason:

- **Doors that have to be opened.** `Go To` on a shut door walks the actor to
  it and stops; the room only changes after `Open`. Both orders are in the
  script because only one of them works.
- **Seven carried objects.** The NES interface shows four, in two columns of
  two, drawn back to front and truncated to thirteen characters -- so this is
  what makes the second row, the scroll arrow and the truncation real rather
  than theoretical.
- **Re-entering a room.** Coming back to the landing checks that object state
  and the inventory survive a room change in both directions.
- **An object script that only prints.** Reading the broken record answers
  "It says: 'Loom soundtrack album'", which is the shortest possible proof that
  a room object's script reaches the charset.
- **A cutscene.** Turning on the television hands control to script 112, which
  runs Mark Eteer's infomercial as actor 17 in room 40 and then returns. That
  is the whole cutscene path in one click: interface off, room swap, a
  different actor talking, and `o2_endCutscene` putting the player back.

`new-kid.txt` is the densest of the five. "New Kid" replaces the verb grid with
the three names -- they are ordinary verbs with ids 20, 21 and 22, which is why
script 4 tests for exactly those numbers at 0x0171, 0x017D and 0x0189. Choosing
one writes `VAR_EGO`, and then the *camera follows the new ego*, and that is
what changes the room: the kid left standing on the mansion path is still
there, so control moves to room 44 with no script ever calling `loadRoom`. It
is the same `setCameraFollows` path that strands the engine in room 0 when it
is missing, exercised from the other direction. It also separates the
inventories -- Dave carries the front-door key, Bernard does not, and the
interface has to show the ego's list.

Actor 3 is Dave, not Bernard. The intro's "BERNARD! Don't be a tuna head!" is
actor 3 talking *to* Bernard, who is actor 5. Worth knowing before writing an
`expect owner` line.

`front-yard.txt` is four objects and four different refusals, in the one room
every other replay crosses without stopping. The mailbox opens the ordinary
way, the bushes reveal the grating by hiding themselves, the grating is locked
and stays locked, and the roll of film says nothing whatsoever. The four are
worth having side by side because from the player's chair three of them look
the same.

`dungeon.txt` is the longest and the only one that needs all three kids. Two
of the game's mechanisms are built identically -- an object that holds a door
open only while the kid who touched it stays put -- and neither is any use to
the kid operating it:

- **The gargoyle**, object 351 in the entry hall. Push or Pull runs script
  149, which sets object 69's intrinsic bit, then reads the pusher's own x and
  y and loops until either changes, at which point it shuts the door again.
  Door 69 says "There's no handle here!" to Open and has no other way through,
  so the handleless door in the hall is opened by standing still somewhere
  else in the room.
- **The loose brick**, object 453 in the dungeon. Push writes the pusher into
  VAR[214] and runs script 137: open doors 159 and 155, delay 180 jiffies,
  then script 56 shuts them. Door 159's Go To compares `VAR[0]` against
  `VAR[214]` and, if they match, has the kid let go of the brick instead of
  leaving. So the brick opens the way out for everyone except whoever pushed
  it.

It is also the lighting replay, and the two go together better than they look.
Rooms 4 and 8 are dark, so the entire escape happens on a black screen -- three
crossings of room 8 with nothing visible but whoever is walking. The batteries
in the refrigerator at the end are the flashlight, and the last three
checkpoints carry it back down to the basement and assert all three values of
VAR[12] in the room the flashlight was always for. Nothing had ever produced
the third one, 12, which is the only value that reaches the flashlight path.

Switching the ego does not move the kid left holding either one, which is the
whole trick and the reason this needs three: Bernard holds the gargoyle so
Razor can reach the basement, and Razor works the brick so Dave can leave.
Edna only catches in the kitchen once -- script 38 moves her upstairs to
room 38 afterwards, where she goes on catching people, as `tentacle.txt`
discovers -- so the other two walk in through the front door, and every door
on the way is already open because Dave opened it.

The two timed windows have plenty of slack. Padding every 30-frame wait in
the replay to 75, which adds about 90 frames inside each window, still gets
everyone through; the replay is not balanced on the edge of the timer.

It ends back in the kitchen, because that is the payoff: Edna is in room 38
now, so the far end of the room is walkable for the first time, and the
refrigerator she shut on her way out has the old batteries in it. Using them
on the flashlight and turning it on runs script 82, whose entire effect is one
`o5_setObjectName` -- no message, no state change, no sound. `expect name 84
lit flashlight` is the only way to see that it worked, and it is the run-time
check that the opcode consumes its own inline text and puts the new name
somewhere the interface will find it. The same sentence also consumes the
batteries, so `expect owner 133 0` is the check that an object handed to
nobody actually leaves the inventory.

`tentacle.txt` is the only replay whose puzzle is a *person*. The Green
Tentacle wants feeding and then a drink, both delivered with Give -- and Give
is the one verb in the grid whose second half is an actor rather than an
object. Script 7 calls `o2_actorFromPos` for verb 3 alone, and only once a
first object has been chosen, so nothing else in these replays goes anywhere
near that path. Nothing could, either, until the actor hit test was fixed: it
compared room pixels against the eight- and two-pixel units an actor's
position is stored in, which cannot match for any actor past the seventh
strip, so Give had never once found a person to give anything to. The two
`point actor 14` steps here are the regression test for that.

It also ends by walking into a wall on purpose, which is described below.

`microwave.txt` picks up where `dungeon.txt` leaves the world and spends a kid
to get there: Dave walks into Edna so that Razor can use the far end of the
kitchen, because the door to the dining room and the pantry is the one she
stands in front of. That is a legitimate move rather than a shortcut -- there
is no other way past her, and only one kid can ever be caught.

What it exercises that nothing else does:

- **VAR[85], which counts what has been put in rather than what is drawn
  inside.** The microwave is full of objects from the first frame and still
  refuses to run, because none of them have been *put* there. Its Open script
  makes a child touchable only if that child's intrinsic bit is already set,
  which is a different gate from the parent rule and easy to mistake for it.
- **A carried object used on a room object, twice, with different outcomes.**
  Jar on faucet fills it; jar on microwave loads it. Both are the same
  sentence shape and neither has anything in common with the other's script.
- **A refusal that gates on a script still running.** For the minute after
  the oven stops, script 60 is still counting down its `delay 3600`, and
  object 83 answers Get with "Ouch! It's still too hot!" instead of the
  pickup. Everything else in these replays gates on a state bit.
- **A coordinate click, deliberately.** Once the jar is inside, the centre of
  the microwave hit-tests as the jar -- object 83 is in the same rectangle,
  touchable, and earlier in the table -- so `point 85` aims at the right place
  and reaches the wrong object. The one `move 128,76` in that file is the
  exception the "click by identity" rule earns.

`telephone.txt` is the longest thing here by a factor of three and the only one
that crosses the whole map, twice. It is described at the top of the file; what
it covers that nothing else does is:

- **A verb the interface cannot express.** Fix is verb 6 and script 164 never
  installs it. "Use tools on phone" reaches it because object 152's Use script
  issues `doSentence 6 136 152` itself.
- **Script 44, twice.** The keypad is a close-up room with its own input loop
  -- `loadRoom 43`, `startScript 7` inside it, then four reads of VAR[68] --
  and its buttons answer verb 255, the default entry, which nothing else here
  touches. The phone and the wall safe in room 9 are its two callers, and both
  are driven, because they differ in which four variables hold the answer.
- **Two numbers rolled at boot.** Script 1 picks the phone number into
  VAR[51..54] and the safe combination into VAR[55..58], writing a different
  constant from a different branch per outcome. Both are asserted at the top of
  the file rather than at the keypad, so a change to seeding fails where it can
  be read.
- **Three kids each doing something only they can do**, which is one more than
  `dungeon.txt` needs: Dave is spent on Edna, Bernard is the only one in the
  party the phone's Fix script accepts, and Razor is the one who does the
  lifting -- literally, because the garage door tests a strength bit that only
  the Hunk-O-Matic in room 25 sets.
- **The camera settling.** Script 14, which raises the garage door, waits for
  two consecutive frames of the same VAR[2] before it animates. That is what
  turned up the camera oscillating forever in any room narrower than the
  screen; see the engine notes in `docs/notes.md`.
- **The telephone twice.** Opening the safe takes longer than one call leaves,
  so Bernard rings her again while Razor carries the envelope down. It works
  because script 34 watches the *dialler* rather than the ego, so Bernard can
  stand at the receiver through four rooms of somebody else's walking -- and it
  is the third mechanism in this game built that way, after the gargoyle and
  the loose brick.
- **VAR[85] == 6.** The envelope and a jar of water in the oven together, which
  is the only value script 58 does anything with, and three `setObjectName`
  calls out of one sentence.

`microwave.txt` fills the oven to 4 and stops there, because the missing 2 is
object 222 and object 222 is behind the whole telephone chain. Between them the
two files describe one puzzle. Worth knowing before editing either: they run
the same kitchen from different world states, so a fix to one is not
automatically a fix to the other.

`poolside.txt` answers the question `front-yard.txt` has been asking since it
was written. The grating there is rusted shut and no amount of clicking opens
it; what it wants is the strength bit from the Hunk-O-Matic, which is on Edna's
floor, past the Green Tentacle. So this file is `telephone.txt` as far as the
weights and then straight back down and out of the front door -- and the same
click that fails in `front-yard.txt` succeeds.

Under the grating is room 29 and the valve for the swimming pool, and turning
it is the single loudest action in any of these replays. Two cutscenes fire
from that one click, neither requested: script 47 takes the camera to room 31
for Dr Fred, and twenty seconds later script 48 takes it to the basement for the
Purple Tentacle. And script 12 starts counting: 7200 jiffies later, script 62
puts every actor in room 0 and takes every object away from everyone.

Emptying the pool uncovers the ladder to room 2, and room 2 has the glowing key
-- which is what the dungeon's two padlocks want -- and the radio. That fits
inside the fuse with about a minute to spare, so the file spends it: six rooms
out through the pantry on the silver key, down the ladder, and take both.

The radio is the easiest thing down there to walk past, because the game has
already shown it to you. Object 140 in the yard is the same radio seen from the
poolside: it lists no verb but the default one, answers "I can't reach it.", and
is a child of the pool at state 0 -- so it is on screen exactly while the water
is in the way, and gone once the water is. What replaces it is object 142 at the
bottom, which has Open, Turn On, Turn Off and Get. Two objects for one radio,
each visible in the state the other is not, is the same trick as the two
ladders: object 285 exists to say "It's full of water!" and 172 exists to be
climbed. Room 2 also has batteries, a pool chair and a red button, none of which
anything here touches.

Then it loses the game on purpose, which is the other reason it exists. Script
12 cannot be stopped without refilling the pool, and refilling the pool takes
the ladder away again -- so there is no version of this that ends tidily. Script
62 is 579 bytes that nothing else here runs a line of: every actor into room 0,
the whole 255-entry object table stripped of owners, and room 47 with the losing
screen. `expect owner 141 0` at the end is the glowing key being taken back.

That fuse is also why this is a separate file rather than four more legs of
`telephone.txt`. Draining the pool puts two minutes on everything after it, and
the microwave chain is an order of magnitude longer.

`security-wing.txt` is the cheapest coverage left in the game and the only one
here written for rooms rather than for a puzzle: 18 and 22 are behind ordinary
doors off the hallway past the steel security door, one screen apart, with
nothing guarding either. No replay had opened them because every route through
room 13 was on its way somewhere else -- both `tentacle.txt` and
`telephone.txt` cross it and turn right. This turns left. It ends by walking
into the tentacle's room and asserting the block, which is the finding
described under `--map` above.

`living-room.txt` is the first one to carry a puzzle rather than a tour, and
each step of it fails in a different way if the engine is wrong. The tape is
behind a loose panel in a dark room two doors from where it is used: turn on
the lamp, open the panel, take the tape, carry it back, use it on the player,
turn the player on. Three of its beats are refusals that have to *stay*
refusals -- the tape in the cabinet cannot be taken because it is untouchable,
the tape in the player cannot be taken back while it is playing, and the sign
cannot be read in the dark -- and each is a different mechanism saying no,
which is why they are asserted rather than skipped.

## Following a walkthrough

`win-bernard.txt` and `win-michael.txt` are the first two replays that finish
the game, and they were written by following somebody else's route rather than
by deciding one. Geluf's FAQ in `nes/walkthrough-faq.txt` gives a walkthrough
per kid, each reaching one of the game's endings, and the two here are the
Meteor Police (Bernard) and the meteor fired into space in the boot of a car
(Michael). Wendy's ending -- the meteor becomes a published author -- and
Syd/Razor's route to the car came later, as `win-wendy.txt` and `win-syd.txt`.

Four things came out of doing it this way, and they are the reason to keep
doing it:

- **It found the one engine defect nothing else could.** Script 42, the Meteor
  Police answering the radio, pans the camera in room 32 and then waits for
  VAR[2] to reach 45, which a 256-pixel-wide view cannot produce in a 480-pixel
  room. The wait loop's body is a `breakHere` and a jump back to it, so the
  game stops dead. It is the same 28-versus-32-column difference as the title
  sequence's hang, and ScummVM patches script 120 for that and does *not* patch
  script 42 -- so the shortest of the four endings hangs there upstream as well.
  Both patches are now in `SCRIPT_PATCHES` in `tools/extract_nes.py`, with the
  argument for why it is two byte patches and not a change to the camera.
- **The order is the part a script listing does not give you.** Every dead end
  in these two files was a sequencing problem rather than a missing mechanism:
  the front door locks itself behind Weird Ed when he answers the doorbell, so
  the kid holding his package has to be *inside already*; script 77 shuts the
  darkroom door on its own before it will develop anything, so the next Go To
  needs an Open first; taking the hamster while Ed watches does not pick it up,
  so the kid who wanted the card key behind it still has to take it himself
  afterwards.
- **`point` runs out at seven objects.** `win-michael.txt` is the first replay
  that has to work the inventory scroll arrow, because `item` is aimed at the
  four visible entries and fails rather than guessing. The arrows are side by
  side on the first inventory row -- a NES layout -- at screen x 128-136 and
  136-144, y 208, and a click on one moves the window by two without producing
  an object.
- **Two minutes is enough if there are two kids.** `poolside.txt` loses the game
  because one kid cannot both turn the valve and be at the bottom of the pool.
  Both winning replays do the same errand with one kid at the valve and one
  already standing at the top of the ladder, and the meltdown never starts
  counting past the first twenty seconds.

Three habits worth copying from how they were built:

- **Assemble from the existing files rather than retyping them.** Both are the
  first 438 lines of `poolside.txt` -- everything up to the Green Tentacle being
  fed -- and then a new tail. The party differs, so `win-michael.txt` rewrites
  the three portrait clicks and every `wait still`/`wait walk` actor number in
  that prefix with a script; doing it by hand is how you get two files that
  differ in a way nobody notices for four hundred steps.
- **`dump` after every room change while writing.** Nearly every failure here
  was "the click landed on something else", and the dump line that says which
  object is under the cursor answers it immediately. The `dump`s come out when
  the file is finished.
- **Assert the mechanism, not just the arrival.** `expect var 93 1` after giving
  Weird Ed the prints is worth more than `expect room 31`, because it is the
  variable script 49 consults before deciding whether the Purple Tentacle throws
  you in the dungeon -- and it is the only difference between the two endings
  driven here.

### Four walkthroughs, three endings, one variable

All four winning replays end on the same problem -- the Purple Tentacle in room
31 -- and reach the same `VAR[151] = 1` past him by four scripts that have
nothing else in common. That is the shape of this game: one door, and one way
through it per kid you are allowed to bring.

| file | ending | past the tentacle | script |
|---|---|---|---|
| `win-bernard.txt` | the Meteor Police take it away | give him the badge the officer dropped | 157 |
| `win-michael.txt` | fired into space in a car boot | let him catch you, and Weird Ed takes you off him | 99 |
| `win-wendy.txt` | it becomes a published author | give him a publishing contract addressed to the meteor | 119 |
| `win-syd.txt` | fired into space in a car boot | let him catch you, and the Green Tentacle owes you one | 115 |
| `gulp.txt` | **the meteor is eaten** | `win-syd.txt`'s route; it diverges after | 115 |

Geluf's fifth walkthrough is Jeff's, and his own note on it is that there is not
one: Jeff and Dave are the two kids with no way past that door at all.

`gulp.txt` is the fourth *ending* rather than a fifth route past the tentacle:
it follows `win-syd.txt` as far as the meteor being in hand and then walks it
back into the house instead of putting it in the car. That heading says three
endings because for a long time this file thought there were three. See "What
is left".

### The talk show has two versions, and `talkshow.txt` drives the second

Wendy's ending is script 124, the interview in room 42, and it branches on
**VAR[75]** in two places -- once at the top to load actor 15's costume, and
once at 016C:

```
016C  isNotEqual VAR[75] 0 -> 01DD     ; nothing more to do if it is zero
0178  putActorInRoom 15 42
0183  walkActorTo 15 38 57
018B  print 15 "I don't care if you've{1}reformed^{3}You're still coming with me!"
01D2  putActorInRoom 16 0              ; and the meteor is taken away
```

VAR[75] is written in exactly one place, **script 42** -- the Meteor Police
answering the radio -- which increments it per call and caps it at 3. So if the
police have been telephoned at any point, they turn up in the middle of the
meteor's television interview and arrest it anyway. Reformed or not.

`win-wendy.txt` gets VAR[75] == 0 and the interview simply ends; `win-bernard.txt`
sets VAR[75] but reaches the other ending, because the police take the meteor
before any contract can. **Driving the variation means doing both in one file**,
and the order is forced by a clock: script 42 hands off to script 136, which
counts 18,000 jiffies before the police arrive to collect, so the contract has
to reach the meteor inside them. Call late, then win quickly.

`talkshow.txt` is that file, and it is `win-wendy.txt` with both borrowed legs
placed **after every race** rather than where the donor took them:

- **The radio tube**, object 73, comes out of the living room's radio during
  Bernard's walk from the phone to the water valve, which crosses room 3
  anyway. An earlier version of this section suggested his *first* crossing,
  on the way to the telephone; the later one is strictly better, because it is
  downstream of the microwave, the doorbell and the post -- the three races in
  `win-wendy.txt`'s middle -- and so moves none of them.
- **The radio and the call** land in the hamster leg, which already passes
  through room 38 one door from room 21: the tube into object 398, the number
  off the wanted poster (script 53 prints VAR[77..80], rolled at boot -- this
  file's is 1977, asserted at the Read), Turn On object 399, then Use it again
  -- script 41, the third and last caller of the keypad room, with buttons
  429 to 437 for 1 to 9 and 300 for 0.

Nothing before the first splice moves, so every hash up to the water valve is
`win-wendy.txt`'s, the boot rolls are `win-wendy.txt`'s, and the re-timing the
`room39.txt` warning predicts was never needed: the file ran end to end on the
second attempt. The fuse has slack to spare -- the police answer at about
frame 87,700 and the meteor signs at 96,780, some nine thousand of the 18,000
jiffies -- and script 136 is seventeen bytes, a pure delay, so nothing else in
the game changes while it counts.

The second attempt rather than the first is the part worth recording. Script
124's arrest branch changes no variable and no object -- actors move, a
message prints, and the credits run either way -- so the state hash cannot see
it, and the one thing that can is the camera. The interview opens on
`setCameraAt 45`, pans to 36, and only the arrest branch pans back up
(`panCameraTo 45` at 01C3); the tail therefore waits for VAR[2] to pass 38 and
come back to **44**. Not 45: a 32-column camera in room 42 clamps at 44 where
the original's 28 columns could reach 45 -- the same difference behind the two
byte patches in `tools/extract_nes.py`, making its third appearance and its
first harmless one. It needs no patch because nothing in the game waits on
that pan; the only thing that ever cared about its final value is this
replay, asserting that the arrest actually happened.

Two of the four end the same way and are not the same replay in any other
respect. `win-michael.txt` reaches the garage having developed a roll of film;
`win-syd.txt` reaches it having posted a demo tape and waited for a record
company to answer. The last two hundred steps are the only part they share.

Three more things came out of `win-wendy.txt` specifically, all of the same
shape: a requirement enforced in one room that nothing in that room mentions.

- **The typewriter wants a television programme watched.** Object 416 reads a
  bit out of array 2968 before it will address an envelope, and the only
  instruction in the game that sets that bit is in script 112 -- Mark Eteer's
  infomercial in the music room, three floors away. `upstairs.txt` has been
  running that cutscene since it was written for the sake of exercising the
  cutscene path.
- **The postal service is the room's exit code.** Room 1's *exit* block tests
  four things and starts script 105 if all four hold, so posting a letter is
  three clicks and then walking out of the yard. No click expresses the last
  step.
- **The stamps are a race that a fixed wait loses.** Script 111's doorbell and
  Weird Ed's "My package is here!" are a few hundred frames apart, and the
  stamps are a child of the package. `wait var 143 == 1` catches it live;
  `wait frames 5000` first overshoots and hands him the head start.

### The last one, and what it cost

`win-syd.txt` is the fourth and it is `telephone.txt` *unchanged* -- the party is
already Dave, Razor and Bernard -- with `win-wendy.txt`'s post bolted on and a
demo tape where the manuscript goes. Making one is four rooms and all of them
the same kid, because object 365, the piano, tests `VAR[0] <= 2`:

1. **The cassette tape**, object 189, from behind the loose panel in room 5.
   Bernard lit that room to find the telephone four hundred steps earlier and
   VAR[134] is still 1, so it costs nothing.
2. **The music room.** Tape into the recorder, recorder on, piano played --
   script 100 writes `VAR[157] = 50` only if the recorder is still running when
   the tune ends -- recorder off, tape back. Object 192's Get answers "It's
   still recording!" if it is not stopped first. The television is in the same
   room and is needed anyway, for the bit the typewriter reads.
3. **The mondo stereo** in room 20, which is where the Green Tentacle has been
   since the moment he was fed. Script 109 plays what is on the tape and, for 50
   with him in the room, hands to script 107: "Hey, this is great stuff! I could
   use someone like you in my band!" He fetches object 33 off his own floor, and
   *its* Get is the swap -- object 189 comes back renamed "demo tape" with
   `VAR[157] = 70`.
4. **The post**, and script 106 scores it out of VAR[157] rather than VAR[160]:
   0 is "A blank tape? Is this a joke?", 44 is "it wouldn't even pass for pukey
   video game music", 50 -- the piano on its own -- is `VAR[101] = 2`, and 70 is
   3. Two is not a smaller prize, it is a trap: it is a contract for the kid
   rather than the band, and script 110's branch for it is the Green Tentacle
   saying "Thanks alot! I think I'll Immolate myself!"

The one thing it cost that the other three did not is **Dr Fred's arcade
machines**. Script 101 takes the camera to room 18 every 7,200 jiffies, and it
calls `o2_cutscene` two instructions before it loads the room -- so a `wait
iface` immediately in front of a click can be satisfied and then overtaken
before the click lands. This file is long enough that it collides, and the
failure reads as "object 135 is not in room 18": a door that exists, in a room
nobody asked to be in. The fix is a `wait frames 600` and a second `wait iface`
in front of the leg, which moves it clear rather than trying to win the race.

That is worth knowing generally. Three separate timed scripts move the camera
without being asked -- script 101 to the arcade, script 142 to Edna's room for
Dr Fred's telephone call, script 87 to Weird Ed's room -- and all three land
inside these files somewhere. Every `verb` in the tails of `win-wendy.txt` and
`win-syd.txt` is preceded by `wait iface` for that reason, and where that is not
enough the answer is to move, not to guard harder.

## The arcade machines, and the end of 0000

`arcade.txt` is the newest file and the only one written to check a claim in
this document rather than to cover a room. It failed the claim.

Every other replay here opens the laboratory's inner door on 0000, and the
justification was that VAR[59..62] is never written by any script in the game.
Script 102 writes it, with one of 7572, 5858, 3301 and 8640, every time Dr Fred
plays a repaired arcade machine. The search that "proved" otherwise is
described under the dungeon's inner door above; the short version is that
`setVarRange` rendered as `VAR[59..62] =` and the needle was `VAR[59]`.

What it takes to get there is most of `telephone.txt` and then four clicks:

- **The wires, object 225 in room 15.** This is what "fixing the Arcades"
  means, and it is the second appearance of **verb 6, Fix** -- the verb the
  grid does not have. `telephone.txt` reaches it through object 152's own Use
  script issuing `doSentence 6`; here the wires simply list verb 6 and verb 11
  with identical code, so "Use tools on wires" is enough.
- **The power off.** With the breakers up, the Fix entry re-issues itself as
  Open and the ego gets a shock. With them down, room 15 has no light of its
  own -- which is what the flashlight is for.
- **A lit flashlight, held by the ego.** Not owned by the other kid, not lying
  in the room, and not merely assembled. Without it the script prints "It's
  kind of dark, but I think I fixed it." and *does not fix it*: no state
  change, no sound, and a message that says the opposite. `expect state 225 8`
  is the only thing that tells the two outcomes apart.
- **Being quick about it.** Script 150 is the battery countdown, and every
  sixty jiffies it asks what room the flashlight's owner is standing in. If the
  answer is 15 it does not decrement VAR[142], it zeroes it, and then turns the
  light out for good -- VAR[156] to 0, VAR[50] to 0, "Looks like the batteries
  went dead." Room 15 is the room with the wires in it. So the flashlight
  cannot be lit somewhere safe and carried in; it has to be switched on and
  used inside the same second, and the two sentences in that leg are written
  tight for that reason rather than for brevity.

Then it waits, and the waiting is the part worth reading before writing
anything else that has to survive a long gap. **Room 31's entry code is
`lights 11`, `stopScript 101`, `stop`** -- so any arrival in the laboratory
cancels the arcade timer, and it does not matter whose arrival it is. Three
things arrive there without being asked:

- **Script 47**, the meltdown reaction, which the breakers themselves start.
  Harmless, because it runs before the repair starts the timer -- but it also
  takes the interface for several hundred frames, and clicks made during it are
  eaten with no message.
- **Script 48**, which 1200 jiffies later sends the Purple Tentacle to the
  basement to see who is there. Script 174 walks actors 1 to 6 looking for one
  in the room with it; if it finds one, script 49 carries him off *through room
  31*. So a kid left standing at the breakers does not merely get caught, he
  silently cancels the thing the file exists to start.
- **Script 148**, which is the one that actually cost the afternoon: Dr Fred
  gloating over Sandy, started by the first walk through the front door and set
  to 21,600 jiffies. Six minutes, once, and nothing else in the game is on that
  clock. This replay goes through the front door at frame 4284, so it fires at
  about 25,900 -- and the first working version of the file fixed the wires at
  24,400 and had script 101 stopped sixteen hundred frames later. Everything
  looked right. The repair held, the power was on, no kid was in room 18, and
  the four digits simply never changed.

The answer to all three is the same and it is not cleverness: wait for script
148 to pass before starting, and be off the reactor floor before the tentacle
gets there. Getting off it is free, which is the other thing worth writing
down, because it does not look free -- object 154, the basement stairs, is
`loadRoomWithEgo 69 room 10` with no test in front of it at all. **The gargoyle
gates the way down and nothing gates the way back up.** The first two versions
of this file were built around the belief that whoever went down for the
breakers was trapped there.

Weird Ed catches Razor on the way out and throws him in the dungeon, which is
left in deliberately: script 89 goes straight to room 4 and never touches room
31, so it is the one capture in this game that costs nothing. The failure
catalogue entry about kids caught in hallways is the reason to expect it.

The number that comes out is 3301, and like the telephone number and the wall
safe it is a fact about our seed rather than about the game -- `getRandomNr`
runs at a frame that moves if any step before it moves. It is asserted digit by
digit, together with object 250, the one of the four display objects script 102
lights to match. The point is not the number. The point is that it is no longer
0000, and every other replay in this directory would now be refused at that
keypad.

## Losing a kid, which is not losing the game

`tombstone.txt` drives script 61, and the reason it is worth a file of its own
is that `poolside.txt` looks as though it already covered this and does not.
Those are two different scripts with two different jobs:

- **Script 62** is the end of the game. Every actor into room 0, the whole
  255-entry object table stripped of owners, room 47 and the losing screen.
  `poolside.txt` runs it by letting the meltdown finish.
- **Script 61** is the end of one *kid*, and it is what nine of the ten ways to
  die in Geluf's section 10 actually reach. Nothing here ran a line of it.

Getting in is a change of mind in the last twenty steps of `win-wendy.txt`.
Object 60, the publishing contract, dispatches on who it is given to, and the
three winning replays take three different branches of script 110 with it: the
Purple Tentacle (script 119, the way past him), the meteor (script 118, the
ending), and — in `win-syd.txt`, with a *different* contract — the Green
Tentacle at VAR[101] == 3, who forms a band. There is a fourth branch. Wendy's
contract is made out to the meteor, VAR[101] is 1, and showing that one to the
Green Tentacle is "A contract for the evil meteor? You're on IT'S side! GRRRR."
and then VAR[95] = 4.

So the file is `win-wendy.txt` as far as `hash contract-taken`, then
`win-syd.txt`'s eight-room walk to room 20 with the actor numbers changed from
Razor to Wendy, then the same four steps aimed at the same actor.

What script 61 does with her, and what to assert about it:

- **It takes everything she owned.** Objects 46 to 53 are unlocked and then the
  whole 253-entry object table is swept for anything she held. That sweep is
  the same shape as script 62's and this is the only other place in the game
  that does it.
- **It sets bit 2952 for her**, which is what the New Kid menu reads to stop
  offering her.
- **It puts up a tombstone.** Objects 62, 63 and 64 are three tombstones in the
  front yard, one per dead kid, chosen by VAR[97]. They have been sitting in
  room 1 at state 10 since the first frame of every replay in this directory --
  untouchable and not drawn -- and `front-yard.txt` walks past all three
  without anything to say about them. The last thing script 61 does is
  `loadRoom 1` and `setCameraAt` her x, so the player is *shown* the tombstone
  rather than told about it.
- **It does not end the game.** Only VAR[97] reaching 3 hands off to script 62.
  So the assertions that matter are `expect var 97 1`, tombstone 62 revealed
  and 63 and 64 still hidden, and then switching to Bernard and finding him
  alive four hundred steps after `win-wendy.txt` left him in the dungeon.

The other nine ways to die all end in the same place and differ only in
VAR[95], which selects the message: 1 is radioactive steam from the microwave,
2 is drowning, 3 is the exploded hamster handed back to Weird Ed, 4 is this
one, and 6 is the mutant plant. Any of them would drive the same 438 bytes;
this is simply the cheapest to reach, because the trunk already existed.

## Building a whole playthrough

The four `win-` files were built the same way and the next one should be too.
This section is the method, the parts list and the list of things that went
wrong, so that a new playthrough is assembly rather than archaeology.

### The method

1. **Decide the route from the walkthrough, then check each leg against the
   bytecode before writing a step.** Every leg in these files that failed for a
   *reason* rather than a typo failed because a script tested something the
   walkthrough does not mention -- a bit, a kid number, a variable set three
   rooms away. `tools/disasm.py --room <n>` and `--grep` answer that, and it is
   much cheaper to ask first.
2. **Dump the whole game's bytecode once and grep it.** `build/dis/` is not in
   the repository and takes about a minute to rebuild:

   ```sh
   mkdir -p build/dis
   for r in $(seq 1 54);  do python3 tools/disasm.py --room $r > build/dis/room$r.txt   2>&1; done
   for s in $(seq 1 200); do python3 tools/disasm.py $s        > build/dis/script$s.txt 2>&1; done
   ```

   `grep -rn "VAR\[93\]" build/dis` in a second beats `--grep` re-disassembling
   the game for every question, and there are a lot of questions.
3. **Write the file as numbered chunks in a scratch directory, not as one file.**
   Each chunk is one leg -- one errand, one room, one puzzle -- ending in a
   `hash` and a `dump`. Concatenate them into `test/inputs/.probe.txt`, run, fix
   the last chunk, repeat. A leg is usually right in two or three passes and a
   whole file is never right in one.
4. **Run with `--objects` when a click misses.** The end-of-run object table
   gives the state byte, the parent and the parent state of everything in the
   room the replay stopped in, and that is the answer to nine refusals out of
   ten.
5. **Strip the `dump` lines when you assemble the final file**, and then run it
   once more before recording the golden. A `dump` is a step and steps cost
   frames; removing eleven of them shifted `win-syd.txt` by eleven frames and
   moved one leg into a cutscene it had been missing. That is the last bug in
   every one of these files and it is worth expecting.

### The parts list

Almost nothing in a new playthrough has to be written from scratch. Splice by
`log` line with `assert s.count(anchor) == 1` around the match -- the intro and
the mid-file walk to the front door are the same eight lines, and `replace(...,
1)` silently takes the wrong one.

| leg | take it from | first `log` anchor |
|---|---|---|
| attract, kid select, intro, the walk to the porch | any | `waiting for the attract sequence` |
| the mat, the key, the front door | `poolside.txt` | `pulling up the door mat` |
| Dave spent on Edna in the kitchen | `poolside.txt` | `Dave walks into Edna` |
| the gargoyle held, the silver key | `poolside.txt` | `switching to Bernard` |
| the Pepsi and the wax fruit | `poolside.txt` | `Razor into the kitchen for the can of Pepsi` |
| the Green Tentacle fed, room 38 | `poolside.txt` | `through the steel security door and up to the tentacle` |
| the yellow key from room 20 | `poolside.txt` | `out to room 21` |
| the Hunk-O-Matic | `poolside.txt` | `to the Hunk-O-Matic in room 25` |
| back down to the entry hall | `poolside.txt` | `back down through the house` |
| the bushes, the grating, room 29 | `poolside.txt` | `out to the front yard` |
| the pantry unlocked, out to room 6 | `poolside.txt` | `through the kitchen and the dining room` |
| the garage, the trunk, the tools | `telephone.txt` | `through the gate to the garage` |
| the phone fixed and dialled, room 9, the safe | `telephone.txt` | `switching to Bernard, who lets go of the gargoyle` |
| the microwave run to VAR[85] == 6 | `telephone.txt` | `to the microwave` |
| the pool drained and refilled, the glowing key | `win-bernard.txt` | `Bernard turns the water valve` |
| the doorbell, the stamps, the package to Weird Ed | `win-wendy.txt` | `out to the front yard while there is time` |
| the post, and the wait for a contract | `win-wendy.txt` | `down to the mailbox` |
| the hamster for the card key | `win-michael.txt` | `switching to Razor, who is still in Weird Ed's room` |
| Edna as the way into the dungeon | `win-michael.txt` | `Michael walks into Edna's room on purpose` |
| the padlocks, the outer door, the 0000 keypad | `win-bernard.txt` | `the glowing key on the top padlock` |
| room 30, the radiation suit, the card slot, room 51 | `win-michael.txt` | `into the big laboratory` |
| the garage, the trunk, the rocket | `win-michael.txt` | `to the car` |
| the flashlight assembled in the kitchen | `arcade.txt` | `Razor to the kitchen for the flashlight` |
| the wires fixed: breakers, room 15, the race | `arcade.txt` | `switching to Razor at the breakers` |
| Bernard's walk down from room 15 to the hall | `room39.txt` | `switching to Bernard in room 15` |
| the envelope opened for the quarter | `room39.txt` | `opening the envelope the microwave unglued` |
| the arcade played, room 39 | `room39.txt` | `the quarter in the Meteor Mess machine` |
| the rocket launched empty, out via room 52 | `gulp.txt` | `starting the car with nothing in it` |
| the meteor carried back indoors and fed | `gulp.txt` | `the meteor back indoors` |
| the radio tube, the socket, the police call | `win-bernard.txt` | `opening the old fashion radio` |
| the doorbell waited out where it can ring | `telescope.txt` | `out through the gate to wait where the mailman cannot see` |
| the package raced off the porch in one click | `telescope.txt` | `through the gate and straight to the porch` |
| the piggy bank and the three dimes | `telescope.txt` | `Razor walks to the piggy bank and waits by it` |
| the coin slot and the two paid views | `telescope.txt` | `three dimes into the coin slot` |

Four of those legs are new and three of them exist because the endgame is
sealed: see "Getting the meteor out of the endgame" for why the last two are
shaped the way they are rather than as a walk.

`telephone.txt` is the longest trunk and `poolside.txt` is its first six hundred
steps with a different ending; `win-wendy.txt` and `win-syd.txt` are
`telephone.txt` plus a tail. Substituting a different kid into `telephone.txt`
is mechanical and is how `win-wendy.txt` was made: change the first portrait
click, and rewrite `wait still`/`wait walk`/`wait var 0 ==`/`expect owner ... N`
for the new actor number. Nothing in that file is kid-specific except Bernard
fixing the telephone.

### Choosing the party

The portraits are objects 260-265 and 395, side by side at 32-pixel intervals,
and each one's verb 255 script writes its kid id into VAR[109]. Screen x is room
x plus 16 to 48, so the middle of each is room x plus 32:

| kid | id / actor | object | click |
|---|---|---|---|
| Dave | 3 | 395 | 32,148 (fixed -- never needs clicking) |
| Razor | 2 | 261 | 66,148 |
| Bernard | 5 | 263 | 98,148 |
| Syd | 1 | 260 | 130,148 |
| Wendy | 6 | 264 | 160,148 |
| Jeff | 7 | 265 | 192,148 |
| Michael | 4 | 262 | 224,148 |

Script 114 counts accepted picks in VAR[111], which starts at 1, and object 403
-- START -- tests it against 3. So **two picks are enough**; the third click in
every file here is refused by `isGreater VAR[111] 3` and is present only because
the first replay had it. Removing it would shift every frame after it and every
recorded hash with it, which is not worth the four lines.

The New Kid verbs follow the order of the picks, not the kid ids: verb 20 is
always Dave, verb 21 is the first pick and verb 22 the second. Actor numbers are
the kid ids in the table above.

### The failure catalogue

Everything below cost at least half an hour the first time and is instantly
recognisable the second.

- **"object N is not in room M", where M is a room nobody went to.** A timed
  script has taken the camera. There are three: 101 to Dr Fred's arcade machines
  in room 18, 142 to Edna's room for his telephone call, 87 to Weird Ed's room.
  Guard every `verb` with `wait iface`. When that is not enough -- script 101
  calls `o2_cutscene` two instructions before it loads the room, so a `wait
  iface` can be satisfied and then overtaken -- put a `wait frames 600` and a
  second `wait iface` in front of the leg and move it clear.
- **"object N is off the side of the screen".** The ego is at the wrong end of a
  wide room. Add `move`/`click`/`wait walk` hops -- but count them, because...
- **...one hop too many walks through a door.** `move 8,150` in the kitchen, the
  entry hall or room 38 lands on an exit and the Go To fires. If a leg ends in
  the wrong room with no error, this is why. The entry hall's front door needs
  `move 8,158` rather than `8,150` for the same reason.
- **A click that answers as something else.** `point` aims at the middle of the
  object's rectangle, and children drawn on a parent own that middle: the sign
  and the bumper sticker over the Weird Edsel's trunk, the tools inside it once
  it is open, the stamps over the package, a garage door panel over the whole
  car. Use a coordinate, and work it out from the `--objects` listing: screen x
  is `(room_x/8 + 2) * 8` and screen y is `room_y * 2 + 32`.
- **"object N is not in the visible inventory".** More than four things carried.
  The scroll arrows are side by side on the first inventory row -- a NES layout
  -- at screen 128-136 for up and 136-144 for down, y 208, and each click moves
  the window by two without producing an object. `move 140,210` / `click` scrolls
  down.

  **Which way to scroll is not the way it reads.** `click_item` in
  `host/hp_replay.c` looks at `mm_find_inventory(ego, count - offset - i)` for
  i in 0..3 -- it counts back from the *end* of the list. So the four entries
  visible at offset zero are the four things picked up **most recently**, and
  the thing you just acquired needs no scrolling at all. Scrolling *down* walks
  away from it. `gulp.txt` spent three attempts pushing the meteor further out
  of reach before the fix turned out to be one click of the *up* arrow, undoing
  a scroll made two hundred steps earlier at the car.
- **A race lost by a fixed wait.** `wait frames 5000` followed by `wait var X ==
  N` overshoots if the variable changed during the 5000. The doorbell is the
  case that matters: Weird Ed reaches the porch a few hundred frames after
  VAR[143] goes to 1. Use `wait var` on its own where the timeout allows.
- **`wait var` times out at 6000 frames and `wait frames` never does.** For the
  long waits -- the Meteor Police, the doorbell, the post -- write runs of
  `wait frames 5000` and put the `wait var` last.
- **`wait var X == N` needs the `==`.** `wait var 108 2` is a parse error, and
  the message is "unrecognised step" with a line number, which reads like a step
  limit.
- **Python's text mode writes CRLF on Windows.** Rewriting `scripts/replay.sh`
  with `io.open(p, 'w')` breaks its shebang and it stops being executable; the
  same thing makes `^...$` regexes silently not match a file written that way.
  Read and write these as bytes.
- **And five of the replays in this directory already are CRLF**, from exactly
  that: `dungeon.txt`, `front-yard.txt`, `living-room.txt`, `microwave.txt`
  and `mutant-plant.txt`.
  So a byte-level edit across the whole suite whose needle spans a line break
  matches fifteen files and silently skips those four. Anchor on a single line,
  or try both terminators and assert the hit count either way. The engine does
  not care -- the parser takes both -- so nothing fails to warn you.
- **A kid caught in a hallway.** Until Weird Ed has been *handed* his commando
  package -- VAR[92] == 1 -- script 91 answers finding any kid with "Intruder,
  halt!" and the dungeon. After the doorbell rings and before that, nowhere with
  a door open is safe; room 29 and room 6 are outdoors and he never goes there.

### What is left

Coverage is done: all four playable walkthroughs, **all four of the game's
endings**, and fifty-three of the fifty-four rooms -- with the fifty-fourth
proven unloadable, so the map is closed. What a further playthrough could
still add:

- ~~**The fourth ending**~~ -- `gulp.txt` drives it; the entry below is kept
  because getting there was three locked doors and one wrong conclusion, and
  the reasoning is worth more than the result.

- ~~**The talk show's second version.**~~ `talkshow.txt` drives it --
  `win-bernard.txt`'s radio call inside `win-wendy.txt`'s file, with the
  contract delivered in half of script 136's 18,000 jiffies. See "The talk
  show has two versions" above.

- **The fourth ending, which is real and is four instructions long.** Geluf's
  section 9 has it -- "Meteor gets eaten. CONDITION: Bring the meteor all the
  way to the mutant plant and GIVE the meteor to the plant" -- and it works
  exactly as written. Carry object 45 to room 27 and Give it to actor 19:

  ```
  0075  isEqual VAR[10] 19 -> 00A1     ; is the recipient the plant?
  007B  isEqual VAR[9] 45 -> 00A1      ; is the object the meteor?
  008E  print 255 "G-U-L-P !!!"
  009F  startScript 63                 ; the credits
  ```

  **That is in script 2, the sentence dispatcher, not in the meteor's verb
  table**, and this entry previously said the ending did not exist in this ROM
  because it was looked for in the wrong place. Object 45 really does have only
  verbs 11 and 14, and Give really does normally dispatch to the given object's
  own verb 3 script -- that is how the kitchen food reaches script 103 and how
  the plant says "Yum yum!" -- but script 2 special-cases this one pair before
  it dispatches anything, so the object never needs a script of its own. It
  also does not appear to care how big the plant is: nothing in that block
  reads VAR[174].

  The second half of the mistake is worth more than the first. The claim that
  script 63 had "exactly three callers" came from a `grep` over a `build/dis`
  generated **before** the disassembler's walk was fixed -- and script 2's
  `startScript 63` sits past a `stopScript 0`, in precisely the kind of tail
  the old linear walk dropped. The fix that would have caught it was already
  written; the query was simply never re-run against it. **After repairing a
  search, re-run the conclusions that were drawn with the broken one.**

  What is left is to drive it, and that is harder than the four instructions
  suggest, because **room 51 is very nearly a cul-de-sac**. Its exits are room
  52, which needs the rocket, and room 16, the garage. Room 30 leads back only
  to room 51 -- there is no way back to room 31 and the dungeon. So the meteor
  leaves the laboratory into the garage or not at all, and then it has to get
  out of the garage.

  The gate is what stops it, and the reason is deliberate. Object 143 is the
  garage side of it, it is **locked** -- its Open answers "It's locked." -- and
  its bit is set only from the other side, by object 138 in room 6. That is
  fine in `telephone.txt`, which opens it on the way in and leaves it open. But
  **script 147 does `setStateIntrinsicOff 143`**, and script 147 is what carries
  the ego from room 31 into room 30 on the way to the laboratory. Entering the
  laboratory shuts the garage behind you. `win-michael.txt` never opens the gate
  at all -- its own header says Michael "arrives in the garage out of the
  laboratory with no way back to room 25" -- and `win-syd.txt` opens it early
  and has it shut again by script 147 long before the meteor is in hand. Either
  way the Go To walks the ego up to a shut door and stops with no message, which
  surfaces six thousand frames later as a `wait room 6` timing out in room 16.

  A second kid opening the gate from room 6 would be the obvious answer -- the
  same shape as the gargoyle and the loose brick -- and there is a third lock
  that stops it. **New Kid is refused for the whole of the endgame.** Object
  163, the dungeon's inner door, sets VAR[175] = 1 on the way through, and
  script 165 builds the kid menu only while VAR[175] is zero; so `verb 7`
  selects, the sentence line reads "New Kid", and none of the three names is
  ever drawn. Only object 166, the door back to the dungeon, clears it, and
  once script 147 has run there is no way back to room 31.

  What works is the thing the game does want you to do with the car, done
  wrong: **launch the rocket empty.** Object 340's Use starts script 130
  whether or not the meteor is in the boot -- `ifStateIntrinsicOff 268` only
  decides whether the countdown is stopped on the way past -- and script 130
  moves every actor standing in room 16 to **room 52** before it checks
  VAR[162], finds 1 rather than 2, and stops without running the credits.

  And room 52 has a way out, because **object 108 is the third view of the same
  gate.** Object 138's Open in room 6 sets the bits of *both* 143 and 108;
  script 147 clears only 143. So the room 52 side has been standing open since
  `telephone.txt` opened it eight hundred steps earlier, and the meteor walks
  out through it. `gulp.txt` is that: the meteor rides out of the laboratory in
  a rocket that is not carrying it, and comes back into the house through the
  one side of the gate nothing thought to lock.
- ~~**The telescope actually paid for.**~~ `telescope.txt` pays for rooms
  35 and 54, and `fourth-view.txt` pays for the last setting: VAR[164] at 3
  with the painting pulled aside, the wall safe's combination in the
  eyepiece. Nothing of the telescope is left undriven -- and the fourth
  view is the replay that found the renderer had never drawn an object
  image at all. See "The fourth view" below.
- ~~**The ways to die.**~~ `tombstone.txt` drives one, `poolside.txt` the
  losing screen behind them, and now `steam.txt` and `hamster.txt` the two
  whose *setups* were uncovered: radioactive steam (VAR[95] = 1, the jar
  filled at the pool rather than the faucet) and the exploded hamster
  (VAR[95] = 3, the microwave run on something other than a jar). See "The
  two deaths the microwave owed" below. `alarm.txt` drives the one
  genuinely separate script, the security keypad used four times -- see
  "The security keypad" below. Of the ten ways to die, all that is left
  now is message variety in front of a script every one of them shares.
- ~~**The arcade machines**~~, which were the intended route to the
  laboratory's combination. `arcade.txt` drives them; see above. What is left
  of that one is the *reading* of it: script 27 shows the new code as a
  close-up in **room 39**. `room39.txt` drives it; see "Room 39, and the two
  wrong answers the quarter cost" below.

## Rooms mapped so far

44 mansion path, 1 front yard, 10 entry hall, 11 upstairs landing, 14 art
studio, 17 music room, 7 kitchen, 37 dining room, 36 pantry, 3 living room,
5 the stairwell behind it, 4 the dungeon, 8 the basement, 13 through the steel
security door, 18 and 22 off that hallway, 40 the television cutscene, 12 the
tentacle's stairs, 23 through the door it blocks, 38 the upstairs hub, 21 and
20 beyond it, 25 the Hunk-O-Matic room, 24 past that, 27 and 15 at the far end
of the landing, 19 Edna's room, 9 above it, 6 the outdoor hub, 16 the garage,
29 under the front yard, 2 under the swimming pool, 43 the keypad, 26 Weird
Ed's room, 31 the laboratory and 47 the losing screen.

The two walkthrough replays added the last of the real ones: 30, the big
laboratory with Sandy in the Zom-B-matic, and 51, the meteor's room behind it.
Both are through the dungeon's inner door, which `win-bernard.txt` opens on
0000 -- the reading of script 46 that had been derived from the bytecode here
and never driven. They also put a kid in 32 and 33 and 46, 48, 49 and 52, which
are cutscene rooms a global script loads and no door leads to.

`mutant-plant.txt` added the last of them: **28**, through the hatch in room 27,
which is the only room on the map that had never been entered by anything.

`MM_WATCH_VAR=4` over every replay in this directory reports rooms 1 to 52
without a gap, plus 54 -- **fifty-three of the fifty-four**, and room 0 as
well, which is the nowhere cutscenes park actors in rather than a room. That
is measured rather than counted by hand; the loop is four lines and worth
re-running rather than trusting this paragraph:

```sh
for f in test/inputs/*.txt; do
    MM_WATCH_VAR=4 ./mmhost build/mmres.bin --frames 160000 --replay "$f" 2>&1 \
        | grep -ao 'VAR\[4\] <- [0-9]*'
done | grep -ao '[0-9]*$' | sort -nu
```

**Only room 53 is left, and it is the ceiling**: an alternate title screen --
the logo over seven kid portraits -- that no script in the game loads, found
by grepping every `loadRoom` in `build/dis`. `room39.txt` took 39,
`telescope.txt` took 35 and 54 (see "The telescope paid for" below), and
`saveload.txt` took 50, which turned out to be the save screen (see "The
save screen" below). Script 23 is a switch on VAR[164]: 0 is room 35, 1 is
room 34, 2 is room 54, and 3 is room 34 again with the wall safe showing if
the painting in room 9 has been pulled aside. VAR[164] *starts at 1*, which
is why `mutant-plant.txt` looks through the telescope and sees room 34
having paid nothing. The fourth view -- the one that reads the wall safe's
combination -- is the only one still undriven, and it is a setting of
VAR[164], not a room.

## Room 39, and the two wrong answers the quarter cost

`room39.txt` is the arcade's high-score screen: script 27, `loadRoom 39`,
`setCameraAt 20`, 300 jiffies. Object 442's Use calls it and wants two things,
the wires already fixed and object 221 -- the quarter -- in hand.

**The quarter is not the coin boxes.** Objects 242 to 247 are six coin returns,
one per machine, and each hands 221 to the ego. They start intrinsic-on, which
their parent's Get reads as "It's empty.", and the only thing that ever refills
one is playing a machine -- which needs a quarter. Object 107, the small key in
room 19, does unlock the boxes; all that buys is getting a *spent* quarter back.
**It is not taking the envelope either**: room 9's object 222 does
`pickupObject 221` on the way past and then `setOwnerOf 221 14` in the next
instruction, which is the machines rather than the kid. It is **script 85,
Open on the envelope**, and not until the envelope has been through the
microwave, because script 85 answers "It's glued shut." while VAR[81] is zero
and only script 58 at VAR[85] == 6 sets it.

### Weird Ed decides which trunk this can be built on

The first build was `arcade.txt`'s opening plus `telephone.txt`'s back half,
and the awkward part looked like the gargoyle: `arcade.txt` needs a kid parked
in the basement while another holds it, and `telephone.txt` needs that same
holder to walk off and fix the phone. That part worked. Park Razor in the
basement, equip Bernard, do the repair, walk Razor back *up* -- which is free,
because object 154 has no test on it -- then walk Bernard down from room 15 and
carry on. Seven rooms, and the only adjustment it needed was two `move 8,158`
hops afterwards, because `telephone.txt`'s back half was written with Razor
standing where he handed the tools over.

**What killed it was the doorbell.** The arcade repair adds about thirteen
thousand frames wherever it is put, and that is enough to push whatever follows
it past script 111: script 88 found Bernard in room 5 with "I got you! To the
dungeon, intruder!", script 89 took him, and the next step failed as "object 136
is not in room 4" -- the telephone, in a room nobody asked to be in. Reversing
the two halves does not help; then the arcade work is what runs late instead.

The fix is not ordering, it is **script 92**. Handing Weird Ed his commando
package sets VAR[92] = 1, which script 91 tests before it answers finding a
kid, and after that the house is safe to work in for as long as you like.
`win-wendy.txt` does that a thousand steps before it finishes -- and is also
the only file here that opens the envelope. So it is the trunk: cut at `hash
envelope-stamped`, where Wendy is standing in Weird Ed's room with the quarter
in her pocket and the patrol called off.

### And the same leg is what rooms 35 and 54 want

Script 92 also starts script 96, which walks the kid up to room 26 to be asked
for the plans and holds **VAR[106] = 1** while it does. VAR[106] is one of the
two things script 116 accepts before letting anybody take a dime out of the
piggy bank, and a dime is what each of the telescope's other two views costs.
`telescope.txt` drives that now -- and measured the window at 479 frames,
which is too short to use; see "The telescope paid for" for the window that
actually works.

### Four things this file had to be taught that no other leg knows

- **Room 38 wants exactly one hop.** Weird Ed's door comes out closer to the
  stairs than anything else in this directory arrives at, so two `move 8,150`
  walks onto them and takes them unasked -- reported as "object 229 is not in
  room 12", the stairs, named from the room they lead to -- and none leaves
  them off the side of the screen.
- **Room 12 cannot be crossed in one click.** It arrives from room 13 into box
  4, a five-unit ledge at the right-hand end, and the stairs up are box 0 at
  the far left. Pointing straight at them issues the Go To and starts the walk,
  and then it never arrives: no message, no error, just `wait room 38` timing
  out six thousand frames later. Three hops along the long floor box first.
- **Script 142 lands in the middle of it.** Dr Fred's telephone call to Edna
  takes the camera on a timer of its own, and `wait iface` is satisfied before
  it starts and then overtaken. Every click made during it is eaten in silence.
  `wait frames 900` and a second `wait iface` moves the leg clear.
- **Do not add steps to the trunk.** The obvious way to get the paint remover
  is six steps in the art studio leg, the way `arcade.txt` does it. Doing that
  here moved the microwave nineteen thousand frames later into something it had
  been missing, and `expect var 81 == 1` failed with the oven half-run. The
  remover is fetched in the tail instead, on the way past room 14, and nothing
  before the cut moves.

## The telescope paid for: rooms 35 and 54

`telescope.txt` is `mutant-plant.txt`'s trunk -- the fruit drinks for the
tentacle, the pool water for the plant, the hatch into room 28 -- with
`win-wendy.txt`'s package chain grafted on to pay for what that file could
only be refused. The coin slot takes dimes into VAR[170], each button press
spends one, and three presses are exactly what the two unseen views cost from
VAR[164] == 1: one left to 0 for room 35, two rights to 2 for room 54. Room
35 is the meteor's crater under a night sky, room 54 is the house next door,
and both arrive through script 23's eyepiece and hand back to room 28 when it
ends. The blinking animation in room 35 is gated on VAR[169], which nothing
else in the game reads or writes, so the `room-35` checkpoint is the only
thing that can ever set it.

Getting the dimes is where the notes already written here turned out to be
half-true, and the file corrected four of them on its way through:

- **Script 96's window is real and useless.** The recipe above said the
  dimes wanted the window script 96 holds open after Weird Ed is handed his
  package. Measured, VAR[106] is 1 for **479 frames** -- and a Get on the
  piggy bank spends most of that walking the ego across the room to it. The
  window that works is the other half of script 116's test, **Weird Ed out
  of room 26**, and the proven way to arrange that is the hamster: the
  escort is about 1,500 frames of empty room. The trick is position --
  Razor walks to the bank and stands there *before* Bernard touches the
  hamster, so the four clicks that follow spend nothing on walking. The
  bank is broken with **Open**, not Get -- Get on the unbroken bank is
  "It's nailed and glued to the table." -- and each dime's Get reveals the
  next: the break reveals 36, 36 reveals 37, 37 reveals 38.
- **The doorbell will not ring while you watch for it.** Script 111 waits
  out its 18,000 jiffies and then loops until the ego is in neither room 1
  nor room 26 and Weird Ed is home. So the wait happens in room 44, behind
  the gate, which the bell's conditions do not mention -- and the package
  race starts one gate from the porch, shorter than `win-wendy.txt`'s
  grating climb. Script 87's "Oh, the doorbell!" cutscene lands 180 jiffies
  after VAR[143] flips and eats every click made during it;
  `win-wendy.txt` never saw it only because its climb takes longer than
  the scene does.
- **The package is one click, aimed low.** The stamps sit on the package's
  right half and win the hit test at its centre, and this file has no
  envelope to put them on -- so Get is aimed by coordinate at the bare left
  edge, and object 57's own script sweeps the stamps to owner 14, the place
  things go to be gone. The saved click matters: Weird Ed shuts the front
  door behind him on his way out to the porch, and the first version of
  this leg spent its lead taking stamps it did not want and met a shut door
  with no message on it.
- **Script 151 shuts the kitchen doors.** Weird Ed's snack scene opens
  doors 68 and 81 for his entrance and shuts them both again on his way
  out, and no replay had ever met them shut, because every one of them left
  the kitchen before his scene ended. This file waits the whole snack out
  at the poolside, so its walk back through the kitchen needs an Open that
  `mutant-plant.txt`'s never did.

And one discovery about the trunk itself: **`mutant-plant.txt` has been
losing Bernard to the dungeon mid-file since it was written.** Ed's snack
walk crosses the entry hall, where that file leaves Bernard standing at the
gargoyle, and script 91 has Ed capture any kid he finds on the way past. No
checkpoint notices, because actor rooms are not in the state hash and that
file never needs him again -- but this file needs him for the hamster, so
its one departure from the shared trunk is to park Bernard in the living
room first, which neither of Ed's outings touches. A note nobody has run is
a hypothesis; a kid nobody has looked at is one too.

## The save screen

Room 50 sat on the unvisited list next to room 53 as "not looked at", and
looking at them took one grep each. Room 53 no script in the game loads: it
is an alternate title screen, the logo over seven kid portraits, and it can
stay unvisited forever because there is nothing to visit it with.

Worth stating why, because "nothing loads it" reads like a trigger someone
has yet to find, and an afternoon can go into looking for one. There is no
trigger. Room 53 is an early version of the character select that was left
in the cartridge when the finished one replaced it -- The Cutting Room Floor
catalogues it under Early Character Select:

  https://tcrf.net/Maniac_Mansion_(NES,_USA)#Early_Character_Select

Dead data, not a gap in the map. It is still perfectly editable, mind:
`tools/export_room.py` reads the archive rather than the game, so room 53
exports like any other. You simply cannot get the result on screen.

Room 50 is the game's own save screen -- the "hold the reset button" warning
and a four-entry menu -- run by script 163, which is started by nothing in
the bytecode either. What starts it is a *key*: Start posts key 16 into script
4, the game's own dispatcher, and both the cartridge's Start button in
`platform/lp_main.c` and the replay step added for the purpose -- `start` --
do exactly that: write VAR[39], run the input script with click area 4.

Script 4's key path has two guards the screen itself does not, and both are
the reason to go through it rather than around it. With VAR[175] set -- the
endgame lock -- it answers "The Meteor has control, and he says, `No saved
games!`", a message that is in the shipped ROM because this is the only
path that ever reached it. And the key is ignored outright unless VAR[21],
the cursor state, is 1, which script 164 sets when it builds the verb grid
-- so the original never offered saving during the intro or out on the
mansion path, and this file walks through the gate before pressing
anything. ScummVM's own MANIAC NES binding, Alt-F5, runs script 163
directly and skips both checks; the first version of the Start button was
transcribed from it before anyone read script 4.

`saveload.txt` is `opening.txt` to the mansion path, the gate, and then
three visits to the screen: Back to the Mansion (object 543) untouched,
Save game (541), and -- after pulling up the door mat so there is something
to undo -- Restore saved game (542). The `restored-at-the-porch` checkpoint
is the point: the mat went from state 0 to 8 and object states are in the
state hash, so it can only match if the load really put the mat back down
rather than merely returning to play. The menu entries are verb-255 objects
like the keypad's buttons, so `point` and `click` drive them; object 545,
"New game", is `o2_restart` and no replay should ever click it. The file is
self-contained across runs because the save it restores is the save it
wrote a hundred steps earlier, into the same `build/sram.bin` the host
defaults to.

## The two deaths the microwave owed

Of Geluf's ten ways to die, eight differ only in the message VAR[95]
selects in front of script 61, and `tombstone.txt` already drives that
script end to end. Two had setups nothing covered, both of them the
microwave's, and each turned on a fact already half-recorded elsewhere in
this file.

**`steam.txt`** (VAR[95] = 1) is the two taps not being interchangeable,
finished. `mutant-plant.txt` recorded that the kitchen faucet writes
VAR[166] = 1 and the swimming pool writes 2, because the plant only grows
on 2; what nothing recorded is who else reads that variable. Object 85's
Open does: with the jar inside, VAR[166] == 2, and script 60 still counting
its 3600-jiffy cooling minute, opening the door is radioactive steam --
VAR[95] = 1 and script 61 on the spot. `microwave.txt` has been running the
identical oven on faucet water since it was written, and the only
difference between its "Ouch! It's still too hot!" and a tombstone is which
water went in. The file is `mutant-plant.txt` verbatim to the kitchen
re-entry -- that trunk already fills the jar at the pool -- and then five
clicks. Both fatal clicks are `move 128,76`, microwave.txt's
oven-not-contents coordinate: the first Open makes object 83 touchable and
nothing untouches it, so the oven's centre answers as the jar even with the
door shut.

**`hamster.txt`** (VAR[95] = 3) cost three lessons:

- **The hamster's Get is the meanest script in the game.** Object 34's
  verb 14 forces VAR[106] to 0 before calling script 116, so the window
  Weird Ed holds open while asking about his plans never applies to his
  own hamster -- being his friend makes no difference, and only his
  absence works.
- **The escort window is not safe without the package.** The first version
  borrowed `telescope.txt`'s trick -- Bernard grabs the hamster under Ed's
  nose, Razor robs the empty room during the escort -- and lost Razor to
  it: `telescope.txt` had handed the package over first, and with the
  patrol still on, Ed's walk back from the dungeon finds any kid it
  passes, including one standing politely in his room. The version that
  works sacrifices nobody. Razor waits out the doorbell in room 21 -- one
  door from the cage, on none of Ed's routes, and outside rooms 1 and 26
  where the bell refuses to ring -- robs the room while Ed answers it, and
  hides again while Ed carries his own package home.
- **Ed shuts doors behind him wherever he goes.** The front door on his
  way to the porch, kitchen doors 68 and 81 after his snack, and now his
  own door 462 when he comes home with the package: the walk back up to
  return the hamster meets it shut, with the usual no-message stop.

The kitchen half is script bookkeeping: Use hamster on the oven re-issues
itself as Use on object 85, which is script 59 -- the hamster goes in and
VAR[85] becomes 1, the one value script 74 answers with script 17 rather
than the ordinary cook. Script 17 is the swap, object 86 behind the glass
becoming object 87, "exploded hamster", at state 11 until the door opens.
Giving that back to its owner is object 87's own Give script: recipient
tested against actor 11, VAR[95] = 3, script 61. He breaks your neck, as
the FAQ has it -- and Bernard, who this version never even moves off the
mansion path, is the kid left alive to prove one death is not the game.

## The security keypad

`alarm.txt` is 224 steps, needs no puzzle solved and no kid spent, and
loses the whole game before frame 7,500 -- the cheapest coverage in the
suite of the most expensive thing a player can do. The FAQ's instruction
is "USE the keypad 4 times", and every word of it decodes into something
the bytecode means precisely:

- **"Go through the Steel Security Door" is load-bearing.** The keypad has
  a face on each side: object 500 in room 11 and object 540 in room 13,
  identical scripts. The room 11 face cannot be clicked, ever -- its 8x8
  box sits entirely inside the door's hit rectangle, and the door comes
  first in the object table, so every pixel of it answers as the door.
  The room 13 face is in the clear, which is what "move your cursor along
  the left side of the door until you find the Keypad" is telling a
  player whose engine will not tell them why nothing highlights.
- **The door shuts itself behind you**, so the first Use already takes
  the counting branch. (With the door open, a Use only slams both faces
  shut -- the alarm's idea of securing the corridor.)
- **Each counting Use is a security challenge nobody can pass.** Script
  167 rolls a fresh code into VAR[63..66] -- eleven getRandomNr-and-
  arithmetic steps -- and puts the room 43 number pad on screen, the same
  close-up the telephone, the wall safe, the police radio and the lab
  door all share. The code was invented that instant and displayed to no
  one; the replay types 1111 and is refused like anybody would be. Note
  for the golden: those rolls consume the RNG, so any step added before
  this file's keypad legs re-rolls every code after it.
- **Failing is free; persistence is fatal.** VAR[192] counts Uses, not
  wrong codes. The fourth Use never shows a pad at all: script 62, every
  actor into room 0, all 255 owners cleared -- `expect owner 55 0` is the
  front-door key going wherever dead games go -- and room 47 with the
  losing screen. That is the same script `poolside.txt` reaches by
  meltdown, by the only other road in the game that leads to it.

After the keypad's Use, the ego is standing at its walk point on the far
right of room 13 with the camera along, so each session starts with one
hop left to bring the keypad back on screen. Everything else is the
`opening.txt` trunk plus the front door.

## The fourth view

`fourth-view.txt` is the union of two trunks, because the telescope's last
setting needs both at once: `mutant-plant.txt`'s (the fruit drinks, the
pool water, the plant, and Bernard parked in the living room) for room 28,
and `telephone.txt`'s whole middle (the yellow key, the Hunk-O-Matic, the
garage, the tools, the phone, Edna, the ladder) for the painting in room 9.
Script 23 at VAR[164] == 3 tests object 218: pulled aside, it hides object
555 and the eyepiece shows the wall safe's combination -- the digits script
1 rolled at boot, scrawled on Mrs. Pelligrini's window next to her spider,
which is this game's idea of how a player learns the code. The two slot
credits are dime 211, lying unguarded in Dr Fred's own room, and one bank
dime robbed during the doorbell exactly as `hamster.txt` does it -- with
one addition: this raid breaks the bank on the way, so it is still in room
26 when script 95's doorstep scene takes the camera, and it waits that out
from inside before leaving. Nobody is spent. The trunk asserts 2275 and
1230 before the intro finishes, and `telephone.txt`'s dialling legs are
donated digit for digit because its boot rolls are the same rolls.

**The first working run showed the spider and no digits, and the reason is
the seventh engine defect -- the largest yet.** The engine had a complete
object-image pipeline: a draw queue, an RLE decoder, and a composed copy
of the NES nametable that every drawn object is patched into. No code path
ever rendered the composed copy. Four small pieces were missing at once:

- the room renderer read the *pristine* nametable, so patches never showed;
- nothing queued intrinsic-state objects at room load (ScummVM's
  `drawRoomObjects()`, descending, behind the same parent-chain test the
  hit test uses) -- so a bit set in another room, like the boot-lit digits
  of room 34, was never drawn in this one;
- the headless host never consumed the queue at all -- the cartridge
  composes every frame, the host composed once, at screenshot time, with
  whatever the last `pickupObject`'s clear had left in the queue;
- and a save's load cleared the queue *after* the room setup that should
  have filled it, so a restore came back with every open door painted shut.

No check could see any of it: `check-gfx.sh` compares backgrounds, the
state hashes cover variables and objects, and the trace compares
instructions. Every object image that looked right on screen was
background art or a costume. The combination in room 34 is the one image
in the game with no background twin -- which is why a replay that paid two
dimes to look at it is what finally made the gap visible, and why "look at
the screen" is in the habits list. The fix also un-broke the opposite
direction: the front yard's three tombstone *covers* -- state 10 from
boot -- now draw, so the yard shows one tombstone after one death instead
of the whole family plot from frame one. The state hashes never moved;
every golden survived both halves of the change untouched. Worth
re-verifying on hardware, since the cartridge now composes object images
it never had before.

The far end of the kitchen belongs to Edna. She is actor 10, script 153 puts
her there when the room loads, and script 37 grabs anyone who reaches walkbox
2 -- so the refrigerator, and the old batteries the flashlight needs, are
behind her. Being grabbed is the only way into room 4 that does not need a
puzzle solved first, and `kitchen.txt` ends there deliberately: it is the only
room change in any of these replays that no click of the player's caused.

Room 5 is dark on arrival and script 2 answers everything with "It's too dark
to read." until lamp 328 is turned on -- which sets VAR[134] rather than an
object state, so `--objects` does not show it and only `expect var 134 1` can
assert it.

Dark is not a room property, it is a decision script 55 makes on entry to every
indoor room, and the value it writes is VAR[12]:

| VAR[12] | means |
|---|---|
| 11 | the room is lit |
| 0 | the room is dark: the screen is solid black |
| 12 | dark, with a lit flashlight owned by someone standing in it |

Rooms 4, 5 and 8 are the ones these replays reach in state 0. That matters when
writing one, because a dark room is *black* -- not dimmed -- so a screenshot
taken there shows nothing but the ego and the interface, and `--objects` is the
only way to see what is in the room. It also matters when reading a refusal:
room 5's is a script check on VAR[134] and has nothing to do with VAR[12], so
the two can disagree and a room can be visibly lit and still answer "It's too
dark to read."

`expect var 12` is the whole of what a replay can assert about lighting -- the
state hash covers variables, not pixels. Telling 0 from 12 on screen needs
`--screenshot`, and the last three checkpoints of `dungeon.txt` are there to
mark the place where that is worth doing.

`--map` says where the rest is. The shape of it, for planning:

- **The house.** 10 the entry hall is the hub: 1 the yard, 7 the kitchen, 3
  the living room, 11 upstairs and 8 through the middle door. 11 reaches 14,
  17 and 13 (the steel security door); 13 reaches 12, 18 and 22; 12 reaches
  23 and 38, and 38 is the second hub with five doors of its own.
- **The dungeon.** 8 connects the entry hall to 4, and 4 to 31. That makes 8
  the way out of the dungeon, and it is one door from the front hall.
- **The grounds.** 1 also goes down to 29 through the grating, and 29 is where
  the puddle of developer is. 6 is the outdoor hub -- 2, 16, 36, 52 -- and 16
  holds the tools the grating needs, which is the long way round to a room
  one click from the start. The only way out to 6 is the pantry's back door,
  object 125, and the only thing that unlocks it is the silver key in room 8.
- Rooms 32-35, 39-43, 46-50, 53 and 54 have no exits in their own scripts:
  they are close-ups and cutscene rooms, entered and left by a global script,
  the way 40 is for the television. 43 is the telephone and safe keypad and 26
  is Weird Ed's room, which script 87 shows on a timer of its own -- so a room
  change that no click caused can happen anywhere outdoors, and a `wait iface`
  rather than a frame count is what survives it.

Four real rooms are left, and none of them is a walk:

- **28**, through the hatch in room 27, needs VAR[174] -- the lovely plant in
  room 12 watered and grown. `tentacle.txt` asserts the refusal.
- **51 and 30** are a closed loop from the outside. The cement slab out of the
  garage is opened from room 51's side and nowhere else, and room 51 is reached
  from room 30, which is loaded by script 147 -- which is started by an object
  in **room 31**. So both are behind the dungeon's inner door.
- **52** needs VAR[152], and the only thing that sets it is script 130, which is
  the rocket: object 340, the Weird Edsel, answering Use in the garage.

Room 31 itself is no longer unvisited -- `poolside.txt` sees it, because
draining the pool takes the camera there for Dr Fred's reaction. What is not
done is *walking* into it, which is the dungeon door below. The glowing key
that door needs is now proven obtainable: `poolside.txt` ends holding it.

### The meltdown, and the order everything has to happen in

`poolside.txt` loses the game because the pool cannot stay empty. That is not
the whole story, and the missing half is the first instruction of script 12:

```
0005  0F  o2_ifStateIntrinsicOn     163 -> 0040      ; 0040 is stopObjectCode
```

Object 163 is the dungeon's inner door. `o2_ifStateIntrinsicOn` jumps when the
bit **is** set, so if that door is already open the meltdown timer stops before
it starts. Drain the pool with the laboratory open and there is no fuse at all.

That makes the endgame one ordered chain rather than four separate problems,
and the order is forced:

1. Drain the pool. Two minutes start.
2. Run to room 2 and take the glowing key. `poolside.txt` does this and gets
   back to the ladder with about a minute to spare.
3. Return to room 29 and turn the valve **off**. Refilling calls script 13,
   which stops the meltdown -- and re-covers the ladder, which no longer
   matters. This is the step `poolside.txt` does not take.
4. Open the dungeon: glowing key on both padlocks, Open the outer door, then
   0000 on the keypad. Object 163 is now intrinsic-on.
5. Drain the pool again. Script 12 sees 163 and stops immediately.
6. Room 31 by the door, and through it script 147 to room 30, and 51 beyond.

Steps 4 to 6 need a kid *in the dungeon* holding the glowing key, and the kid
who fetched it is outdoors. Room 4 is entered by being caught by Edna (once
only, and `telephone.txt` spends that on Dave) or through door 155 from the
basement while somebody else holds the loose brick -- which is `dungeon.txt`.
So the file that does this needs the outdoor half of `telephone.txt` and the
three-kid choreography of `dungeon.txt` in the same run.

**This is derived from the bytecode and has not been driven.** The polarity of
that one jump is the whole of the argument, so check it first: it is the same
`if_state_not_zero_common` that made the water valve behave as observed, which
is the only reason to trust it. Room 52 is separate and needs VAR[152], which
only script 130 -- the rocket, from Use on the Weird Edsel -- ever sets.

**Room 31, through the dungeon's inner door, is not.** It is mapped and it is
the last real puzzle left, so it is written out here:

- Object 160, the outer door, is locked, and objects 161 and 162 -- a padlock
  each at top and bottom -- are its children while it is. Both take Use with
  object 141, and object 160 unlocks only once *both* are open: each padlock's
  script tests the other before clearing the lock bit.
- Object 141 is the glowing key, and it is in room 2. Room 2 is off room 6, so
  the dungeon's inner door is behind the outdoor branch and therefore behind
  the pantry, the silver key and everything in `telephone.txt`.
- Object 163, the inner door itself, is a child of 160 at state 8 -- invisible
  until the outer one is open, which is why `point 163` in the dungeon lands on
  the outer door instead and answers "The door is locked."
- Its Open runs script 46, which is **script 44 a third time**: the same keypad
  room, with the combination in VAR[59..62]. Those four are zero at boot, so
  the code is 0000 -- *until somebody fixes the arcade machines*. Script 102
  then writes one of 7572, 5858, 3301 and 8640 into them, and the 0000 that
  every file here opens the laboratory with stops being the answer. Geluf knew:
  his section 11 says "the code for the inner door to the lab will always be
  0000 unless you fix the Arcades, so don't fix them."

  This entry used to say those four were never written by any script in the
  game, and cited the search that proved it: `--grep "VAR[59]"` found exactly
  one instruction and it was the read. The search was the mistake.
  `setVarRange` rendered its targets as `VAR[59..62] =`, and "VAR[59..62]" does
  not contain "VAR[59]" -- the write was three characters outside the needle,
  in the one opcode whose listing did not name the variables it assigns.
  `disasm.py` prints a range as one `VAR[n] = v` per variable now, so the same
  needle finds all four writes, and so does a plain `grep -rn` over
  `build/dis`, which is the form step 2 of the method above actually uses.

  It was the only opcode with the problem, because it is the only one that
  assigns more than one variable, and all five uses of it in the game are
  four-digit codes: the telephone (VAR[51..54]), the wall safe (VAR[55..58]),
  this door (VAR[59..62]) and the police radio (VAR[77..80]). The shape is
  worth keeping though, because it is not a bug you would ever see: **a search
  that returns something reads as a search that worked.** One hit for "who
  writes this variable" should have been the suspicious answer, not the
  convincing one -- a variable that is read but never written is a strange
  thing for a shipped game to contain.

So it needs a kid who has been outdoors, and a kid in the dungeon, which is two
kids and most of `telephone.txt` before it starts.

## The way to room 9

`telephone.txt` drives this, and what follows is the map it was written from.
It now runs to the end of the chain: **VAR[85] == 6**, the jar (4) and the
envelope (2) in the oven together, which is the only value script 58 tests
before setting VAR[81] and handing off to scripts 84 and 81. `microwave.txt`
reaches 4 and stops, because the missing 2 is object 222 and object 222 is in
the wall safe in room 9.

One detail of the encoding is worth having, because it looks like a bug in the
extractor and is not: object 222's name in ROM is `envelope` followed by eleven
spaces. The padding is the rename table's, not the interface's -- script 84 can
write `memoir in stamped envelope` into the same slot, and the game reserves the
room up front.

`tentacle.txt` gets five of the seven doors there, and the last two are worth
writing down because each is a separate puzzle:

1. **10 -> 11 -> 13** is free. The steel security door has no lock; Open and
   Go To is the whole of it.
2. **13 -> 12** is free too. Its stairs refuse only when VAR[105] is 1, and
   VAR[105] is the Green Tentacle: room 12 sets it through script 51 on entry
   and clears it again on the way out, so it is 1 exactly while somebody is
   standing in the room with an unfed tentacle. The refusal reads "that
   monster's got my friend!", which is misleading -- nothing has been taken.
3. **12 -> 38** is the Green Tentacle, and `tentacle.txt` does it: give it
   the bowl of wax fruit from the art studio -- script 103 short-circuits its
   food count to seven for object 198 alone -- and then something to drink,
   which is the can of Pepsi from the refrigerator.
4. **38 -> 19** is Edna. Script 38 sends her here after she catches someone
   in the kitchen, script 36 has her across the room in two seconds, and door
   461's own Go To puts her at the top of the ladder the moment it finds her
   in room 19. Racing her does not work at any timing tried.
5. **19 -> 9** is the ladder, and it is free once room 19 is survivable.

Edna is got rid of with the telephone in room 5: object 136's Use runs script
30, which dials, and a correct number runs script 35 -- which sets VAR[161],
and script 36 returns immediately while it holds. Everything else about door
461 stays as it was: its Go To still repositions her at the top of the ladder
if it finds her in room 19, *except* when script 35 is running, which is the
one branch the whole chain turns on.

Three things stand between that and a replay, and the second of them was not
visible from here:

- **The phone is broken.** Object 136 is state 12 and answers Use with "It
  seems to be broken." Its verb 6 is Fix -- a verb the grid does not have, and
  the sentence that reaches it is "Use tools on phone", because object 152's
  own Use script issues `doSentence 6 136 152`. Verb 6 also tests VAR[0]
  against 7 and 5 before it looks at the tools at all, so only two of the six
  kids can do it; Bernard is the one in the standard party.
- **The tools are locked in a car.** Object 152 is in room 16, but it is inside
  object 151, the trunk of the Weird Edsel, at parent state 8 -- and the trunk
  wants object 215, the yellow key, which is in room 20, which is out through
  room 21 off room 38. So the errand that opens the *ground* floor starts on
  the *top* one. The garage door in front of the car is a second gate again:
  object 144 reads a bit out of array 2944 indexed by the ego, and only the
  Hunk-O-Matic in room 25 sets it. That same bit is what the front yard's
  grating tests, which is the answer to a refusal `front-yard.txt` has been
  recording since it was written.
- **The numbers are random.** Script 1 rolls `getRandomNr VAR[111] = 4` at boot
  and writes one of 5235, 1547, 2275, 3444 and 7537 into VAR[51..54] from a
  different branch per outcome, lighting the matching note object as it goes;
  it does the same for the wall safe into VAR[55..58]. Our RNG is
  deterministic, so both are dialable -- but the value depends on when the roll
  happens, which depends on the frame the replay presses START, so it is a fact
  about one replay rather than about the build. `MM_WATCH_VAR=51` over the
  first ninety steps of a file prints what that file will get. Assert them with
  `expect var 51` at the top, where a change to seeding fails legibly, rather
  than at the keypad, where it only says the number was refused.

And, like the gargoyle and the loose brick, the phone needs two kids: script 35
waits for Edna to be in room 19 before it starts, and the phone is in room 5,
which is five rooms from the ladder. One kid dials while the other is already
standing at door 461 -- and it works because script 34, which hangs up the
moment the dialler moves, watches the *dialler*, not the ego. Switching kids
leaves the receiver off the hook, which is the third time this game builds a
puzzle on that and the first where what is held open is a script.

Getting Edna into room 19 needs nothing at all: script 40 moves her there on
its own once nobody is standing near her in room 38, which has already happened
by the time anyone climbs the stairs. The replay asserts that rather than
arranging it.

The cassette tape and record in the music room both answer "I can't pick that
up" for the same reason the one in the living-room cabinet does: state bit 2.
