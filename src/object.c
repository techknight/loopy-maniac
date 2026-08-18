//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Rooms and objects.
//
// Transcribed from ScummVM's ScummEngine_v3old::setupRoomSubBlocks(),
// ScummEngine_v3old::resetRoomObjects(), ScummEngine_v4::resetRoomObject() and
// ScummEngine::getVerbEntrypoint(), restricted to the v1/NES layout.
//
// The room resource is a flat little-endian structure with a fixed header, so
// every field here is a documented byte offset rather than a struct overlay --
// which is also what keeps it safe on a big-endian, alignment-trapping CPU.
//

#include <string.h>

#include "lp_res.h"
#include "gfx.h"
#include "loopycam.h"
#include "mm.h"
#include "vm/vars.h"

// Room header field offsets. Widths and heights are in tiles for the NES
// version and get multiplied up to pixels.
#define ROOM_WIDTH       0x04   // LE16, tiles
#define ROOM_HEIGHT      0x06   // LE16, tiles
#define ROOM_NUM_OBJECTS 0x14   // byte
#define ROOM_NUM_SOUNDS  0x16   // byte
#define ROOM_NUM_SCRIPTS 0x17   // byte
#define ROOM_EXCD_OFFS   0x18   // LE16
#define ROOM_ENCD_OFFS   0x1A   // LE16

// The object table starts here: numObjects little-endian image offsets
// followed by numObjects little-endian code offsets.
#define ROOM_OBJECT_TABLE 28

// Ownership. A byte in the global data blob packs both fields.
#define OF_OWNER_MASK  0x0F
#define OF_STATE_SHL   4
#define OF_OWNER_ROOM  0x0F

// The verb table inside an object's code block, and the entry that matches
// any verb.
#define OBCD_VERB_TABLE   15
#define OBCD_VERB_DEFAULT 0xFF

// Byte 14 holds the offset of the object's name within the same block. v1 and
// v2 only: v0 keeps it at 13 and everything from v3 on at 16 or 18.
#define OBCD_NAME_OFFSET  14

//
// Object code headers are addressed two bytes before the recorded offset in
// the old bundle format -- getOBCDFromObject() returns the unadjusted address
// but resetRoomObject() steps back before reading the fields. Both conventions
// are live at once, which is exactly the sort of thing worth naming.
//
#define OBCD_HEADER_BIAS 2

static struct mm_object objects[MM_NUM_LOCAL_OBJECTS];
static int num_objects_in_room;

//
// Seed object ownership and state from the global data blob.
//
// This blob is the whole of 00.LFL's payload beyond its magic: one byte per
// global object, packing the owner in the low nibble and the state in the
// high one. It is why the archive's globdata is exactly 775 bytes.
//
void mm_init_global_data(void)
{
	const uint8_t *data = LP_ResGlobalData();
	uint32_t size = LP_ResGlobalDataSize();
	uint32_t i;

	memset(mm.object_owner, 0, sizeof mm.object_owner);
	memset(mm.object_state, 0, sizeof mm.object_state);

	if (!data) {
		mm_error("no global data in archive");
		return;
	}

	if (size > MM_NUM_GLOBAL_OBJECTS)
		size = MM_NUM_GLOBAL_OBJECTS;

	for (i = 0; i < size; i++) {
		mm.object_owner[i] = data[i] & OF_OWNER_MASK;
		mm.object_state[i] = data[i] >> OF_STATE_SHL;
	}
}

// ---------------------------------------------------------------------------
// Object lookup
// ---------------------------------------------------------------------------

int mm_get_object_index(int object)
{
	int i;

	if (object < 1)
		return -1;

	// Reverse order, matching ScummVM: when two slots carry the same object
	// number the later one wins.
	for (i = num_objects_in_room; i > 0; i--)
		if (objects[i].obj_nr == object)
			return i;

	return -1;
}

int mm_where_is_object(int object)
{
	int i;

	if (object >= MM_NUM_GLOBAL_OBJECTS || object < 1)
		return MM_WIO_NONE;

	// Anything not owned by the room is either carried or gone.
	if (mm.object_owner[object] != OF_OWNER_ROOM) {
		for (i = 0; i < MM_NUM_INVENTORY; i++)
			if (mm.inventory[i] == object)
				return MM_WIO_INVENTORY;
		return MM_WIO_NONE;
	}

	for (i = num_objects_in_room; i > 0; i--)
		if (objects[i].obj_nr == object)
			return MM_WIO_ROOM;

	return MM_WIO_NONE;
}

