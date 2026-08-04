//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Actors, object state and ownership -- the parts the virtual machine touches.
//
// Walking, pathfinding, costume animation and drawing arrive in M3/M4. What is
// here is only what scripts read and write, which keeps the M1 trace diff
// measuring interpreter behaviour rather than renderer behaviour.
//

#include <string.h>

#include "mm.h"
#include "vm/vars.h"

// Actor positions are stored in *script* units, exactly as ScummVM stores
// Actor::_pos for v1/v2. The V12_X/Y multipliers exist only at render time
// (see bcr->_actorX *= V12_X_MULTIPLIER in ScummVM's actor.cpp), so applying
// them here and dividing them back out in the getters would be a pair of
// compensating errors -- self-consistent for round trips, but wrong the
// moment a walk speed or a distance is expressed in the same units.

//
// SCUMM stores facing as a bearing in degrees but scripts work in the four
// cardinal directions, so the two representations coexist and have to be
// converted at the boundary. Transcribed from ScummVM's newDirToOldDir().
//
int mm_new_dir_to_old_dir(int dir)
{
	if (dir >= 71 && dir <= 109)
		return 1;
	if (dir >= 109 && dir <= 251)
		return 2;
	if (dir >= 251 && dir <= 289)
		return 0;
	return 3;
}

int mm_old_dir_to_new_dir(int dir)
{
	static const int table[4] = { 270, 90, 180, 0 };

	return table[dir & 3];
}

//
// Reset every actor to the state the engine starts them in.
//
// Facing 180 is not an arbitrary default -- it is what ScummVM's initActor()
// uses, and a script reading an actor's facing before anything has set it
// would otherwise get a different answer here than there.
//
void mm_init_actors(void)
{
	int i;

	memset(mm.actors, 0, sizeof mm.actors);

	for (i = 0; i < MM_NUM_ACTORS; i++) {
		mm.actors[i].number = (uint8_t) i;
		mm.actors[i].facing = 180;
		mm.actors[i].walkbox = 0;
		mm.actors[i].visible = 0;
		mm.actors[i].cost_curpos = 0xFFFF;
	}
}

struct mm_actor *mm_deref_actor(int id, const char *context)
{
	if (id < 0 || id >= MM_NUM_ACTORS) {
		// Not fatal. Maniac Mansion's own scripts index actors out of
		// range, and the original engine simply tolerated it -- turning
		// that into an error would stop the game where it used to work.
		mm_debug("invalid actor %d in %s", id, context);
		return 0;
	}
	return &mm.actors[id];
}

int mm_actor_in_current_room(const struct mm_actor *a)
{
	return a && a->room == mm.current_room;
}

// Defined with the walking code below; used before it.
static void start_anim_actor(struct mm_actor *a, int frame);
static void stop_actor_moving(struct mm_actor *a);

//
// Snap an actor onto walkable floor, from Actor::adjustActorPos.
//
// Scripts place actors by eye, on coordinates that are frequently a pixel or
// two off the box they are meant to stand in. The original pulls them back on
// before showing them, which is also what stops an actor appearing to hover.
//
static void adjust_actor_pos(struct mm_actor *a)
{
	int x = a->x;
	int y = a->y;
	int box = mm_adjust_xy_to_be_in_box(&x, &y);

	a->x = (int16_t) x;
	a->y = (int16_t) y;
	a->dest_box = (uint8_t) (box < 0 ? MM_INVALID_BOX : box);
	if (box >= 0)
		a->walkbox = (uint8_t) box;
	a->walk_x = -1;
	stop_actor_moving(a);
}

