//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Saved games, into the cartridge's 8 KB of battery-backed SRAM.
//
// Maniac Mansion drives save and load from its own scripts -- there is no
// engine-level menu in the original -- so the whole feature hangs off one
// opcode, o4_saveLoadGame, which script 163 calls with 1 for load and 2 for
// save and then reads a result code back out of a variable.
//
// The state that has to survive is about 18 KB uncompressed, against 8 KB of
// SRAM, so it is byte-RLE'd on the way out. That is not a gamble: SCUMM state
// is mostly runs of a repeated byte -- three 775-entry object tables that
// barely change from their initial values, 80 script slots of which a handful
// are ever live, 2,080 local variables that are nearly all zero, and 32-bit
// variables whose top three bytes are almost always zero. mm_save_measure()
// exists so the ratio is a measurement rather than a hope; the host harness
// prints it.
//
// Everything here is written and read byte-wise, big-endian. The format is our
// own rather than SCUMM's, but a save written by the desktop harness has to be
// loadable by the cartridge for the round-trip test to prove anything, so
// struct layout and host endianness must not leak into it.
//

#include <string.h>

#include "gfx.h"
#include "lp_res.h"
#include "lp_save.h"
#include "mm.h"
#include "vm/vars.h"

// Bumped whenever the field list below changes. A save from an older build is
// refused rather than misread -- the failure mode of guessing is a corrupted
// game several rooms later, which is exactly the bug class that is hardest to
// attribute.
// Bumped to 2 when actor names joined the actor record, to 3 when carried
// objects gained the address of their code block, and to 4 when o5_setObjectName
// started recording renames. An older save has no field there, so reading one
// would shift everything after it -- which is exactly the failure the version
// check exists to refuse. Bumped to 5 when MM_VERB_NAME_MAX grew from 16 to
// 32 for the title sequence's copyright text, which widens every verb record.
#define MM_SAVE_VERSION 5

#define MM_SAVE_MAGIC 0x4D4D5631u   // "MMV1"

// Header, then the RLE stream. Sixteen bytes, all big-endian.
//
//   0  u32 magic
//   4  u16 version
//   6  u16 room
//   8  u32 raw_len        length of the staged image, for the decoder
//  12  u16 crc16          over the *staged* image, not the compressed one
//  14  u16 reserved
#define MM_SAVE_HDR 16

// The staging buffer. Sized well above what mm_save_measure() reports, so that
// adding fields does not silently start truncating saves; if it ever is
// outgrown, stage_state() reports it rather than overrunning, and the harness's
// --savetest prints the real figure on every run.
#define MM_SAVE_RAW_MAX 24576

static uint8_t staging[MM_SAVE_RAW_MAX];

// Compressed image, shared by save, load and measure -- none of which can be
// in flight at once. Sized for RLE's worst case, one control byte per 128
// literals, so a completely incompressible state still fits.
static uint8_t packed[MM_SAVE_RAW_MAX + MM_SAVE_RAW_MAX / 128 + 16];

// ---------------------------------------------------------------------------
// Primitives
// ---------------------------------------------------------------------------

//
// A cursor that can run off the end without writing off the end.
//
// Serialization is a long straight-line sequence of appends, and checking each
// one at its call site would triple the length of the code and give thirty
// places for the check to be forgotten. Instead the cursor latches an overflow
// flag and stops writing; the caller tests once at the end.
//
struct sl_cursor {
	uint8_t *buf;
	unsigned len;
	unsigned cap;
	int overflow;
};

static void sl_u8(struct sl_cursor *c, unsigned v)
{
	if (c->len >= c->cap) {
		c->overflow = 1;
		return;
	}
	c->buf[c->len++] = (uint8_t) v;
}

static void sl_u16(struct sl_cursor *c, unsigned v)
{
	sl_u8(c, v >> 8);
	sl_u8(c, v);
}

static void sl_u32(struct sl_cursor *c, uint32_t v)
{
	sl_u8(c, v >> 24);
	sl_u8(c, v >> 16);
	sl_u8(c, v >> 8);
	sl_u8(c, v);
}

