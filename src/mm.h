//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Engine state for the SCUMM v1 (NES Maniac Mansion) interpreter.
//
// ScummVM's class hierarchy -- ScummEngine_v2 : v3old : v3 : v4 : v5 : Engine,
// with a separate Gdi, CostumeRenderer, CharsetRenderer and ResourceManager --
// collapses here into one flat struct and a set of plain functions. There is
// exactly one game and one platform, so the indirection buys nothing, and on a
// cacheless SH-1 every vtable dispatch is a cache-miss-equivalent.
//
// This file must not include any Loopy or SH-1 header. Everything hardware
// facing goes through platform/, which is what lets host/ build these same
// sources natively.
//

#ifndef __MM_H__
#define __MM_H__

#include <stdint.h>

// ---------------------------------------------------------------------------
// Resource space
//
// From ScummVM's resource_v2.cpp, the branch for version 1 on kPlatformNES.
// Costume space is overloaded: 0-24 real costumes, 25-36 sprite tables,
// 37-76 room graphics, 77 the charset translation table, 78 the preposition
// list, 79 allocated but unused.
// ---------------------------------------------------------------------------

#define MM_NUM_GLOBAL_OBJECTS 775
#define MM_NUM_VARIABLES      800
#define MM_NUM_INVENTORY      80
#define MM_NUM_ACTORS         25
#define MM_NUM_VERBS          50
#define MM_NUM_LOCAL_SCRIPTS  200
#define MM_NUM_LOCAL_OBJECTS  200
// _numNewNames, which readIndexFile() sets to 50 for a v1/v2 game. The
// original overflows the table with an error rather than reusing a slot, so
// the size is part of the behaviour and not a budget.
#define MM_NUM_NEW_NAMES      50

// From ScummVM's script.h. Deliberately kept at its values: a v2 game uses far
// fewer slots in practice, but matching removes a whole class of "works in
// ScummVM, not here" divergence, and 80 slots costs about 9 KB of a budget
// with hundreds of kilobytes spare.
#define MM_NUM_SCRIPT_SLOT  80
#define MM_NUM_SCRIPT_LOCAL 25
#define MM_MAX_CUTSCENE     5
#define MM_MAX_NESTING      15

// Script slot status (ScriptSlot.status). MM_SS_FROZEN is a flag ORed on top
// of the state, not a state of its own -- a script can be frozen while it is
// also waiting out a delay.
enum {
	MM_SS_DEAD    = 0,
	MM_SS_PAUSED  = 1,
	MM_SS_RUNNING = 2,
	MM_SS_FROZEN  = 0x80
};

// Where a running script's code lives (ScriptSlot.where).
enum {
	MM_WIO_NONE = 0,
	MM_WIO_ROOM = 1,
	MM_WIO_GLOBAL = 2,
	MM_WIO_LOCAL = 3,
	MM_WIO_INVENTORY = 4,
	MM_WIO_FLOBJECT = 5
};

// Pseudo script numbers for a room's entry and exit code.
// Slot index meaning "no script is executing".
#define MM_NO_SCRIPT 0xFF

#define MM_SCRIPT_EXCD 10001
#define MM_SCRIPT_ENCD 10002

// Argument-mode bits in a v2 opcode. The low five bits select the operation;
// these say whether each operand is a variable index or an immediate.
#define MM_PARAM_1 0x80
#define MM_PARAM_2 0x40
#define MM_PARAM_3 0x20

struct mm_script_slot {
	uint32_t offs;
	int32_t delay;
	uint16_t number;
	uint16_t delay_frame_count;
	uint8_t status;
	uint8_t where;
	uint8_t freeze_count;
	uint8_t cutscene_override;
	uint8_t cycle;
	uint8_t freeze_resistant;
	uint8_t recursive;
	uint8_t didexec;
};

struct mm_nested_script {
	uint16_t number;
	uint8_t where;
	uint8_t slot;
};

