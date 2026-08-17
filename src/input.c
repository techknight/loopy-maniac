//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Turning pointer input into SCUMM sentences.
//
// The engine never sees a button. It sees a *click area* -- scene, verb,
// inventory, sentence line -- plus a value, and runs script 4 with those as
// local variables. Everything the player can do goes through that one door,
// which is why the gamepad scheme below can be built entirely on top of a
// virtual cursor without the game knowing the difference.
//
// Screen geometry is transcribed from ScummEngine_v2::initNESMouseOver and
// checkExecVerbs. The NES layout differs from every other platform: the
// inventory starts 48 pixels into the verb area rather than 32, and is two
// columns of two rather than a single list.
//

#include <string.h>

#include "gfx.h"
#include "mm.h"
#include "vm/vars.h"

// Inventory hit boxes, relative to the top of the verb area.
#define INV_AREA_TOP    48
#define INV_LEFT_COL_L  16
#define INV_LEFT_COL_R  120
#define INV_RIGHT_COL_L 152
#define INV_RIGHT_COL_R 256
#define INV_ROW_H       8
#define INV_ARROW_UP_L  128
#define INV_ARROW_UP_R  136
#define INV_ARROW_DN_L  136
#define INV_ARROW_DN_R  144

// The sentence line occupies the first eight rows of the verb area.
#define SENTENCE_H 8

// Click codes passed to script 4: 1 for a primary click, 2 for secondary.
#define CLICK_CODE_PRIMARY   1
#define CLICK_CODE_SECONDARY 2

static int cursor_x = MM_SCREEN_W / 2;
static int cursor_y = MM_ROOM_TOP + MM_ROOM_H / 2;

int mm_cursor_x(void) { return cursor_x; }
int mm_cursor_y(void) { return cursor_y; }

void mm_set_cursor(int x, int y)
{
	if (x < 0)
		x = 0;
	if (x >= MM_SCREEN_W)
		x = MM_SCREEN_W - 1;
	if (y < 0)
		y = 0;
	if (y >= MM_SCREEN_H)
		y = MM_SCREEN_H - 1;

	cursor_x = x;
	cursor_y = y;
}

//
// Hand a click to the game.
//
// Script 4 is the verb script: it decides what a click means, assembles the
// sentence and eventually runs it. The three locals it reads are the click
// area, a value whose meaning depends on the area, and the button code.
//
void mm_run_input_script(int click_area, int value, int mode)
{
	int args[MM_NUM_SCRIPT_LOCAL];

	mm_write_var(MM_VAR_CLICK_AREA, click_area);

	switch (click_area) {
	case MM_CLICK_VERB:
		mm_write_var(MM_VAR_CLICK_VERB, value);
		break;
	case MM_CLICK_INVENTORY:
		mm_write_var(MM_VAR_CLICK_OBJECT, value);
		break;
	default:
		break;
	}

	memset(args, 0, sizeof args);
	args[0] = click_area;
	args[1] = value;
	args[2] = mode;

	mm_run_script(MM_VERB_SCRIPT, 0, 0, args);
}

//
// Which of the four inventory slots the cursor is over, or -1.
//
// ScummVM keeps this in _mouseOverBoxV2 and refreshes it once a frame from
// checkV2MouseOver; computing it on demand comes to the same thing here,
// because the cursor is always current. It exists for o2_findObject, which on
// NES answers with the item under the cursor when the room has nothing there
// -- and that is the only route by which a carried object ever becomes part of
// a sentence.
//
int mm_mouse_over_inventory(void)
{
	int rel_y = cursor_y - MM_VERB_TOP - INV_AREA_TOP;
	int row;

	if (!(mm.user_state & MM_USERSTATE_IFACE_INVENTORY))
		return -1;
	if (rel_y < 0)
		return -1;

	row = rel_y / INV_ROW_H;
	if (row > 1)
		return -1;

	if (cursor_x >= INV_LEFT_COL_L && cursor_x < INV_LEFT_COL_R)
		return row * 2;
	if (cursor_x >= INV_RIGHT_COL_L && cursor_x < INV_RIGHT_COL_R)
		return row * 2 + 1;

	return -1;
}