static void sl_bytes(struct sl_cursor *c, const void *p, unsigned n)
{
	const uint8_t *b = (const uint8_t *) p;
	unsigned i;

	for (i = 0; i < n; i++)
		sl_u8(c, b[i]);
}

// The reader is the mirror image, and short-reads as zero rather than reading
// past the buffer -- a truncated save then loads as a plausible-but-wrong
// state instead of a wild read, and the CRC has already rejected it anyway.
struct sl_reader {
	const uint8_t *buf;
	unsigned len;
	unsigned pos;
	int overflow;
};

static unsigned rd_u8(struct sl_reader *r)
{
	if (r->pos >= r->len) {
		r->overflow = 1;
		return 0;
	}
	return r->buf[r->pos++];
}

static unsigned rd_u16(struct sl_reader *r)
{
	unsigned hi = rd_u8(r);

	return (hi << 8) | rd_u8(r);
}

static uint32_t rd_u32(struct sl_reader *r)
{
	uint32_t v = (uint32_t) rd_u16(r) << 16;

	return v | rd_u16(r);
}

static void rd_bytes(struct sl_reader *r, void *p, unsigned n)
{
	uint8_t *b = (uint8_t *) p;
	unsigned i;

	for (i = 0; i < n; i++)
		b[i] = (uint8_t) rd_u8(r);
}

//
// CRC-16/CCITT, bitwise.
//
// Over six kilobytes at 16 MHz this is a fraction of a millisecond and runs
// twice per save, so the 512-byte table the fast version would need is not
// worth the RAM.
//
static uint16_t crc16(const uint8_t *p, unsigned n)
{
	uint16_t crc = 0xFFFF;
	unsigned i, b;

	for (i = 0; i < n; i++) {
		crc ^= (uint16_t) p[i] << 8;
		for (b = 0; b < 8; b++)
			crc = (crc & 0x8000) ? (uint16_t) ((crc << 1) ^ 0x1021)
			                     : (uint16_t) (crc << 1);
	}
	return crc;
}

// ---------------------------------------------------------------------------
// Byte RLE
//
//   0x00..0x7F  run: (n + 1) copies of the following byte      (1..128)
//   0x80..0xFF  literal: (n - 0x7F) bytes follow               (1..128)
//
// A run costs two bytes, so runs of two are left as literals -- encoding them
// as runs would break even at best and cost a byte whenever it interrupts a
// literal stretch.
// ---------------------------------------------------------------------------

static unsigned rle_encode(const uint8_t *src, unsigned n, uint8_t *dst,
                           unsigned cap)
{
	unsigned i = 0, out = 0;

	while (i < n) {
		unsigned run = 1;

		while (run < 128 && i + run < n && src[i + run] == src[i])
			run++;

		if (run >= 3) {
			if (out + 2 > cap)
				return 0;
			dst[out++] = (uint8_t) (run - 1);
			dst[out++] = src[i];
			i += run;
			continue;
		}

		// Gather literals up to the next run of three or more.
		{
			unsigned start = i, lit = 0;

			while (i < n && lit < 128) {
				if (i + 2 < n && src[i] == src[i + 1] &&
				    src[i] == src[i + 2])
					break;
				i++;
				lit++;
			}
			if (out + 1 + lit > cap)
				return 0;
			dst[out++] = (uint8_t) (0x7F + lit);
			memcpy(dst + out, src + start, lit);
			out += lit;
		}
	}
	return out;
}

static unsigned rle_decode(const uint8_t *src, unsigned n, uint8_t *dst,
                           unsigned cap)
{
	unsigned i = 0, out = 0;

	while (i < n) {
		unsigned c = src[i++];

		if (c < 0x80) {
			unsigned run = c + 1;

			if (i >= n || out + run > cap)
				return 0;
			memset(dst + out, src[i++], run);
			out += run;
		} else {
			unsigned lit = c - 0x7F;

			if (i + lit > n || out + lit > cap)
				return 0;
			memcpy(dst + out, src + i, lit);
			i += lit;
			out += lit;
		}
	}
	return out;
}