struct mm_vm {
	uint32_t cutscene_ptr[MM_MAX_CUTSCENE];
	uint8_t cutscene_script[MM_MAX_CUTSCENE];
	int16_t cutscene_data[MM_MAX_CUTSCENE];
	int16_t cutscene_script_index;
	uint8_t cutscene_stack_pointer;

	struct mm_script_slot slot[MM_NUM_SCRIPT_SLOT];
	int32_t localvar[MM_NUM_SCRIPT_SLOT][MM_NUM_SCRIPT_LOCAL + 1];

	struct mm_nested_script nest[MM_MAX_NESTING];
	uint8_t num_nested_scripts;
};

// Only the fields the virtual machine itself reads or writes. Rendering state
// (costume frame, animation counters, z-order) joins this in M3 -- keeping it
// out until then means the trace diff is comparing VM behaviour and nothing
// else.
struct mm_actor {
	uint8_t number;
	uint8_t room;
	int16_t x, y;
	uint8_t elevation;
	uint16_t facing;   // bearing in degrees, as SCUMM stores it
	uint8_t costume;
	uint8_t talk_color;
	uint8_t moving;           // MM_MF_* bitmask, not a boolean
	uint8_t visible;
	uint8_t sound;
	uint8_t walkbox;
	uint8_t anim;

	// Walk state, from ScummVM's ActorWalkData. All of it is saved: an
	// actor caught mid-leg by a save has to resume the same leg, and the
	// route it is following is not recoverable from its position alone.
	int16_t walk_x, walk_y;             // final destination
	int16_t walk_cur_x, walk_cur_y;     // where this leg started
	int16_t walk_next_x, walk_next_y;   // where this leg ends
	int16_t walk_delta_x, walk_delta_y; // step direction, one unit each
	uint16_t walk_xfrac, walk_yfrac;    // Bresenham accumulators
	uint16_t walk_xadd, walk_yadd;
	int16_t step_threshold;
	int16_t dest_dir;                   // facing on arrival, or -1
	uint8_t dest_box, cur_box;
	uint8_t walk_facing;                // quadrant of travel, 0-3
	uint16_t target_facing;
	// Where the actor's name sits in the archive, or 0 for none. An offset
	// rather than a pointer because it has to survive a save: the archive
	// is at a fixed address in cartridge ROM but at a malloc'd one in the
	// host harness, and the name itself is script data that is only ever
	// set once, by the boot script.
	uint32_t name_offs;
	// NES costumes are a flat sprite list animated as one unit, so a single
	// slot suffices where classic SCUMM needs sixteen.
	uint16_t cost_curpos;
	uint16_t cost_start;
	uint16_t cost_end;
	uint16_t cost_frame;
	uint8_t palette[16];
};

// One object as it appears in the current room. Positions are stored in tiles
// in the resource and scaled to pixels on load.
struct mm_object {
	uint16_t obj_nr;
	uint16_t obcd_offset;
	uint16_t obim_offset;
	int16_t x_pos, y_pos;
	uint16_t width, height;
	int16_t walk_x, walk_y;
	uint8_t parent;
	uint8_t parentstate;
	uint8_t actordir;
};

// User-interface state bits, from ScummVM's scumm.h. Scripts drive the
// interface through these, and the freeze bits are the ones with real VM
// consequences.
enum {
	MM_USERSTATE_SET_FREEZE      = 0x01,
	MM_USERSTATE_SET_CURSOR      = 0x02,
	MM_USERSTATE_SET_IFACE       = 0x04,
	MM_USERSTATE_FREEZE_ON       = 0x08,
	MM_USERSTATE_CURSOR_ON       = 0x10,
	MM_USERSTATE_IFACE_SENTENCE  = 0x20,
	MM_USERSTATE_IFACE_INVENTORY = 0x40,
	MM_USERSTATE_IFACE_VERBS     = 0x80
};

#define MM_USERSTATE_IFACE_ALL (MM_USERSTATE_IFACE_SENTENCE | \
                                MM_USERSTATE_IFACE_INVENTORY | \
                                MM_USERSTATE_IFACE_VERBS)

