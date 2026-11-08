//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Verbs.
//
// The twelve-verb grid at the bottom of the screen is not built into the
// engine -- the game's own scripts create every verb through o2_verbOps, name
// it, and place it. That matters for the port: anything that walks the verbs
// (the gamepad's verb-cycling, hit testing, redrawing) has to read the live
// table rather than a hardcoded list, or it will be wrong on the kid-select
// screen, during cutscenes and at the endgame.
//
// Transcribed from ScummEngine_v2::o2_verbOps and verbs.cpp.
//

#include <string.h>

#include "gfx.h"
#include "loopycam.h"
#include "lp_res.h"
#include "mm.h"
#include "vm/vars.h"

// Verb names are inline in the script; ScummVM copies them into a resource.
// The grid's own names are short -- "Push", "Turn on" -- but the title
// sequence's copyright screen animates four full text lines through verbs,
// and its longest string is 30 characters ("--    ...    --", and
// "LucasArts Entertainment Co." among the finals). 16 here silently cut
// every line to 15 characters, which is exactly the "non-centred, right
// side missing" copyright screen seen on hardware.
#define MM_VERB_NAME_MAX 32

struct mm_verb {
	uint8_t verbid;
	uint8_t curmode;      // 0 = off, 1 = on, 2 = dimmed
	uint8_t prep;         // preposition index, v1 only
	uint8_t saveid;       // what getVerbSlot matches on; always 0 in v2
	uint8_t key;          // keyboard shortcut
	int16_t x, y;
	char name[MM_VERB_NAME_MAX];
};

static struct mm_verb verbs[MM_NUM_VERBS];

// The verb the last mm_cycle_verb() press dispatched, or 0. Cycling only
// continues from a verb it picked itself; anything else -- a verb clicked
// by hand, a sentence executed, a fresh screen -- restarts the cycle.
static uint8_t cycle_last_id;

//
// The NES keyboard shortcuts, in slot order. ScummVM notes these are really
// keyboard-layout dependent; on this target they are only a label, since the
// Loopy has a gamepad rather than a keyboard.
//
static const char nes_verb_keys[12] = {
	'q', 'w', 'e', 'r',
	'a', 's', 'd', 'f',
	'z', 'x', 'c', 'v'
};

void mm_reset_verbs(void)
{
	memset(verbs, 0, sizeof verbs);
	cycle_last_id = 0;
}

//
// Find a verb by id, from ScummEngine::getVerbSlot.
//
// The second field matched is `saveid`, not the preposition. o2_verbOps sets
// saveid to zero for every verb it creates and nothing in v2 ever changes it,
// so this is effectively "the first verb with this id" -- but matching on prep
// instead is not the same thing at all: "Use" carries a non-zero preposition,
// so every lookup for it failed and the sentence line stayed blank whenever
// the chosen verb happened to take one.
//
int mm_get_verb_slot(int verbid, int saveid)
{
	int i;

	for (i = 1; i < MM_NUM_VERBS; i++)
		if (verbs[i].verbid == verbid && verbs[i].saveid == saveid)
			return i;

	return 0;
}

void mm_kill_verb(int slot)
{
	if (slot <= 0 || slot >= MM_NUM_VERBS)
		return;

	verbs[slot].verbid = 0;
	verbs[slot].curmode = 0;
	verbs[slot].name[0] = 0;
}

int mm_verb_count(void)
{
	return MM_NUM_VERBS;
}

int mm_verb_active(int slot)
{
	if (slot <= 0 || slot >= MM_NUM_VERBS)
		return 0;
	return verbs[slot].verbid != 0 && verbs[slot].curmode == 1;
}

const char *mm_verb_name(int slot)
{
	if (slot <= 0 || slot >= MM_NUM_VERBS)
		return "";
	return verbs[slot].name;
}

int mm_verb_id(int slot)
{
	if (slot <= 0 || slot >= MM_NUM_VERBS)
		return 0;
	return verbs[slot].verbid;
}

void mm_verb_position(int slot, int *x, int *y)
{
	if (slot <= 0 || slot >= MM_NUM_VERBS) {
		*x = *y = 0;
		return;
	}
	*x = verbs[slot].x;
	*y = verbs[slot].y;
}

