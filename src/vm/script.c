//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// The SCUMM virtual machine: slots, dispatch, operand decoding.
//
// Transcribed from ScummVM's engines/scumm/script.cpp and script_v2.cpp,
// restricted to what version 1 on the NES actually needs. Two simplifications
// fall out of the target rather than from cutting corners:
//
//   - Resources live in memory-mapped cartridge ROM and never move, so
//     ScummVM's refreshScriptPointer()/_lastCodePtr machinery -- which exists
//     to survive the resource manager relocating a script mid-execution -- has
//     no analogue here and is simply absent.
//   - v1 has no arrays, so nukeArrays() is a no-op and is not reproduced.
//
// Everything else is kept deliberately faithful, including slot counts and
// iteration order, because the host harness diffs this against ScummVM
// opcode-for-opcode and any "harmless" tidy-up shows up as a divergence.
//

#include <string.h>

#include "lp_res.h"
#include "loopycam.h"
#include "mm.h"
#include "gfx.h"
#include "vm/vars.h"

struct mm_state mm;

// Offset of a global script's first opcode. ScummEngine_v3old sets
// _resourceHeaderSize = 4 and ScummEngine_v2 inherits it.
#define MM_RESOURCE_HEADER_SIZE 4

// Scripts below this number are global; at or above it they are local to the
// current room and located through mm.local_script_offset.
//
// ScummVM hardcodes the same 200 for this engine, in the
// ScummEngine_v4::readMAXS that ScummEngine_v2 inherits. Being wrong here
// would show up immediately as a divergence on the first local-script call.
#define MM_NUM_GLOBAL_SCRIPTS 200

#define MM_NO_SCRIPT 0xFF

// ---------------------------------------------------------------------------
// Fetch and operand decoding
// ---------------------------------------------------------------------------

uint8_t mm_fetch_byte(void)
{
	return *mm.script_ptr++;
}

uint16_t mm_fetch_word(void)
{
	uint16_t value = MM_LE16(mm.script_ptr);

	mm.script_ptr += 2;
	return value;
}

int16_t mm_fetch_word_signed(void)
{
	return (int16_t) mm_fetch_word();
}

int mm_get_var(void)
{
	return mm_read_var(mm_fetch_byte());
}

int mm_get_var_or_direct_byte(uint8_t mask)
{
	if (mm.opcode & mask)
		return mm_get_var();
	return mm_fetch_byte();
}

int mm_get_var_or_direct_word(uint8_t mask)
{
	if (mm.opcode & mask)
		return mm_get_var();
	return mm_fetch_word_signed();
}

void mm_get_result_pos(void)
{
	mm.result_var_number = mm_fetch_byte();
}

void mm_get_result_pos_indirect(void)
{
	mm.result_var_number = (uint16_t) mm.vars[mm_fetch_byte()];
}

void mm_set_result(int value)
{
	mm_write_var(mm.result_var_number, value);
}

void mm_jump_relative(int condition)
{
	int16_t offset = (int16_t) mm_fetch_word();

	if (!condition)
		mm.script_ptr += offset;
}

// ---------------------------------------------------------------------------
// Variables
// ---------------------------------------------------------------------------

int mm_read_var(unsigned var)
{
	// Variables 14-16 are indirect in v1 and later: the variable's own value
	// names the variable actually being read.
	if (var >= 14 && var <= 16)
		var = (unsigned) mm.vars[var];

	if (var >= MM_NUM_VARIABLES) {
		mm_error("read of variable %u out of range", var);
		return 0;
	}
	return mm.vars[var];
}

//
// Report every write to one variable, with the script and offset that did it.
//
// Answers "who cleared this?", which the opcode trace cannot: the trace records
// that an instruction ran, not what it wrote. Set MM_WATCH_VAR in the harness.
//
// Host build only. mm_write_var is on the hot path -- every jump condition in
// the game reads through it -- and a branch per write is not something to pay
// for on a 16 MHz part with no cache.
//
#ifndef CASIO_LOOPY
int mm_watch_var = -1;
#endif