// The script that turns a completed sentence into actions.
#define MM_SENTENCE_SCRIPT 2

// The sentence queue: verb plus up to two objects, waiting to be run.
#define MM_NUM_SENTENCE 6

struct mm_sentence {
	uint8_t verb;
	uint8_t preposition;
	uint16_t object_a;
	uint16_t object_b;
};

// The verb script: every click is handed to this, which decides what it means.
#define MM_VERB_SCRIPT 4

// The room virtual screen is 32 tiles across, which is what o2_roomOps clamps
// the camera scroll limits against.
#define MM_SCREEN_TILES_W 32
#define MM_SCREEN_W (MM_SCREEN_TILES_W * 8)   // 256
#define MM_SCREEN_H 240

// Longest inline message a script can emit. ScummVM uses a 512-byte stack
// buffer for the same purpose.
#define MM_MESSAGE_MAX 512

// Minimum frames a message stays up under the M1 stand-in timer.
#define MM_MESSAGE_MIN_FRAMES 30

struct mm_state {
	struct mm_vm vm;

	// Interpreter cursor. script_ptr walks script_org, which points into
	// cartridge ROM -- so unlike ScummVM there is never a reallocation to
	// guard against and refreshScriptPointer() has no analogue.
	const uint8_t *script_org;
	const uint8_t *script_ptr;
	uint8_t current_script;      // slot index, or 0xFF for none
	uint8_t opcode;
	uint16_t result_var_number;

	// 32-bit to match ScummVM. Not padding: o2_setBitVar packs bit variables
	// into this same array, and bit 15 of a 16-bit slot would be the sign bit.
	int32_t vars[MM_NUM_VARIABLES];

	uint8_t object_owner[MM_NUM_GLOBAL_OBJECTS];
	uint8_t object_state[MM_NUM_GLOBAL_OBJECTS];
	uint8_t object_room[MM_NUM_GLOBAL_OBJECTS];

	uint16_t inventory[MM_NUM_INVENTORY];
	// Where each carried object's code block sits in the archive, as an
	// offset from LP_ResArchiveBase(). ScummVM copies the block into an
	// rtInventory resource on pickup; there is nothing to copy here,
	// because the source is in cartridge ROM, so the address is recorded
	// instead. Zero means the slot is empty.
	uint32_t inventory_obcd[MM_NUM_INVENTORY];

	// Objects renamed by o5_setObjectName, and where the replacement name
	// lives in the archive. The game renames as a puzzle advances -- the
	// glass jar becomes the jar of water becomes the jar of developer --
	// and the new text is inline script data in cartridge ROM, so an
	// offset is all that has to be kept. Zero in new_name_obj[] is a free
	// slot.
	uint16_t new_name_obj[MM_NUM_NEW_NAMES];
	uint32_t new_name_offs[MM_NUM_NEW_NAMES];

	struct mm_actor actors[MM_NUM_ACTORS];

	uint16_t current_room;
	uint16_t room_resource;
	const uint8_t *room_ptr;
	uint16_t room_width;
	uint16_t room_height;
	uint16_t room_excd_offs;
	uint16_t room_encd_offs;
	uint16_t local_script_offset[MM_NUM_LOCAL_SCRIPTS];