//
// Create or reconfigure a verb.
//
// Called from o2_verbOps' default branch. The name follows inline in the
// script and has to be consumed whether or not it is stored, or the
// instruction stream desynchronises.
//
void mm_new_verb(int slot, int verbid, int x, int y, int prep)
{
	struct mm_verb *vs;

	if (slot <= 0 || slot >= MM_NUM_VERBS) {
		mm_debug("verb slot %d out of range", slot);
		return;
	}

	vs = &verbs[slot];
	vs->verbid = (uint8_t) verbid;
	vs->curmode = 1;
	vs->prep = (uint8_t) prep;
	vs->saveid = 0;
	vs->x = (int16_t) x;
	vs->y = (int16_t) y;
	vs->key = (slot >= 1 && slot <= 12) ? (uint8_t) nes_verb_keys[slot - 1] : 0;
	vs->name[0] = 0;
}

void mm_set_verb_name(int slot, const uint8_t *name, int len)
{
	int i;

	if (slot <= 0 || slot >= MM_NUM_VERBS)
		return;

	if (len > MM_VERB_NAME_MAX - 1)
		len = MM_VERB_NAME_MAX - 1;

	for (i = 0; i < len; i++)
		verbs[slot].name[i] = (char) name[i];
	verbs[slot].name[len] = 0;
}

void mm_set_verb_mode(int slot, int mode)
{
	if (slot <= 0 || slot >= MM_NUM_VERBS)
		return;
	verbs[slot].curmode = (uint8_t) mode;
}

//
// Whether a slot's verb has this name, by name rather than id: the ids are
// the scripts' business and nothing guarantees them across the screens
// that rebuild the grid. `want` is lowercase with no spaces; the stored
// name is compared ignoring case, spaces and the '@' padding verbs carry
// (a verb stored as "New@Kid" draws as "New Kid").
//
static int verb_name_is(const struct mm_verb *v, const char *want)
{
	const char *n = v->name;
	int i = 0;

	for (; *n; n++) {
		char c = *n;

		if (c == '@' || c == ' ')
			continue;
		if (c >= 'A' && c <= 'Z')
			c = (char) (c + ('a' - 'A'));
		if (!want[i] || c != want[i])
			return 0;
		i++;
	}
	return i > 0 && want[i] == 0;
}

//
// The gamepad's verb-cycling. The first press lands on Push -- the grid's
// top-left, so the cycle always begins somewhere predictable -- and each
// press while the sentence still holds the cycle's own pick advances to
// the next active verb in slot order, wrapping. The dispatch goes through
// script 4 exactly as a click on that verb would, so the game's own
// dispatcher keeps every rule it enforces on a real click. New Kid is
// skipped: switching kids mid-puzzle is destructive enough that it stays
// a deliberate, pointed-at act.
//
// The pointed-at object survives the press: script 4's verb branch starts
// a fresh sentence, which on a real click is right, but cycling is meant
// to change only the verb -- "WALK TO PEPSI" cycled to Get should read
// "GET PEPSI", not "GET". So the object is carried across the dispatch
// and the sentence recomposed. The preposition and second object are not:
// they belong to the old verb's sentence shape.
//
// The walk reads the live table (see the header comment) rather than a
// fixed list, so on screens whose scripts built a different set of verbs
// the cycle covers exactly what is clickable there.
//
void mm_cycle_verb(void)
{
	int cur = mm_read_var(MM_VAR_SENTENCE_VERB);
	int target = 0;
	int slot, i, obj1;

	if (!(mm.user_state & MM_USERSTATE_IFACE_VERBS))
		return;

	if (cur != 0 && cur == cycle_last_id) {
		// An unbroken run of presses: advance from the current verb.
		slot = mm_get_verb_slot(cur, 0);
		for (i = 1; i < MM_NUM_VERBS; i++) {
			slot++;
			if (slot >= MM_NUM_VERBS)
				slot = 1;
			if (!mm_verb_active(slot) || !verbs[slot].name[0])
				continue;
			if (verb_name_is(&verbs[slot], "newkid"))
				continue;
			target = slot;
			break;
		}
	} else {
		// Anything else restarts the cycle at Push -- or, on a screen
		// whose grid has no Push, at the first active verb.
		for (slot = 1; slot < MM_NUM_VERBS; slot++) {
			if (!mm_verb_active(slot) || !verbs[slot].name[0])
				continue;
			if (verb_name_is(&verbs[slot], "newkid"))
				continue;
			if (verb_name_is(&verbs[slot], "push")) {
				target = slot;
				break;
			}
			if (!target)
				target = slot;
		}
	}
	if (!target)
		return;

	obj1 = mm_read_var(MM_VAR_SENTENCE_OBJECT1);
	mm_run_input_script(MM_CLICK_VERB, verbs[target].verbid, 1);
	cycle_last_id = verbs[target].verbid;
	mm_write_var(MM_VAR_SENTENCE_OBJECT1, obj1);
	mm_draw_sentence();
}