// ---------------------------------------------------------------------------
// The state itself
// ---------------------------------------------------------------------------

//
// One walk over everything that has to survive, in a fixed order.
//
// Save and load are written as one function parameterised by direction rather
// than two mirrored ones, because two mirrored lists drift: the failure mode is
// a field added to one and forgotten in the other, which silently shifts every
// subsequent field and is invisible until some unrelated variable comes back
// wrong. Here a field cannot exist on one side only.
//
#define SL_FIELD(save_expr, load_expr) do { \
	if (saving) { save_expr; } else { load_expr; } \
} while (0)

static void sl_walk(struct sl_cursor *c, struct sl_reader *r, int saving)
{
	int i, j;

	// -- variables ----------------------------------------------------
	//
	// 32 bits each, matching the in-memory width. v2 variables are bytes
	// in the original, but o2_setBitVar packs bit variables into the same
	// array and the engine keeps them widened, so narrowing here would
	// lose the high bits of whatever the bit-variable block happens to
	// occupy. The RLE reclaims the three zero bytes.
	for (i = 0; i < MM_NUM_VARIABLES; i++)
		SL_FIELD(sl_u32(c, (uint32_t) mm.vars[i]),
		         mm.vars[i] = (int32_t) rd_u32(r));

	// -- object tables ------------------------------------------------
	SL_FIELD(sl_bytes(c, mm.object_owner, MM_NUM_GLOBAL_OBJECTS),
	         rd_bytes(r, mm.object_owner, MM_NUM_GLOBAL_OBJECTS));
	SL_FIELD(sl_bytes(c, mm.object_state, MM_NUM_GLOBAL_OBJECTS),
	         rd_bytes(r, mm.object_state, MM_NUM_GLOBAL_OBJECTS));
	SL_FIELD(sl_bytes(c, mm.object_room, MM_NUM_GLOBAL_OBJECTS),
	         rd_bytes(r, mm.object_room, MM_NUM_GLOBAL_OBJECTS));

	// -- inventory ----------------------------------------------------
	for (i = 0; i < MM_NUM_INVENTORY; i++) {
		SL_FIELD(sl_u16(c, mm.inventory[i]),
		         mm.inventory[i] = (uint16_t) rd_u16(r));
		// An archive offset, not a pointer -- see struct mm_state.
		SL_FIELD(sl_u32(c, mm.inventory_obcd[i]),
		         mm.inventory_obcd[i] = rd_u32(r));
	}

	// -- renamed objects ----------------------------------------------
	//
	// Which puzzle steps have happened is recorded in object state, but
	// what the player is *told* about them is here: a jar that has been
	// filled reads "jar of water" and there is nothing else that says so.
	for (i = 0; i < MM_NUM_NEW_NAMES; i++) {
		SL_FIELD(sl_u16(c, mm.new_name_obj[i]),
		         mm.new_name_obj[i] = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u32(c, mm.new_name_offs[i]),
		         mm.new_name_offs[i] = rd_u32(r));
	}

	// -- actors -------------------------------------------------------
	for (i = 0; i < MM_NUM_ACTORS; i++) {
		struct mm_actor *a = &mm.actors[i];

		SL_FIELD(sl_u8(c, a->number),   a->number = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, a->room),     a->room = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->x), a->x = (int16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->y), a->y = (int16_t) rd_u16(r));
		SL_FIELD(sl_u8(c, a->elevation), a->elevation = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u16(c, a->facing),  a->facing = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u8(c, a->costume),  a->costume = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, a->talk_color), a->talk_color = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, a->moving),   a->moving = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, a->visible),  a->visible = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, a->sound),    a->sound = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, a->walkbox),  a->walkbox = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, a->anim),     a->anim = (uint8_t) rd_u8(r));

		// The whole of ActorWalkData. An actor caught mid-leg has to
		// resume that leg: its route is not recoverable from where it
		// happens to be standing.
		SL_FIELD(sl_u16(c, (uint16_t) a->walk_x),
		         a->walk_x = (int16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->walk_y),
		         a->walk_y = (int16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->walk_cur_x),
		         a->walk_cur_x = (int16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->walk_cur_y),
		         a->walk_cur_y = (int16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->walk_next_x),
		         a->walk_next_x = (int16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->walk_next_y),
		         a->walk_next_y = (int16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->walk_delta_x),
		         a->walk_delta_x = (int16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->walk_delta_y),
		         a->walk_delta_y = (int16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, a->walk_xfrac),
		         a->walk_xfrac = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, a->walk_yfrac),
		         a->walk_yfrac = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, a->walk_xadd),
		         a->walk_xadd = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, a->walk_yadd),
		         a->walk_yadd = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->step_threshold),
		         a->step_threshold = (int16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, (uint16_t) a->dest_dir),
		         a->dest_dir = (int16_t) rd_u16(r));
		SL_FIELD(sl_u8(c, a->dest_box), a->dest_box = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, a->cur_box),  a->cur_box = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, a->walk_facing),
		         a->walk_facing = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u16(c, a->target_facing),
		         a->target_facing = (uint16_t) rd_u16(r));
		// An archive offset, not a pointer -- see struct mm_actor.
		SL_FIELD(sl_u32(c, a->name_offs),
		         a->name_offs = rd_u32(r));
		SL_FIELD(sl_u16(c, a->cost_curpos),
		         a->cost_curpos = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, a->cost_start),
		         a->cost_start = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, a->cost_end),
		         a->cost_end = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, a->cost_frame),
		         a->cost_frame = (uint16_t) rd_u16(r));
		SL_FIELD(sl_bytes(c, a->palette, sizeof a->palette),
		         rd_bytes(r, a->palette, sizeof a->palette));
	}

	// -- script slots and their locals --------------------------------
	for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++) {
		struct mm_script_slot *s = &mm.vm.slot[i];

		SL_FIELD(sl_u32(c, s->offs), s->offs = rd_u32(r));
		SL_FIELD(sl_u32(c, (uint32_t) s->delay),
		         s->delay = (int32_t) rd_u32(r));
		SL_FIELD(sl_u16(c, s->number), s->number = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, s->delay_frame_count),
		         s->delay_frame_count = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u8(c, s->status),  s->status = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, s->where),   s->where = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, s->freeze_count),
		         s->freeze_count = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, s->cutscene_override),
		         s->cutscene_override = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, s->cycle),   s->cycle = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, s->freeze_resistant),
		         s->freeze_resistant = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, s->recursive),
		         s->recursive = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, s->didexec), s->didexec = (uint8_t) rd_u8(r));

		for (j = 0; j <= MM_NUM_SCRIPT_LOCAL; j++)
			SL_FIELD(sl_u32(c, (uint32_t) mm.vm.localvar[i][j]),
			         mm.vm.localvar[i][j] = (int32_t) rd_u32(r));
	}

	// -- cutscene and nesting stacks ----------------------------------
	for (i = 0; i < MM_MAX_CUTSCENE; i++) {
		SL_FIELD(sl_u32(c, mm.vm.cutscene_ptr[i]),
		         mm.vm.cutscene_ptr[i] = rd_u32(r));
		SL_FIELD(sl_u8(c, mm.vm.cutscene_script[i]),
		         mm.vm.cutscene_script[i] = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u16(c, (uint16_t) mm.vm.cutscene_data[i]),
		         mm.vm.cutscene_data[i] = (int16_t) rd_u16(r));
	}
	SL_FIELD(sl_u16(c, (uint16_t) mm.vm.cutscene_script_index),
	         mm.vm.cutscene_script_index = (int16_t) rd_u16(r));
	SL_FIELD(sl_u8(c, mm.vm.cutscene_stack_pointer),
	         mm.vm.cutscene_stack_pointer = (uint8_t) rd_u8(r));

	for (i = 0; i < MM_MAX_NESTING; i++) {
		SL_FIELD(sl_u16(c, mm.vm.nest[i].number),
		         mm.vm.nest[i].number = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u8(c, mm.vm.nest[i].where),
		         mm.vm.nest[i].where = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, mm.vm.nest[i].slot),
		         mm.vm.nest[i].slot = (uint8_t) rd_u8(r));
	}
	SL_FIELD(sl_u8(c, mm.vm.num_nested_scripts),
	         mm.vm.num_nested_scripts = (uint8_t) rd_u8(r));

	// -- room and interface -------------------------------------------
	SL_FIELD(sl_u16(c, mm.current_room), mm.current_room = (uint16_t) rd_u16(r));
	SL_FIELD(sl_u16(c, mm.room_resource),
	         mm.room_resource = (uint16_t) rd_u16(r));
	SL_FIELD(sl_u8(c, mm.user_state),  mm.user_state = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.user_put),    mm.user_put = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.costume_set), mm.costume_set = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.camera_follows),
	         mm.camera_follows = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.camera_mode),
	         mm.camera_mode = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.camera_moving_to_actor),
	         mm.camera_moving_to_actor = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u16(c, (uint16_t) mm.camera_cur_x),
	         mm.camera_cur_x = (int16_t) rd_u16(r));
	SL_FIELD(sl_u16(c, (uint16_t) mm.camera_dest_x),
	         mm.camera_dest_x = (int16_t) rd_u16(r));
	SL_FIELD(sl_u16(c, (uint16_t) mm.screen_start_strip),
	         mm.screen_start_strip = (int16_t) rd_u16(r));
	SL_FIELD(sl_u8(c, mm.inventory_offset),
	         mm.inventory_offset = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.default_talk_color),
	         mm.default_talk_color = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.actor_to_print_for),
	         mm.actor_to_print_for = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.current_sound), mm.current_sound = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.current_music), mm.current_music = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.flashlight_x_strips),
	         mm.flashlight_x_strips = (uint8_t) rd_u8(r));
	SL_FIELD(sl_u8(c, mm.flashlight_y_strips),
	         mm.flashlight_y_strips = (uint8_t) rd_u8(r));

	// -- sentence queue -----------------------------------------------
	SL_FIELD(sl_u8(c, mm.sentence_num), mm.sentence_num = (uint8_t) rd_u8(r));
	for (i = 0; i < MM_NUM_SENTENCE; i++) {
		SL_FIELD(sl_u8(c, mm.sentence[i].verb),
		         mm.sentence[i].verb = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u8(c, mm.sentence[i].preposition),
		         mm.sentence[i].preposition = (uint8_t) rd_u8(r));
		SL_FIELD(sl_u16(c, mm.sentence[i].object_a),
		         mm.sentence[i].object_a = (uint16_t) rd_u16(r));
		SL_FIELD(sl_u16(c, mm.sentence[i].object_b),
		         mm.sentence[i].object_b = (uint16_t) rd_u16(r));
	}
	SL_FIELD(sl_bytes(c, mm.sentence_text, sizeof mm.sentence_text),
	         rd_bytes(r, mm.sentence_text, sizeof mm.sentence_text));

	SL_FIELD(sl_bytes(c, mm.resource_mapper, sizeof mm.resource_mapper),
	         rd_bytes(r, mm.resource_mapper, sizeof mm.resource_mapper));

	// -- state owned by other modules ---------------------------------
	//
	// The verb table is script-created, so it cannot be rebuilt by
	// re-entering the room -- the scripts that made it have already run.
	// The box flags are the one thing in the game that writes room data.
	{
		unsigned n;
		uint8_t tmp[64];

		n = mm_verbs_state_size();
		if (saving) {
			// Serialized straight into the cursor rather than via a
			// scratch buffer: 1,200 bytes is more stack than this
			// build's 32 KB is worth spending on a copy.
			unsigned start = c->len;

			if (c->len + n <= c->cap) {
				mm_verbs_state_save(c->buf + start);
				c->len += n;
			} else {
				c->overflow = 1;
			}
		} else {
			if (r->pos + n <= r->len) {
				mm_verbs_state_load(r->buf + r->pos);
				r->pos += n;
			} else {
				r->overflow = 1;
			}
		}

		n = mm_boxes_state_size();
		if (n > sizeof tmp)
			n = sizeof tmp;
		if (saving) {
			mm_boxes_state_save(tmp);
			sl_bytes(c, tmp, n);
		} else {
			rd_bytes(r, tmp, n);
			// Deferred: mm_load_boxes() has not run yet and would
			// overwrite these. mm_save_load() applies them after.
			memcpy(staging + MM_SAVE_RAW_MAX - sizeof tmp, tmp, n);
		}
	}
}