	uint8_t user_state;
	uint8_t user_put;
	uint8_t sentence_num;
	struct mm_sentence sentence[MM_NUM_SENTENCE];
	// Verb, object, preposition, object -- composed by mm_draw_sentence()
	// and drawn every frame. Eighty bytes because that is what ScummVM
	// sizes its own buffer at: sixty printable characters, the padding
	// spaces the verb names carry, and a newline escape.
	uint8_t sentence_text[80];
	uint8_t default_talk_color;
	uint8_t actor_to_print_for;
	// Who is playing the talking chore, or 0 for nobody. This is ScummVM's
	// _useTalkAnims rather than its VAR_TALK_ACTOR: the variable records who
	// the *line* belongs to, for scripts to read, and is 0xFF for narration,
	// while this records who was actually given a mouth to move and so must
	// be given it back. Deliberately not saved -- no message state is, and a
	// restore re-shows the room's actors, which resets the chore anyway.
	uint8_t talk_anim_actor;
	// Bumped whenever the composed room image's inputs change: an object
	// repaint of the nametable, or a room load. The background cache in
	// gfx.c keys on it, so a missed bump would show a stale room --
	// which is why the bumps sit exactly where the inputs are written.
	// Renderer bookkeeping like objects_dirty below: neither saved nor
	// hashed.
	uint8_t room_image_gen;
	// Set when an object's intrinsic-state bit changes, cleared by the
	// sweep that repaints the room. Renderer bookkeeping, not VM state, so
	// it is neither saved nor hashed.
	uint8_t objects_dirty;
	//
	// ScummVM's _keepText: the last message ended with control code 2, so
	// it stays on screen and the *next* thing printed continues it rather
	// than replacing it.
	//
	// The wanted poster is what this is for. Script 53 prints "If found,
	// call {2}" and then, with no waitForMessage in between, prints one of
	// five numbers depending on VAR[76] -- so the line the player reads is
	// composed from two prints and only looks like one.
	//
	uint8_t keep_text;
	//
	// How much of the room has been revealed since it was entered, in
	// eight-pixel strips. The screen wipe; see mm_draw_room().
	//
	uint8_t room_reveal;
	// The engine's own status line -- quicksave and quickload say so here.
	// Transient, so neither saved nor hashed.
	// Long enough for the longest message plus its terminator: "quickload
	// failed (no data)" is twenty-six characters and was being cut to "no
	// da" at twenty-four.
	uint8_t status_text[32];
	uint16_t status_timer;
	uint8_t current_sound;
	uint8_t current_music;
	uint8_t camera_follows;
	uint8_t resource_mapper[128];
	uint8_t message[MM_MESSAGE_MAX];
	uint16_t message_length;
	// Whether the current message draws in the highlight sub-palette --
	// ScummVM's charset colour, reduced the way its NES renderer reduces
	// it (`_color ? 12 : 8`): narration prints in the normal text colour,
	// any actor with a non-zero talk colour speaks in the highlight one.
	// Set at message start beside VAR_TALK_ACTOR; transient like all
	// message state, so neither saved nor hashed.
	uint8_t message_highlight;
	// Offset of the page currently on screen. A message is not one screenful
	// of text but a sequence of them; see mm_message_page_end().
	uint16_t message_page;
	uint16_t message_timer;
	uint8_t costume_set;
	uint8_t inventory_offset;   // first inventory item shown
	uint8_t flashlight_x_strips;
	uint8_t flashlight_y_strips;
	uint8_t full_redraw;
	// Camera, mirroring ScummVM's CameraData. cur/dest are pixels;
	// VAR_CAMERA_POS_X is published from cur in script units. See the
	// camera block in gfx.c.
	uint8_t camera_mode;
	uint8_t camera_moving_to_actor;
	int16_t camera_cur_x;
	int16_t camera_dest_x;
	int16_t screen_start_strip;

	// Set when a script asks the engine to stop stepping this frame.
	uint8_t quit;
};

extern struct mm_state mm;

// ---------------------------------------------------------------------------
// Little-endian resource access
//
// SCUMM data is little-endian; the SH-1 is big-endian and raises a CPU address
// error on an unaligned 16- or 32-bit load. Every read of script or room data
// goes through these. Never cast a resource pointer to a wider type.
// ---------------------------------------------------------------------------