//
// Show and hide, from Actor::showActor and Actor::hideActor.
//
// This engine composites the whole screen every frame rather than keeping a
// dirty background, so `visible` carries what ScummVM splits between _visible
// and its redraw bookkeeping: an actor in the current room that is not shown
// is simply not drawn.
//
// The costume work matters as much as the flag. An actor that appears without
// its frames decoded still has cost_curpos wherever the last animation left
// it, which draws a sprite from the wrong pose -- or, from the 0xFFFF that
// mm_init_actors leaves behind, nothing at all. That is what kept the kids
// invisible on the mansion porch after the intro.
//
void mm_show_actor(struct mm_actor *a)
{
	if (!a || !mm.current_room || a->visible)
		return;

	adjust_actor_pos(a);

	// v1 and v2 decode three frames in this order and keep the last:
	// stand, init, then talk-stop. costumeDecodeData overwrites the
	// animation each time, so the order is what decides where the actor
	// ends up -- ScummVM does exactly this and the result is the standing
	// pose facing whichever way the actor already faced.
	start_anim_actor(a, MM_ACTOR_STAND_FRAME);
	start_anim_actor(a, MM_ACTOR_INIT_FRAME);
	start_anim_actor(a, MM_ACTOR_TALK_STOP_FRAME);

	stop_actor_moving(a);
	a->visible = 1;
}

//
// The talking chore, from ScummEngine::actorTalk and stopTalk by way of
// Actor::runActorTalkScript.
//
// There is less to it than the three functions suggest. v1 and v2 have no talk
// *script* -- _talkScript is zero for every actor in this game -- so
// runActorTalkScript reduces to startAnimActor on the two chore frames the
// actor was initialised with: 5 to start, 4 to stop. The costume data does the
// rest, because chore 5 *is* the mouth cycling and mm_costume_increase_anim()
// loops whatever is selected from cost_start to cost_end once a frame, for as
// long as it stays selected. Nothing here has to time anything.
//
// Which is why the symptom was total rather than partial: MM_ACTOR_TALK_START
// _FRAME was defined and never once referenced, so every line in the game was
// delivered by an actor standing perfectly still. mm_show_actor() has always
// run the *stop* frame, which is the closed mouth, and that is what everyone
// wore for the whole playthrough.
//
void mm_start_talk_anim(int actor)
{
	struct mm_actor *a;

	// Whoever was talking stops first, whether or not this line has a
	// speaker to hand it to. ScummVM's actorTalk calls stopTalk() on both
	// of its branches, and it matters on both: two actors trading lines
	// would otherwise leave the first one's mouth going, and the narrator's
	// 0xFF is not an actor at all and has no mouth to move.
	mm_stop_talk_anim();

	if (actor <= 0 || actor >= MM_NUM_ACTORS)
		return;

	a = &mm.actors[actor];

	// An actor can be spoken for while off-screen -- scripts print for
	// actors in other rooms -- and there is then nothing to animate and,
	// more to the point, nothing that would need putting back.
	if (!mm_actor_in_current_room(a))
		return;

	start_anim_actor(a, MM_ACTOR_TALK_START_FRAME);
	mm.talk_anim_actor = (uint8_t) actor;
}

void mm_stop_talk_anim(void)
{
	struct mm_actor *a;

	if (!mm.talk_anim_actor)
		return;

	a = &mm.actors[mm.talk_anim_actor];
	mm.talk_anim_actor = 0;

	// The actor may have left the room mid-sentence, which is not unusual
	// -- script 37 walks Edna out while she is still talking. ScummVM
	// checks isInCurrentRoom() here for the same reason.
	if (mm_actor_in_current_room(a))
		start_anim_actor(a, MM_ACTOR_TALK_STOP_FRAME);
}

void mm_hide_actor(struct mm_actor *a)
{
	if (!a || !a->visible)
		return;

	if (a->moving) {
		stop_actor_moving(a);
		start_anim_actor(a, MM_ACTOR_STAND_FRAME);
	}
	a->visible = 0;
}

//
// Every actor belonging to the room that has just been entered, from
// ScummEngine::showActors. Called by mm_start_scene() after the room's
// resources are in place and before its entry code runs, which is where
// ScummVM calls it -- the entry script expects to be able to move actors that
// are already showing.
//
void mm_show_actors(void)
{
	int i;

	for (i = 1; i < MM_NUM_ACTORS; i++)
		if (mm_actor_in_current_room(&mm.actors[i]))
			mm_show_actor(&mm.actors[i]);
}