// ---------------------------------------------------------------------------
// Public entry points
// ---------------------------------------------------------------------------

//
// Serialize into `staging`, returning the length. Zero means it did not fit,
// which can only be a coding error -- MM_SAVE_RAW_MAX is checked against the
// real figure by mm_save_measure().
//
static unsigned stage_state(void)
{
	struct sl_cursor c;

	c.buf = staging;
	c.len = 0;
	// Leave the tail free for the deferred box flags on the load path, so
	// the two never overlap regardless of how the state grows.
	c.cap = MM_SAVE_RAW_MAX - 64;
	c.overflow = 0;

	sl_walk(&c, 0, 1);
	return c.overflow ? 0 : c.len;
}

unsigned mm_save_measure(unsigned *compressed)
{
	unsigned raw = stage_state();

	if (compressed)
		*compressed = raw ? rle_encode(staging, raw, packed,
		                               sizeof packed)
		                  : 0;
	return raw;
}

//
// Write the current state to one of the two SRAM slots.
//
// The game's own save screen reaches the first; the quicksave buttons reach
// the second. Nothing else differs between them -- same staging, same
// compression, same header -- so they are one function with the slot passed
// in rather than two that would drift apart.
//
static int save_to(uint32_t off, unsigned cap)
{
	unsigned raw, n;
	uint8_t *body = packed + MM_SAVE_HDR;
	struct sl_cursor hdr;

	raw = stage_state();
	if (!raw)
		return 0;

	n = rle_encode(staging, raw, body, cap - MM_SAVE_HDR);
	if (!n)
		return 0;

	hdr.buf = packed;
	hdr.len = 0;
	hdr.cap = MM_SAVE_HDR;
	hdr.overflow = 0;
	sl_u32(&hdr, MM_SAVE_MAGIC);
	sl_u16(&hdr, MM_SAVE_VERSION);
	sl_u16(&hdr, mm.current_room);
	sl_u32(&hdr, raw);
	sl_u16(&hdr, crc16(staging, raw));
	sl_u16(&hdr, 0);

	LP_SaveWrite(off, packed, (uint16_t) (MM_SAVE_HDR + n));
	return 1;
}