//
// Draw the verb grid.
//
// The verb area sits below the room. Verbs place themselves through
// o2_verbOps, so this walks the table rather than laying anything out itself.
//
// The stored position is an absolute screen coordinate, not an offset into the
// verb area: o2_verbOps multiplies the script's byte by 8 and stores it as-is,
// and ScummVM's drawVerb passes curRect.top straight to the charset, which
// then picks whichever virtual screen contains that line. Adding MM_VERB_TOP
// here put every verb at y >= 336 and drew nothing at all.
//
static void draw_verb_grid(uint8_t *framebuffer, int pitch)
{
	int slot;

	// The interface can be switched off entirely -- cutscenes do exactly
	// that through o2_cursorCommand.
	if (!(mm.user_state & MM_USERSTATE_IFACE_VERBS))
		return;

	for (slot = 1; slot < MM_NUM_VERBS; slot++) {
		if (!mm_verb_active(slot) || !verbs[slot].name[0])
			continue;

		// The verb grid takes the highlight sub-palette; the sentence
		// line and the inventory keep the normal one. Two colours, as
		// the cartridge has: its verbs are white against a yellow
		// sentence and inventory.
		mm_draw_string(framebuffer, pitch, verbs[slot].x,
		               verbs[slot].y,
		               (const uint8_t *) verbs[slot].name, 1);
	}
}

// ---------------------------------------------------------------------------
// The sentence line and the inventory
//
// Geometry from ScummEngine_v2::initNESMouseOver, which is a *separate*
// function from initV2MouseOver and lays the NES interface out differently:
// two columns of two items starting 48 pixels into the verb area rather than
// a single list starting at 32, and both scroll arrows side by side between
// the columns rather than stacked. Everything here is an absolute screen
// coordinate; ScummVM's are relative to the verb virtual screen, whose top
// line is MM_VERB_TOP.
// ---------------------------------------------------------------------------

#define MM_SENTENCE_LEFT  16
#define MM_SENTENCE_TOP   MM_VERB_TOP

// Where the item list starts within the verb area, and how tall a row is.
#define MM_INV_AREA_TOP   48
#define MM_INV_ROW_H      8

#define MM_INV_LEFT_COL_X   16
#define MM_INV_RIGHT_COL_X  152
#define MM_INV_ARROW_UP_X   128
#define MM_INV_ARROW_DOWN_X 136

// Four items visible at once, and thirteen characters each -- the left column
// runs from x=16 to x=120, which is exactly thirteen glyphs.
#define MM_INV_VISIBLE  4
#define MM_INV_MAX_CHARS 13

// The NES charset's scroll arrows.
#define MM_INV_ARROW_UP   0x7E
#define MM_INV_ARROW_DOWN 0x7F

// Costume resource 78 is the preposition list: five NUL-terminated strings in
// eight-byte slots -- "", " in", " with", " on", " to". Every other platform
// has these hardcoded in the interpreter; on NES they are data.
#define MM_PREPOSITION_RESOURCE 78
#define MM_PREPOSITION_STRIDE   8

//
// The sentence line is two rows of the text band, indented to clear the
// border, so a row holds this many glyphs.
//
// ScummVM instead counts thirty *printable* characters and breaks there, and
// sixty before it truncates. Those numbers are not the geometry -- the '@'
// padding a verb name carries renders blank but still advances the pen, so a
// count that skips it wraps in the wrong place. See mm_draw_sentence().
//
#define MM_SENTENCE_COLS ((MM_SCREEN_W - MM_SENTENCE_LEFT) / 8)
#define MM_SENTENCE_ROWS 2