void mm_write_var(unsigned var, int value)
{
#ifndef CASIO_LOOPY
	if ((int) var == mm_watch_var)
		mm_debug("VAR[%u] <- %d (script %d @ %04X)", var, value,
		         mm_current_script_number(),
		         (unsigned) mm_current_script_offset());
#endif

	if (var >= MM_NUM_VARIABLES) {
		mm_error("write to variable %u out of range", var);
		return;
	}

	// The cutscene-exit key is remapped on the way in. Early SCUMM stored
	// platform-specific key codes here; anything that meant "escape" becomes
	// the canonical value. Skipping this is invisible until the first
	// cutscene refuses to be skipped -- and it showed up in the trace diff
	// as a state divergence six opcodes into the boot script.
	if (var == MM_VAR_CUTSCENEEXIT_KEY) {
		if (value == 4 || value == 13 || value == 64)
			value = 27;
	}

	mm.vars[var] = value;
}

// ---------------------------------------------------------------------------
// Script location
// ---------------------------------------------------------------------------

static const uint8_t *script_base_address(void)
{
	const struct mm_script_slot *ss;

	if (mm.current_script == MM_NO_SCRIPT)
		return 0;

	ss = &mm.vm.slot[mm.current_script];
	switch (ss->where) {
	case MM_WIO_LOCAL:
	case MM_WIO_ROOM:
		// Local scripts and object code are both offsets into the room
		// resource, so they share a base.
		return mm.room_ptr;

	case MM_WIO_GLOBAL:
		return LP_ResScript(ss->number);

	case MM_WIO_INVENTORY: {
		int idx;

		for (idx = 0; idx < MM_NUM_INVENTORY; idx++)
			if (mm.inventory[idx] == ss->number)
				return mm_inventory_address(idx);
		mm_error("inventory script %u not found", ss->number);
		return 0;
	}

	default:
		mm_error("bad script location %u", ss->where);
		return 0;
	}
}

static void get_script_base_address(void)
{
	if (mm.current_script == MM_NO_SCRIPT)
		return;

	mm.script_org = script_base_address();

	// Confirmed against the original disassembly: v1 and v2 treat a missing
	// script resource as an immediate, silent stop rather than an error.
	if (!mm.script_org) {
		mm.vm.slot[mm.current_script].status = MM_SS_DEAD;
		mm.current_script = MM_NO_SCRIPT;
	}
}

static void reset_script_pointer(void)
{
	if (mm.current_script == MM_NO_SCRIPT)
		return;
	mm.script_ptr = mm.script_org + mm.vm.slot[mm.current_script].offs;
}

static void update_script_ptr(void);

// Suspend the current script: record where it got to and stop stepping it.
// This is o5_breakHere's whole implementation, and also how a script yields
// at the end of a frame.
void mm_set_no_script(void)
{
	mm.current_script = MM_NO_SCRIPT;
}

void mm_break_here(void)
{
	update_script_ptr();
	mm.current_script = MM_NO_SCRIPT;
}

static void update_script_ptr(void)
{
	if (mm.current_script == MM_NO_SCRIPT)
		return;
	mm.vm.slot[mm.current_script].offs =
	    (uint32_t) (mm.script_ptr - mm.script_org);
}

// ---------------------------------------------------------------------------
// Dispatch
// ---------------------------------------------------------------------------

#define MM_OPCODE_PROTOTYPES
#include "opcodes.inc"

#define MM_OPCODE_TABLE
#include "opcodes.inc"

const char *mm_opcode_name(uint8_t opcode)
{
	return vm_opcode_names[opcode];
}

static void execute_script(void)
{
	while (mm.current_script != MM_NO_SCRIPT) {
		mm.opcode = mm_fetch_byte();
		MM_TRACE_OPCODE(mm.opcode);
		vm_opcodes[mm.opcode]();
	}
}

// ---------------------------------------------------------------------------
// Slots
// ---------------------------------------------------------------------------