static int load_from(uint32_t off)
{
	struct sl_reader r;
	struct sl_reader hdr;
	unsigned len, raw, got;
	uint32_t magic;
	unsigned version, room;
	uint16_t want_crc;
	uint8_t boxflags[64];

	len = LP_SaveLength(off);
	if (len < MM_SAVE_HDR || len > sizeof packed)
		return 0;
	if (!LP_SaveRead(off, packed, (uint16_t) len))
		return 0;

	hdr.buf = packed;
	hdr.len = MM_SAVE_HDR;
	hdr.pos = 0;
	hdr.overflow = 0;
	magic = rd_u32(&hdr);
	version = rd_u16(&hdr);
	room = rd_u16(&hdr);
	raw = rd_u32(&hdr);
	want_crc = (uint16_t) rd_u16(&hdr);

	if (magic != MM_SAVE_MAGIC || version != MM_SAVE_VERSION)
		return 0;
	if (!raw || raw > MM_SAVE_RAW_MAX - 64)
		return 0;

	got = rle_decode(packed + MM_SAVE_HDR, len - MM_SAVE_HDR, staging,
	                 MM_SAVE_RAW_MAX - 64);
	if (got != raw || crc16(staging, raw) != want_crc)
		return 0;

	r.buf = staging;
	r.len = raw;
	r.pos = 0;
	r.overflow = 0;
	sl_walk(0, &r, 0);
	if (r.overflow)
		return 0;

	memcpy(boxflags, staging + MM_SAVE_RAW_MAX - sizeof boxflags,
	       sizeof boxflags);

	//
	// Rebuild everything derived from the room resource.
	//
	// Not mm_start_scene(): that would run the room's entry code and
	// script 5, which between them would overwrite a good part of what was
	// just restored. The room's *resource-derived* state is all that is
	// missing, because it is the only thing not in the save -- it lives in
	// cartridge ROM and is reachable from the room number alone.
	//
	// Stale draw requests from before the load go first, so the sweep at
	// the end of mm_setup_room_resource() -- which queues the restored
	// room's intrinsic-state objects for drawing -- survives. With the
	// order reversed, a load put the room back with every open door and
	// revealed object painted shut.
	// The room's objects are repainted from the states just restored.
	mm.objects_dirty = 1;

	if (!mm_setup_room_resource((int) room))
		return 0;

	// After mm_load_boxes(), which re-read the unmodified ROM copy.
	mm_boxes_state_load(boxflags);

	mm_load_costume_set(mm.costume_set);

	// Actor sprite data is a decoded view of the costume, keyed on the
	// frame that was restored.
	{
		int i;

		for (i = 0; i < MM_NUM_ACTORS; i++)
			if (mm.actors[i].costume)
				mm_costume_decode_data(&mm.actors[i],
				                       mm.actors[i].cost_frame);
	}

	mm.full_redraw = 1;
	return 1;
}

