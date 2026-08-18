// This program is free software; you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation; either version 2 of the License, or (at your option)
// any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.

#ifndef MM_LOOPYCAM_H
#define MM_LOOPYCAM_H

#include <stdint.h>

//
// The LOOPY CAM: a synthetic inventory item that photographs the screen to
// the Loopy's sticker printer. It exists nowhere in the NES ROM -- the number
// is picked from the range the game's data never uses (30..564 are real
// objects, the tables run to 775) -- so its name, preposition and verb
// behaviour are special-cased at the engine level rather than read from a
// code block. See NES-CHANGES.md.
//
#define MM_OBJ_LOOPY_CAM 700

// The sticker of the Purple Tentacle: minted into the photographer's
// inventory when a print SUCCEEDS with actor 13 inside the reticle -- the
// in-game sticker and the physical one in the player's hand are the same
// event, deliberately, so Jeff's route past the tentacle costs one real
// sticker on hardware. Giving it to him in room 31 runs the injected scene
// script (gamescripts/199.txt).
#define MM_OBJ_STICKER 701
#define MM_SCRIPT_STICKER 199

int  mm_loopycam_active(void);

// Once per interpreter step, from the top of mm_step_frame(): seeds the cam
// into Jeff's inventory the first time he is the ego, and finishes a pending
// print. Runs before (and regardless of) the frozen-VM early return.
void mm_loopycam_frame(void);

// The sentence intercept: returns nonzero if the sentence was the cam's READ
// or USE, or the sticker given to the Purple Tentacle, and has been handled
// -- in which case script 2 must not run.
int  mm_loopycam_sentence(int verb, int object_a, int object_b);

// Which device the band speaks to: nonzero for the mouse layout. The
// platform calls this whenever it knows -- the cartridge on every input
// poll, so a hot-swap flips the band mid-mode.
void mm_loopycam_set_mouse(int present);

void mm_loopycam_enter(void);
void mm_loopycam_exit(void);
void mm_loopycam_zoom(int dir);
void mm_loopycam_print_request(void);
void mm_loopycam_band_click(int x, int y);
void mm_loopycam_rect(int *x, int *y, int *w, int *h);

// Render-side hooks, both called after mm_draw_screen() while the mode is
// active: the first captures the reticle rect from the clean compose (when a
// print is armed), the second draws the reticle outline over it. Order
// matters -- the capture must never contain the outline.
void mm_loopycam_after_compose(const uint8_t *framebuffer, int pitch);
void mm_loopycam_draw_overlay(uint8_t *framebuffer, int pitch);

// The interface band while the mode is active, called by mm_draw_verbs()
// after the black clear; and the mode's contribution to the band's repaint
// checksum, folded into ui_hash().
void mm_loopycam_draw_band(uint8_t *framebuffer, int pitch);
uint32_t mm_loopycam_ui_hash(uint32_t h);

// Successful prints since boot, for replay assertions.
int  mm_loopycam_prints(void);

// An engine-authored spoken line: everything decode_parse_string() publishes,
// from a C string instead of script bytes. The actor is a real actor number
// (the ego), never the 0xFF narrator.
void mm_say(int actor, const char *text);

#endif