// Slot 0 is reserved, matching ScummVM -- the search starts at 1.
static int get_script_slot(void)
{
	int i;

	for (i = 1; i < MM_NUM_SCRIPT_SLOT; i++)
		if (mm.vm.slot[i].status == MM_SS_DEAD)
			return i;

	mm_error("too many scripts running, %d max", MM_NUM_SCRIPT_SLOT);
	return -1;
}

static void initialize_locals(int slot, const int *lvars)
{
	int i;

	for (i = 0; i < MM_NUM_SCRIPT_LOCAL; i++)
		mm.vm.localvar[slot][i] = lvars ? lvars[i] : 0;
}

static void run_script_nested(int slot)
{
	struct mm_nested_script *nest;
	struct mm_script_slot *ss;

	update_script_ptr();

	if (mm.vm.num_nested_scripts >= MM_MAX_NESTING) {
		mm_error("too many nested scripts");
		return;
	}

	nest = &mm.vm.nest[mm.vm.num_nested_scripts];

	if (mm.current_script == MM_NO_SCRIPT) {
		nest->number = 0;
		nest->where = 0xFF;
	} else {
		ss = &mm.vm.slot[mm.current_script];
		nest->number = ss->number;
		nest->where = ss->where;
		nest->slot = mm.current_script;
	}

	mm.vm.num_nested_scripts++;

	mm.current_script = (uint8_t) slot;
	get_script_base_address();
	reset_script_pointer();
	execute_script();

	if (mm.vm.num_nested_scripts != 0)
		mm.vm.num_nested_scripts--;

	if (nest->number) {
		// Resume the caller, but only if it is still the same script in
		// the same place and has not been stopped or frozen while we ran.
		ss = &mm.vm.slot[nest->slot];
		if (ss->number == nest->number && ss->where == nest->where &&
		    ss->status != MM_SS_DEAD && ss->freeze_count == 0) {
			mm.current_script = nest->slot;
			get_script_base_address();
			reset_script_pointer();
			return;
		}
	}
	mm.current_script = MM_NO_SCRIPT;
}

void mm_run_script(int script, int freeze_resistant, int recursive,
                   const int *lvars)
{
	struct mm_script_slot *ss;
	uint32_t offs;
	uint8_t where;
	int slot;

	if (!script)
		return;

	if (!recursive)
		mm_stop_script(script);

	if (script < MM_NUM_GLOBAL_SCRIPTS) {
		if (!LP_ResScript(script)) {
			// Nine scripts in the original are zero length. Calling
			// one is not an error; it simply does nothing.
			return;
		}
		offs = MM_RESOURCE_HEADER_SIZE;
		where = MM_WIO_GLOBAL;
	} else {
		offs = mm.local_script_offset[script - MM_NUM_GLOBAL_SCRIPTS];
		if (offs == 0) {
			mm_error("local script %d is not in room %u", script,
			         mm.current_room);
			return;
		}
		where = MM_WIO_LOCAL;
	}

	slot = get_script_slot();
	if (slot < 0)
		return;

	ss = &mm.vm.slot[slot];
	ss->number = (uint16_t) script;
	ss->offs = offs;
	ss->status = MM_SS_RUNNING;
	ss->where = where;
	ss->freeze_resistant = (uint8_t) freeze_resistant;
	ss->recursive = (uint8_t) recursive;
	ss->freeze_count = 0;
	ss->delay_frame_count = 0;
	ss->cycle = 1;

	initialize_locals(slot, lvars);
	run_script_nested(slot);
}

//
// Run a room's entry or exit code.
//
// These are not resources in their own right -- they are offsets into the room
// resource -- so unlike mm_run_script() there is nothing to look up, and the
// slot is filled in directly. They are identified by the pseudo script numbers
// MM_SCRIPT_ENCD / MM_SCRIPT_EXCD, which is how scripts that ask "am I the
// entry script?" get a sensible answer.
//
void mm_run_room_code(uint32_t offset, int number)
{
	struct mm_script_slot *ss;
	int slot = get_script_slot();

	if (slot < 0)
		return;

	ss = &mm.vm.slot[slot];
	ss->number = (uint16_t) number;
	ss->offs = offset;
	ss->status = MM_SS_RUNNING;
	ss->where = MM_WIO_ROOM;
	ss->freeze_resistant = 0;
	ss->recursive = 0;
	ss->freeze_count = 0;
	ss->delay_frame_count = 0;
	ss->cycle = 1;

	initialize_locals(slot, 0);
	run_script_nested(slot);
}

