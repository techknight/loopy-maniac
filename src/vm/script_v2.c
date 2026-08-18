//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// SCUMM v2 opcode handlers.
//
// Names keep ScummVM's o<version>_ prefixes -- the v2 dispatch table reuses a
// good deal of the v5 implementation unchanged, and preserving the names keeps
// the two codebases greppable against each other while the trace diff is being
// used to hunt divergence.
//
// Handlers not defined here fall back to the weak stubs in stubs.c, which
// report themselves the moment the game reaches them. That is what drives
// implementation order: rather than guessing which of the 107 handlers Maniac
// Mansion needs, run it and let it say so, in the order it actually needs them.
//
// Anything transcribed here has been read from the ScummVM source rather than
// inferred from the opcode name. Several of these are subtler than they look
// -- see the unsigned comparisons and the bit-variable packing below.
//

#include "gfx.h"
#include "loopycam.h"
#include "lp_res.h"
#include "mm.h"
#include "vm/vars.h"

// ---------------------------------------------------------------------------
// Assignment and arithmetic
// ---------------------------------------------------------------------------

void vm_o5_move(void)
{
	mm_get_result_pos();
	mm_set_result(mm_get_var_or_direct_word(MM_PARAM_1));
}

void vm_o2_assignVarByte(void)
{
	mm_get_result_pos();
	mm_set_result(mm_fetch_byte());
}

void vm_o2_assignVarWordIndirect(void)
{
	mm_get_result_pos_indirect();
	mm_set_result(mm_get_var_or_direct_word(MM_PARAM_1));
}

void vm_o2_add(void)
{
	int a;

	mm_get_result_pos();
	a = mm_get_var_or_direct_word(MM_PARAM_1);
	// Deliberately not mm_set_result(): the original adds to the variable's
	// raw contents, bypassing the indirection that readVar applies to
	// variables 14-16.
	mm.vars[mm.result_var_number] += a;
}

void vm_o2_subtract(void)
{
	int a;

	mm_get_result_pos();
	a = mm_get_var_or_direct_word(MM_PARAM_1);
	mm.vars[mm.result_var_number] -= a;
}

void vm_o2_addIndirect(void)
{
	int a;

	mm_get_result_pos_indirect();
	a = mm_get_var_or_direct_word(MM_PARAM_1);
	mm.vars[mm.result_var_number] += a;
}

void vm_o2_subIndirect(void)
{
	int a;

	mm_get_result_pos_indirect();
	a = mm_get_var_or_direct_word(MM_PARAM_1);
	mm.vars[mm.result_var_number] -= a;
}

void vm_o5_increment(void)
{
	mm_get_result_pos();
	mm_set_result(mm_read_var(mm.result_var_number) + 1);
}

void vm_o5_decrement(void)
{
	mm_get_result_pos();
	mm_set_result(mm_read_var(mm.result_var_number) - 1);
}

// ---------------------------------------------------------------------------
// Comparisons
//
// These compare as *unsigned* 16-bit, which is not an accident of the original
// source and is not safe to tidy into signed comparison: scripts rely on the
// wraparound. Both operands are narrowed before comparing, exactly as ScummVM
// does.
// ---------------------------------------------------------------------------

void vm_o2_isGreater(void)
{
	uint16_t a = (uint16_t) mm_get_var();
	uint16_t b = (uint16_t) mm_get_var_or_direct_word(MM_PARAM_1);

	mm_jump_relative(b > a);
}

void vm_o2_isGreaterEqual(void)
{
	uint16_t a = (uint16_t) mm_get_var();
	uint16_t b = (uint16_t) mm_get_var_or_direct_word(MM_PARAM_1);

	mm_jump_relative(b >= a);
}

void vm_o2_isLess(void)
{
	uint16_t a = (uint16_t) mm_get_var();
	uint16_t b = (uint16_t) mm_get_var_or_direct_word(MM_PARAM_1);

	mm_jump_relative(b < a);
}

void vm_o2_isLessEqual(void)
{
	uint16_t a = (uint16_t) mm_get_var();
	uint16_t b = (uint16_t) mm_get_var_or_direct_word(MM_PARAM_1);

	mm_jump_relative(b <= a);
}

void vm_o5_isEqual(void)
{
	int16_t a, b;
	// Version 2 and below index the variable with a byte, not a word. This
	// one line is the whole difference from the v5 handler, and getting it
	// wrong would desynchronise the instruction stream rather than merely
	// compare the wrong things.
	int var = mm_fetch_byte();

	a = (int16_t) mm_read_var(var);
	b = (int16_t) mm_get_var_or_direct_word(MM_PARAM_1);

	mm_jump_relative(b == a);
}

void vm_o5_isNotEqual(void)
{
	int16_t a = (int16_t) mm_get_var();
	int16_t b = (int16_t) mm_get_var_or_direct_word(MM_PARAM_1);

	mm_jump_relative(b != a);
}

void vm_o5_equalZero(void)
{
	int a = mm_get_var();

	mm_jump_relative(a == 0);
}

void vm_o5_notEqualZero(void)
{
	int a = mm_get_var();

	mm_jump_relative(a != 0);
}

void vm_o5_jumpRelative(void)
{
	mm_jump_relative(0);
}

// ---------------------------------------------------------------------------
// Bit variables
//
// v2 has no separate bit-variable array: bits are packed sixteen to a slot
// inside the ordinary variable space. That is why mm.vars is 32-bit -- bit 15
// of a 16-bit slot would land on the sign bit.
// ---------------------------------------------------------------------------

void vm_o2_setBitVar(void)
{
	int var = mm_fetch_word();
	uint8_t a = (uint8_t) mm_get_var_or_direct_byte(MM_PARAM_1);
	int bit_var = var + a;
	int bit_offset = bit_var & 0x0F;

	bit_var >>= 4;

	if (mm_get_var_or_direct_byte(MM_PARAM_2))
		mm.vars[bit_var] |= (1 << bit_offset);
	else
		mm.vars[bit_var] &= ~(1 << bit_offset);
}

void vm_o2_getBitVar(void)
{
	int var, bit_var, bit_offset;
	uint8_t a;

	mm_get_result_pos();
	var = mm_fetch_word();
	a = (uint8_t) mm_get_var_or_direct_byte(MM_PARAM_1);

	bit_var = var + a;
	bit_offset = bit_var & 0x0F;
	bit_var >>= 4;

	mm_set_result((mm.vars[bit_var] & (1 << bit_offset)) ? 1 : 0);
}

// ---------------------------------------------------------------------------
// Flow control
// ---------------------------------------------------------------------------

void vm_o5_breakHere(void)
{
	mm_break_here();
}

void vm_o5_stopObjectCode(void)
{
	mm_stop_object_code();
}

void vm_o2_dummy(void)
{
	// Opcode 0xEE is used by Maniac Mansion and Zak but has no purpose.
	if (mm.opcode != 0xEE)
		mm_debug("o2_dummy invoked (opcode 0x%02X)", mm.opcode);
}

void vm_o5_isScriptRunning(void)
{
	mm_get_result_pos();
	mm_set_result(mm_is_script_running(mm_get_var_or_direct_byte(MM_PARAM_1)));
}

// ---------------------------------------------------------------------------
// Script control
// ---------------------------------------------------------------------------

void vm_o2_startScript(void)
{
	int script = mm_get_var_or_direct_byte(MM_PARAM_1);

	// ScummVM guards this with two Maniac-specific workarounds (the
	// doorbell colliding with Ted's capture cutscene, and Purple Tentacle
	// getting stranded in the lab). Both are deliberately omitted for now:
	// they change behaviour relative to the original engine, and while the
	// trace diff is the tool being used to find real divergence, matching
	// the original matters more than matching ScummVM's bug fixes. Revisit
	// once the interpreter is known good.
	mm_run_script(script, 0, 0, 0);
}