static int append_str(int at, const uint8_t *src)
{
	if (!src)
		return at;

	while (*src && at < (int) sizeof mm.sentence_text - 1)
		mm.sentence_text[at++] = *src++;

	return at;
}

//
// Compose the sentence line, from ScummEngine_v2::drawSentence.
//
// Called by o2_drawSentence and by script 4 whenever the sentence changes;
// the result is held in mm.sentence_text and painted every frame.
//
// The early return when the verb has no name is ScummVM's and is deliberate:
// the previous sentence stays on screen rather than being blanked, which is
// what happens between a verb being chosen and an object being pointed at.
//
void mm_draw_sentence(void)
{
	int slot = mm_get_verb_slot(mm_read_var(MM_VAR_SENTENCE_VERB), 0);
	const char *name = mm_verb_name(slot);
	uint8_t buf[sizeof mm.sentence_text];
	int prep, obj, at = 0, out = 0;
	// Where the sentence may be broken: before the object, and before the
	// preposition that introduces the second one. See the wrap below.
	int brk[2];
	int nbrk = 0;

	// ScummVM tests IFACE_SENTENCE or, on NES, any of IFACE_ALL. The
	// sentence bit is one of the three, so the NES condition subsumes it.
	if (!(mm.user_state & MM_USERSTATE_IFACE_ALL))
		return;

	if (!name[0])
		return;

	at = append_str(0, (const uint8_t *) name);

	obj = mm_read_var(MM_VAR_SENTENCE_OBJECT1);
	if (obj > 0) {
		const uint8_t *text = mm_object_or_actor_name(obj);

		if (text) {
			brk[nbrk++] = at;
			at = append_str(at, (const uint8_t *) " ");
			at = append_str(at, text);
		}
		// The preposition ScummVM computes here is for non-NES v1;
		// on NES the sentence script sets VAR_SENTENCE_PREPOSITION.
	}

	prep = mm_read_var(MM_VAR_SENTENCE_PREPOSITION);
	if (prep > 0 && prep <= 4) {
		const uint8_t *table = LP_ResCostume(MM_PREPOSITION_RESOURCE);

		if (table) {
			brk[nbrk++] = at;
			at = append_str(at, table + 2 +
			                    prep * MM_PREPOSITION_STRIDE);
		}
	}

	obj = mm_read_var(MM_VAR_SENTENCE_OBJECT2);
	if (obj > 0) {
		const uint8_t *text = mm_object_or_actor_name(obj);

		if (text) {
			at = append_str(at, (const uint8_t *) " ");
			at = append_str(at, text);
		}
	}

	mm.sentence_text[at] = 0;

	//
	// Wrap between fields, not in the middle of a word.
	//
	// ScummVM breaks the sentence after the thirtieth *printable* character
	// wherever that happens to land, and truncates at sixty. The cartridge
	// does not, and the difference is plain: hovering the ketchup in the
	// kitchen with Go To, a real NES reads
	//
	//     GO TO
	//     BROKEN BOTTLES OF KETCHUP
	//
	// while the character rule gives "GO TO   BROKEN BOTTLES OF KETC" and
	// then "HU" -- and the final "p" lands on a third row that the verb grid
	// paints over, so it is lost outright. Two screenshots fix the rule
	// between them: "GET PAINT REMOVER" is seventeen cells and shares one
	// row, so it is not "the verb always gets its own line"; and the ketchup
	// breaks before the object rather than after "OF", so it is not a greedy
	// word wrap either. What fits both is a field wrap -- a field moves to
	// the next row whole when it will not fit on this one.
	//
	// The '@' padding is not measured, because it is not drawn: the charset
	// skips it without advancing the pen, so a verb stored as "Get@@@@" is
	// three cells wide and not seven. Which is also why ScummVM counts the
	// same way -- its rule is wrong about *where* to break, not about what
	// occupies space.
	//
	{
		int start = 0, row = 0, rows = 1, i;

		for (i = 0; i <= nbrk; i++) {
			int end = (i < nbrk) ? brk[i] : at;
			int cells = 0, k;

			for (k = start; k < end; k++)
				if (mm.sentence_text[k] != '@')
					cells++;

			// A field that will not fit on the row in progress
			// starts the next one, and its leading space goes with
			// the break rather than indenting the new row.
			if (row && row + cells > MM_SENTENCE_COLS) {
				if (rows >= MM_SENTENCE_ROWS)
					break;
				buf[out++] = 0xFF;
				buf[out++] = 8;   // newline
				rows++;
				row = 0;
				if (start < end && mm.sentence_text[start] == ' ')
					start++;
			}

			while (start < end && out < (int) sizeof buf - 3) {
				uint8_t ch = mm.sentence_text[start++];

				buf[out++] = ch;
				if (ch != '@')
					row++;
			}
			start = end;
		}
		buf[out] = 0;
	}

	memcpy(mm.sentence_text, buf, (size_t) out + 1);
}