uint32_t mm_get_obcd_offset(int object)
{
	int idx;

	// A carried object's code block is addressed from its own base, so the
	// offset is zero -- getOBCDOffs returns the same. Falling through to
	// the room table instead would add the offset twice.
	if (mm_where_is_object(object) == MM_WIO_INVENTORY)
		return 0;

	idx = mm_get_object_index(object);
	if (idx < 0)
		return 0;
	return objects[idx].obcd_offset;
}

//
// Where an object's code block lives, from getOBCDFromObject.
//
// Two places, and the difference is the whole reason carried objects have
// scripts at all. A room object's block is inside the room resource. A carried
// one is wherever it was picked up from, which may be a room that is no longer
// loaded -- so the address is recorded at pickup time and kept.
//
// ScummVM copies the block into an rtInventory resource; there is nothing to
// copy here, because the source is in cartridge ROM and cannot change.
//
const uint8_t *mm_obcd_pointer(int object)
{
	if (mm_where_is_object(object) == MM_WIO_INVENTORY) {
		int i;

		for (i = 0; i < MM_NUM_INVENTORY; i++)
			if (mm.inventory[i] == object)
				return mm_inventory_address(i);
		return 0;
	}

	if (!mm.room_ptr || mm_get_object_index(object) < 0)
		return 0;
	return mm.room_ptr + mm_get_obcd_offset(object);
}

//
// Find the offset of an object's script for a given verb.
//
// The verb table is a list of {verb, offset} byte pairs terminated by a zero
// verb. Entry 0xFF matches any verb, which is how objects provide a default
// action.
//
int mm_get_verb_entrypoint(int object, int entry)
{
	const uint8_t *objptr;
	const uint8_t *verbptr;

	if (mm_where_is_object(object) == MM_WIO_NONE)
		return 0;

	objptr = mm_obcd_pointer(object);
	if (!objptr)
		return 0;
	verbptr = objptr + OBCD_VERB_TABLE;

	for (;;) {
		if (!*verbptr)
			return 0;
		if (*verbptr == entry || *verbptr == OBCD_VERB_DEFAULT)
			break;
		verbptr += 2;
	}

	return *(verbptr + 1);
}

//
// Walk an object's verb table, for diagnostics.
//
// Returns 0 past the end. Entry 0xFF is the catch-all, so an object that
// reports only 0xFF responds to everything with one script -- which is a
// different thing from responding to nothing, and impossible to tell apart
// through mm_get_verb_entrypoint() alone.
//
int mm_object_verb_entry(int object, int index, int *verb, int *offset)
{
	const uint8_t *objptr;
	const uint8_t *verbptr;

	if (mm_where_is_object(object) == MM_WIO_NONE || !mm.room_ptr)
		return 0;

	objptr = mm_obcd_pointer(object);
	if (!objptr)
		return 0;
	verbptr = objptr + OBCD_VERB_TABLE + index * 2;

	if (!*verbptr)
		return 0;

	*verb = *verbptr;
	*offset = *(verbptr + 1);
	return 1;
}

//
// Where an object sits, in pixels.
//
// Room objects carry their position in their header. Objects being carried
// have no position of their own -- ScummVM reports the actor's, which needs
// the inventory model, so for now they report the origin and say so.
//
void mm_get_object_xy(int object, int *x, int *y)
{
	int dir;

	mm_get_object_xy_dir(object, x, y, &dir);
}

//
// As above, plus the direction an actor should face on arrival.
//
// The direction is part of the object's header, not something derived from
// where the actor came from: "open the fridge" faces the fridge whichever side
// the player approached it from.
//
void mm_get_object_xy_dir(int object, int *x, int *y, int *dir)
{
	int idx = mm_get_object_index(object);

	if (idx < 0) {
		*x = 0;
		*y = 0;
		*dir = 0;
		return;
	}

	// The stored walk point is the resource's byte times eight, in both
	// axes. Actor coordinates are 8x2 pixel units, so getting back to them
	// means shifting x down by three and y by *one* -- not three. Returning
	// the raw value instead puts every walk-to target eight times too far
	// right and twice too far down: the mansion's front door reads as
	// (192,80) in a room whose walkable area is 60 units wide, so an actor
	// sent there is clamped to whatever box is nearest the corner and the
	// script that was waiting for it to arrive decides it never did.
	*x = objects[idx].walk_x >> 3;
	*y = objects[idx].walk_y >> 1;
	*dir = mm_old_dir_to_new_dir(objects[idx].actordir);
}