//
// Shared by o2_stopScript and the chain/cutscene paths.
//
// The subtlety is the zero case: stopping "script 0" means stopping *this*
// script, and a script stopping itself must go through stopObjectCode so the
// interpreter drops out of its own execute loop rather than merely marking a
// slot dead underneath itself.
//
static void stop_script_common(int script)
{
	if (script == 0)
		script = mm.vm.slot[mm.current_script].number;

	if (mm.current_script != 0 &&
	    mm.vm.slot[mm.current_script].number == script) {
		mm_stop_object_code();
	} else {
		mm_stop_script(script);
	}
}

void vm_o2_stopScript(void)
{
	stop_script_common(mm_get_var_or_direct_byte(MM_PARAM_1));
}

void vm_o2_chainScript(void)
{
	int script = mm_get_var_or_direct_byte(MM_PARAM_1);

	mm_stop_script(mm.vm.slot[mm.current_script].number);
	mm_set_no_script();
	mm_run_script(script, 0, 0, 0);
}

void vm_o2_delay(void)
{
	// Three bytes little-endian, then complemented. The original stores a
	// countdown, so the script writes the complement of the delay it wants.
	int delay = mm_fetch_byte();

	delay |= mm_fetch_byte() << 8;
	delay |= mm_fetch_byte() << 16;
	delay = 0xFFFFFF - delay;

	mm.vm.slot[mm.current_script].delay = delay;
	mm.vm.slot[mm.current_script].status = MM_SS_PAUSED;
	mm_break_here();
}

void vm_o2_waitForMessage(void)
{
	if (mm_read_var(MM_VAR_HAVE_MSG)) {
		// Step back onto this instruction so it re-executes next frame.
		mm.script_ptr--;
		mm_break_here();
	}
}

void vm_o2_waitForActor(void)
{
	struct mm_actor *a =
	    mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o2_waitForActor");

	if (a && a->moving) {
		// Two bytes: the opcode and its operand.
		mm.script_ptr -= 2;
		mm_break_here();
	}
}

//
// Take one completed sentence off the queue and run script 2 on it.
//
// This is the step between "the player expressed an intention" and "the game
// acts on it". o2_doSentence only queues; without this the queue grows and
// nothing ever happens -- which is precisely how it presented, as a game that
// rendered perfectly, tracked the cursor, highlighted objects, assembled the
// sentence line, and then ignored every click in every room.
//
// From ScummEngine::checkAndRunSentenceScript, taking only the v2 branches.
// Called once per frame after the scripts have run, matching scummLoop's order:
// a sentence queued this frame is executed on the next, and that one frame of
// latency is observable, because o2_waitForSentence depends on it.
//
void mm_check_and_run_sentence_script(void)
{
	const struct mm_sentence *st;
	int i;

	// Only one sentence at a time. A running-but-frozen script does not
	// count -- otherwise freezing during a cutscene would wedge the queue
	// until the cutscene ended.
	for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++) {
		const struct mm_script_slot *ss = &mm.vm.slot[i];

		if (ss->number == MM_SENTENCE_SCRIPT &&
		    ss->status != MM_SS_DEAD && ss->freeze_count == 0)
			return;
	}

	// ScummVM also tests the pending sentence's own freezeCount here. In v2
	// nothing ever sets it -- freezeScripts takes the early return that only
	// touches script slots -- so there is no field for it to test.
	if (!mm.sentence_num)
		return;

	st = &mm.sentence[--mm.sentence_num];

	// "Use X with X" is not a sentence. Dropped after the pop, so it is
	// consumed rather than retried forever.
	if (st->preposition && st->object_b == st->object_a)
		return;

	// The LOOPY CAM's READ and USE, and the tentacle sticker's GIVE, are
	// answered by the engine, not the ROM -- there is no code block for
	// script 2 to walk to, and the default responses of script 3 are
	// wrong for objects that do work. Handled here, where verb and
	// objects are first seen together, so script 2 never runs: no walk,
	// no reach check, no VAR_ACTIVE writes. Other verbs on them fall
	// through and get the stock refusals, like any unscripted object.
	if (mm_loopycam_sentence(st->verb, st->object_a, st->object_b))
		return;

	mm_write_var(MM_VAR_ACTIVE_VERB, st->verb);
	mm_write_var(MM_VAR_ACTIVE_OBJECT1, st->object_a);
	mm_write_var(MM_VAR_ACTIVE_OBJECT2, st->object_b);
	mm_write_var(MM_VAR_VERB_ALLOWED,
	             mm_get_verb_entrypoint(st->object_a, st->verb) != 0);

	mm_run_script(MM_SENTENCE_SCRIPT, 0, 0, 0);
}

void vm_o2_waitForSentence(void)
{
	if (!mm.sentence_num && !mm_is_script_running(MM_SENTENCE_SCRIPT))
		return;

	mm.script_ptr--;
	mm_break_here();
}

// ---------------------------------------------------------------------------
// Cutscenes
//
// v2 overrides the generic cutscene handling entirely: it uses only slot 0 of
// the cutscene stack and stashes the interface state to restore afterwards.
// ---------------------------------------------------------------------------

void vm_o2_cutscene(void)
{
	mm.vm.cutscene_data[0] = (int16_t) (mm.user_state | (mm.user_put ? 16 : 0));
	mm.vm.cutscene_data[1] = (int16_t) mm_read_var(MM_VAR_CURSORSTATE);
	mm.vm.cutscene_data[2] = (int16_t) mm.current_room;
	mm.vm.cutscene_data[3] = 0;  // camera mode; camera lands in M4

	mm_write_var(MM_VAR_CURSORSTATE, 200);

	// Hide the inventory, freeze scripts, hide the cursor.
	mm_set_user_state(MM_USERSTATE_SET_IFACE | MM_USERSTATE_SET_CURSOR |
	                  MM_USERSTATE_SET_FREEZE | MM_USERSTATE_FREEZE_ON);

	mm.sentence_num = 0;
	mm_stop_script(MM_SENTENCE_SCRIPT);
	mm_reset_sentence();

	mm.vm.cutscene_ptr[0] = 0;
}

void vm_o2_endCutscene(void)
{
	mm.vm.cutscene_stack_pointer = 0;

	mm_write_var(MM_VAR_OVERRIDE, 0);
	mm.vm.cutscene_script[0] = 0;
	mm.vm.cutscene_ptr[0] = 0;

	mm_write_var(MM_VAR_CURSORSTATE, mm.vm.cutscene_data[1]);

	mm_set_user_state((uint8_t) (mm.vm.cutscene_data[0] |
	                             MM_USERSTATE_SET_IFACE |
	                             MM_USERSTATE_SET_CURSOR |
	                             MM_USERSTATE_SET_FREEZE));

	// The room-restoring path ScummVM has here -- put the camera back in
	// the room the cutscene interrupted -- is for non-NES v1. NES takes
	// the else branch and refollows the ego instead, which is not the same
	// thing at all: following an actor who is in another room *enters*
	// that room. That is how the game moves the player on at the end of a
	// cutscene, and leaving it out strands the engine in whichever room
	// the cutscene happened to leave loaded.
	mm_actor_follow_camera(mm_deref_actor(mm_read_var(MM_VAR_EGO),
	                                      "o2_endCutscene"));
}

void vm_o2_beginOverride(void)
{
	mm.vm.cutscene_ptr[0] = (uint32_t) (mm.script_ptr - mm.script_org);
	mm.vm.cutscene_script[0] = mm.current_script;

	// Skip the jump instruction that follows.
	mm_fetch_byte();
	mm_fetch_word();
}

// ---------------------------------------------------------------------------
// Actors
// ---------------------------------------------------------------------------