//
// Put a function in RAM rather than leaving it in cartridge ROM.
//
// The SH-1 has no instruction cache, so every instruction of a hot loop is
// fetched over the cartridge bus. Copying the handful of functions that run
// per-pixel into work RAM at boot is one of the largest wins available and
// costs only the RAM they occupy. The linker script already places .ramtext
// inside .data, so crt0 copies it across with everything else.
//
// Inert on the host build, where it would mean nothing.
//
#ifdef CASIO_LOOPY
#define MM_HOT __attribute__((section(".ramtext")))
#else
#define MM_HOT
#endif

//
// Hotter still: a function in the CPU's 1 KB of on-chip RAM, copied up at
// boot (tools/loopy.ld, .onchip). Its fetches leave the bus to its data, so
// a loop that reads and writes work RAM stops paying a row change on every
// fetch. Room for very little: the strip drawers, LP_CopyRam and libgcc's
// variable shift fill it. tools/mm_cost.py prices a move before it is made;
// over 12 dumped frames, the strip drawers here and mm_draw_verbs and
// mm_draw_char in work RAM took the mean frame from 27.5 to 19.1 ms, and a
// room redraw from 64.7 to 45.4.
//
#ifdef CASIO_LOOPY
#define MM_ONCHIP __attribute__((section(".onchip.text"), noinline))
#else
#define MM_ONCHIP
#endif

//
// A large copy from work RAM to work RAM, for the room restore that runs
// every frame. On the console it goes through LP_CopyRam
// (platform/lp_onchip.s), which runs from the CPU's on-chip RAM and moves
// twelve halfwords per row change; memcpy from the cartridge pays a row
// change on nearly every access. n and both addresses must be even and the
// two must not overlap. Plain memcpy on the host.
//
#ifdef CASIO_LOOPY
void LP_CopyRam(uint8_t *d, const uint8_t *s, unsigned n);
#define MM_COPY_RAM(d, s, n) LP_CopyRam((d), (s), (n))
#else
#define MM_COPY_RAM(d, s, n) memcpy((d), (s), (n))
#endif

#define MM_LE16(p) ((uint16_t) ((p)[0] | ((p)[1] << 8)))
#define MM_LE32(p) ((uint32_t) ((p)[0] | ((p)[1] << 8) | \
                                ((uint32_t) (p)[2] << 16) | \
                                ((uint32_t) (p)[3] << 24)))

// ---------------------------------------------------------------------------
// VM
// ---------------------------------------------------------------------------

void mm_vm_init(void);

// Fetch and decode.
uint8_t mm_fetch_byte(void);
uint16_t mm_fetch_word(void);
int16_t mm_fetch_word_signed(void);
int mm_get_var(void);
int mm_get_var_or_direct_byte(uint8_t mask);
int mm_get_var_or_direct_word(uint8_t mask);
void mm_get_result_pos(void);
void mm_get_result_pos_indirect(void);
void mm_set_result(int value);
void mm_jump_relative(int condition);

// Variables.
int mm_read_var(unsigned var);
void mm_write_var(unsigned var, int value);

// Script control.
void mm_run_script(int script, int freeze_resistant, int recursive,
                   const int *lvars);
void mm_run_object_script(int object, int entry, int freeze_resistant,
                          int recursive, const int *lvars, int slot);
void mm_stop_script(int script);
void mm_stop_object_code(void);
void mm_break_here(void);

// Drop the interpreter out of its execute loop without recording a position;
// used by o2_chainScript, which is replacing the running script wholesale.
void mm_set_no_script(void);
int mm_is_script_running(int script);
void mm_run_all_scripts(void);
void mm_decrease_script_delay(int amount);
// How many jiffies (60ths) the next mm_step_frame is worth to o2_delay.
// Every platform calls this each frame -- the cartridge from its rate
// accumulator, the desktop harness with a flat 4 -- so game time runs at
// the NES's own 60 jiffies a second everywhere.
void mm_set_frame_jiffies(int jiffies);
void mm_step_frame(void);
void mm_execute_script(void);
void mm_freeze_scripts(int flag);
void mm_unfreeze_scripts(void);