//
// Move an actor, from Actor::putActor.
//
// The show/hide half is not decoration: this is the only path by which an
// actor put into the room the player is standing in becomes visible, and the
// only one by which an actor sent elsewhere stops being drawn.
//
void mm_put_actor(struct mm_actor *a, int x, int y)
{
	if (!a)
		return;

	a->x = (int16_t) x;
	a->y = (int16_t) y;

	if (a->visible) {
		if (mm_actor_in_current_room(a)) {
			if (a->moving) {
				stop_actor_moving(a);
				start_anim_actor(a, MM_ACTOR_STAND_FRAME);
			}
			adjust_actor_pos(a);
		} else {
			mm_hide_actor(a);
		}
	} else {
		if (mm_actor_in_current_room(a))
			mm_show_actor(a);
	}
}

//
// Turn an actor, from Actor::setDirection.
//
// The costume has to be re-decoded because the NES format folds facing into
// the animation index -- four entries per frame -- so turning around is a
// costume change and not a mirror. The early-out is ScummVM's: a v1/v2 actor
// only skips the decode when both the direction and the frame are already
// what is being asked for.
//
void mm_set_actor_direction(struct mm_actor *a, int direction)
{
	int frame;

	if (!a)
		return;

	direction = (direction + 360) % 360;
	if (a->facing == (uint16_t) direction)
		return;

	a->facing = (uint16_t) direction;

	if (!a->costume || a->cost_curpos == 0xFFFF)
		return;

	if ((a->cost_frame & 3) == (uint16_t) mm_new_dir_to_old_dir(direction) &&
	    (a->cost_frame >> 2) == a->anim)
		return;

	frame = a->cost_frame >> 2;
	a->anim = (uint8_t) frame;
	mm_costume_decode_data(a, frame);
}

//
// The animateActor opcode's argument, from Actor::animateActor.
//
// The low two bits are a direction and the rest is a chore command, biased so
// that the interesting values land on 2, 3 and 4. Anything else is a frame
// number in its own right. Getting the bias wrong turns every "stop walking"
// into a request for a costume frame that does not exist, which is silent.
//
void mm_animate_actor(struct mm_actor *a, int anim)
{
	int chore = 0x3F - (anim >> 2) + 2;
	int dir = mm_old_dir_to_new_dir(anim & 3);

	if (!a)
		return;

	switch (chore) {
	case 2:   // stop walking
		start_anim_actor(a, MM_ACTOR_STAND_FRAME);
		stop_actor_moving(a);
		break;
	case 3:   // face this way now
		mm_set_actor_direction(a, dir);
		break;
	case 4:   // turn to face this way
		// No turning animation on NES -- v1/v2 actors snap round, which
		// is what turnToDirection reduces to once there is no
		// intermediate frame to play.
		mm_set_actor_direction(a, dir);
		break;
	default:
		// v1 and v2 pass the frame, not the raw argument.
		start_anim_actor(a, anim >> 2);
		break;
	}
}

// ---------------------------------------------------------------------------
// Walking
//
// The v1/v2 movement model, transcribed from Actor_v2 and the parts of Actor
// and Actor_v3 it inherits. An actor walks a *route*, not a straight line: the
// room's box matrix names the next box to step into, and each leg runs from
// the actor's position to the closest point on the boundary between the box it
// is in and the box it is heading for.
//
// Both halves matter for more than looks. Scripts wait on `moving` and poll
// positions, so a walk that takes the wrong path or the wrong number of frames
// desynchronises the game from the original -- which is exactly what the
// opcode trace diff measures.
// ---------------------------------------------------------------------------

// Actor_v2::initActor. One unit per frame in each axis; unlike v3 there is no
// per-box speed.
#define MM_ACTOR_SPEED_X 1
#define MM_ACTOR_SPEED_Y 1
#define MM_ACTOR_STEP_X  1

// v2's _facingXYratio. Three for v3, one here -- it decides how much taller
// than wide a leg has to be before the actor faces up or down instead of left
// or right.
#define MM_FACING_XY_RATIO 1