void vm_o2_actorOps(void)
{
	int act = mm_get_var_or_direct_byte(MM_PARAM_1);
	int arg = mm_get_var_or_direct_byte(MM_PARAM_2);
	struct mm_actor *a;
	int i;

	// The sub-opcode reuses mm.opcode, so anything below that still wants
	// the original must read it first.
	mm.opcode = mm_fetch_byte();

	if (act == 0 && mm.opcode == 5) {
		// The Maniac and Zak boot scripts use actor 0 to set the default
		// talk colour rather than to address a real actor.
		mm.default_talk_color = (uint8_t) arg;
		return;
	}

	a = mm_deref_actor(act, "actorOps");
	if (!a)
		return;

	switch (mm.opcode) {
	case 1:  // sound
		a->sound = (uint8_t) arg;
		break;
	case 2:  // palette
		// Version 1 uses the actor number as the palette index; later
		// versions read an extra byte for it.
		i = act;
		mm_set_actor_palette(a, i, arg);
		break;
	case 3:  // name
		// The name is inline resource data. It stays in ROM -- the
		// sentence line needs it, because objects below MM_NUM_ACTORS
		// are actors and "Give key to Bernard" has to name Bernard --
		// but the bytes still have to be consumed either way, or the
		// instruction stream desynchronises.
		a->name_offs = (uint32_t) (mm.script_ptr - LP_ResArchiveBase());
		while (mm_fetch_byte() != 0)
			;
		break;
	case 4:  // costume
		mm_set_actor_costume(a, arg);
		break;
	case 5:  // talk colour
		a->talk_color = (uint8_t) arg;
		break;
	default:
		mm_error("o2_actorOps: sub-opcode %d not supported", mm.opcode);
	}
}

void vm_o2_putActor(void)
{
	int act = mm_get_var_or_direct_byte(MM_PARAM_1);
	struct mm_actor *a = mm_deref_actor(act, "o2_putActor");
	int x, y;

	// Operands are fetched even when the actor is invalid: skipping them
	// would leave the interpreter mid-instruction.
	x = mm_get_var_or_direct_byte(MM_PARAM_2);
	y = mm_get_var_or_direct_byte(MM_PARAM_3);

	mm_put_actor(a, x, y);
}

void vm_o2_walkActorTo(void)
{
	int act = mm_get_var_or_direct_byte(MM_PARAM_1);
	struct mm_actor *a = mm_deref_actor(act, "o2_walkActorTo");
	int x, y;

	// Operands are fetched regardless of whether the actor is valid --
	// scripts do walk invalid actor numbers, and skipping the reads would
	// leave the interpreter mid-instruction.
	x = mm_get_var_or_direct_byte(MM_PARAM_2);
	y = mm_get_var_or_direct_byte(MM_PARAM_3);

	mm_start_walk_actor(a, x, y, -1);
}

void vm_o2_putActorInRoom(void)
{
	int act = mm_get_var_or_direct_byte(MM_PARAM_1);
	int room = mm_get_var_or_direct_byte(MM_PARAM_2);
	struct mm_actor *a = mm_deref_actor(act, "o2_putActorInRoom");

	if (!a)
		return;

	a->room = (uint8_t) room;

	// Room 0 means "nowhere": the actor is parked off-stage. The facing
	// reset ScummVM does alongside this is for non-NES v1.
	if (!room)
		mm_put_actor(a, 0, 0);
}

void vm_o2_putActorAtObject(void)
{
	struct mm_actor *a =
	    mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o2_putActorAtObject");
	int obj = mm_get_var_or_direct_word(MM_PARAM_2);
	int x, y;

	if (mm_where_is_object(obj) != MM_WIO_NONE) {
		mm_get_object_xy(obj, &x, &y);
	} else {
		// The original's fallback for an object that is not here.
		x = 30;
		y = 60;
	}

	// Walkbox adjustment (adjustXYToBeInBox) arrives with pathfinding in M4;
	// until then the actor lands on the unadjusted spot.
	mm_put_actor(a, x, y);
}

void vm_o2_getActorElevation(void)
{
	struct mm_actor *a;

	mm_get_result_pos();
	a = mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o2_getActorElevation");
	mm_set_result(a ? a->elevation : 0);
}

void vm_o2_setActorElevation(void)
{
	struct mm_actor *a =
	    mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o2_setActorElevation");
	int elevation = mm_get_var_or_direct_byte(MM_PARAM_2);

	if (a)
		a->elevation = (uint8_t) elevation;
}

void vm_o5_getActorRoom(void)
{
	struct mm_actor *a;

	mm_get_result_pos();
	a = mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o5_getActorRoom");
	// Scripts do call this with out-of-range actor numbers, which the
	// original engine tolerated; mm_deref_actor reports and returns NULL.
	mm_set_result(a ? a->room : 0);
}

void vm_o5_getActorCostume(void)
{
	struct mm_actor *a;

	mm_get_result_pos();
	a = mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o5_getActorCostume");
	mm_set_result(a ? a->costume : 0);
}

void vm_o5_getActorMoving(void)
{
	struct mm_actor *a;

	mm_get_result_pos();
	a = mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o5_getActorMoving");
	mm_set_result(a ? a->moving : 0);
}

// Positions are stored pre-multiplied, so reading them back divides again.
void vm_o2_getActorX(void)
{
	struct mm_actor *a;

	mm_get_result_pos();
	a = mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o2_getActorX");
	mm_set_result(a ? a->x : 0);
}

void vm_o2_getActorY(void)
{
	struct mm_actor *a;

	mm_get_result_pos();
	a = mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o2_getActorY");
	mm_set_result(a ? a->y : 0);
}

void vm_o5_setState(void)
{
	int obj = mm_get_var_or_direct_word(MM_PARAM_1);
	int state = mm_get_var_or_direct_byte(MM_PARAM_2);

	mm_put_state(obj, state);
}

void vm_o5_getState(void)
{
	int obj;

	mm_get_result_pos();
	obj = mm_get_var_or_direct_word(MM_PARAM_1);
	mm_set_result(mm_get_state(obj));
}

void vm_o5_animateActor(void)
{
	int act = mm_get_var_or_direct_byte(MM_PARAM_1);
	int anim = mm_get_var_or_direct_byte(MM_PARAM_2);
	struct mm_actor *a = mm_deref_actor(act, "o5_animateActor");

	mm_animate_actor(a, anim);
}

//
// Turn an actor towards an object, from Actor::faceToObject.
//
// v1 and v2 only ever face left or right -- the comparison is on x alone, and
// the two other directions the costume holds are for walking towards and away
// from the camera.
//
// ScummVM's turnToDirection sets MF_TURN and lets the walk code play the turn
// out over several frames. There is no turning animation in the NES costumes,
// so the turn is a direction change and nothing else; going through _moving
// here would only give o2_waitForActor something to spin on that never
// finishes.
//
void vm_o5_faceActor(void)
{
	int act = mm_get_var_or_direct_byte(MM_PARAM_1);
	int obj = mm_get_var_or_direct_word(MM_PARAM_2);
	struct mm_actor *a = mm_deref_actor(act, "o5_faceActor");
	int x, y;

	if (!a || !mm_actor_in_current_room(a))
		return;
	if (!mm_object_or_actor_xy(obj, &x, &y))
		return;

	mm_set_actor_direction(a, x > a->x ? 90 : 270);
}

//
// Point the camera at an actor -- and follow them into their room.
//
// The room change is the half that is easy to miss and the half the game
// depends on: following an actor who is somewhere else is how SCUMM enters a
// room when no script says loadRoom. Maniac Mansion's opening cutscene is
// exactly that case. Script 1 unloads the character-select screen with
// loadRoom(0), puts the three kids in room 44 and starts script 131; script
// 131's first instruction is actorFollowCamera(VAR_EGO). Without it the
// cutscene plays out in full, the verbs get installed, and the game then sits
// in room 0 forever with nothing left running but the hover script.
//
void vm_o5_actorFollowCamera(void)
{
	int act = mm_get_var_or_direct_byte(MM_PARAM_1);

	mm_actor_follow_camera(mm_deref_actor(act, "o5_actorFollowCamera"));
}