void mm_run_object_script(int object, int entry, int freeze_resistant,
                          int recursive, const int *lvars, int slot)
{
	struct mm_script_slot *ss;
	uint32_t obcd;
	int where, offs;

	if (!object)
		return;

	// v1 and v2 deliberately do not stop a running object script here;
	// ScummVM gates that on version >= 3.

	where = mm_where_is_object(object);
	if (where == MM_WIO_NONE) {
		mm_debug("code for object %d not in room %u", object,
		         mm.current_room);
		return;
	}

	obcd = mm_get_obcd_offset(object);

	if (slot == -1)
		slot = get_script_slot();
	if (slot < 0)
		return;

	offs = mm_get_verb_entrypoint(object, entry);
	if (offs == 0)
		return;

	ss = &mm.vm.slot[slot];
	ss->number = (uint16_t) object;
	ss->offs = obcd + (uint32_t) offs;
	ss->status = MM_SS_RUNNING;
	ss->where = (uint8_t) where;
	ss->freeze_resistant = (uint8_t) freeze_resistant;
	ss->recursive = (uint8_t) recursive;
	ss->freeze_count = 0;
	ss->delay_frame_count = 0;
	ss->cycle = 1;

	initialize_locals(slot, lvars);
	run_script_nested(slot);
}

// Shared by mm_stop_script and mm_stop_object_script: they differ only in
// which set of `where` values they consider theirs.
static int is_script_location(uint8_t where)
{
	return where == MM_WIO_GLOBAL || where == MM_WIO_LOCAL;
}

static int is_object_location(uint8_t where)
{
	return where == MM_WIO_ROOM || where == MM_WIO_INVENTORY ||
	       where == MM_WIO_FLOBJECT;
}

static void stop_common(int number, int (*matches)(uint8_t))
{
	int i;

	if (number == 0)
		return;

	for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++) {
		struct mm_script_slot *ss = &mm.vm.slot[i];

		if (ss->number == number && ss->status != MM_SS_DEAD &&
		    matches(ss->where)) {
			// v1 and v2 do not treat stopping a script that holds a
			// cutscene override as an error; ScummVM gates that on
			// version >= 5.
			ss->number = 0;
			ss->status = MM_SS_DEAD;
			if (mm.current_script == i)
				mm.current_script = MM_NO_SCRIPT;
		}
	}

	for (i = 0; i < mm.vm.num_nested_scripts; i++) {
		if (mm.vm.nest[i].number == number &&
		    matches(mm.vm.nest[i].where)) {
			mm.vm.nest[i].number = 0;
			mm.vm.nest[i].slot = 0xFF;
			mm.vm.nest[i].where = 0xFF;
		}
	}
}

void mm_stop_script(int script)
{
	stop_common(script, is_script_location);
}

void mm_stop_object_script(int script)
{
	stop_common(script, is_object_location);
}

//
// End the *currently executing* script.
//
// Note this acts on the current script only -- an earlier version of this
// swept every slot killing object scripts, which let execution fall off the
// end of a finished script and run whatever bytes followed it. The trace diff
// against ScummVM caught it at the exact instruction.
//
void mm_stop_object_code(void)
{
	struct mm_script_slot *ss;

	if (mm.current_script == MM_NO_SCRIPT)
		return;

	ss = &mm.vm.slot[mm.current_script];

	if (ss->where == MM_WIO_GLOBAL || ss->where == MM_WIO_LOCAL) {
		// A global or local script stopping itself stops every slot
		// running that same script number, not just this one.
		mm_stop_script(ss->number);
	} else {
		ss->number = 0;
		ss->status = MM_SS_DEAD;
	}

	mm.current_script = MM_NO_SCRIPT;
}