//
// Make an object visible, optionally relocating it.
//
// Transcribed from ScummEngine_v2::o2_drawObject. The sweep at the end clears
// the intrinsic-state bit on any other object sharing this one's exact
// rectangle: that is the mechanism behind alternative appearances, where an
// open door and a closed door are two objects occupying the same space and
// drawing one implicitly hides the other.
//
void mm_draw_object(int obj, int xpos, int ypos)
{
	struct mm_object *od;
	int idx = mm_get_object_index(obj);
	int x, y, w, h, i;

	if (idx < 0)
		return;

	od = &objects[idx];

	// 0xFF means "leave it where it is".
	if (xpos != 0xFF) {
		od->walk_x = (int16_t) (od->walk_x + (xpos * 8) - od->x_pos);
		od->x_pos = (int16_t) (xpos * 8);
		od->walk_y = (int16_t) (od->walk_y + (ypos * 8) - od->y_pos);
		od->y_pos = (int16_t) (ypos * 8);
	}

	// Unconditionally, not by way of the state write below: this opcode can
	// also *move* an object, and relocating one whose bit is already set
	// changes the picture without changing any state.
	mm.objects_dirty = 1;

	x = od->x_pos;
	y = od->y_pos;
	w = od->width;
	h = od->height;

	for (i = num_objects_in_room; i > 0; i--) {
		if (objects[i].obj_nr && objects[i].x_pos == x &&
		    objects[i].y_pos == y && objects[i].width == w &&
		    objects[i].height == h)
			mm_put_state(objects[i].obj_nr,
			             mm_get_state(objects[i].obj_nr) &
			             ~MM_OBJ_STATE_INTRINSIC);
	}

	mm_put_state(obj, mm_get_state(od->obj_nr) | MM_OBJ_STATE_INTRINSIC);
}

//
// Redraw the room's objects, from ScummEngine::drawRoomObjects.
//
// An object is on screen if its intrinsic-state bit is set. That is the whole
// rule, and the reason this has to be a sweep rather than a queue: the bit is
// most often set by `o2_setStateIntrinsicOn`, which is a *state* opcode and
// draws nothing. Pulling up the door mat is one instruction --
// `setStateIntrinsicOn VAR[9]` -- and the mat's lifted corner, the bush pulled
// aside from the grate and the Hunk-O-Matic's animation are all that same
// instruction. Drawing only what o2_drawObject explicitly asked for left every
// one of them invisible while the puzzle behind it worked perfectly: the key
// under the mat became takeable, it just could not be seen.
//
// The walk up the parent chain is drawRoomObject()'s: an object is only drawn
// if every ancestor is in the state that ancestor's child expects, which is
// what keeps the things inside a closed refrigerator from being painted on the
// front of it.
//
// The sweep runs from the last object backwards so that lower-numbered objects
// end up on top, matching ScummVM's loop.
//
void mm_draw_room_objects(void)
{
	int i;

	if (!mm.room_ptr)
		return;

	// Patching is destructive, so anything that has been switched *off*
	// since the last sweep can only be erased by starting from the room as
	// it was loaded.
	mm_gfx_reset_objects();

	for (i = num_objects_in_room; i >= 1; i--) {
		const struct mm_object *od = &objects[i];
		int b = i;

		if (od->obj_nr < 1 ||
		    !(mm_get_state(od->obj_nr) & MM_OBJ_STATE_INTRINSIC))
			continue;

		do {
			uint8_t parentstate = objects[b].parentstate;

			b = objects[b].parent;
			if (b == 0) {
				if (od->obim_offset)
					mm_gfx_decode_object(
					        mm.room_ptr + od->obim_offset,
					        od->x_pos / 8, od->y_pos,
					        od->width, od->height);
				break;
			}
			if (b > num_objects_in_room)
				break;
			if ((mm_get_state(objects[b].obj_nr) &
			     MM_OBJ_STATE_INTRINSIC) != parentstate)
				break;
		} while (1);
	}

	mm.objects_dirty = 0;
	// The nametable just changed under the composed-room cache.
	mm.room_image_gen++;
}

//
// The per-frame entry point: repaint only if something moved.
//
// A sweep costs a full restore of the tile tables plus a decode of every
// object on screen, and the set of objects on screen changes a handful of
// times a minute. Doing it unconditionally would be correct and would also be
// most of a frame's budget on an SH-1.
//
void mm_update_room_objects(void)
{
	if (mm.objects_dirty)
		mm_draw_room_objects();
}