void vm_o5_getActorFacing(void)
{
	struct mm_actor *a;

	mm_get_result_pos();
	a = mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o5_getActorFacing");
	mm_set_result(a ? mm_new_dir_to_old_dir(a->facing) : 0);
}

void vm_o5_getObjectOwner(void)
{
	mm_get_result_pos();
	mm_set_result(mm_get_owner(mm_get_var_or_direct_word(MM_PARAM_1)));
}

void vm_o5_delayVariable(void)
{
	mm.vm.slot[mm.current_script].delay = mm_get_var();
	mm.vm.slot[mm.current_script].status = MM_SS_PAUSED;
	mm_break_here();
}

//
// Assign a run of consecutive variables.
//
// The width of each value depends on the *opcode's* PARAM_1 bit, not on a
// per-value flag, and the result variable advances by one each time -- so
// getting the width wrong walks the instruction stream off course rather than
// merely writing wrong values.
//
void vm_o5_setVarRange(void)
{
	int count, value;

	mm_get_result_pos();
	count = mm_fetch_byte();

	do {
		if (mm.opcode & 0x80)
			value = mm_fetch_word_signed();
		else
			value = mm_fetch_byte();

		mm_set_result(value);
		mm.result_var_number++;
	} while (--count);
}

//
// Map pseudo-room numbers onto real rooms.
//
// Rooms numbered 0x80 and up are aliases resolved through this table. Maniac
// Mansion does not appear to use it, but the opcode still has to consume its
// variable-length operand list correctly.
//
void vm_o5_pseudoRoom(void)
{
	int i = mm_fetch_byte();
	int j;

	while ((j = mm_fetch_byte()) != 0) {
		if (j >= 0x80)
			mm.resource_mapper[j & 0x7F] = (uint8_t) i;
	}
}

//
// o5_startMusic is _sound->startSound(nr) in ScummVM -- music is an
// ordinary sound resource whose header asks for slot 2. This handler
// recorded the number and started nothing for the whole of M5-M7, which is
// why the intro's thunder played (startSound is wired) while the title
// theme never made a note anywhere: not on the host, not under emulation,
// not on hardware.
//
void vm_o5_startMusic(void)
{
	int nr = mm_get_var_or_direct_byte(MM_PARAM_1);

	mm.current_music = (uint8_t) nr;
	mm_sound_start(nr);
}

// _sound->stopAllSounds() upstream: music and effects both.
void vm_o5_stopMusic(void)
{
	mm.current_music = 0;
	mm.current_sound = 0;
	mm_sound_stop();
}

//
// Set a range of walkbox flags.
//
// This is the opcode that forces the box table into RAM: it writes flags that
// live inside the room resource, which on this target is cartridge ROM. See
// src/boxes.c.
//
//
// Create, delete or toggle a verb.
//
// The verb grid is entirely script-driven: the game builds all twelve verbs
// through this opcode, names them inline, and positions them. Nothing about
// the layout is built into the engine.
//
// Positions in these two are multiplied up before searching: scripts speak in
// script units, the object and actor tables in pixels.
//
// Assemble, run, or print a sentence.
//
// This is where "use key on front door" becomes an object script call. The
// sub-opcode at the end decides what happens to the sentence just built:
// nothing, execute it, or display it on the sentence line.
//
void vm_o2_doSentence(void)
{
	struct mm_sentence *st;
	int a = mm_get_var_or_direct_byte(MM_PARAM_1);

	// Two magic verbs that clear rather than queue.
	if (a == 0xFC) {
		mm.sentence_num = 0;
		mm_stop_script(MM_SENTENCE_SCRIPT);
		return;
	}
	if (a == 0xFB) {
		mm_reset_sentence();
		return;
	}

	if (mm.sentence_num >= MM_NUM_SENTENCE) {
		mm_error("sentence queue overflow");
		return;
	}

	st = &mm.sentence[mm.sentence_num++];
	st->verb = (uint8_t) a;
	st->object_a = (uint16_t) mm_get_var_or_direct_word(MM_PARAM_2);
	st->object_b = (uint16_t) mm_get_var_or_direct_word(MM_PARAM_3);
	st->preposition = st->object_b != 0;

	mm.opcode = mm_fetch_byte();

	switch (mm.opcode) {
	case 0:
		// Queue it and nothing more.
		break;

	case 1: {
		// Run it.
		int background = 0;
		int special = 0;
		int slot = -1;
		int i;

		mm.sentence_num--;

		if (st->verb == 254) {
			mm_stop_object_script(st->object_a);
			break;
		}

		// Verbs 253 and 250 are not real verbs: they select how the
		// object's script runs rather than what it does.
		if (st->verb != 253 && st->verb != 250) {
			mm_write_var(MM_VAR_ACTIVE_VERB, st->verb);
			mm_write_var(MM_VAR_ACTIVE_OBJECT1, st->object_a);
			mm_write_var(MM_VAR_ACTIVE_OBJECT2, st->object_b);
		} else {
			background = st->verb == 250;
			special = 1;
			st->verb = 253;
		}

		// Reuse an existing slot if this object's script is already
		// running in the same mode. ScummVM notes it stores those two
		// v1/v2 script flags in freezeResistant and recursive to avoid
		// a savegame format change; the same reuse is kept here so slot
		// allocation matches.
		for (i = 0; i < MM_NUM_SCRIPT_SLOT; i++) {
			const struct mm_script_slot *ss = &mm.vm.slot[i];

			if (ss->number == st->object_a &&
			    ss->freeze_resistant == background &&
			    ss->recursive == special &&
			    (ss->where == MM_WIO_ROOM ||
			     ss->where == MM_WIO_INVENTORY ||
			     ss->where == MM_WIO_FLOBJECT)) {
				slot = i;
				break;
			}
		}

		mm_run_object_script(st->object_a, st->verb, background, special,
		                     0, slot);
		break;
	}

	case 2:
		// Show it on the sentence line.
		mm.sentence_num--;
		mm_write_var(MM_VAR_SENTENCE_VERB, st->verb);
		mm_write_var(MM_VAR_SENTENCE_OBJECT1, st->object_a);
		mm_write_var(MM_VAR_SENTENCE_OBJECT2, st->object_b);
		mm_draw_sentence();
		break;

	default:
		mm_error("o2_doSentence: unknown sub-opcode %d", mm.opcode);
	}
}

void vm_o2_drawSentence(void)
{
	mm_draw_sentence();
}

// ---------------------------------------------------------------------------
// Object classes, prepositions and distance
// ---------------------------------------------------------------------------

//
// Test an object's class bits.
//
// v1 and v2 have no class table -- the classes are a single byte in the
// object's code header. An object that is not here fails the test by taking
// the jump unconditionally.
//
void vm_o2_ifClassOfIs(void)
{
	int obj = mm_get_var_or_direct_word(MM_PARAM_1);
	int clsop = mm_get_var_or_direct_byte(MM_PARAM_2);
	int cls = mm_get_object_class_byte(obj);

	if (cls < 0) {
		mm_jump_relative(0);   // unconditional jump
		return;
	}

	mm_jump_relative((cls & clsop) == clsop);
}

void vm_o2_getObjPreposition(void)
{
	int obj;

	mm_get_result_pos();
	obj = mm_get_var_or_direct_word(MM_PARAM_1);

	if (mm_where_is_object(obj) != MM_WIO_NONE)
		mm_set_result(mm_get_object_preposition(obj));
	else
		mm_set_result(0xFF);
}