static void start_anim_actor(struct mm_actor *a, int frame)
{
	if (mm_actor_in_current_room(a) && a->costume) {
		mm_costume_decode_data(a, frame);
		a->anim = (uint8_t) frame;
	}
}

static void stop_actor_moving(struct mm_actor *a)
{
	a->moving = 0;
}

//
// Constrain a direction to what the box underfoot allows, from
// Actor_v2::remapDirection.
//
// The three tables are the original's. A box's low three flag bits say which
// way an actor standing on it may face -- stairs force the walking direction,
// doorways force facing into the room -- and the tables fold that together
// with the quadrant the actor is travelling in.
//
static int remap_direction(struct mm_actor *a, int dir)
{
	static const uint8_t remap1[32] = {
		0x04, 0x01, 0x02, 0x00, 0x01, 0x02, 0x03, 0x00,
		0x06, 0x01, 0x03, 0x00, 0x01, 0x02, 0x03, 0x00,
		0x07, 0x00, 0x03, 0x00, 0x01, 0x02, 0x03, 0x00,
		0x05, 0x00, 0x02, 0x00, 0x01, 0x02, 0x03, 0x00
	};
	static const uint8_t remap2[32] = {
		0x00, 0x01, 0x03, 0x02, 0x03, 0x00, 0x02, 0x00,
		0x00, 0x01, 0x03, 0x02, 0x01, 0x03, 0x01, 0x02,
		0x00, 0x01, 0x03, 0x02, 0x01, 0x00, 0x02, 0x02,
		0x00, 0x01, 0x03, 0x02, 0x03, 0x03, 0x01, 0x01
	};
	static const uint8_t remap3[32] = {
		0x00, 0x00, 0x02, 0x00, 0x01, 0x03, 0x02, 0x00,
		0x01, 0x01, 0x02, 0x00, 0x01, 0x03, 0x02, 0x00,
		0x02, 0x01, 0x02, 0x00, 0x01, 0x03, 0x02, 0x00,
		0x03, 0x00, 0x03, 0x00, 0x01, 0x03, 0x02, 0x00
	};
	int flags = mm_get_box_flags(a->walkbox) & 7;
	int old = mm_new_dir_to_old_dir(dir);

	if (a->moving & ~MM_MF_TURN)
		a->target_facing = (uint16_t) mm_old_dir_to_new_dir(
		    remap2[old * 8 + remap1[a->walk_facing * 8 + flags]]);
	else
		a->target_facing = (uint16_t) mm_old_dir_to_new_dir(
		    remap3[old * 8 + flags]);

	// The 0x400 bit asks the caller to interpolate rather than snap.
	return a->target_facing | 0x400;
}

//
// One step of a turn, from Actor::updateActorDirection.
//
// The interpolation table turns "facing A, want B" into the next direction to
// face, so a v2 actor turning through 180 degrees passes through a side view
// instead of flipping. Indexed by target in the low two bits and current
// facing in the next two.
//
static int update_actor_direction(struct mm_actor *a)
{
	static const uint8_t interpolate[16] = {
		0, 2, 2, 3, 2, 1, 2, 3, 0, 1, 2, 1, 0, 1, 0, 3
	};
	int dir = remap_direction(a, a->target_facing);

	if (dir & 0x400)
		dir = mm_old_dir_to_new_dir(
		    interpolate[mm_new_dir_to_old_dir(dir & 0x3FF) |
		                (mm_new_dir_to_old_dir(a->facing) << 2)]);

	return dir;
}