int mm_is_script_running(int script)
{
	int i;

	for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++) {
		const struct mm_script_slot *ss = &mm.vm.slot[i];

		if (ss->number == script && is_script_location(ss->where) &&
		    ss->status != MM_SS_DEAD)
			return 1;
	}
	return 0;
}

int mm_is_room_script_running(int script)
{
	int i;

	for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++) {
		const struct mm_script_slot *ss = &mm.vm.slot[i];

		if (ss->number == script && ss->where == MM_WIO_ROOM &&
		    ss->status != MM_SS_DEAD)
			return 1;
	}
	return 0;
}

// ---------------------------------------------------------------------------
// Frame stepping
// ---------------------------------------------------------------------------

//
// Advance the paused-script timers by one frame's worth.
//
// o2_delay parks a script with a countdown; this is what eventually wakes it.
// Without it the intro sits still forever, because almost every cutscene beat
// is a delay.
//
void mm_decrease_script_delay(int amount)
{
	int i;

	for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++) {
		struct mm_script_slot *ss = &mm.vm.slot[i];

		if (ss->status == MM_SS_PAUSED) {
			ss->delay -= amount;
			if (ss->delay < 0) {
				ss->status = MM_SS_RUNNING;
				ss->delay = 0;
			}
		}
	}
}

//
// How many jiffies (60ths of a second) the next frame is worth to o2_delay.
//
// The delay operand is in jiffies -- on the NES the interpreter stepped once
// per 60 Hz NMI, so one frame WAS one jiffy. This engine's frame is 20-60 fps
// depending on the room, so a platform that knows real time reports how many
// jiffies actually passed (lp_main.c) and every scripted delay runs at the
// NES's intended pace whatever the frame rate is doing. The default of 1
// keeps the desktop harness on its frame-counted timebase, where the replay
// goldens live -- the host never calls the setter.
//
// Only o2_delay scales. The message timer and the status line stay
// frame-counted: reading time that stretches with a slow room is a kindness,
// not a defect, and the message-paging goldens are baselined on it.
//
static int frame_jiffies = 1;

void mm_set_frame_jiffies(int jiffies)
{
	// ScummVM's scummLoop clamps its delta the same way, so a stall (a
	// long room decode, an emulator pause) reads as a beat, not a
	// fast-forward through every pending delay.
	if (jiffies < 0)
		jiffies = 0;
	if (jiffies > 15)
		jiffies = 15;
	frame_jiffies = jiffies;
}