//
// Paint the inventory, from ScummEngine_v2::redrawV2Inventory.
//
// The NES walks the list backwards -- item `count - offset - i` rather than
// `i + 1 + offset` -- which is the difference between the player picking up
// the object they clicked on and the one on the opposite row.
//
static void draw_inventory(uint8_t *framebuffer, int pitch)
{
	static int last_ego;
	int ego, count, visible, i;

	if (!(mm.user_state & MM_USERSTATE_IFACE_INVENTORY))
		return;

	ego = mm_read_var(MM_VAR_EGO);
	count = mm_inventory_count(ego);

	// The scroll offset is view state, not game state. Switching kids
	// starts the new kid's inventory at its first page -- carried over,
	// the offset can point past the end of a shorter inventory and the
	// page draws blank (seen on hardware, play-test 3). Consuming items
	// can strand it the same way, so an offset at or past the count also
	// snaps home. This runs every frame, so the click handlers never see
	// a stale offset either.
	if (ego != last_ego) {
		last_ego = ego;
		mm.inventory_offset = 0;
	}
	if (mm.inventory_offset >= count)
		mm.inventory_offset = 0;

	visible = count - mm.inventory_offset;
	if (visible > MM_INV_VISIBLE)
		visible = MM_INV_VISIBLE;

	for (i = 0; i < visible; i++) {
		int obj = mm_find_inventory(ego, count - mm.inventory_offset - i);
		const uint8_t *text;
		uint8_t line[MM_INV_MAX_CHARS + 1];
		int n = 0;

		if (!obj)
			break;

		text = mm_object_or_actor_name(obj);
		if (!text)
			continue;

		while (text[n] && n < MM_INV_MAX_CHARS) {
			line[n] = text[n];
			n++;
		}
		line[n] = 0;

		mm_draw_string(framebuffer, pitch,
		               (i & 1) ? MM_INV_RIGHT_COL_X : MM_INV_LEFT_COL_X,
		               MM_VERB_TOP + MM_INV_AREA_TOP +
		               (i >> 1) * MM_INV_ROW_H,
		               line, 0);
	}

	// The arrows are side by side on NES, not stacked, and both sit on the
	// first row between the two columns.
	//
	// The down arrow's condition is a deliberate divergence from the NES
	// (see NES-CHANGES.md): the original shows it as soon as a second row
	// exists -- offset + 2 < count, ScummVM's `isNES ? 2 : 4` -- so a
	// third item puts an arrow on screen with nothing hidden behind it.
	// Every other SCUMM v2 platform waits for a genuinely hidden item,
	// and that is what the arrow means, so this port does too.
	// check_inventory() guards the click with the same test.
	if (mm.inventory_offset > 0) {
		uint8_t up[2] = { MM_INV_ARROW_UP, 0 };

		mm_draw_string(framebuffer, pitch, MM_INV_ARROW_UP_X,
		               MM_VERB_TOP + MM_INV_AREA_TOP, up, 0);
	}
	if (mm.inventory_offset + MM_INV_VISIBLE < count) {
		uint8_t down[2] = { MM_INV_ARROW_DOWN, 0 };

		mm_draw_string(framebuffer, pitch, MM_INV_ARROW_DOWN_X,
		               MM_VERB_TOP + MM_INV_AREA_TOP, down, 0);
	}
}

