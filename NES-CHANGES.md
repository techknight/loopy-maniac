# What's different from the NES

Fidelity is this port's default: the interpreter is verified opcode-for-opcode
against ScummVM running the same ROM, and where the NES original is quirky the
quirk is normally kept — the inventory walks its list backwards, brackets
cannot be drawn because the charset maps them to the space tile, pausing goes
through script 4 the way Start did on the console. This file is the list of
every place the port *deliberately* behaves differently from the NES cartridge.
If a difference is not listed here, it is a bug.

## Interface

- **The inventory's down arrow appears only when an item is actually hidden.**
  The NES shows it as soon as a second row exists — ScummVM's
  `isNES ? 2 : 4` in `redrawV2Inventory` — so carrying three items puts a
  down arrow on screen with all three already visible, and clicking it
  scrolls a row for no reason. This port uses the `offset + 4 < count` test
  every other SCUMM v2 platform uses, in both the drawing and the click guard
  (`src/verbs.c`, `src/input.c`). Clicking the arrow still scrolls one row of
  two, exactly as the NES does; the D button turns whole pages of four.

- **Clicking an inventory slot picks the item displayed in that slot.**
  ScummVM's NES rendering walks the inventory backwards, but its click
  handling (`checkV2Inventory`) walks forwards on every platform — with more
  than one item carried, the slot clicked and the item taken disagree, and
  clicking the first slot picks the last item. This port matches the display,
  which is what the slot the player clicked on says it will do. Whether the
  real cartridge's own 6502 front-end shared ScummVM's inconsistency is
  unverified; if hardware ever shows it did, this stays a divergence by
  choice.

## Controls

The NES had a d-pad and two buttons driving a cursor; the Loopy has a
six-button pad and the XN-110 mouse, so the whole scheme is an addition rather
than a transcription — the full tables are in the README's **Controls**
section. The pieces with no NES counterpart at all:

- Cursor speed policy: a tap moves exactly 1 px, a hold ramps 25 → 75 px/s,
  and R boosts to 150 px/s from the first moment.
- **C** cycles the sentence verb, **D** turns inventory pages — one button
  each, wrapping.
- **B** is skip-only (cutscenes), never a click.
- The XN-110 mouse is a full peripheral: same cursor, same clicks, hot-swap
  with the pad, right button skips, and a 16×8 px hotspot in the top-right
  corner opens the pause menu so a mouse-only player can reach saving.

## Additions

- **Quicksave and quickload**, on L+Left / L+Right. The quicksave lives in a
  second SRAM slot at `0x1000` that the game's own save screen knows nothing
  about; the two slots are independent.
- **An engine status line** in the blank row between the verb grid and the
  inventory — a row the layout has and the game never writes. It carries
  engine messages (quicksave/quickload confirmations) for about three
  seconds.
- **The LOOPY CAM.** A new inventory item — object 700, a number the ROM's
  data never uses — that Jeff carries by default, added because the Loopy has
  a sticker printer and Maniac Mansion has an ace photographer to be
  unimpressed by it. The engine seeds it the first time Jeff is the ego,
  answers READ with a per-kid line of its own (no ROM script runs), and
  answers USE by freezing the game under a camera viewfinder: the cursor
  aims a reticle, R/L (or the ZOOM IN / ZOOM OUT labels, for the mouse)
  resize it through four framings, A or a click in the scene prints the
  framed region to the sticker printer, B or a right click resumes play
  exactly where it stopped. While the viewfinder is up the verb grid shows
  its instructions — matched to the plugged-in device, since a mouse player
  has no R or L and a pad player nothing to click — the inventory rows its
  status, and every other control —
  Start, quicksave, verb and inventory cycling — is disconnected. GIVE works
  through the game's own script, so the other kids can hold and READ it.
  Printing supports the standard XS-11 cassette (the XS-14 four-up prints
  the same window as four small stickers); the XS-31 VHS cassette is
  refused by name. Two quirks are deliberate: in a dark room the flashlight
  follows the cursor even while frozen (the viewfinder sees what the player
  sees), and holding L freezes d-pad aiming because L is elsewhere a
  modifier — L is a tap. Music pauses with the world, and the whole mode is
  transient: never saved, invisible to the replay state hash.
- **Jeff has a way past the Purple Tentacle, and it costs a sticker.**
  Geluf's FAQ is blunt: Jeff and Dave are the two kids with no route past
  the door in room 31, and nobody ever picks Jeff for it. The camera in his
  pocket is now the fifth answer: photograph the monster where he stands,
  print — a successful print with him in the frame mints a **sticker**
  (object 701) into the photographer's pocket, and on real hardware that
  print is a real sticker; the route deliberately costs one — and GIVE him
  his own portrait. The scene that follows is script 199, the first script
  the ROM never shipped, hand-assembled into an empty slot of the archive's
  script directory (`gamescripts/199.txt`, `tools/asm_script.py`): he
  admires the suction cups, has one very Day-of-the-Tentacle thought —
  "Why guard this stupid rock when I could take over the world MYSELF?" —
  and quits, setting the same `VAR[151]` all four ROM routes converge on.
  The other four doors are untouched; `test/inputs/win-jeff.txt` finishes
  the game this way, and it is the shortest win in the suite.

## Omissions, and things deliberately deferred

- **The room-entry wipe is implemented and switched off.** On the NES every
  room change redraws under a visible stall — not an effect but the VRAM
  budget showing through, since SCUMM v2 has no transition opcode. It is
  transcribed from the 6502 with the stall intact and parked behind `WIPE=1`
  (see `src/gfx.h`); the port otherwise cuts rooms instantly.
- **The cartridge is currently silent.** `LP_AUDIO_DISABLED` in
  `platform/lp_sound.c` holds audio off until the project's sound pass. The
  engine above it is fully wired — the desktop harness hears every note —
  so this is one define, not a missing feature.
- **`o5_isSoundRunning` answers 0.** The game asks 34 times, always about the
  ego's theme; answering truthfully moves VM state and therefore every
  golden, so the stub stays until a pass that intends to move them.
- **The Jaleco and LucasFilm logo screens do not appear.** They are drawn by
  the NES cartridge's native 6502 front-end before the SCUMM interpreter
  starts and are not in the SCUMM data this port runs; ScummVM starts at
  "Twenty years ago today..." exactly as this port does. Listed here because
  a player will notice, though it is not fixable from the data we have.