//
// The object at a point, or 0.
//
// The parent walk in the middle is what makes composite scenery work: an
// object may hang off a parent, and it only counts as present when the
// parent's state matches the value the child expects. That is how a drawer
// inside a desk disappears when the desk is shown closed.
//
int mm_find_object(int x, int y)
{
	int i;

	for (i = 1; i <= num_objects_in_room; i++) {
		const struct mm_object *od = &objects[i];
		int b;

		if (od->obj_nr < 1)
			continue;

		// v1 and v2 use the untouchable state bit rather than a class.
		if (mm_get_state(od->obj_nr) & MM_OBJ_STATE_UNTOUCHABLE)
			continue;

		b = i;
		do {
			uint8_t parentstate = objects[b].parentstate;

			b = objects[b].parent;
			if (b == 0) {
				if (od->x_pos <= x && od->x_pos + od->width > x &&
				    od->y_pos <= y && od->y_pos + od->height > y)
					return od->obj_nr;
				break;
			}
			if (b > num_objects_in_room)
				break;

			if ((mm_get_state(objects[b].obj_nr) &
			     MM_OBJ_STATE_INTRINSIC) != parentstate)
				break;
		} while (1);
	}

	return 0;
}

//
// The actor at a point, or 0, from getActorFromPos().
//
// x and y arrive in room pixels -- o2_actorFromPos multiplies the virtual
// mouse by eight and two before calling -- while an actor's own position is in
// script units, x being the eight-pixel strip and y the two-pixel row its feet
// stand on. Comparing the two directly is what this did until it was noticed
// that no actor was ever clickable: at any x past the seventh strip the test
// cannot succeed, so Give, and every other verb aimed at a person, silently
// found nothing to aim at.
//
// The version-specific parts, from ScummVM, for a v1 Maniac Mansion:
//
//   - the ego is skipped, so clicking on yourself does nothing
//   - the box runs from the actor's feet to eighty pixels above them
//   - both ends are truncated to a byte after the elevation comes off, which
//     is not a clumsy way of writing "clamp" and must not be tidied into one:
//     an actor high enough on the screen wraps its top edge above its bottom
//     one and stops being selectable, which is how the man-eating plant is
//     kept out of the player's reach
//
int mm_get_actor_from_pos(int x, int y)
{
	int ego = mm_read_var(MM_VAR_EGO);
	int i;

	for (i = 1; i < MM_NUM_ACTORS; i++) {
		const struct mm_actor *a = &mm.actors[i];
		int y1, y2;

		if (i == ego)
			continue;
		if (!mm_actor_in_current_room(a) || !a->visible)
			continue;

		// ScummVM asks which strips the costume actually drew into.
		// Nothing here records that, so the strip the actor stands in
		// and its two neighbours stand in for it -- the width of a
		// three-tile sprite, which is what the kids are. The cost is
		// that a wider costume is not clickable at its outer edge.
		if (x / 8 < a->x - 1 || x / 8 > a->x + 1)
			continue;

		// The feet, in pixels, and the elevation taken off afterwards
		// rather than before.
		//
		// That is not the same thing. The renderer scales *after*
		// subtracting -- Actor_v2::prepareDrawActorCostume is
		// (_pos.y - _elevation) times two, which is what gfx_costume.c
		// does -- so it lifts the sprite by two pixels per unit of
		// elevation, while this lifts the box by one. An actor standing
		// on something is therefore selectable from a box sitting one
		// elevation lower than the sprite it belongs to.
		//
		// Both are transcribed as they stand. ScummVM carries the same
		// asymmetry, deliberately: the surrounding branch is annotated
		// "Yes, it's really like this in the original code", and the
		// truncation below is what that comment is defending. Elevation
		// is zero for every actor on any path exercised so far, so
		// nothing observable turns on it -- but harmonising the two
		// would be inventing behaviour rather than copying it.
		y2 = a->y * 2;
		y1 = y2 - 40 * 2;

		y2 = (uint8_t) (y2 - a->elevation);
		y1 = (uint8_t) (y1 - a->elevation);

		if (y >= y1 && y <= y2)
			return i;
	}

	return 0;
}

//
// How many things an actor is carrying, and the n-th of them.
//
// Inventory is a flat table of object numbers; ownership is what associates an
// entry with an actor, so both of these are searches rather than lookups.
//
int mm_inventory_count(int owner)
{
	int i, count = 0;

	for (i = 0; i < MM_NUM_INVENTORY; i++)
		if (mm.inventory[i] && mm_get_owner(mm.inventory[i]) == owner)
			count++;

	return count;
}

int mm_find_inventory(int owner, int index)
{
	int i, count = 0;

	if (index <= 0)
		return 0;

	for (i = 0; i < MM_NUM_INVENTORY; i++)
		if (mm.inventory[i] && mm_get_owner(mm.inventory[i]) == owner)
			if (++count == index)
				return mm.inventory[i];

	return 0;
}