//
// Advance one frame along the current leg, from Actor_v2::actorWalkStep.
//
// Bresenham with the accumulator carried in the actor: the axis with the
// longer span steps every frame and the other steps when its fraction rolls
// over. `step_threshold` is that span, so no division happens per frame.
//
static void actor_walk_step(struct mm_actor *a)
{
	a->walk_xfrac = (uint16_t) (a->walk_xfrac + a->walk_xadd);
	if ((int) a->walk_xfrac >= a->step_threshold) {
		if (a->x != a->walk_next_x)
			a->x = (int16_t) (a->x + a->walk_delta_x);
		a->walk_xfrac = (uint16_t) (a->walk_xfrac - a->step_threshold);
	}

	a->walk_yfrac = (uint16_t) (a->walk_yfrac + a->walk_yadd);
	if ((int) a->walk_yfrac >= a->step_threshold) {
		if (a->y != a->walk_next_y)
			a->y = (int16_t) (a->y + a->walk_delta_y);
		a->walk_yfrac = (uint16_t) (a->walk_yfrac - a->step_threshold);
	}

	if (a->x == a->walk_next_x && a->y == a->walk_next_y)
		a->moving |= MM_MF_IN_LEG;
}

//
// Set up a leg, from Actor_v3::calcMovementFactor (the v2 tail of it).
//
static void calc_movement_factor(struct mm_actor *a, int nx, int ny)
{
	int diff_x, diff_y, dxf, dyf;

	if (a->x == nx && a->y == ny) {
		a->moving |= MM_MF_IN_LEG;
		return;
	}

	diff_x = nx - a->x;
	diff_y = ny - a->y;

	a->step_threshold = (int16_t) (MM_ABS(diff_y) / MM_ACTOR_SPEED_Y >
	                               MM_ABS(diff_x) / MM_ACTOR_STEP_X
	                               ? MM_ABS(diff_y) / MM_ACTOR_SPEED_Y
	                               : MM_ABS(diff_x) / MM_ACTOR_STEP_X);

	dxf = MM_ACTOR_STEP_X;
	dyf = MM_ACTOR_SPEED_Y;
	if (diff_x < 0)
		dxf = -dxf;
	if (diff_y < 0)
		dyf = -dyf;

	a->walk_xfrac = a->walk_xadd = (uint16_t) (dxf ? diff_x / dxf : 0);
	a->walk_yfrac = a->walk_yadd = (uint16_t) (dyf ? diff_y / dyf : 0);
	a->walk_cur_x = a->x;
	a->walk_cur_y = a->y;
	a->walk_next_x = (int16_t) nx;
	a->walk_next_y = (int16_t) ny;
	a->walk_delta_x = (int16_t) dxf;
	a->walk_delta_y = (int16_t) dyf;
	a->walk_facing = (uint8_t) (diff_x >= 0 ? (diff_y >= 0 ? 1 : 0)
	                                        : (diff_y >= 0 ? 2 : 3));

	a->target_facing = (uint16_t) mm_old_dir_to_new_dir(
	    (MM_ABS(diff_y) * MM_FACING_XY_RATIO) > MM_ABS(diff_x)
	    ? 3 - (diff_y >= 0 ? 1 : 0)
	    : (diff_x >= 0 ? 1 : 0));

	a->moving &= (uint8_t) ~MM_MF_IN_LEG;
	if (a->facing != a->target_facing)
		a->moving |= MM_MF_TURN;

	if (a->anim != MM_ACTOR_WALK_FRAME || a->facing != a->target_facing) {
		// startWalkAnim(1, _facing): face the way we already face and
		// put the walk frames up. The turn, if any, plays out over the
		// following frames.
		mm_set_actor_direction(a, a->facing);
		start_anim_actor(a, MM_ACTOR_WALK_FRAME);
	}

	if (!(a->moving & MM_MF_TURN))
		actor_walk_step(a);
}

//
// Begin walking an actor toward a point, from Actor::startWalkActor.
//
// The destination is pulled onto walkable floor twice, exactly as the original
// does: once by the caller's coordinates being adjusted and once here. Scripts
// routinely send actors to an object's position, which is usually on the
// scenery the object is part of rather than on the floor.
//
void mm_start_walk_actor(struct mm_actor *a, int x, int y, int dir)
{
	int box;

	if (!a)
		return;

	// v<=6: an actor who is not in the room being displayed does not walk,
	// it is simply placed. Scripts rely on this to arrange rooms the
	// player has not reached yet.
	if (!mm_actor_in_current_room(a)) {
		a->x = (int16_t) x;
		a->y = (int16_t) y;
		if (dir != -1)
			a->facing = (uint16_t) dir;
		return;
	}

	box = mm_adjust_xy_to_be_in_box(&x, &y);
	if (a->x == x && a->y == y && (dir == -1 || a->facing == dir))
		return;

	a->walk_x = (int16_t) x;
	a->walk_y = (int16_t) y;
	a->dest_box = (uint8_t) (box < 0 ? MM_INVALID_BOX : box);
	a->dest_dir = (int16_t) dir;
	a->cur_box = a->walkbox;

	a->moving = (uint8_t) ((a->moving & ~MM_MF_LAST_LEG) |
	                       MM_MF_IN_LEG | MM_MF_NEW_LEG);
}