//
// The whole interface band below the room: sentence line, verb grid,
// inventory.
//
// One function owns the band because one function clears it. ScummVM redraws
// each piece on demand against a retained buffer; this engine composites every
// frame, so the three are painted together over a fresh black strip.
//
//
// The engine's own status line, in the blank row between the verb grid and the
// inventory.
//
// That row exists in the layout and the game never writes it, which makes it
// the one place a message of ours can go without displacing anything the game
// wanted there -- unlike the text band above the room, which is the game's own
// and busy with dialogue exactly when a player is most likely to be saving.
//
// It takes the inventory's colour -- the unhighlighted text sub-palette, which
// is what mm_draw_string() picks with highlight clear -- rather than a colour
// of its own.
//
// A colour of its own was tried: NES 0x23, light purple, named absolutely out
// of the slots that mirror the NES palette, so that it would be the same in
// every room and could not be mistaken for a verb or an inventory item. The
// reasoning was sound and the result was not. Light purple is not a colour the
// mansion leaves spare -- it is the kitchen's stove and tiles, the library
// floor, half the doors -- so a line in it reads as more scenery rather than
// as the engine speaking, and picking any absolute colour means picking one
// the next room may be full of. The interface's own yellow has the opposite
// property: a player already reads it as the machine talking, because the
// sentence line and the inventory are the only other things wearing it.
//
#define MM_STATUS_TOP    (MM_VERB_TOP + 40)
// Three seconds at the interpreter's 15 steps a second.
#define MM_STATUS_FRAMES 45

void mm_set_status(const char *text)
{
	unsigned i;

	for (i = 0; i + 1 < sizeof mm.status_text && text[i]; i++)
		mm.status_text[i] = (uint8_t) text[i];
	mm.status_text[i] = 0;
	mm.status_timer = MM_STATUS_FRAMES;
}

static void draw_status(uint8_t *framebuffer, int pitch)
{
	int n = 0, x;

	if (!mm.status_timer || !mm.status_text[0])
		return;

	while (mm.status_text[n])
		n++;

	// Centred, unlike everything else in this band. The sentence line starts
	// at the border indent and the inventory sits in two fixed columns,
	// because both belong to the game's layout; this line belongs to no
	// column and centring is what stops it looking like a third one.
	x = (MM_SCREEN_W - n * MM_GLYPH_W) / 2;
	if (x < 0)
		x = 0;

	mm_draw_string(framebuffer, pitch, x, MM_STATUS_TOP,
	               mm.status_text, 0);
}

//
// A checksum of everything the interface band draws from.
//
// The band is by far the most expensive thing on the screen -- hardware
// profiled it at ~70 ms a frame, twice the whole room -- and most frames it
// is identical to the last one. Nothing else writes below MM_VERB_TOP, so
// when the inputs have not changed the band's pixels from the previous
// compose are still in the framebuffer, and the repaint can be skipped
// outright.
//
// A checksum of the inputs rather than dirty flags at every mutation site:
// a missed site would be a stale-interface bug that ships, a checksum can
// only ever cost a redundant repaint. FNV-1a over ~1.5 KB of state is
// nothing next to the repaint it replaces. The framebuffer pointer is
// hashed too, so a caller composing into a different buffer (the desktop
// harness renders rooms into fresh allocations) can never inherit a stale
// skip.
//
static uint32_t ui_hash_bytes(uint32_t h, const void *p, unsigned n)
{
	const uint8_t *b = p;

	while (n--) {
		h ^= *b++;
		h *= 16777619u;
	}
	return h;
}