//
// Distance between two objects-or-actors.
//
// Chebyshev, not Euclidean: the original takes the larger of the two axis
// deltas, which is why proximity checks in the game behave like a square
// rather than a circle. Numbers below the actor count are actors; everything
// else is an object.
//
int mm_get_obj_act_dist(int a, int b)
{
	int x1, y1, x2, y2;

	if (!mm_object_or_actor_xy(a, &x1, &y1))
		return 0xFF;
	if (!mm_object_or_actor_xy(b, &x2, &y2))
		return 0xFF;

	// An actor measuring its distance to an *object* measures to where it
	// could actually stand, not to the coordinate in the object's header.
	// Those are frequently nowhere near each other: the front gate in room
	// 44 records (0,120) in a room whose walkable area stops at y=62, so
	// the raw distance is 58 and the sentence script decides the actor
	// cannot reach a thing it is standing on. Skipped when both are actors
	// -- ScummVM notes that adjusting then too caused its bug #1320.
	if (a < MM_NUM_ACTORS && b >= MM_NUM_ACTORS)
		mm_adjust_xy_to_be_in_box(&x2, &y2);

	{
		int dx = x1 > x2 ? x1 - x2 : x2 - x1;
		int dy = y1 > y2 ? y1 - y2 : y2 - y1;

		return dx > dy ? dx : dy;
	}
}

//
// Position of an object or an actor. Returns 0 if it is not locatable.
//
// Anything numbered below the actor count is an actor -- SCUMM overloads the
// same number space for both, which is why this has to disambiguate rather
// than the caller.
//
int mm_object_or_actor_xy(int object, int *x, int *y)
{
	if (object < MM_NUM_ACTORS) {
		const struct mm_actor *a = &mm.actors[object];

		if (!mm_actor_in_current_room(a))
			return 0;
		*x = a->x;
		*y = a->y;
		return 1;
	}

	switch (mm_where_is_object(object)) {
	case MM_WIO_NONE:
		return 0;
	case MM_WIO_INVENTORY: {
		// A carried object is wherever its owner is standing.
		int owner = mm_get_owner(object);

		if (owner < MM_NUM_ACTORS &&
		    mm_actor_in_current_room(&mm.actors[owner])) {
			*x = mm.actors[owner].x;
			*y = mm.actors[owner].y;
			return 1;
		}
		return 0;
	}
	default:
		break;
	}

	mm_get_object_xy(object, x, y);
	return 1;
}

//
// The name shown in the sentence line and the inventory, from
// getObjOrActorName.
//
// Two different lookups behind one call because SCUMM overloads the number
// space: anything below the actor count names an actor, and its name is
// script data the boot script handed to o2_actorOps. Everything else names an
// object, whose name is inside its code block at the offset byte 14 records --
// a v1/v2 layout, not a general one.
//
// The pointer is into cartridge ROM and stays valid until the room changes,
// which is exactly as long as ScummVM's is valid. Returns NULL rather than an
// empty string when there is no name, so a caller can tell "unnamed" from
// "named nothing" -- the sentence line drops the word entirely in the first
// case and would otherwise print a stray space.
//
const uint8_t *mm_object_or_actor_name(int object)
{
	const uint8_t *objptr;
	int i;

	// The LOOPY CAM and its sticker have no code blocks for their names
	// to live in -- both objects are synthesized by the engine (see
	// loopycam.c) -- so the names live here.
	if (object == MM_OBJ_LOOPY_CAM)
		return (const uint8_t *) "LOOPY CAM";
	if (object == MM_OBJ_STICKER)
		return (const uint8_t *) "sticker";

	if (object < MM_NUM_ACTORS) {
		const struct mm_actor *a = &mm.actors[object];

		if (!a->name_offs)
			return 0;
		return LP_ResArchiveBase() + a->name_offs;
	}

	// A name set by o5_setObjectName wins over the one in the code block:
	// that is the whole point of the opcode, and the game uses it to tell
	// the player a puzzle has moved on -- "glass jar" becomes "jar of
	// water" the moment it is filled.
	for (i = 0; i < MM_NUM_NEW_NAMES; i++)
		if (mm.new_name_obj[i] == object)
			return LP_ResArchiveBase() + mm.new_name_offs[i];

	objptr = mm_obcd_pointer(object);
	if (!objptr)
		return 0;
	return objptr + objptr[OBCD_NAME_OFFSET];
}