void vm_o2_setObjPreposition(void)
{
	(void) mm_get_var_or_direct_word(MM_PARAM_1);
	(void) mm_fetch_byte();

	// The NES build does not store this: ScummVM returns early for
	// kPlatformNES before touching the object header. The operands still
	// have to be consumed.
}

void vm_o5_getDist(void)
{
	int a, b;

	mm_get_result_pos();
	a = mm_get_var_or_direct_word(MM_PARAM_1);
	b = mm_get_var_or_direct_word(MM_PARAM_2);
	mm_set_result(mm_get_obj_act_dist(a, b));
}

//
// The nearest object to an actor, searched downwards through a range.
//
// The range comes from VAR_ACTOR_RANGE_MIN/MAX, and distances above 255 are
// indistinguishable from "not found" -- a limitation of the original that is
// kept deliberately, since scripts are written against it.
//
void vm_o5_getClosestObjActor(void)
{
	int closest_obj = 0xFF;
	int closest_dist = 0xFF;
	int act, obj, lo;

	mm_get_result_pos();
	act = mm_get_var_or_direct_word(MM_PARAM_1);
	obj = mm_read_var(MM_VAR_ACTOR_RANGE_MAX);
	lo = mm_read_var(MM_VAR_ACTOR_RANGE_MIN);

	do {
		int dist = mm_get_obj_act_dist(act, obj);

		if (dist < closest_dist) {
			closest_dist = dist;
			closest_obj = obj;
		}
	} while (--obj >= lo);

	mm_set_result(closest_obj);
}

// ---------------------------------------------------------------------------
// Walking to things
// ---------------------------------------------------------------------------

void vm_o2_walkActorToObject(void)
{
	int act = mm_get_var_or_direct_byte(MM_PARAM_1);
	int obj = mm_get_var_or_direct_word(MM_PARAM_2);

	if (mm_where_is_object(obj) != MM_WIO_NONE) {
		struct mm_actor *a = mm_deref_actor(act, "o2_walkActorToObject");
		int x, y;

		int dir;

		mm_get_object_xy_dir(obj, &x, &y, &dir);
		mm_start_walk_actor(a, x, y, dir);
	}
}

void vm_o5_walkActorToActor(void)
{
	int nr = mm_get_var_or_direct_byte(MM_PARAM_1);
	int nr2 = mm_get_var_or_direct_byte(MM_PARAM_2);
	int dist = mm_fetch_byte();
	struct mm_actor *a, *target;

	a = mm_deref_actor(nr, "o5_walkActorToActor");
	target = mm_deref_actor(nr2, "o5_walkActorToActor(2)");

	if (!a || !target)
		return;
	if (!mm_actor_in_current_room(a) || !mm_actor_in_current_room(target))
		return;

	// Stop `dist` short rather than walking into them.
	{
		int x = target->x;

		if (a->x < target->x)
			x -= dist;
		else
			x += dist;

		mm_start_walk_actor(a, x, target->y, -1);
	}
}

// ---------------------------------------------------------------------------
// Objects and rooms
// ---------------------------------------------------------------------------

void vm_o2_pickupObject(void)
{
	int obj = mm_get_var_or_direct_word(MM_PARAM_1);

	if (obj < 1) {
		mm_error("pickupObject received invalid index %d", obj);
		return;
	}

	mm_pickup_object(obj);

	// The NES build plays its pickup sound directly rather than queueing
	// it, which ScummVM notes is deliberate.
	mm_sound_start(51);
}

//
// Rename an object, from setObjectName().
//
// The replacement text follows the opcode inline, and *has* to be stepped over
// whether or not the rename is honoured: leaving it in the instruction stream
// means the next opcode fetched is a letter. Maniac Mansion calls this
// twenty-four times -- the glass jar becoming the jar of water becoming the jar
// of developer, the flashlight becoming the lit flashlight -- so the desync is
// reachable as soon as a player picks up any of those.
//
// The bytes are in cartridge ROM and never move, so the table records an
// archive offset rather than copying the text, which is what ScummVM's
// rtObjectName resource does with a heap it has and this does not.
//
void vm_o5_setObjectName(void)
{
	int obj = mm_get_var_or_direct_word(MM_PARAM_1);
	uint32_t offs = (uint32_t) (mm.script_ptr - LP_ResArchiveBase());
	int i, free_slot = -1;

	// resStrLen: a NUL ends the string, but an escape introduced by 0xFF
	// carries one byte and, for codes other than 1, 2, 3 and 8, two more --
	// any of which may be zero. Counting with strlen would stop early and
	// leave the tail of the name to be executed.
	for (;;) {
		uint8_t c = mm_fetch_byte();

		if (!c)
			break;
		if (c == 0xFF) {
			c = mm_fetch_byte();
			if (c != 1 && c != 2 && c != 3 && c != 8) {
				mm_fetch_byte();
				mm_fetch_byte();
			}
		}
	}

	// An actor's name comes from o2_actorOps and cannot be replaced here;
	// the original treats it as a fatal script error. Checked *after* the
	// name has been consumed rather than before, unlike ScummVM: its
	// error() does not return, mm_error() may, and a refusal that leaves
	// the text in the instruction stream would be worse than the rename.
	if (obj < MM_NUM_ACTORS) {
		mm_error("new-name-of applied to actor %d", obj);
		return;
	}

	// Renaming the same object twice replaces its entry rather than
	// consuming a second slot. ScummVM clears the old entry and then takes
	// the first free one, which can be a different index; nothing reads the
	// table by index, so the mapping that results is the same.
	for (i = 0; i < MM_NUM_NEW_NAMES; i++) {
		if (mm.new_name_obj[i] == obj) {
			mm.new_name_offs[i] = offs;
			mm_draw_sentence();
			return;
		}
		if (!mm.new_name_obj[i] && free_slot < 0)
			free_slot = i;
	}

	if (free_slot < 0) {
		mm_error("new-name-of table full at object %d", obj);
		return;
	}

	mm.new_name_obj[free_slot] = (uint16_t) obj;
	mm.new_name_offs[free_slot] = offs;

	// runInventoryScript: the inventory is painted from the live list every
	// frame, but the sentence line is latched and would keep the old name.
	mm_draw_sentence();
}

//
// Move the player to another room, positioned relative to an object.
//
// This is the door-walking opcode: it puts the ego in the new room, places it
// beside the object it arrived through, points it away from that object, and
// snaps the camera before running the room's own setup.
//
void vm_o2_loadRoomWithEgo(void)
{
	int obj = mm_get_var_or_direct_word(MM_PARAM_1);
	int room = mm_get_var_or_direct_byte(MM_PARAM_2);
	struct mm_actor *a = mm_deref_actor(mm_read_var(MM_VAR_EGO),
	                                    "o2_loadRoomWithEgo");
	int x, y, x2, y2;

	if (a) {
		a->room = (uint8_t) room;
		mm_put_actor(a, 0, 0);
	}

	// Two signed bytes follow the operands: an optional walk target.
	x = (int8_t) mm_fetch_byte();
	y = (int8_t) mm_fetch_byte();

	mm_start_scene(room);

	if (a) {
		mm_get_object_xy(obj, &x2, &y2);
		mm_adjust_xy_to_be_in_box(&x2, &y2);
		mm_put_actor(a, x2, y2);
		a->visible = 1;

		mm.camera_dest_x = mm.camera_cur_x = (int16_t) (a->x * 8);
		mm_set_camera_at(a->x * 8);
		mm_set_camera_follows(a);
	}

	mm_reset_sentence();

	// A negative coordinate means "stay put".
	if (x >= 0 && y >= 0)
		mm_start_walk_actor(a, x, y, -1);

	mm_run_script(5, 0, 0, 0);
}