//
// One frame of walking, from Actor_v2::walkActor.
//
// MF_IN_LEG means "the current leg is finished", which reads backwards until
// you notice it is set by actorWalkStep on arrival. So the flag test below is
// "have we arrived at the intermediate point yet"; if we have, pick the next
// box on the route and start a new leg.
//
void mm_walk_actor(struct mm_actor *a)
{
	int next_x, next_y;

	if (a->moving & MM_MF_TURN) {
		int new_dir = update_actor_direction(a);

		if (a->target_facing == (uint16_t) new_dir)
			a->moving &= (uint8_t) ~MM_MF_TURN;
		mm_set_actor_direction(a, new_dir);
		return;
	}

	if (!(a->moving & MM_MF_NEW_LEG))
		return;

	if (!(a->moving & MM_MF_IN_LEG)) {
		actor_walk_step(a);
		return;
	}

	if (a->moving & MM_MF_LAST_LEG) {
		// turnToDirection for v<=6 is exactly "record the target and
		// stay in MF_TURN", and it does nothing at all for -1 -- which
		// leaves the previous target in place deliberately, so an
		// actor that arrived without being told where to face
		// finishes the turn it was already making.
		a->moving = MM_MF_TURN;
		start_anim_actor(a, MM_ACTOR_STAND_FRAME);
		if (a->dest_dir != -1)
			a->target_facing = (uint16_t) a->dest_dir;
		return;
	}

	a->walkbox = a->cur_box;

	if (a->walkbox == a->dest_box) {
		next_x = a->walk_x;
		next_y = a->walk_y;
		a->moving |= MM_MF_LAST_LEG;
	} else {
		int next_box = mm_get_next_box(a->walkbox, a->dest_box);
		int tmp_x = 0, tmp_y = 0;
		int flags;

		if (next_box < 0) {
			a->moving |= MM_MF_LAST_LEG;
			return;
		}

		// A locked box is a door the game has closed. Stopping here
		// rather than walking through it is the whole point of the
		// flag; destdir goes to -1 so the actor does not then turn to
		// face a room it never entered.
		flags = mm_get_box_flags(next_box);
		if (flags & MM_BOX_FLAG_LOCKED) {
			a->moving |= MM_MF_LAST_LEG;
			a->dest_dir = -1;
		}

		a->cur_box = (uint8_t) next_box;

		// Two projections, not one: the closest point on the box being
		// entered, then the closest point to *that* on the box being
		// left. The result is a point on the shared edge, which is
		// what keeps an actor from cutting a corner through a wall.
		mm_closest_pt_on_box(a->cur_box, a->x, a->y, &tmp_x, &tmp_y);
		mm_closest_pt_on_box(a->walkbox, tmp_x, tmp_y,
		                     &next_x, &next_y);
	}

	calc_movement_factor(a, next_x, next_y);
}

//
// ScummEngine::walkActors, plus the costume advance processActors does.
//
// Only actors in the room being displayed move: the others are wherever a
// script put them, and stepping them would drift them off their marks.
//
void mm_step_actors(void)
{
	int i;

	for (i = 1; i < MM_NUM_ACTORS; i++) {
		struct mm_actor *a = &mm.actors[i];

		if (!mm_actor_in_current_room(a))
			continue;

		mm_walk_actor(a);

		// _animSpeed is zero for v2, so the costume advances every
		// frame rather than every nth.
		if (a->costume)
			mm_costume_increase_anim(a);
	}
}