//
// Take an object into inventory.
//
// The state bits matter as much as the ownership: an object in the inventory
// is marked intrinsic (it exists) and untouchable (it is no longer part of the
// room's clickable scenery).
//
void mm_pickup_object(int obj)
{
	int i;

	if (obj < 1 || mm_get_object_index(obj) < 0)
		return;

	// Taking something twice would duplicate the inventory entry.
	if (mm_where_is_object(obj) == MM_WIO_INVENTORY)
		return;

	for (i = 0; i < MM_NUM_INVENTORY; i++) {
		if (!mm.inventory[i]) {
			mm.inventory[i] = (uint16_t) obj;
			// Remember where the code block is *before* the owner
			// changes: a moment later mm_obcd_pointer will look
			// here instead of at the room.
			mm.inventory_obcd[i] = (uint32_t)
			    (mm.room_ptr + mm_get_obcd_offset(obj) -
			     LP_ResArchiveBase());
			break;
		}
	}
	if (i == MM_NUM_INVENTORY) {
		mm_debug("inventory full, cannot take object %d", obj);
		return;
	}

	mm_put_owner(obj, mm_read_var(MM_VAR_EGO));
	mm_put_state(obj, mm_get_state(obj) | MM_OBJ_STATE_INTRINSIC |
	                  MM_OBJ_STATE_UNTOUCHABLE);
}

//
// Drop an object out of whoever owns it, from clearOwnerOf().
//
// Reached when a script hands ownership to nobody -- an item used up, given
// away, or put down. Without it a consumed object stays in the inventory
// forever, which is not a subtle symptom: the sponge you just used is still
// listed and still clickable.
//
// The slot is left empty rather than closed up. ScummVM compacts the list, but
// only from v4 on -- "verified from INDY3 disasm, the gaps were not being
// filled up before v4" -- and the order the interface shows items in is
// visible, so this is one of the version-specific branches worth getting
// right rather than tidying.
//
// ScummVM's other branch, for an object still owned by the room, nukes
// floating objects. v1 and v2 have none, so it has no analogue here.
//
void mm_clear_owner_of(int obj)
{
	int i;

	// An object whose code is running when it stops existing would carry on
	// executing out of a block nothing owns.
	mm_stop_object_script(obj);

	if (mm_get_owner(obj) == OF_OWNER_ROOM)
		return;

	for (i = 0; i < MM_NUM_INVENTORY; i++) {
		if (mm.inventory[i] == obj) {
			mm.inventory[i] = 0;
			mm.inventory_obcd[i] = 0;
			break;
		}
	}
}

//
// The class byte of an object.
//
// v1 and v2 do not have the class *table* later versions use -- the classes
// live in a single byte of the object's code header, so this is a read rather
// than a lookup.
//
int mm_get_object_class_byte(int object)
{
	int idx = mm_get_object_index(object);

	if (idx < 0 || !mm.room_ptr)
		return -1;
	return mm.room_ptr[objects[idx].obcd_offset + 6];
}

//
// The preposition an object expects, from its code header.
//
int mm_get_object_preposition(int object)
{
	int idx = mm_get_object_index(object);

	// The LOOPY CAM must answer 0, and the answer is load-bearing: script
	// 4 only executes a one-object sentence when the preposition is 0,
	// and every carried object falls out of this function as 0xFF (the
	// room-table lookup below fails for inventory items). Without this,
	// USE on the cam composes "Use LOOPY CAM with" and waits forever for
	// a second object.
	if (object == MM_OBJ_LOOPY_CAM)
		return 0;

	if (idx < 0 || !mm.room_ptr)
		return 0xFF;
	{
		const uint8_t *objptr = mm_obcd_pointer(object);

		if (!objptr)
			return 0xFF;
		return objptr[12] >> 5;
	}
}

//
// The code block of the index'th carried object.
//
// Recorded as an offset from the archive base rather than a pointer, for the
// same reason actor names are: the archive sits at a fixed address in
// cartridge ROM but at a malloc'd one in the host harness, and this has to
// survive a save.
//
const uint8_t *mm_inventory_address(int index)
{
	if (index < 0 || index >= MM_NUM_INVENTORY || !mm.inventory_obcd[index])
		return 0;
	return LP_ResArchiveBase() + mm.inventory_obcd[index];
}

// ---------------------------------------------------------------------------
// Room loading
// ---------------------------------------------------------------------------