//
// Restart the game from scratch.
//
void vm_o2_restart(void)
{
	mm_sound_stop();
	mm_vm_init();
	mm_init_global_data();
	mm_init_actors();
	mm_reset_verbs();
	mm_sound_init();

	mm.current_room = 0;
	mm.room_ptr = 0;

	mm_run_script(1, 0, 0, 0);
}

//
// What is under a point, from ScummEngine_v2::o2_findObject.
//
// The NES tail is the part that matters and the part that is easy to leave
// out: when the room has nothing at that point and the inventory is showing,
// the answer is the *carried item under the cursor*. Script 7 polls this every
// frame and feeds the result into VAR_SENTENCE_OBJECT1/2, so it is the only
// route by which an inventory object ever joins a sentence. Without it the
// game can never form "Use key with front door" -- the verb and the door go in,
// the key cannot, and the door reports itself locked forever.
//
// The list is walked back to front, matching redrawV2Inventory: slot 0 shows
// the last item, not the first.
//
void vm_o2_findObject(void)
{
	int x, y, obj;

	mm_get_result_pos();
	x = mm_get_var_or_direct_byte(MM_PARAM_1) * 8;
	y = mm_get_var_or_direct_byte(MM_PARAM_2) * 2;

	obj = mm_find_object(x, y);

	if (!obj && (mm.user_state & MM_USERSTATE_IFACE_INVENTORY)) {
		int slot = mm_mouse_over_inventory();

		if (slot >= 0 && slot < 4) {
			int ego = mm_read_var(MM_VAR_EGO);
			int count = mm_inventory_count(ego);

			obj = mm_find_inventory(ego, count -
			                        mm.inventory_offset - slot);
		}
	}

	mm_set_result(obj);
}

void vm_o2_actorFromPos(void)
{
	int x, y;

	mm_get_result_pos();
	x = mm_get_var_or_direct_byte(MM_PARAM_1) * 8;
	y = mm_get_var_or_direct_byte(MM_PARAM_2) * 2;
	mm_set_result(mm_get_actor_from_pos(x, y));
}

void vm_o2_verbOps(void)
{
	int verb = mm_fetch_byte();
	int slot;

	switch (verb) {
	case 0:   // delete
		slot = mm_get_var_or_direct_byte(MM_PARAM_1) + 1;
		mm_kill_verb(slot);
		break;

	case 0xFF: {   // on/off
		int state;

		verb = mm_fetch_byte();
		state = mm_fetch_byte();
		slot = mm_get_verb_slot(verb, 0);
		mm_set_verb_mode(slot, state);
		break;
	}

	default: {   // new verb
		int x = mm_fetch_byte() * 8;
		int y = mm_fetch_byte() * 8;
		int prep;
		uint8_t name[64];
		int len = 0;

		slot = mm_get_var_or_direct_byte(MM_PARAM_1) + 1;
		prep = mm_fetch_byte();

		// NES verbs sit eight pixels right of where other platforms
		// put them, inside the verb area below the sentence line.
		x += 8;

		mm_new_verb(slot, verb, x, y, prep);

		// The name follows inline, NUL-terminated. It must be consumed
		// even when the slot is invalid.
		while (len < (int) sizeof name - 1) {
			uint8_t c = mm_fetch_byte();

			if (!c)
				break;
			name[len++] = c;
		}
		name[len] = 0;

		mm_set_verb_name(slot, name, len);
		break;
	}
	}
}

void vm_o3_setBoxFlags(void)
{
	int a = mm_get_var_or_direct_byte(MM_PARAM_1);
	int b = mm_fetch_byte();

	mm_set_box_flags(a, b);
}

void vm_o2_getActorWalkBox(void)
{
	struct mm_actor *a;

	mm_get_result_pos();
	a = mm_deref_actor(mm_get_var_or_direct_byte(MM_PARAM_1),
	                   "o2_getActorWalkBox");
	mm_set_result(mm_actor_in_current_room(a) ? a->walkbox : 0xFF);
}

// ---------------------------------------------------------------------------
// Object state
//
// The eight setState/clearState pairs and their eight ifState counterparts all
// reduce to one of four helpers over a single state bit.
// ---------------------------------------------------------------------------

static int active_object(void)
{
	return mm_get_var_or_direct_word(MM_PARAM_1);
}

static void set_state_common(uint8_t bit)
{
	int obj = active_object();

	mm_put_state(obj, mm_get_state(obj) | bit);
}

static void clear_state_common(uint8_t bit)
{
	int obj = active_object();

	mm_put_state(obj, mm_get_state(obj) & ~bit);
}

static void if_state_zero_common(uint8_t bit)
{
	int obj = active_object();

	mm_jump_relative((mm_get_state(obj) & bit) != 0);
}

static void if_state_not_zero_common(uint8_t bit)
{
	int obj = active_object();

	mm_jump_relative((mm_get_state(obj) & bit) == 0);
}

void vm_o2_setStateIntrinsicOn(void)   { set_state_common(MM_OBJ_STATE_INTRINSIC); }
void vm_o2_setStateIntrinsicOff(void)  { clear_state_common(MM_OBJ_STATE_INTRINSIC); }
void vm_o2_setStateLocked(void)        { set_state_common(MM_OBJ_STATE_LOCKED); }
void vm_o2_setStateUnlocked(void)      { clear_state_common(MM_OBJ_STATE_LOCKED); }
void vm_o2_setStateUntouchable(void)   { set_state_common(MM_OBJ_STATE_UNTOUCHABLE); }
void vm_o2_setStateTouchable(void)     { clear_state_common(MM_OBJ_STATE_UNTOUCHABLE); }
void vm_o2_setStatePickupable(void)    { set_state_common(MM_OBJ_STATE_PICKUPABLE); }
void vm_o2_setStateUnpickupable(void)  { clear_state_common(MM_OBJ_STATE_PICKUPABLE); }

void vm_o2_ifStateIntrinsicOff(void)   { if_state_zero_common(MM_OBJ_STATE_INTRINSIC); }
void vm_o2_ifStateIntrinsicOn(void)    { if_state_not_zero_common(MM_OBJ_STATE_INTRINSIC); }
void vm_o2_ifStateUnlocked(void)       { if_state_zero_common(MM_OBJ_STATE_LOCKED); }
void vm_o2_ifStateLocked(void)         { if_state_not_zero_common(MM_OBJ_STATE_LOCKED); }
void vm_o2_ifStateTouchable(void)      { if_state_zero_common(MM_OBJ_STATE_UNTOUCHABLE); }
void vm_o2_ifStateUntouchable(void)    { if_state_not_zero_common(MM_OBJ_STATE_UNTOUCHABLE); }
void vm_o2_ifStateUnpickupable(void)   { if_state_zero_common(MM_OBJ_STATE_PICKUPABLE); }
void vm_o2_ifStatePickupable(void)     { if_state_not_zero_common(MM_OBJ_STATE_PICKUPABLE); }

//
// Make an object visible, optionally moving it.
//
// The loop at the end is not redundant: any *other* object occupying the exact
// same rectangle is switched off. That is how the original swaps between
// alternative appearances of one thing -- an open door and a closed door are
// two objects sharing a rectangle, and drawing one hides the other.
//
void vm_o2_drawObject(void)
{
	int obj = mm_get_var_or_direct_word(MM_PARAM_1);
	int xpos = mm_get_var_or_direct_byte(MM_PARAM_2);
	int ypos = mm_get_var_or_direct_byte(MM_PARAM_3);

	mm_draw_object(obj, xpos, ypos);
}

void vm_o2_setOwnerOf(void)
{
	int obj = mm_get_var_or_direct_word(MM_PARAM_1);
	int owner = mm_get_var_or_direct_byte(MM_PARAM_2);

	mm_set_owner_of(obj, owner);
}