//
// One engine frame's worth of script execution.
//
// Deliberately separate from presentation: the Loopy will run this at a fixed
// logic rate while the renderer keeps whatever framerate it can, so the two
// must not be welded together.
//
void mm_step_frame(void)
{
	// The LOOPY CAM's tick runs first and unconditionally -- it is what
	// finishes a print -- and while the camera is up the step ends here,
	// the room wipe's precedent (below) applied to a different pause:
	// scripts do not run, actors do not move, messages and timers do not
	// age, sound does not advance. The renderer keeps presenting the
	// frozen scene; only the reticle moves.
	mm_loopycam_frame();
	if (mm_loopycam_active())
		return;

	// Retire an outstanding message once its stand-in timer expires -- or,
	// if the speech has more pages, turn to the next one. A page break
	// leaves VAR_HAVE_MSG set, exactly as ScummVM's control code 3 does, so
	// whatever is blocked in o2_waitForMessage stays blocked until the last
	// page has been read.
	if (mm.message_timer && --mm.message_timer == 0) {
		int next = mm_message_page_end(mm.message_page, 0);

		if (next) {
			mm_message_set_page(next);
		} else {
			mm_write_var(MM_VAR_HAVE_MSG, 0);
			// ScummVM's stopTalk(), and the reason the mouth keeps
			// moving across a page break: the speech is not over
			// until there is no page after this one.
			mm_stop_talk_anim();
		}
	}

#ifdef MM_ROOM_WIPE
	//
	// Two more strips of the new room arrive, and nothing else happens at
	// all. See MM_ROOM_REVEAL_STEP in gfx.h for where this comes from.
	//
	// The return is the point of it. On the NES this is not an effect being
	// played over a running game -- the redraw loop at $810A enqueues a pair
	// of columns and then spins in $E449 until the frame handler has taken
	// it, so the interpreter is stopped for the whole sweep. Scripts do not
	// run, actors do not move, sound does not advance and messages do not
	// time out. Only the sprites keep being displayed, because OAM is the
	// NMI's business rather than the main loop's, which is why an actor is
	// visible over a half-drawn room.
	//
	// Skipping the rest of this function is that, exactly.
	//
	if (mm.room_reveal < MM_NUM_STRIPS) {
		mm.room_reveal = (uint8_t) (mm.room_reveal + MM_ROOM_REVEAL_STEP);
		return;
	}
#endif

	// The engine's own status line ages out on its own; nothing clears it.
	if (mm.status_timer)
		mm.status_timer--;

	// Four ticks a step: the NES sound driver expects its 60 Hz NMI
	// cadence, and one tick a step ran the music at quarter speed. That
	// was tolerable while the desktop also dealt game time at quarter
	// speed; now that o2_delay runs at real jiffies everywhere, every
	// script that synchronizes with a piece of music -- the piano
	// recording, the chandelier -- needs the music on the same clock.
	// This is the tick source the audio-revival note above asks for.
	mm_sound_frame();
	mm_sound_frame();
	mm_sound_frame();
	mm_sound_frame();

	// The order is ScummVM's scummLoop, and it is not interchangeable.
	// Scripts run *before* actors move, so a script that starts a walk and
	// then polls the actor's position sees the position from before the
	// step it just asked for -- which is one poll's worth of difference in
	// every wait loop in the game, and shows up immediately in the trace
	// diff against ScummVM.
	mm_decrease_script_delay(frame_jiffies);
	mm_publish_camera();
	mm_run_all_scripts();
	mm_check_and_run_sentence_script();
	mm_step_actors();
	mm_update_camera();
}

void mm_run_all_scripts(void)
{
	int i;

	for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++)
		mm.vm.slot[i].didexec = 0;

	mm.current_script = MM_NO_SCRIPT;

	for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++) {
		struct mm_script_slot *ss = &mm.vm.slot[i];

		if (ss->status == MM_SS_RUNNING && ss->didexec == 0) {
			mm.current_script = (uint8_t) i;
			get_script_base_address();
			reset_script_pointer();
			execute_script();
		}
	}
}

//
// Freezing, version 2 style.
//
// v2 marks a frozen script with status bit 0x80 and *does not touch
// freezeCount at all* -- that is the v3-and-later path. The distinction is not
// cosmetic: run_script_nested() refuses to resume a caller whose freeze_count
// is non-zero, so incrementing it here severs the return path out of every
// nested script started inside a cutscene, and the whole call chain unwinds to
// nothing instead of resuming. Found by the trace diff against ScummVM.
//
// Frozen (0x80) and delayed (MM_SS_PAUSED) are also distinct states: a script
// waiting out an o2_delay is not frozen, and vice versa.
//
void mm_freeze_scripts(int flag)
{
	int i;

	(void) flag;

	for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++) {
		if (mm.current_script != i &&
		    mm.vm.slot[i].status != MM_SS_DEAD &&
		    !mm.vm.slot[i].freeze_resistant)
			mm.vm.slot[i].status |= MM_SS_FROZEN;
	}
}

void mm_unfreeze_scripts(void)
{
	int i;

	// v2 thaws everything unconditionally rather than balancing counts.
	for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++)
		mm.vm.slot[i].status &= (uint8_t) ~MM_SS_FROZEN;
}

// ---------------------------------------------------------------------------
// Cutscenes and overrides
// ---------------------------------------------------------------------------