//
// Decode one object's header.
//
// Positions are stored in tiles and scaled to pixels here; the low bits of
// several fields carry unrelated flags, hence the masking.
//
static void reset_room_object(struct mm_object *od)
{
	const uint8_t *ptr = mm.room_ptr + od->obcd_offset - OBCD_HEADER_BIAS;

	od->obj_nr = MM_LE16(ptr + 6);
	od->x_pos = (int16_t) (ptr[9] * 8);
	od->y_pos = (int16_t) ((ptr[10] & 0x7F) * 8);
	od->parentstate = (uint8_t) ((ptr[10] & 0x80) ? 8 : 0);
	od->width = (uint16_t) (ptr[11] * 8);
	od->parent = ptr[12];
	od->walk_x = (int16_t) (ptr[13] * 8);
	od->walk_y = (int16_t) ((ptr[14] & 0x1F) * 8);
	od->actordir = (uint8_t) (ptr[15] & 7);
	od->height = (uint16_t) (ptr[15] & 0xF8);
}

static void reset_room_objects(void)
{
	const uint8_t *table;
	int i;

	memset(objects, 0, sizeof objects);

	if (!num_objects_in_room)
		return;

	// Image offsets first, then code offsets, both numObjects long.
	table = mm.room_ptr + ROOM_OBJECT_TABLE;

	for (i = 1; i <= num_objects_in_room; i++) {
		struct mm_object *od = &objects[i];

		od->obim_offset = MM_LE16(table);
		od->obcd_offset = MM_LE16(table + 2 * num_objects_in_room);
		reset_room_object(od);
		table += 2;
	}
}

//
// Run a room's entry or exit code.
//
// These are not scripts in their own right -- they are offsets into the room
// resource -- so they get a slot directly rather than going through
// mm_run_script().
//
static void run_room_script(uint16_t offset, int number)
{
	if (!offset)
		return;
	mm_run_room_code(offset, number);
}

//
// Switch rooms.
//
// A reduced ScummVM startScene(): everything the virtual machine observes is
// here, while actor placement, camera setup and the palette/screen effects
// arrive with the renderer in M2/M4. Anything deferred is inert rather than
// wrong -- scripts cannot see it yet.
//
void mm_start_scene(int room)
{
	// Drop the running script only if it lives in the room being left.
	//
	// A global script survives the room change and resumes at the
	// instruction after the load -- which is how the intro works: script 120
	// loads a room and then carries on. Clearing the current script
	// unconditionally here instead severs that link, and the whole nested
	// call chain unwinds to nothing. The trace diff against ScummVM caught
	// exactly that.
	if (mm.current_script != MM_NO_SCRIPT) {
		const struct mm_script_slot *ss = &mm.vm.slot[mm.current_script];

		if (ss->where == MM_WIO_ROOM || ss->where == MM_WIO_FLOBJECT ||
		    ss->where == MM_WIO_LOCAL)
			mm_set_no_script();
	}

	// The outgoing room's exit code runs after that, before anything else
	// changes.
	if (mm.room_ptr && mm.current_room)
		run_room_script(mm.room_excd_offs, MM_SCRIPT_EXCD);

	// killScriptsAndResources: every *slot* holding a script that lives in
	// the room being left, not just the one currently executing.
	//
	// Clearing mm.current_script alone is not enough, and the difference is
	// not subtle. Object scripts are addressed as offsets into the room
	// resource, so a slot that survives the change resumes at the same
	// offset into a *different* room -- reading whatever byte happens to be
	// there as an opcode. The front gate in room 44 does exactly this: its
	// script calls loadRoomWithEgo and would otherwise be resumed after the
	// new room is in place, where offset 0x026B is no longer
	// o2_loadRoomWithEgo but o2_drawObject, and the game walks off into
	// nonsense while looking like it merely failed to change room.
	{
		int i;

		for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++) {
			struct mm_script_slot *ss = &mm.vm.slot[i];

			if (ss->where == MM_WIO_ROOM ||
			    ss->where == MM_WIO_FLOBJECT ||
			    ss->where == MM_WIO_LOCAL) {
				ss->status = MM_SS_DEAD;
				ss->cutscene_override = 0;
			}
		}
	}


	// Kept text does not survive a room change -- ScummVM's restoreCharsetBg
	// clears _keepText -- and without this a half-sentence left waiting for
	// its other half would sit above the next room indefinitely.
	mm.keep_text = 0;

	// And the new room sweeps in rather than appearing. See mm_draw_room().
	mm.room_reveal = 0;

	// v1 and v2 clear the pending sentence on every room change. It is four
	// variable writes, so leaving it out shows up immediately in the trace's
	// state hash.
	mm_reset_sentence();

	// Every actor is hidden across a room change; mm_show_actors() below
	// puts back the ones that belong in the new room, once its resources
	// are in place.
	{
		int i;

		for (i = 1; i < MM_NUM_ACTORS; i++)
			mm_hide_actor(&mm.actors[i]);
	}

	mm.current_room = (uint16_t) room;
	mm.room_resource = (uint16_t) room;
	mm_write_var(MM_VAR_ROOM, room);
	mm_write_var(MM_VAR_ROOM_RESOURCE, room);

	if (room == 0) {
		mm.room_ptr = 0;
		mm.room_excd_offs = 0;
		mm.room_encd_offs = 0;
		num_objects_in_room = 0;
		return;
	}

	if (!mm_setup_room_resource(room))
		return;

	// Before the entry code, not after: ScummVM calls showActors() here and
	// the entry script routinely moves actors that are already showing.
	mm_show_actors();

	run_room_script(mm.room_encd_offs, MM_SCRIPT_ENCD);

	// v1 and v2 always run script 5 on entering a room; on NES it is what
	// starts the character-dependent music.
	mm_run_script(5, 0, 0, 0);
}