// ---------------------------------------------------------------------------
// Room
// ---------------------------------------------------------------------------

void vm_o2_roomOps(void)
{
	int a = mm_get_var_or_direct_byte(MM_PARAM_1);
	int b = mm_get_var_or_direct_byte(MM_PARAM_2);

	mm.opcode = mm_fetch_byte();

	switch (mm.opcode & 0x1F) {
	case 1: {  // camera scroll limits
		int half = MM_SCREEN_TILES_W * 8 / 2;

		a *= 8;
		b *= 8;
		if (a < half)
			a = half;
		if (b < half)
			b = half;
		if (mm.room_width && a > (int) mm.room_width - half)
			a = (int) mm.room_width - half;
		if (mm.room_width && b > (int) mm.room_width - half)
			b = (int) mm.room_width - half;
		mm_write_var(MM_VAR_CAMERA_MIN_X, a);
		mm_write_var(MM_VAR_CAMERA_MAX_X, b);
		break;
	}
	case 2:  // room colour; handled by the renderer in M2
		break;
	default:
		break;
	}
}

//
// Clear the pending sentence.
//
// Four variable writes, which is why it shows up in the trace's state hash the
// moment it is missing -- the sentence is ordinary VM state, not UI state.
//
void mm_reset_sentence(void)
{
	mm_write_var(MM_VAR_SENTENCE_VERB, mm_read_var(MM_VAR_BACKUP_VERB));
	mm_write_var(MM_VAR_SENTENCE_OBJECT1, 0);
	mm_write_var(MM_VAR_SENTENCE_OBJECT2, 0);
	mm_write_var(MM_VAR_SENTENCE_PREPOSITION, 0);
}

// ---------------------------------------------------------------------------
// Sound
//
// The queue is recorded but nothing is played yet. M5 replaces the NES APU
// path entirely -- the uPD937 is a wavetable synth reachable only as MIDI, and
// there is no PCM path on a stock cartridge -- so what matters here is that
// the requests reach the same place in the same order.
// ---------------------------------------------------------------------------

void vm_o5_startSound(void)
{
	int sound = mm_get_var_or_direct_byte(MM_PARAM_1);

	mm_write_var(MM_VAR_LAST_SOUND, sound);
	mm.current_sound = (uint8_t) sound;
	mm_sound_start(sound);
}

void vm_o5_stopSound(void)
{
	int sound = mm_get_var_or_direct_byte(MM_PARAM_1);

	mm.current_sound = 0;
	// By number, not everything: Player_NES::stopSound(nr). Room 33's exit
	// code stops its two ambients on the way out, and stopping the world
	// there would take the title theme with it.
	mm_sound_stop_id(sound);
}

void vm_o5_isSoundRunning(void)
{
	int sound;

	mm_get_result_pos();
	sound = mm_get_var_or_direct_byte(MM_PARAM_1);
	// Nothing is actually playing, so nothing is ever still running. That is
	// the right answer for now: reporting otherwise would hang any script
	// that waits for a sound to finish.
	mm_set_result(sound && sound == mm.current_sound ? 0 : 0);
}

// ---------------------------------------------------------------------------
// Messages
// ---------------------------------------------------------------------------

//
// Find the end of the page starting at `from`. See the note in mm.h.
//
int mm_message_page_end(int from, int *chars)
{
	const uint8_t *p = mm.message + from;
	int n = 0;

	while (*p) {
		if (*p == 0xFF) {
			uint8_t code = p[1];

			// 3 is "wait, then show the rest"; 2 is the same break
			// with the previous text left up. Nothing in Maniac
			// Mansion emits a 2, but treating it as a page end
			// costs nothing and is what ScummVM does.
			if (code == 2 || code == 3) {
				if (chars)
					*chars = n;
				// Unless the break is the last thing in the
				// message, in which case there is no page after
				// it and saying otherwise puts an empty band on
				// screen for a second. The game does end a
				// message this way -- "If found, call {2}" is
				// its one example.
				return p[2] ? (int) (p + 2 - mm.message) : 0;
			}

			// 1 is a line break within this page, and the codes
			// above 3 carry a parameter and its terminator. Both
			// are the renderer's business, not ours.
			p += 2;
			if (code > 3)
				p += 2;
			continue;
		}

		n++;
		p++;
	}

	if (chars)
		*chars = n;

	return 0;
}

//
// Put a page on screen and time how long it stays there.
//
// The timer is the M1 stand-in for the charset renderer's own pacing: ScummVM
// accumulates _talkDelay per character as it lays the page out, so a longer
// page stays up longer. Scaling by the page's glyph count rather than the whole
// message's length is what makes a five-page speech read at a steady rate
// instead of holding its first screenful for the length of all five.
//
void mm_message_set_page(int from)
{
	int chars = 0;

	mm_message_page_end(from, &chars);

	mm.message_page = (uint16_t) from;
	mm.message_timer = (uint16_t) (MM_MESSAGE_MIN_FRAMES + chars / 2);
}

//
// Consume an inline message and store it for the text renderer.
//
// Transcribed from ScummEngine_v2::decodeParseString(). The encoding is a
// NUL-terminated byte string where bit 7 of a character means "and a space
// after this one", and values below 8 are control codes -- those above 3
// carrying an extra parameter byte. Getting the parameter-byte rule wrong
// would not merely garble text, it would desynchronise the instruction stream,
// which is why this is transcribed rather than approximated.
//
//
// Append a signed decimal, stopping at the buffer's end.
//
// snprintf would do, and is available on both targets, but the engine is
// otherwise free of the printf family and a message buffer is not the place to
// introduce it: this is eleven lines and no format-string parser.
//
static uint8_t *append_int(uint8_t *out, const uint8_t *end, int value)
{
	char digits[12];
	int n = 0;
	unsigned int v;

	if (value < 0) {
		if (out < end)
			*out++ = '-';
		v = (unsigned int) -(value + 1) + 1u;   // INT_MIN-safe
	} else {
		v = (unsigned int) value;
	}

	do {
		digits[n++] = (char) ('0' + v % 10);
		v /= 10;
	} while (v);

	while (n-- && out < end)
		*out++ = (uint8_t) digits[n];

	return out;
}