//
// Messages are paged, not scrolled.
//
// A single print opcode can carry far more text than the two-line band above
// the room holds, and the game data says where the breaks go: control code 3
// ends a screenful and waits, code 1 breaks the line within one. ScummVM's
// handleNextCharsetCode() stops on a 3, leaves _haveMsg set so the script stays
// blocked on it, and resumes with the rest once the talk delay expires.
//
// mm_message_page_end() returns the offset of the page after the one starting
// at `from`, or 0 if `from` is the last, and reports how many glyphs that page
// draws. mm_message_set_page() puts a page on screen and starts its timer.
//
int mm_message_page_end(int from, int *chars);
void mm_message_set_page(int from);

void mm_begin_cutscene(const int *args);
void mm_end_cutscene(void);
void mm_begin_override(void);
void mm_end_override(void);
// The B button during a cutscene the script marked skippable.
void mm_abort_cutscene(void);

void mm_stop_object_script(int script);
int mm_is_room_script_running(int script);
const char *mm_opcode_name(uint8_t opcode);

// Where the currently executing script lives, and how far into it we are.
// Used by diagnostics and by the opcode trace.
int mm_current_script_number(void);
uint32_t mm_current_script_offset(void);

// ---------------------------------------------------------------------------
// Objects
//
// Implemented in src/object.c. Declared here because the VM needs them to
// locate object code.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Actors
// ---------------------------------------------------------------------------

// NULL and an error report for an out-of-range index, matching ScummVM's
// derefActor(). Scripts do index actors out of range in practice, so this is
// a real path rather than a formality.
struct mm_actor *mm_deref_actor(int id, const char *context);

#define MM_ABS(x) ((x) < 0 ? -(x) : (x))

// Movement flags, from ScummVM's MoveFlags. mm_actor::moving holds this
// bitmask rather than a 0/1 flag, because o5_getActorMoving hands the raw
// value to scripts and o2_waitForActor spins on it being non-zero.
#define MM_MF_NEW_LEG  0x01
#define MM_MF_IN_LEG   0x02
#define MM_MF_TURN     0x04
#define MM_MF_LAST_LEG 0x08
#define MM_MF_FROZEN   0x80

// kOldInvalidBox: v1/v2 use 255, not the 0 later versions use.
#define MM_INVALID_BOX 255

// The standard chore frames, from Actor_v2::initActor. These are indices into
// the costume's animation table, not sprite numbers, and v1/v2 differ from
// every later version -- v3 onwards uses 1/2/3/4/5 for the same five.
#define MM_ACTOR_WALK_FRAME       0
#define MM_ACTOR_STAND_FRAME      1
#define MM_ACTOR_INIT_FRAME       2
#define MM_ACTOR_TALK_STOP_FRAME  4
#define MM_ACTOR_TALK_START_FRAME 5

void mm_init_actors(void);
int mm_new_dir_to_old_dir(int dir);
int mm_old_dir_to_new_dir(int dir);
void mm_put_actor(struct mm_actor *a, int x, int y);
void mm_show_actor(struct mm_actor *a);
void mm_hide_actor(struct mm_actor *a);
void mm_show_actors(void);
void mm_set_actor_direction(struct mm_actor *a, int direction);
void mm_animate_actor(struct mm_actor *a, int anim);
void mm_start_talk_anim(int actor);
void mm_stop_talk_anim(void);
void mm_start_walk_actor(struct mm_actor *a, int x, int y, int dir);
void mm_walk_actor(struct mm_actor *a);
void mm_step_actors(void);

// Costumes (src/gfx_costume.c).
void mm_load_costume_set(int set);
const uint8_t *mm_sprite_palette(void);
void mm_costume_decode_data(struct mm_actor *a, int frame);
int mm_costume_increase_anim(struct mm_actor *a);
void mm_draw_actor(struct mm_actor *a, uint8_t *framebuffer, int pitch,
                   const uint8_t *zmask);