static uint32_t ui_hash(const uint8_t *framebuffer)
{
	uint32_t h = 2166136261u;
	int ego = mm_read_var(MM_VAR_EGO);
	int count = mm_inventory_count(ego);
	int status_up = mm.status_timer != 0;
	int slot, i;

	h = ui_hash_bytes(h, &framebuffer, sizeof framebuffer);
	h = ui_hash_bytes(h, &mm.user_state, sizeof mm.user_state);
	h = ui_hash_bytes(h, mm.sentence_text,
	                  (unsigned) sizeof mm.sentence_text);
	h = ui_hash_bytes(h, &status_up, sizeof status_up);
	if (status_up)
		h = ui_hash_bytes(h, mm.status_text,
		                  (unsigned) sizeof mm.status_text);

	for (slot = 1; slot < MM_NUM_VERBS; slot++) {
		const struct mm_verb *v = &verbs[slot];

		h = ui_hash_bytes(h, &v->verbid, sizeof v->verbid);
		h = ui_hash_bytes(h, &v->curmode, sizeof v->curmode);
		h = ui_hash_bytes(h, &v->x, sizeof v->x);
		h = ui_hash_bytes(h, &v->y, sizeof v->y);
		h = ui_hash_bytes(h, v->name, (unsigned) sizeof v->name);
	}

	// The camera mode replaces the whole band, so its state is band
	// state: without this fold the replaced band would draw once and
	// freeze, its inputs invisible to everything hashed above.
	h = mm_loopycam_ui_hash(h);

	h = ui_hash_bytes(h, &ego, sizeof ego);
	h = ui_hash_bytes(h, &count, sizeof count);
	h = ui_hash_bytes(h, &mm.inventory_offset, sizeof mm.inventory_offset);
	for (i = 0; i < MM_INV_VISIBLE; i++) {
		int obj = (i < count - mm.inventory_offset)
		        ? mm_find_inventory(ego, count - mm.inventory_offset - i)
		        : 0;

		h = ui_hash_bytes(h, &obj, sizeof obj);
	}

	return h;
}

// In work RAM: ui_hash runs every frame, band redrawn or not, and from the
// cartridge it cost about 5 ms of each one (tools/mm_cost.py).
MM_HOT void mm_draw_verbs(uint8_t *framebuffer, int pitch)
{
	static uint32_t last_hash;
	uint32_t h = ui_hash(framebuffer);
	int y;

	if (h == last_hash)
		return;
	last_hash = h;

	for (y = 0; y < MM_VERB_H; y++)
		memset(framebuffer + (MM_VERB_TOP + y) * pitch,
		       MM_SLOT_NES_BASE + MM_NES_BLACK, MM_SCREEN_W);

	// The camera mode takes the whole band: instructions where the verbs
	// were, status where the inventory was. The game's own band state is
	// untouched underneath and comes back exactly as it was on exit.
	if (mm_loopycam_active()) {
		mm_loopycam_draw_band(framebuffer, pitch);
		return;
	}

	if (mm.user_state & MM_USERSTATE_IFACE_ALL)
		mm_draw_string(framebuffer, pitch, MM_SENTENCE_LEFT,
		               MM_SENTENCE_TOP, mm.sentence_text, 0);

	draw_verb_grid(framebuffer, pitch);
	draw_inventory(framebuffer, pitch);
	draw_status(framebuffer, pitch);
}
//
// Serialize the verb table.
//
// Field by field rather than a memcpy of the array: struct padding is not
// part of the ABI contract between a host build and an SH-1 build, and a save
// written by the desktop harness must be readable by the cartridge for the
// round-trip test to mean anything.
//
unsigned mm_verbs_state_size(void)
{
	return MM_NUM_VERBS * (8 + MM_VERB_NAME_MAX);
}

void mm_verbs_state_save(uint8_t *p)
{
	int i, j;

	for (i = 0; i < MM_NUM_VERBS; i++) {
		const struct mm_verb *v = &verbs[i];

		*p++ = v->verbid;
		*p++ = v->curmode;
		*p++ = v->prep;
		*p++ = v->key;
		*p++ = (uint8_t) (v->x >> 8);
		*p++ = (uint8_t) v->x;
		*p++ = (uint8_t) (v->y >> 8);
		*p++ = (uint8_t) v->y;
		for (j = 0; j < MM_VERB_NAME_MAX; j++)
			*p++ = (uint8_t) v->name[j];
	}
}

void mm_verbs_state_load(const uint8_t *p)
{
	int i, j;

	for (i = 0; i < MM_NUM_VERBS; i++) {
		struct mm_verb *v = &verbs[i];

		v->verbid = *p++;
		v->curmode = *p++;
		v->prep = *p++;
		v->key = *p++;
		v->x = (int16_t) ((p[0] << 8) | p[1]); p += 2;
		v->y = (int16_t) ((p[0] << 8) | p[1]); p += 2;
		for (j = 0; j < MM_VERB_NAME_MAX; j++)
			v->name[j] = (char) *p++;
		v->name[MM_VERB_NAME_MAX - 1] = 0;
	}
}