static void decode_parse_string(void)
{
	uint8_t *out = mm.message;
	const uint8_t *end = mm.message + MM_MESSAGE_MAX - 4;
	int continued = mm.keep_text;
	int keep = 0;
	uint8_t c;

	//
	// Continue the message already on screen, if the last one asked to be
	// kept. ScummVM does this by leaving the charset renderer's position
	// where it was and not clearing the text area; the buffer is the
	// equivalent here, so the new text is simply appended to it.
	//
	if (continued) {
		out = mm.message + mm.message_length;
		mm.keep_text = 0;
	}

	while ((c = mm_fetch_byte()) != 0) {
		int insert_space = (c & 0x80) != 0;

		c &= 0x7F;

		if (out >= end) {
			// Keep consuming so the script pointer stays correct even
			// if the message is longer than we are willing to store.
			if (c < 8 && c > 3)
				(void) mm_fetch_byte();
			continue;
		}

		if (c == 2) {
			// Keep text. The message ends here and stays up, and
			// whatever is printed next continues it -- so the code
			// itself is not stored: it would only stop the renderer
			// mid-line once the continuation had been appended after
			// it. ScummVM keeps it in the buffer and acts on it as
			// the charset walks past; the effect is the same and
			// this way the pager never sees a code it would have to
			// treat differently from a page break.
			keep = 1;
			continue;
		}

		if (c == 4) {
			// A variable's value, spelled out in decimal.
			//
			// ScummVM does this a step later, in convertIntMessage()
			// by way of addMessageToStack, but the result is the same
			// string and doing it here means the renderer and the
			// pager never have to know the code exists. It is the
			// only one of codes 4 to 7 this game uses -- there is no
			// verb, actor-name or string insertion anywhere in
			// Maniac Mansion -- and it is used exactly four times,
			// all of them in room 1's mailbox:
			//
			//   "{4:226}{4:227}{4:228}{4:229} cemetery lane."
			//
			// which is the house number, computed digit by digit by
			// the script immediately above the print. Dropping the
			// code, as this used to, left the mansion at
			// " cemetery lane."
			out = append_int(out, end, mm_read_var(mm_fetch_byte()));
		} else if (c < 8) {
			// Normalise the control codes into the same escaped form
			// later SCUMM versions use.
			*out++ = 0xFF;
			*out++ = c;
			if (c > 3) {
				*out++ = mm_fetch_byte();
				*out++ = 0;
			}
		} else {
			*out++ = c;
		}

		if (insert_space)
			*out++ = ' ';
	}
	*out = 0;

	mm.message_length = (uint16_t) (out - mm.message);

	// A message is outstanding until it has been displayed. This is what
	// o2_waitForMessage spins on, and setting it is what the engine does --
	// so it is set here, matching ScummVM exactly.
	//
	// Unless it ended with a keep-text code, which is ScummVM's `_haveMsg =
	// 0` in handleNextCharsetCode: the message is over the instant it is
	// laid out, with no reading pause, because it is only half a sentence
	// and the script is about to print the other half. The text stays on
	// screen regardless -- mm_draw_message() draws on mm.keep_text as well.
	mm.keep_text = (uint8_t) keep;
	mm_write_var(MM_VAR_HAVE_MSG, keep ? 0 : 0xFF);

	//
	// How much of the line has been printed.
	//
	// ScummVM zeroes this when speech starts and increments it once per
	// character in CHARSET_1; since a whole line is laid out in one pass,
	// what a script observes is the finished length. Scripts genuinely wait
	// on it: script 131, which runs the kids' departure after the character
	// select, spins on `VAR_CHARCOUNT > 28` and never advances without it,
	// leaving the game in room 0 forever.
	//
	mm_write_var(MM_VAR_CHARCOUNT, mm.message_length);

	// Show the first page. Everything after the first control code 3 is a
	// later screenful and waits its turn in mm_step_frame(); without this
	// the whole speech was laid out on one line, which past the thirtieth
	// character simply ran off the right edge and was clipped away.
	//
	// A continuation stays on the page it is continuing -- it is the same
	// line of text, arriving in two prints -- and only re-times it, so that
	// the reading pause covers the whole of what is now on screen.
	mm_message_set_page(continued ? mm.message_page : 0);

	// The talking actor is published for scripts to read. 0xFF means the
	// line is not attributed to anyone on screen, which is how the intro
	// narration is delivered.
	mm_write_var(MM_VAR_TALK_ACTOR, mm.actor_to_print_for);

	// And decides the text colour, as in ScummVM's actorTalk(): narration
	// takes the default talk colour, a talking actor its own. The NES
	// charset renders any non-zero colour with the highlight sub-palette
	// (CharsetRendererNES: `_color ? 12 : 8`), so on the cartridge every
	// character speaks in white and only narration stays yellow. A kept
	// line takes the colour of whatever print finishes it -- the band is
	// repainted whole each frame, one colour per message, which is as
	// much as the two sub-palettes can say anyway.
	{
		struct mm_actor *a;

		if (mm.actor_to_print_for == 0xFF) {
			mm.message_highlight = mm.default_talk_color != 0;
		} else {
			a = mm_deref_actor(mm.actor_to_print_for, "talk colour");
			mm.message_highlight = a && a->talk_color != 0;
		}
	}

	// And the same actor opens its mouth. This is ScummVM's actorTalk()
	// reaching runActorTalkScript(_talkStartFrame); the chore runs until
	// the last page of this message has been read, which is where
	// mm_step_frame() closes it again.
	mm_start_talk_anim(mm.actor_to_print_for);
}

void vm_o5_print(void)
{
	mm.actor_to_print_for = (uint8_t) mm_get_var_or_direct_byte(MM_PARAM_1);
	decode_parse_string();
	mm_debug("print(actor %d): \"%s\"", mm.actor_to_print_for, mm.message);
}

void vm_o5_printEgo(void)
{
	mm.actor_to_print_for = (uint8_t) mm_read_var(MM_VAR_EGO);
	decode_parse_string();
	mm_debug("printEgo(actor %d): \"%s\"", mm.actor_to_print_for,
	         mm.message);
}

void vm_o5_loadRoom(void)
{
	int room = mm_get_var_or_direct_byte(MM_PARAM_1);

	mm_start_scene(room);
}

//
// Load, lock and unlock resources.
//
// Nothing to do. Every resource is already present, in cartridge ROM, at a
// fixed address -- there is no resource manager to ask, nothing to page in and
// nothing that can be evicted. This is one of the places where the target
// makes the engine smaller rather than harder.
//
// The operands must still be consumed exactly, or the instruction stream
// desynchronises.
//
void vm_o2_resourceRoutines(void)
{
	(void) mm_get_var_or_direct_byte(MM_PARAM_1);
	(void) mm_fetch_byte();
}

void vm_o2_lights(void)
{
	int a = mm_get_var_or_direct_byte(MM_PARAM_1);
	int b = mm_fetch_byte();
	int c = mm_fetch_byte();

	if (c == 0) {
		// NES takes the value as-is; the remapping ScummVM does here is
		// for non-NES v1, which used a different set of light modes.
		mm_write_var(MM_VAR_CURRENT_LIGHTS, a);
	} else if (c == 1) {
		mm.flashlight_x_strips = (uint8_t) a;
		mm.flashlight_y_strips = (uint8_t) b;
	}

	mm.full_redraw = 1;
}

void vm_o2_panCameraTo(void)
{
	// The operand is in script units; the camera works in pixels.
	mm_pan_camera_to(mm_get_var_or_direct_byte(MM_PARAM_1) * 8);
}

void vm_o2_setCameraAt(void)
{
	mm_set_camera_at_ex(mm_get_var_or_direct_byte(MM_PARAM_1) * 8);
}

void vm_o2_cursorCommand(void)
{
	uint16_t cmd = (uint16_t) mm_get_var_or_direct_word(MM_PARAM_1);
	uint8_t state = (uint8_t) (cmd >> 8);

	if (cmd & 0xFF)
		mm_write_var(MM_VAR_CURSORSTATE, cmd & 0xFF);

	mm_set_user_state(state);
}

//
// Pseudo-random numbers.
//
// A caveat for the trace diff: ScummVM uses its own Common::RandomSource, so
// any script path through here will diverge from a ScummVM reference trace for
// reasons that are not bugs. Either seed both identically or exclude
// random-dependent runs from the comparison -- do not "fix" the divergence.
//
// xorshift32, chosen for being deterministic, seedable and three lines.
//
static uint32_t rng_state = 0x2A6E1B93u;

void mm_seed_random(uint32_t seed)
{
	rng_state = seed ? seed : 1;
}

static int random_number(int max)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;

	if (max <= 0)
		return 0;
	return (int) (rng_state % (uint32_t) (max + 1));
}

void vm_o5_getRandomNr(void)
{
	int max;

	mm_get_result_pos();
	max = mm_get_var_or_direct_byte(MM_PARAM_1);
	mm_set_result(random_number(max));
}

void vm_o2_switchCostumeSet(void)
{
	// The NES version has two groups of costumes and switches between them
	// here. With the pattern tables pre-decoded at build time this is a
	// pointer assignment; the renderer picks it up in M3.
	mm_load_costume_set(mm_fetch_byte() & 1);
}
