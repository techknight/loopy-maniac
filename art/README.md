# art/ -- overrides for room graphics

Drop edited art here and `make` splices it into the game. This is how the
pause/save screen (room 50) or any other room gets restyled from Photoshop.

## Workflow

```sh
# 1. Export the room as a layered PSD (50 = the pause/save screen):
python3 tools/export_room.py build/mmres.bin 50 --psd --out art/

# 2. Edit art/room50.psd in Photoshop and save.

# 3. Rebuild:
make
```

After a build, **look at `build/art-preview/`**: `room-NN.png` (and
`-objNNN` / `-composed`) is exactly what the console will render, and
`room-NN.txt` reports everything the importer had to do to your art to make
it fit the hardware. `make assets` alone is enough to refresh the preview.

## Getting back to the original

**Nothing in here can damage the game's art.** The NES ROM is the only source
of the original graphics, it is opened read-only, and every build re-extracts
from it and then applies whatever is in this directory on top. The one thing
that can be lost is your own work on the files here, so those are what to
keep a copy of.

To throw away an edit, delete the file and rebuild:

```sh
rm art/room50.psd
make            # or: make assets, if you only want the archive back
```

That really does restore the original, byte for byte -- the build tracks the
*list* of files here as well as their contents, so a deletion retriggers
extraction the same way an edit does.

Smaller undos, in increasing order of bluntness:

- **One object image**: switch that layer off. Hidden means "leave this
  alone", so its original art goes back into the game.
- **One room**: delete its file here, as above.
- **Everything**: delete every file here except this README.

### Getting a clean copy of the original art to work from

There is one trap worth knowing. `export_room.py` reads a *built archive*,
so once you have built with an override, exporting that room again hands
back your own edited art rather than the original. To get a genuinely clean
copy, extract an archive with no overrides applied and export from that:

```sh
python3 tools/extract_nes.py "../nes/Maniac Mansion (USA).unh" \
        --archive /tmp/pristine.bin
python3 tools/export_room.py /tmp/pristine.bin 50 --psd --out /tmp/clean
```

`/tmp/clean/room50.psd` is then the untouched original, whatever is in this
directory. Copy it over your working file, or open both and pull a layer
across.

## What the layers mean

| Layer | Meaning |
|---|---|
| `background` | the room with no objects drawn on it |
| `obj541`, `obj542`, ... | one object image each, at the position the game draws it |

The names are what the importer matches on, so keep them. Anything else you
add -- a scribble layer, a duplicate you renamed -- is merged into the
background, which is usually what you want; the report lists what it took.

**A layer starts switched on only if the game paints that object when you
walk into the room**, so the document opens showing the screen rather than
every object state stacked on top of each other. Most rooms open with some
object layers on and some off.

The save screen opens with *all* of them off, and that is correct: every
button, plate and label you see on that screen is background art. Objects
541-546 are the highlighted versions the game swaps in while the cursor is
over a button, plus one spare tile in the corner. Switch them all on and you
get a picture the game never draws -- two buttons lit as though selected,
and the New Game button blanked out under its own alternate appearance.

Four things follow:

- **To edit an object image, switch its layer on first.** Hidden means
  "leave this one alone", so an edit to a layer that stays off never reaches
  the game.
- **Hiding a layer never erases anything.** Hide the `objNNN` layers to see
  the background you are painting; hide `background` to work on an object
  only. A hidden layer keeps its original art.
- **Objects always draw on top**, whatever order the layers are in. That is
  the hardware: an object image overwrites the background tiles rather than
  blending with them.
- **A hidden object still constrains the colours.** Its original art is
  still in the game and still shares 16x16 blocks with the background, so
  recolouring the background out from under a hidden object is the one way
  to make the importer fight you. Recolour them together.

One consequence of all this is worth stating plainly: on the save screen,
restyling the menu means editing the **background** layer. The object layers
are only the highlight states.

Objects cannot be moved or resized -- position and size come from the room's
object table, not the image. If a room has art sitting past its right edge
the canvas is widened to fit it, with a guide marking where the room ends.

## PNGs instead

`--psd` is optional. Without it the same pixels come out as separate files,
which is the way to go if you would rather not work in Photoshop:

| File | Meaning |
|---|---|
| `roomNN.png` | room background, width x 128 (224 x 128 for room 50) |
| `roomNN-objNNN.png` | one object image |
| `roomNN-composed.png` | exported reference of the full screen; ignored on import |

Delete the files you did not change; missing ones fall back to the original
art. Don't mix the two forms for one room -- a `roomNN.psd` next to
`roomNN.png` is an error rather than a guess about which you meant.

## Hardware constraints (auto-fixed, reported)

- Colours must come from the NES's fixed 64-colour palette; anything else is
  snapped to the nearest entry.
- Each 16x16-pixel block uses one of four 4-colour sub-palettes, shared by
  the whole room (background and objects together). Guides in the PSD show
  that grid. The importer solves the assignment; if the art needs more than
  four 4-colour sets, the nearest colours are merged and the report says
  which blocks lost what.
- The room is built from 8x8 tiles: at most 256 distinct tiles including the
  98 shared base tiles (text glyphs live there and are never evicted). Art
  too detailed to fit is a build error with the counts. Recolouring is free
  -- it costs no tiles at all -- while redrawing shapes is what spends them.
- Objects one tile-row tall (e.g. pause-menu buttons 541/545) cannot carry
  their own sub-palette, and taller ones cannot on any row or column their
  attribute patch does not reach. Where that bites, their colours have to
  fit the background's palette for those blocks.

Photoshop features that live outside the pixels -- layer effects like drop
shadows, and adjustment layers -- are reported and *not* applied, because
the file records them as parameters for Photoshop to draw rather than as
image data. Rasterize or merge them before saving. 16-bit, Indexed and CMYK
documents are refused by name with the menu command that converts them back.

Everything you do not override round-trips byte-identically --
`./scripts/check-art.sh` proves that across all 54 rooms, through both the
PNG and the PSD path.