void mm_draw_actors(uint8_t *framebuffer, int pitch, const uint8_t *zmask);
void mm_set_actor_costume(struct mm_actor *a, int costume);
void mm_set_actor_palette(struct mm_actor *a, int index, int value);
int mm_actor_in_current_room(const struct mm_actor *a);

// ---------------------------------------------------------------------------
// Object state and ownership
// ---------------------------------------------------------------------------

int mm_get_state(int object);
void mm_put_state(int object, int state);
int mm_get_owner(int object);
void mm_put_owner(int object, int owner);
void mm_set_owner_of(int object, int owner);

// ---------------------------------------------------------------------------
// Input (src/input.c)
//
// The engine sees click *areas*, never buttons; everything the player does is
// routed through script 4.
// ---------------------------------------------------------------------------

int mm_cursor_x(void);
int mm_cursor_y(void);
void mm_set_cursor(int x, int y);
void mm_run_input_script(int click_area, int value, int mode);
void mm_handle_click(int primary);
void mm_update_virtual_mouse(void);
int mm_mouse_over_inventory(void);

// Inventory (src/object.c).
int mm_inventory_count(int owner);
int mm_find_inventory(int owner, int index);

// ---------------------------------------------------------------------------
// Verbs (src/verbs.c)
//
// Every verb is created by the game's own scripts, so anything that iterates
// them must read the live table rather than assume a fixed set.
// ---------------------------------------------------------------------------

void mm_reset_verbs(void);
int mm_get_verb_slot(int verbid, int saveid);
void mm_kill_verb(int slot);
int mm_verb_count(void);
int mm_verb_active(int slot);
const char *mm_verb_name(int slot);
int mm_verb_id(int slot);
void mm_verb_position(int slot, int *x, int *y);
void mm_new_verb(int slot, int verbid, int x, int y, int prep);
void mm_set_verb_name(int slot, const uint8_t *name, int len);
void mm_set_verb_mode(int slot, int mode);
void mm_draw_verbs(uint8_t *framebuffer, int pitch);

// Advance the sentence verb to the next active one, wrapping, skipping New
// Kid; dispatched through script 4 exactly like a click on that verb.
void mm_cycle_verb(void);

// Render the current sentence onto the sentence line.
void mm_draw_sentence(void);

// ---------------------------------------------------------------------------
// Walkboxes (src/boxes.c)
//
// The only room data the game writes, which is why it is shadowed in RAM
// rather than used in place from cartridge ROM.
// ---------------------------------------------------------------------------

// Box flags, from ScummVM's BoxFlags. The low three bits are a direction
// constraint the walk code reads; these two are the ones scripts set.
#define MM_BOX_FLAG_INVISIBLE 0x80
#define MM_BOX_FLAG_LOCKED    0x40

struct mm_box_coords {
	uint8_t ulx, urx, llx, lrx;   // corner x, upper and lower pairs
	uint8_t uy, ly;               // the two horizontal edges
};

void mm_load_boxes(const uint8_t *room);
int mm_get_num_boxes(void);
int mm_get_box_flags(int box);
void mm_set_box_flags(int box, int value);
int mm_get_box_mask(int box);
int mm_get_box_coords(int box, struct mm_box_coords *out);
int mm_check_xy_in_box(int box, int x, int y);
int mm_get_box_at(int x, int y);
int mm_adjust_xy_to_be_in_box(int *x, int *y);
long mm_closest_pt_on_box(int box, int x, int y, int *outx, int *outy);
int mm_get_next_box(int from, int to);

// ---------------------------------------------------------------------------
// Interface state
// ---------------------------------------------------------------------------

void mm_set_user_state(uint8_t state);
void mm_reset_sentence(void);

// Dequeue one completed sentence and run script 2 on it. Once per frame,
// after the scripts have run.
void mm_check_and_run_sentence_script(void);
void mm_seed_random(uint32_t seed);

// ---------------------------------------------------------------------------
// Sound (src/sound.c)
//
// Maniac Mansion's own music driver, with the NES APU register writes replaced
// by MIDI note events. The uPD937 is a wavetable synth with no PCM path, so
// the emulator half of ScummVM's player is discarded entirely.
// ---------------------------------------------------------------------------