void mm_begin_cutscene(const int *args)
{
	int scr = mm.current_script;
	int idx;

	mm.vm.slot[scr].cutscene_override++;

	idx = ++mm.vm.cutscene_stack_pointer;
	if (idx >= MM_MAX_CUTSCENE) {
		mm_error("cutscene stack overflow");
		return;
	}

	mm.vm.cutscene_data[idx] = args ? args[0] : 0;
	mm.vm.cutscene_script[idx] = 0;
	mm.vm.cutscene_ptr[idx] = 0;

	mm.vm.cutscene_script_index = (int16_t) mm_read_var(MM_VAR_CUTSCENEEXIT_KEY);
}

void mm_end_cutscene(void)
{
	struct mm_script_slot *ss = &mm.vm.slot[mm.current_script];
	int args[MM_NUM_SCRIPT_LOCAL];

	if (ss->cutscene_override > 0)
		ss->cutscene_override--;

	memset(args, 0, sizeof args);
	args[0] = mm.vm.cutscene_data[mm.vm.cutscene_stack_pointer];

	mm_write_var(MM_VAR_OVERRIDE, 0);

	if (mm.vm.cutscene_script[mm.vm.cutscene_stack_pointer])
		mm_run_script(mm.vm.cutscene_script[mm.vm.cutscene_stack_pointer],
		              0, 0, args);

	mm.vm.cutscene_ptr[mm.vm.cutscene_stack_pointer] = 0;
	mm.vm.cutscene_script[mm.vm.cutscene_stack_pointer] = 0;

	if (mm.vm.cutscene_stack_pointer > 0)
		mm.vm.cutscene_stack_pointer--;
}

//
// Leave the cutscene that is running, from ScummEngine::abortCutscene.
//
// Whether this is allowed is the *script's* decision, not the engine's, and
// that is the whole design: `o2_beginOverride` records a point in the script to
// jump to if the player asks to stop watching, and a cutscene that never
// records one simply cannot be left. Twenty-nine of them do -- the opening
// narration and the kids' arrival among them -- and each one's override lands
// on the code that puts the world into the state the cutscene would have
// reached, so skipping is never the same as not having watched.
//
// The key is the game's own too. Script 1 writes 64 into VAR_CUTSCENEEXIT_KEY
// at boot, which is the NES's code for the B button -- the remap in
// mm_write_var() turns it into the canonical 27 the way ScummVM does, but the
// number the cartridge chose is what says which button this belongs on.
//
void mm_abort_cutscene(void)
{
	int idx = mm.vm.cutscene_stack_pointer;
	uint32_t offs = mm.vm.cutscene_ptr[idx];
	struct mm_script_slot *ss;

	// No override recorded means this cutscene is not skippable, and the
	// button does nothing at all. That is the common case.
	if (!offs)
		return;

	ss = &mm.vm.slot[mm.vm.cutscene_script[idx]];
	ss->offs = offs;
	ss->status = MM_SS_RUNNING;
	ss->freeze_count = 0;

	if (ss->cutscene_override > 0)
		ss->cutscene_override--;

	// The script reads this to tell "the player skipped" from "it ended on
	// its own", which several of them do differently.
	mm_write_var(MM_VAR_OVERRIDE, 1);

	mm.vm.cutscene_ptr[idx] = 0;
}

void mm_begin_override(void)
{
	int idx = mm.vm.cutscene_stack_pointer;

	mm.vm.cutscene_ptr[idx] = (uint32_t) (mm.script_ptr - mm.script_org);
	mm.vm.cutscene_script[idx] = mm.current_script;

	mm_write_var(MM_VAR_OVERRIDE, 0);
}

void mm_end_override(void)
{
	int idx = mm.vm.cutscene_stack_pointer;

	mm.vm.cutscene_ptr[idx] = 0;
	mm.vm.cutscene_script[idx] = 0;

	mm_write_var(MM_VAR_OVERRIDE, 0);
}

// ---------------------------------------------------------------------------
// Init
// ---------------------------------------------------------------------------

void mm_vm_init(void)
{
	memset(&mm.vm, 0, sizeof mm.vm);
	memset(mm.vars, 0, sizeof mm.vars);

	mm.current_script = MM_NO_SCRIPT;
	mm.script_org = 0;
	mm.script_ptr = 0;
}