void mm_set_actor_costume(struct mm_actor *a, int costume)
{
	if (!a)
		return;
	a->costume = (uint8_t) costume;
}

void mm_set_actor_palette(struct mm_actor *a, int index, int value)
{
	if (!a || index < 0 || index >= 16)
		return;
	a->palette[index] = (uint8_t) value;
}

// ---------------------------------------------------------------------------
// Object state and ownership
//
// Both tables are indexed by global object number and are pure VM state --
// scripts read and write them constantly, and they are a large part of what
// the trace's state hash covers.
// ---------------------------------------------------------------------------

int mm_get_state(int object)
{
	if (object < 0 || object >= MM_NUM_GLOBAL_OBJECTS) {
		mm_debug("getState on out-of-range object %d", object);
		return 0;
	}
	return mm.object_state[object];
}

void mm_put_state(int object, int state)
{
	if (object < 0 || object >= MM_NUM_GLOBAL_OBJECTS) {
		mm_debug("putState on out-of-range object %d", object);
		return;
	}

	// The intrinsic bit is what decides whether an object is on screen, so a
	// change to it is a change to the picture. ScummVM has nothing like this
	// flag because it redraws every object over the background every frame;
	// here the images are patched into the tile tables and stay there, so the
	// sweep has to be told when it is worth running again. See
	// mm_draw_room_objects().
	if (((mm.object_state[object] ^ (uint8_t) state) &
	     MM_OBJ_STATE_INTRINSIC) != 0)
		mm.objects_dirty = 1;

	mm.object_state[object] = (uint8_t) state;
}

int mm_get_owner(int object)
{
	if (object < 0 || object >= MM_NUM_GLOBAL_OBJECTS) {
		mm_debug("getOwner on out-of-range object %d", object);
		return 0;
	}
	return mm.object_owner[object];
}

void mm_put_owner(int object, int owner)
{
	if (object < 0 || object >= MM_NUM_GLOBAL_OBJECTS) {
		mm_debug("putOwner on out-of-range object %d", object);
		return;
	}
	mm.object_owner[object] = (uint8_t) owner;
}

void mm_set_owner_of(int object, int owner)
{
	if (object < 1) {
		mm_debug("setOwnerOf on object %d", object);
		return;
	}

	// Owner 0 is nobody, and it is the only case that has to unpick
	// anything: the object leaves whoever was carrying it. Every other
	// owner is a handover, and the receiving side is just the byte.
	if (owner == 0)
		mm_clear_owner_of(object);

	mm_put_owner(object, owner);

	// ScummVM finishes with runInventoryScript(), which for v2 is the
	// inventory redraw alone. This engine paints the inventory from the
	// live list every frame, so there is nothing to schedule.
}

// ---------------------------------------------------------------------------
// Interface state
// ---------------------------------------------------------------------------

//
// Transcribed from ScummEngine_v2::setUserState(). The interface half is
// recorded but has no effect until the verb UI exists in M4; the freeze half
// is live now, because it changes which scripts run and would otherwise show
// up as a trace divergence.
//
void mm_set_user_state(uint8_t state)
{
	if (state & MM_USERSTATE_SET_IFACE) {
		// The NES build merges the interface bits rather than replacing
		// them wholesale, unlike every other platform.
		mm.user_state = (uint8_t) ((mm.user_state & ~MM_USERSTATE_IFACE_ALL) |
		                           (state & MM_USERSTATE_IFACE_ALL));
	}

	if (state & MM_USERSTATE_SET_FREEZE) {
		if (state & MM_USERSTATE_FREEZE_ON)
			mm_freeze_scripts(0);
		else
			mm_unfreeze_scripts();
	}

	if (state & MM_USERSTATE_SET_CURSOR) {
		mm.user_state = (uint8_t) ((mm.user_state & ~MM_USERSTATE_CURSOR_ON) |
		                           (state & MM_USERSTATE_CURSOR_ON));
		mm.user_put = (state & MM_USERSTATE_CURSOR_ON) ? 1 : 0;
	}
}