void mm_sound_init(void);
void mm_sound_frame(void);
void mm_sound_start(int nr);
void mm_sound_stop(void);
void mm_sound_stop_id(int nr);
void mm_sound_suspend(void);
void mm_sound_resume(void);
int mm_sound_is_running(int nr);

void mm_init_global_data(void);
void mm_start_scene(int room);

// The resource half of a room change, without running the room's code. Used by
// mm_start_scene() and, on its own, by a saved-game load.
int mm_setup_room_resource(int room);

// ---------------------------------------------------------------------------
// Saved games (src/saveload.c)
//
// State that lives outside struct mm_state has to opt in; these are the two
// pieces that do.
// ---------------------------------------------------------------------------

unsigned mm_verbs_state_size(void);
void mm_verbs_state_save(uint8_t *p);
void mm_verbs_state_load(const uint8_t *p);

unsigned mm_boxes_state_size(void);
void mm_boxes_state_save(uint8_t *p);
void mm_boxes_state_load(const uint8_t *p);

int mm_save_game(void);
int mm_load_game(void);
// The quicksave slot, which the game's own save screen never touches.
int mm_quick_save(void);
int mm_quick_load(void);
// Whether there is anything in it, so a failed load can say which failure.
int mm_quick_exists(void);
// Post a line to the status row between the verbs and the inventory.
void mm_set_status(const char *text);

// Uncompressed size of the serialized state, and (if asked) its compressed
// size. Exists so the SRAM budget is measured rather than assumed.
unsigned mm_save_measure(unsigned *compressed);
int mm_get_object_index(int object);
int mm_num_objects_in_room(void);
void mm_get_object_xy(int object, int *x, int *y);
void mm_get_object_xy_dir(int object, int *x, int *y, int *dir);
void mm_draw_object(int obj, int xpos, int ypos);
int mm_find_object(int x, int y);
int mm_get_actor_from_pos(int x, int y);
int mm_get_obj_act_dist(int a, int b);
int mm_object_or_actor_xy(int object, int *x, int *y);
const uint8_t *mm_object_or_actor_name(int object);
const uint8_t *mm_obcd_pointer(int object);
int mm_object_verb_entry(int object, int index, int *verb, int *offset);
void mm_pickup_object(int obj);
void mm_clear_owner_of(int obj);
int mm_get_object_class_byte(int object);
int mm_get_object_preposition(int object);
// Repaint the room's objects from their states. mm_update_room_objects() is
// the one to call per frame -- it does nothing unless something changed.
void mm_draw_room_objects(void);
void mm_update_room_objects(void);
const struct mm_object *mm_object_at(int index);

// Run a room's entry or exit code, which is an offset into the room resource
// rather than a script resource of its own.
void mm_run_room_code(uint32_t offset, int number);

int mm_where_is_object(int object);
uint32_t mm_get_obcd_offset(int object);
int mm_get_verb_entrypoint(int object, int entry);
const uint8_t *mm_inventory_address(int index);

// Diagnostics. mm_error() reports and halts; on the host harness it aborts
// with a stack trace, on the Loopy it prints over serial and stops.
void mm_error(const char *fmt, ...);
void mm_debug(const char *fmt, ...);

// Stop, unrecoverably. On the Loopy this halts with the fault backdrop; in the
// host harness it aborts so a debugger catches the stack.
void mm_halt(void) __attribute__((noreturn));

// Called for every opcode before it executes, when tracing is compiled in.
// The host harness uses this to emit a line-per-opcode log that is diffed
// against ScummVM's; see host/trace.c.
#ifdef MM_TRACE
void mm_trace_opcode(uint8_t opcode);
#define MM_TRACE_OPCODE(op) mm_trace_opcode(op)
#else
#define MM_TRACE_OPCODE(op) ((void) 0)
#endif

#endif