//
// Which inventory object a click at a point selects, if any.
//
// Two columns of two. The NES build iterates the inventory in reverse, which
// is why the index is counted back from the total rather than forward from
// zero -- get this wrong and the player picks up the wrong item.
//
// A deliberate divergence from ScummVM (NES-CHANGES.md keeps the list):
// redrawV2Inventory walks the list backwards for NES, but checkV2Inventory
// walks it forwards for every platform. With more than one item carried those
// two disagree, so clicking the first slot picks the last item. Matching the
// *display* is what a player expects, and what the slot they clicked on says
// it will do; matching ScummVM here would be reproducing an inconsistency
// rather than a behaviour. Worth revisiting against hardware.
//
static int check_inventory(int x, int y, int primary)
{
	int rel_y = y - MM_VERB_TOP - INV_AREA_TOP;
	int slot, count;

	if (rel_y < 0 || !primary)
		return 0;

	count = mm_inventory_count(mm_read_var(MM_VAR_EGO));

	// The scroll arrows come first and consume the click without naming an
	// object -- checkV2Inventory falls through to the item search after
	// adjusting the offset, which then finds nothing because the arrows sit
	// in the gap between the two columns. Both are on the first row, side
	// by side, which is a NES layout and not the stacked pair every other
	// platform has.
	if (rel_y < INV_ROW_H) {
		if (x >= INV_ARROW_UP_L && x < INV_ARROW_UP_R) {
			if (mm.inventory_offset >= 2)
				mm.inventory_offset -= 2;
			return 0;
		}
		if (x >= INV_ARROW_DN_L && x < INV_ARROW_DN_R) {
			// + 4, not the NES's + 2: the arrow only appears when
			// an item is actually hidden, and the guard must match
			// what draw_inventory() shows or an invisible arrow
			// would still take clicks. See NES-CHANGES.md.
			if (mm.inventory_offset + 4 < count)
				mm.inventory_offset += 2;
			return 0;
		}
	}

	slot = mm_mouse_over_inventory();
	if (slot < 0)
		return 0;

	return mm_find_inventory(mm_read_var(MM_VAR_EGO),
	                         count - mm.inventory_offset - slot);
}

//
// The verb under a point, or 0.
//
// Verbs place themselves through o2_verbOps, so this measures against the live
// table rather than a fixed grid.
//
static int find_verb_at(int x, int y)
{
	int slot;

	for (slot = 1; slot < MM_NUM_VERBS; slot++) {
		int vx, vy, len;

		if (!mm_verb_active(slot))
			continue;

		mm_verb_position(slot, &vx, &vy);
		len = (int) strlen(mm_verb_name(slot)) * 8;
		if (!len)
			continue;

		// vy is already an absolute screen coordinate -- o2_verbOps
		// stores the script's byte times eight and nothing else.
		if (x >= vx && x < vx + len && y >= vy && y < vy + 8)
			return slot;
	}

	return 0;
}

//
// Dispatch a click at the cursor.
//
// Transcribed from ScummEngine_v2::checkExecVerbs. The order matters: the
// sentence line and the inventory are tested by height first, and only what is
// left falls through to verb and scene hit testing.
//
void mm_handle_click(int primary)
{
	int code = primary ? CLICK_CODE_PRIMARY : CLICK_CODE_SECONDARY;
	int x = cursor_x;
	int y = cursor_y;

	// The interface is switched off during cutscenes.
	if (!mm.user_put)
		return;

	if (y >= MM_VERB_TOP) {
		if (y <= MM_VERB_TOP + SENTENCE_H) {
			mm_run_input_script(MM_CLICK_SENTENCE, 0, 0);
			return;
		}
		if (y >= MM_VERB_TOP + INV_AREA_TOP) {
			int object = check_inventory(x, y, primary);

			if (object > 0)
				mm_run_input_script(MM_CLICK_INVENTORY, object, 0);
			return;
		}
	}

	{
		int over = find_verb_at(x, y);

		if (over) {
			mm_run_input_script(MM_CLICK_VERB, mm_verb_id(over), code);
			return;
		}
	}

	// Anything else is a click on the scene -- or on the verb area's dead
	// space, which the original also routes as a verb click.
	mm_run_input_script(y < MM_VERB_TOP ? MM_CLICK_SCENE : MM_CLICK_VERB,
	                    0, code);
}

//
// Publish the cursor position for scripts to read.
//
// The game does its own hit testing through VAR_VIRT_MOUSE_X/Y -- that is how
// "walk to here" knows where "here" is -- so these are in room coordinates,
// scrolled and scaled back into script units.
//
void mm_update_virtual_mouse(void)
{
	int x = (cursor_x + mm_camera_x()) / 8;
	int y = (cursor_y - MM_ROOM_TOP) / 2;

	if (y < 0)
		y = 0;

	mm_write_var(MM_VAR_VIRT_MOUSE_X, x);
	mm_write_var(MM_VAR_VIRT_MOUSE_Y, y);

	// Narrow rooms are centred, so the border has to come off the reported
	// position or every click lands that far right of the target. The width
	// of it is mm_gfx.start_strip and not a literal 2, which is the same
	// number by arithmetic for every room in this game but was worth saying
	// out loud: the drawing side spelled the border one way and this side the
	// other, and the actor renderer -- the one place that named neither --
	// was drawing every actor in every narrow room two strips out. See
	// mm_draw_actor().
	if (mm_gfx.start_strip > 0) {
		int adj = mm_read_var(MM_VAR_VIRT_MOUSE_X) - mm_gfx.start_strip;

		mm_write_var(MM_VAR_VIRT_MOUSE_X, adj < 0 ? 0 : adj);
	}
}
