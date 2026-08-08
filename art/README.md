# art/ -- PNG overrides for room graphics

Drop edited PNGs here and `make` splices them into the game. This is how the
pause/save screen (room 50) or any other room gets restyled from Photoshop.

## Workflow

```sh
# 1. Get editable PNGs for a room (50 = the pause/save screen):
python3 tools/export_room.py build/mmres.bin 50 --out art/

# 2. Edit art/room50.png and/or art/room50-objNNN.png in Photoshop.
#    Save as PNG (RGB is fine -- colours are snapped back automatically).
#    Delete any exported file you did not change; missing files fall back
#    to the original art.

# 3. Rebuild. The overrides are spliced into build/mmres.bin:
make
```

After a build, **look at `build/art-preview/`**: `room-NN.png` (and
`-objNNN` / `-composed`) is exactly what the console will render, and
`room-NN.txt` reports everything the importer had to do to your art to make
it fit the hardware. `make assets` alone is enough to refresh the preview.

## File naming

| File | Meaning |
|---|---|
| `roomNN.png` | room background, width x 128 (224 x 128 for room 50) |
| `roomNN-objNNN.png` | one object image (e.g. the pause menu's buttons), position and size fixed |
| `roomNN-composed.png` | exported reference of the full screen; ignored on import |

## Hardware constraints (auto-fixed, reported)

- Colours must come from the NES's fixed 64-colour palette; anything else is
  snapped to the nearest entry.
- Each 16x16-pixel block uses one of four 4-colour sub-palettes, shared by
  the whole room (background and objects together). The importer solves the
  assignment; if the art needs more than four 4-colour sets, the nearest
  colours are merged and the report says which blocks lost what.
- The room is built from 8x8 tiles: at most 256 distinct tiles including the
  98 shared base tiles (text glyphs live there and are never evicted). Art
  too detailed to fit is a build error with the counts.
- Objects keep their position and size; only pixels are editable. Objects
  one tile-row tall (e.g. pause-menu buttons 541/545) cannot carry their own
  sub-palette, so their colours must fit the background's palette for those
  blocks -- and taller objects have the same tie on any row or column their
  attribute patch cannot reach (odd-aligned edges). Practical rule: when
  recolouring a shared colour, recolour it in the background *and* every
  object PNG that shows it, or the importer will have to merge colours and
  the report will say so.

Everything you do not override round-trips byte-identically --
`./scripts/check-art.sh` proves that across all 54 rooms.