//
// The two slots.
//
// The game's own save screen writes the first and knows nothing about the
// second; the quicksave is ours, reached from the shoulder buttons, and the
// point of it is that using it cannot cost somebody the save they made
// deliberately. That is the whole reason for a separate slot rather than a
// second way of writing the same one.
//
int mm_save_game(void)  { return save_to(LP_SAVE_OFF_GAME, LP_SAVE_GAME_MAX); }
int mm_load_game(void)  { return load_from(LP_SAVE_OFF_GAME); }
int mm_quick_save(void) { return save_to(LP_SAVE_OFF_QUICK, LP_SAVE_QUICK_MAX); }
int mm_quick_load(void) { return load_from(LP_SAVE_OFF_QUICK); }

//
// Whether the quick slot holds anything, so a refused load can say which of
// the two failures it was: nothing saved yet, or something there that could
// not be read. They mean opposite things to a player -- one is "you have not
// done it" and the other is "your save is gone".
//
int mm_quick_exists(void)
{
	return LP_SaveLength(LP_SAVE_OFF_QUICK) >= MM_SAVE_HDR;
}

// ---------------------------------------------------------------------------
// The opcode
// ---------------------------------------------------------------------------

//
// o4_saveLoadGame.
//
// ScummVM's ScummEngine_v4::o4_saveLoadGame special-cases Maniac Mansion v1:
// the argument is not the usual packed operation-and-slot byte but simply 1
// for load and 2 for save, and the slot is always 1. The result codes it
// writes back are the ones the game's own script tests against -- 3 and 5 for
// a load that did or did not work, 0 and 2 for a save.
//
void vm_o4_saveLoadGame(void)
{
	int a, result = 0;

	mm_get_result_pos();
	a = mm_get_var_or_direct_byte(MM_PARAM_1);

	switch (a) {
	case 1:
		result = mm_load_game() ? 3 : 5;
		break;
	case 2:
		result = mm_save_game() ? 0 : 2;
		break;
	default:
		mm_debug("saveLoadGame: unhandled operation %d", a);
		result = 2;
		break;
	}

	mm_set_result(result);

	// A successful load replaced every script slot, including the one this
	// opcode is executing from. Carrying on would step a pointer into the
	// old script at an offset that now means something else, so drop out of
	// the execute loop the same way o2_chainScript does when it replaces
	// the running script wholesale. The restored slots resume next frame.
	if (a == 1 && result == 3)
		mm_set_no_script();
}