//
// Bring every piece of room-derived state in line with a room number, without
// running any of that room's code.
//
// Split out of mm_start_scene() because loading a saved game needs exactly this
// half and none of the other: the save already holds the state the entry code
// and script 5 would produce, so re-running them would overwrite what was
// restored. Returns 0 if the room is not in the archive.
//
int mm_setup_room_resource(int room)
{
	const uint8_t *ptr;
	uint16_t excd, encd;

	ptr = LP_ResRoom(room);
	if (!ptr) {
		mm_error("room %d not present in archive", room);
		return 0;
	}
	mm.room_ptr = ptr;

	// The NES version stores dimensions in tiles.
	mm.room_width = (uint16_t) (MM_LE16(ptr + ROOM_WIDTH) * 8);
	mm.room_height = (uint16_t) (MM_LE16(ptr + ROOM_HEIGHT) * 8);

	// Narrow rooms are centred and the edges are never drawn, so widening
	// them here keeps the camera arithmetic uniform. ScummVM does the same.
	if (mm.room_width < MM_SCREEN_TILES_W * 8)
		mm.room_width = MM_SCREEN_TILES_W * 8;

	num_objects_in_room = ptr[ROOM_NUM_OBJECTS];
	if (num_objects_in_room >= MM_NUM_LOCAL_OBJECTS) {
		mm_error("room %d has %d objects, max %d", room,
		         num_objects_in_room, MM_NUM_LOCAL_OBJECTS - 1);
		return 0;
	}

	excd = MM_LE16(ptr + ROOM_EXCD_OFFS);
	encd = MM_LE16(ptr + ROOM_ENCD_OFFS);
	mm.room_excd_offs = excd;
	mm.room_encd_offs = encd;

	// Version 2 has no local scripts at all -- the room lists sound and
	// script resource ids to preload, not offsets to run. With everything
	// already resident in cartridge ROM there is nothing to preload, so the
	// list is skipped entirely and mm.local_script_offset stays empty.
	memset(mm.local_script_offset, 0, sizeof mm.local_script_offset);

	reset_room_objects();
	mm_gfx_room_changed(mm.room_ptr);
	mm_load_boxes(mm.room_ptr);

	// Camera scroll limits follow from the room's width. Scripts read these
	// directly, so they are ordinary VM state rather than renderer state --
	// which is exactly how their absence showed up, as a variables-only
	// divergence in the trace immediately after a room load.
	//
	// VAR_ROOM_WIDTH and VAR_ROOM_HEIGHT are not defined in v2, so unlike
	// later versions there is nothing to publish for them.
	mm_write_var(MM_VAR_CAMERA_MIN_X, MM_SCREEN_W / 2);
	mm_write_var(MM_VAR_CAMERA_MAX_X, mm.room_width - MM_SCREEN_W / 2);

	// startScene drops out of follow mode. It deliberately does not reset
	// the camera's x for v1/v2 -- later versions recentre, these carry the
	// old position into the new room and let moveCamera walk it back.
	mm.camera_mode = 1;   /* kNormalCameraMode */

	// Everything on screen is drawn from its state by mm_draw_room_objects().
	//
	// This used to be the only place that ran that sweep, and an earlier note
	// here explained the objects that still appeared by saying the state
	// opcodes drew their own. They do not -- `o2_setStateIntrinsicOn` is four
	// lines of putState and nothing else. What was really happening is that a
	// room's objects were composed once, on entry, from whatever their states
	// were at that moment, and every change made while the player stood there
	// went unpainted until they left and came back.
	mm.objects_dirty = 1;

	return 1;
}

int mm_num_objects_in_room(void)
{
	return num_objects_in_room;
}

const struct mm_object *mm_object_at(int index)
{
	if (index < 1 || index > num_objects_in_room)
		return 0;
	return &objects[index];
}
