//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Screen layout and the NES background renderer.
//

#ifndef __MM_GFX_H__
#define __MM_GFX_H__

#include <stdint.h>

#include "mm.h"

// Screen bands, matching ScummVM's initScreens(16, 144) for the NES build.
// The room occupies exactly sixteen tile rows in the middle of the field.
#define MM_BANNER_TOP  0
#define MM_BANNER_H    16
#define MM_TEXT_TOP    16
#define MM_TEXT_H      16
#define MM_ROOM_TOP    32
#define MM_ROOM_H      128
#define MM_VERB_TOP    160
#define MM_VERB_H      80

// Framebuffer bytes are *logical palette slots*, not raw NES colour indices.
//
// ScummVM stores 0x00-0x3F and resolves the active sub-palette per pixel,
// because it must map through a 64-entry host palette. That per-pixel lookup
// is the last thing wanted in the innermost blit loop of a cacheless 16 MHz
// part. The Loopy palette has 256 entries and only 32 need to be live, so:
//
//   slots  0-15   background: sub-palette * 4 + pixel
//   slots 16-31   sprites:    sub-palette * 4 + pixel
//   slots 64-127  the full 64-colour NES palette, for the few places that
//                 name an absolute colour (NES black, borders)
//
// Emitting a pixel then costs an OR against a constant, and changing the room
// palette is 32 register writes rather than a repaint.
// Every glyph is one tile wide; the charset has no proportional widths.
// Named here because the interface has to lay text out without reaching into
// the renderer for it.
#define MM_GLYPH_W 8

#define MM_SLOT_BG_BASE   0
#define MM_SLOT_SPR_BASE  16
#define MM_SLOT_NES_BASE  64

// NES black is palette index 0x1D, not 0.
#define MM_NES_BLACK 0x1D

//
// Write four pixels at once into the framebuffer.
//
// This is the one place a wide store is legitimate. The endianness rule that
// scripts/regress.sh enforces is about *resource* data: SCUMM stores its
// operands little-endian and the SH-1 traps unaligned word loads, so casting a
// resource pointer is a CPU address error waiting to happen. The framebuffer
// is neither -- it is our own RAM, four-byte aligned by construction, holding
// bytes we just produced. The MM_ALIGNED token exempts these lines from the
// check, so the guard keeps its teeth everywhere else.
//
#define MM_ALIGNED_STORE32(p, v) (*(uint32_t *) (p) = (v))   /* MM_ALIGNED */

#define MM_STRIP_W     8
#define MM_NUM_STRIPS  (MM_SCREEN_W / MM_STRIP_W)   // 32

// Decoded background state for the current room. Exposed because the costume
// renderer in M3 needs the mask; nothing else should reach into it.
struct mm_nes_gfx {
	uint8_t nametable[16][64];
	uint8_t nametable_obj[16][64];
	uint8_t attributes[64];
	uint8_t attributes_obj[64];
	uint8_t masktable[16][8];
	uint8_t masktable_obj[16][8];
	uint8_t palette[16];        // NES colour indices for the four sub-palettes
	const uint8_t *pat;         // background pattern table, in ROM
	uint16_t width;             // room width in tiles
	uint8_t start_strip;        // narrow rooms are centred
	uint8_t has_mask;
	uint8_t obj_x;
};

extern struct mm_nes_gfx mm_gfx;

int mm_is_light_on(void);
int mm_is_flashlight_on(void);

void mm_gfx_room_changed(const uint8_t *room);
//
// The screen wipe, in strips per frame. OFF unless MM_ROOM_WIPE is defined --
// `make WIPE=1`, on either target.
//
// It is off because it is faithful. Reproducing it properly means reproducing
// the *stall*, not just the sweep: the interpreter stops dead for the whole
// quarter-second, because that is what the original does. That is a real cost
// paid on every room change for something the player is told nothing by, and
// whether it belongs in a port that is not otherwise pretending to be an NES
// is a judgement call rather than a correctness one. The flag is here so the
// answer can be changed without any of it having to be worked out again.
//
// It also moves the goldens when enabled, for the same reason -- every script
// waiting behind a room change resumes a dozen frames later -- so the recorded
// checkpoints belong to the default build.
//
// Not an effect the game asks for -- there is no transition opcode anywhere in
// SCUMM v2, and ScummVM plays this game with no room transition at all. It is
// the NES engine's VRAM budget showing through. Every video update on that
// machine goes through a sixteen-entry job queue drained one job per frame
// ($6EBE, dispatched from $8352), and the callers enqueue a job and then block
// until it completes ($E410 then $E449). The full-screen redraw a room change
// triggers is a loop -- $810A -- that walks the room two columns at a time,
// waiting a frame for each:
//
//     LDA $72BB : STA $17          ; first column
//     LDA $72B9 : STA $6D3F        ; room width, in columns
//   loop:
//     INC $17 : INC $17            ; two columns on
//     LDX $17 : LDA #$08
//     JSR $E410 : JSR $E449        ; enqueue, then wait a frame for it
//     DEC $6D3F : DEC $6D3F
//     BNE loop
//
// so the room sweeps in from the left over half as many frames as it is
// columns wide -- fourteen for a twenty-eight-column room, about a quarter of
// a second. The room is blanked to $1D, the NES palette's black, immediately
// before ($DF44), which is what makes it a wipe rather than a redraw over the
// old picture.
//
// A cartridge that composes the whole framebuffer in RAM and DMAs it has no
// such budget and so no such wipe, which is why this has to be put back
// deliberately.
//
#define MM_ROOM_REVEAL_STEP 2

void mm_draw_status_string(uint8_t *framebuffer, int pitch, int x, int y,
                           const uint8_t *text, uint8_t nes_colour);

void mm_gfx_reset_objects(void);
void mm_gfx_decode_object(const uint8_t *ptr, int xpos, int ypos,
                          int width, int height);

// Render one 8-pixel column of tiles as palette slots. mask_out may be NULL.
void mm_gfx_draw_strip(uint8_t *dst, int pitch, int strip, int top, int height,
                       uint8_t *mask_out, int mask_pitch, int object_mode);

void mm_gfx_draw_strip_mask(uint8_t *dst, int pitch, int strip, int top,
                            int height, int object_mode);

// The 16 NES colour indices to load into background palette slots 0-15.
const uint8_t *mm_gfx_background_palette(void);

// Paint the visible part of the room into the framebuffer.
void mm_draw_room(uint8_t *framebuffer, int pitch);

// Compose a whole frame: background, then actors, then the message line.
void mm_draw_screen(uint8_t *framebuffer, int pitch);

// The z-plane built by mm_draw_room: one bit per pixel, set where scenery is
// in front of actors.
const uint8_t *mm_zmask(void);

// Text (src/gfx_charset.c).
int mm_draw_char(uint8_t *framebuffer, int pitch, int x, int y, int chr,
                 int highlight);
void mm_draw_string(uint8_t *framebuffer, int pitch, int x, int y,
                    const uint8_t *text, int highlight);
void mm_draw_message(uint8_t *framebuffer, int pitch);

// Where the camera is, in pixels. Clamped to the room.
int mm_camera_x(void);

// Advance the camera and publish VAR_CAMERA_POS_X. Called once per frame.
void mm_update_camera(void);
void mm_publish_camera(void);
void mm_set_camera_at(int pos_x);
void mm_set_camera_at_ex(int pos_x);
void mm_pan_camera_to(int pos_x);
void mm_set_camera_follows(struct mm_actor *a);
void mm_actor_follow_camera(struct mm_actor *a);

#endif
