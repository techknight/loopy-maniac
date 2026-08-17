//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Desktop harness entry point.
//
//   mmhost build/mmres.bin [--trace out.txt] [--limit N]
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "loopycam.h"
#include "lp_res.h"
#include "lp_save.h"
#include "mm.h"
#include "vm/vars.h"

void mm_halt(void)
{
	mm_host_trace_close();
	printf("halted after %llu opcodes\n",
	       (unsigned long long) mm_host_opcode_count());
	// abort() rather than exit() so a debugger stops here with the stack
	// still intact -- the whole point of running the engine on a PC.
	abort();
}

//
// Render every room to a PNG, for comparison against tools/dump_rooms.py.
//
// Deliberately does not go through mm_start_scene(): that runs entry code and
// script 5, and the point here is to exercise the decoder alone. Rooms are
// rendered at their full width rather than screen width so the images line up
// with the Python reference's geometry byte for byte.
//
static int dump_rooms(const char *dir)
{
    uint8_t *buf;
    int room, written = 0;

    // Widest room in the game is 60 tiles; allocate for the maximum.
    const int max_w = 64 * 8;

    buf = malloc((size_t) max_w * MM_ROOM_H);
    if (!buf)
        return 0;

    // Nothing has run the VM, so VAR_CURRENT_LIGHTS is zero and the renderer
    // would correctly use the lights-off palette. The Python reference renders
    // rooms as lit, so match it: this is about comparing tile decoding, not
    // which palette a script happened to select.
    mm_write_var(MM_VAR_CURRENT_LIGHTS, 2 /* LIGHTMODE_room_lights_on */);

    for (room = 1; room < MM_NUM_ROOMS; room++) {
        const uint8_t *ptr = LP_ResRoom(room);
        char path[512];
        int pitch, strip;

        if (!ptr)
            continue;

        mm.room_ptr = ptr;
        mm_gfx_room_changed(ptr);
        if (!mm_gfx.pat || !mm_gfx.width)
            continue;

        pitch = mm_gfx.width * 8;
        memset(buf, 0, (size_t) pitch * MM_ROOM_H);

        for (strip = 0; strip < mm_gfx.width; strip++)
            mm_gfx_draw_strip(buf + strip * MM_STRIP_W, pitch, strip,
                              0, MM_ROOM_H, NULL, 0, 0);

        mm_load_boxes(ptr);

        printf("  room %2d: %2d tiles, %2d boxes\n", room,

               mm_gfx.width, mm_get_num_boxes());

        

        snprintf(path, sizeof path, "%s/room-%02d.png", dir, room);
        if (mm_host_write_png(path, buf, pitch, MM_ROOM_H, pitch))
            written++;
    }

    free(buf);
    printf("rendered %d rooms to %s\n", written, dir);
    return written;
}

//
// Scripted clicks, so a headless run can get past a screen that waits for the
// player.
//
// The game's attract sequence ends at the character-select screen and stays
// there indefinitely, which makes "run for N frames and see if anything
// breaks" stop testing anything after that point. A handful of timed clicks is
// enough to push it into real gameplay, where the interesting scripts are.
//
#define MAX_CLICKS 16

struct host_click {
    long frame;
    int x, y;
    int primary;
};

static struct host_click clicks[MAX_CLICKS];
static int num_clicks;

static int add_click(const char *spec)
{
    struct host_click c;
    char kind = 'l';

    // frame,x,y[,l|r|m] -- m moves the cursor without clicking
    if (sscanf(spec, "%ld,%d,%d,%c", &c.frame, &c.x, &c.y, &kind) < 3)
        return 0;
    if (num_clicks >= MAX_CLICKS)
        return 0;

    c.primary = (kind == 'm') ? -1 : (kind != 'r');
    clicks[num_clicks++] = c;
    return 1;
}

//
// Publish the cursor every frame, not only when it is clicked.
//
// The game polls VAR_VIRT_MOUSE_X/Y continuously -- on the character-select
// screen, script 7 does nothing but call findObject on them in a loop, to
// highlight whichever kid the cursor is over. Writing them only at click time
// made the harness a poor model of the device, where lp_main.c updates them
// every frame, and hid the fact that a click has to be preceded by a hover.
//
static void run_clicks(long frame)
{
    int i;

    for (i = 0; i < num_clicks; i++) {
        if (clicks[i].frame != frame)
            continue;
        mm_set_cursor(clicks[i].x, clicks[i].y);
    }

    mm_update_virtual_mouse();

    for (i = 0; i < num_clicks; i++) {
        if (clicks[i].frame != frame || clicks[i].primary < 0)
            continue;
        {
            // Report what is under the cursor, so a scripted click can be
            // aimed at a real object rather than guessed at.
            int vx = (int) mm_read_var(MM_VAR_VIRT_MOUSE_X);
            int vy = (int) mm_read_var(MM_VAR_VIRT_MOUSE_Y);

            printf("  virt mouse %d,%d -> object %d, %d objects in room\n",
                   vx, vy, mm_find_object(vx * 8, vy * 2),
                   mm_num_objects_in_room());
        }
        {
            // The variables script 4's dispatch branches on, so a decode of
            // its bytecode can be checked against what it actually saw.
            static const int watch[] = { 21, 26, 27, 29, 32, 33, 34, 175 };
            unsigned k;

            printf("  vars:");
            for (k = 0; k < sizeof watch / sizeof watch[0]; k++)
                printf(" [%d]=%d", watch[k], (int) mm_read_var(watch[k]));
            printf("\n");
        }
        mm_handle_click(clicks[i].primary);
        printf("  after click: [26]=%d [27]=%d [32]=%d\n",
               (int) mm_read_var(26), (int) mm_read_var(27),
               (int) mm_read_var(32));
        printf("frame %ld: click %s at %d,%d (room %d, user_put %d, iface %02X, cursorstate %d)\n", frame,
               clicks[i].primary ? "primary" : "secondary",
               clicks[i].x, clicks[i].y, mm.current_room,
               mm.user_put, mm.user_state,
               (int) mm_read_var(MM_VAR_CURSORSTATE));
    }
}

//
// Save, perturb, load, compare -- M6's exit criterion, run under ASan.
//
// The comparison is the same state hash the opcode trace uses, so "the state
// came back" means the same thing here as it does when diffing against
// ScummVM: every variable, every object table entry, every actor. Perturbing
// between the save and the load matters more than it looks -- without it a
// load that restored nothing at all would still pass.
//
//
// mode 0: save, perturb, load, compare within one process.
// mode 1: save only, and print the hash -- the other half runs in a second
//         process, which is what proves the save survives losing all RAM.
// mode 2: load only, and print the hash.
//
static int save_round_trip(int mode)
{
    uint32_t before, after;
    unsigned raw, packed = 0;
    int i;
    // The state hash cannot cover renamed objects: the ScummVM side of the
    // opcode trace computes the same three hashes and knows nothing about
    // this table, so adding it there would report a divergence that is only
    // the instrumentation. Compared directly instead.
    uint16_t names_obj[MM_NUM_NEW_NAMES];
    uint32_t names_offs[MM_NUM_NEW_NAMES];

    raw = mm_save_measure(&packed);
    printf("state: %u bytes raw, %u compressed (%.1f%%), SRAM slot holds %u\n",
           raw, packed, raw ? 100.0 * packed / raw : 0.0,
           (unsigned) LP_SAVE_GAME_MAX);

    if (!raw) {
        printf("FAIL: state does not fit the staging buffer\n");
        return 0;
    }

    if (mode == 2) {
        if (!mm_load_game()) {
            printf("FAIL: load rejected\n");
            return 0;
        }
        printf("loaded at room %d, hash %08X\n", mm.current_room,
               (unsigned) mm_host_state_hash());
        return 1;
    }

    before = mm_host_state_hash();
    memcpy(names_obj, mm.new_name_obj, sizeof names_obj);
    memcpy(names_offs, mm.new_name_offs, sizeof names_offs);
    if (!mm_save_game()) {
        printf("FAIL: save rejected (compressed %u > %u available)\n",
               packed, (unsigned) LP_SAVE_GAME_MAX);
        return 0;
    }
    printf("saved at room %d, hash %08X\n", mm.current_room,
           (unsigned) before);

    // Scribble over everything the save is supposed to bring back.
    for (i = 0; i < MM_NUM_VARIABLES; i++)
        mm.vars[i] = 0x5A5A;
    memset(mm.object_state, 0xA5, sizeof mm.object_state);
    memset(mm.object_owner, 0xA5, sizeof mm.object_owner);
    memset(mm.object_room, 0xA5, sizeof mm.object_room);
    memset(mm.actors, 0, sizeof mm.actors);
    memset(mm.inventory, 0, sizeof mm.inventory);
    memset(mm.new_name_obj, 0, sizeof mm.new_name_obj);
    memset(mm.new_name_offs, 0, sizeof mm.new_name_offs);
    printf("perturbed, hash now %08X\n", (unsigned) mm_host_state_hash());

    if (!mm_load_game()) {
        printf("FAIL: load rejected\n");
        return 0;
    }

    after = mm_host_state_hash();
    printf("loaded at room %d, hash %08X\n", mm.current_room,
           (unsigned) after);

    if (before != after) {
        printf("FAIL: state hash differs (%08X -> %08X)\n",
               (unsigned) before, (unsigned) after);
        return 0;
    }

    if (memcmp(names_obj, mm.new_name_obj, sizeof names_obj) ||
        memcmp(names_offs, mm.new_name_offs, sizeof names_offs)) {
        printf("FAIL: renamed objects did not come back\n");
        return 0;
    }

    //
    // And the quicksave slot, which is only worth having if it is genuinely a
    // separate one. Saving the regular slot, quicksaving a *different* state,
    // and then restoring each in turn is the whole claim: if the two ever
    // shared storage this is where it would show, because the second restore
    // would bring back the first state.
    //
    {
        uint32_t quick;

        mm.vars[100] = 0x1234;             /* a state that is not `before` */
        quick = mm_host_state_hash();
        if (!mm_quick_save()) {
            printf("FAIL: quicksave rejected\n");
            return 0;
        }
        printf("quicksaved, hash %08X\n", (unsigned) quick);

        for (i = 0; i < MM_NUM_VARIABLES; i++)
            mm.vars[i] = 0x3C3C;
        memset(mm.object_state, 0xC3, sizeof mm.object_state);

        if (!mm_load_game()) {
            printf("FAIL: load rejected after quicksave\n");
            return 0;
        }
        if (mm_host_state_hash() != before) {
            printf("FAIL: the quicksave overwrote the regular slot\n");
            return 0;
        }

        if (!mm_quick_load()) {
            printf("FAIL: quickload rejected\n");
            return 0;
        }
        if (mm_host_state_hash() != quick) {
            printf("FAIL: quickload did not bring back the quicksave\n");
            return 0;
        }
        printf("PASS: the two slots are independent\n");
    }

    printf("PASS: save/load round trip is exact\n");
    return 1;
}

static void usage(void)
{
	fprintf(stderr,
	        "usage: mmhost <mmres.bin> [--trace <file>] [--limit <n>]\n");
	exit(2);
}

int main(int argc, char **argv)
{
	const char *archive = NULL;
	const char *trace = NULL;
	int frames = 0;
	const char *dumprooms = NULL;
	const char *screenshot = NULL;
	int testactor = 0;
	int playmusic = 0;
	int savetest = 0;
	int dumpscript = 0;
	int dumproom = -1;
	int dumpobjects = 0;
	const char *midilog = NULL;
	const char *replay = NULL;
	const char *golden = NULL;
	const char *emitsteps = NULL;
	int replay_ok = 1;
	int i;

	// mm_halt() ends in abort(), which discards buffered output -- and the
	// last thing printed before a halt is invariably the thing you needed
	// to read.
	setvbuf(stdout, NULL, _IONBF, 0);

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--trace") && i + 1 < argc) {
			trace = argv[++i];
		} else if (!strcmp(argv[i], "--limit") && i + 1 < argc) {
			mm_host_opcode_limit = strtoull(argv[++i], NULL, 0);
		} else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
			frames = (int) strtol(argv[++i], NULL, 0);
		} else if (!strcmp(argv[i], "--dumprooms") && i + 1 < argc) {
			dumprooms = argv[++i];
		} else if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) {
			screenshot = argv[++i];
		} else if (!strcmp(argv[i], "--click") && i + 1 < argc) {
			if (!add_click(argv[++i]))
				usage();
		} else if (!strcmp(argv[i], "--playmusic") && i + 1 < argc) {
			playmusic = (int) strtol(argv[++i], NULL, 0);
		} else if (!strcmp(argv[i], "--midilog") && i + 1 < argc) {
			midilog = argv[++i];
		} else if (!strcmp(argv[i], "--dumpscript") && i + 1 < argc) {
			dumpscript = (int) strtol(argv[++i], NULL, 0);
		} else if (!strcmp(argv[i], "--dumproom") && i + 1 < argc) {
			dumproom = (int) strtol(argv[++i], NULL, 0);
		} else if (!strcmp(argv[i], "--sram") && i + 1 < argc) {
			mm_host_set_sram_path(argv[++i]);
		} else if (!strcmp(argv[i], "--replay") && i + 1 < argc) {
			replay = argv[++i];
		} else if (!strcmp(argv[i], "--golden") && i + 1 < argc) {
			golden = argv[++i];
		} else if (!strcmp(argv[i], "--emit-steps") && i + 1 < argc) {
			emitsteps = argv[++i];
		} else if (!strcmp(argv[i], "--objects")) {
			dumpobjects = 1;
		} else if (!strcmp(argv[i], "--savetest")) {
			savetest = 1;
		} else if (!strcmp(argv[i], "--saveonly")) {
			savetest = 2;
		} else if (!strcmp(argv[i], "--loadonly")) {
			savetest = 3;
		} else if (!strcmp(argv[i], "--testactor")) {
			testactor = 1;
		} else if (argv[i][0] == '-') {
			usage();
		} else if (!archive) {
			archive = argv[i];
		} else {
			usage();
		}
	}

	// Compiling a replay for the cartridge to carry needs the parser and
	// nothing else -- no archive, no engine, no frames run. See
	// mm_replay_emit_c().
	if (emitsteps) {
		if (!replay) {
			fprintf(stderr, "--emit-steps needs --replay\n");
			return 1;
		}
		if (!mm_replay_load(replay))
			return 1;
		return mm_replay_emit_c(emitsteps) ? 0 : 1;
	}

	if (!archive)
		usage();

	if (!mm_host_load_archive(archive))
		return 1;

	if (!LP_ResInit()) {
		fprintf(stderr, "archive rejected: %s\n", LP_ResError());
		return 1;
	}

	printf("archive OK: %u bytes, globdata 0x%04X, base tiles %d\n",
	       (unsigned) LP_ResSize(), (unsigned) LP_ResGlobalDataSize(),
	       LP_ResBaseTiles());

	if (dumpscript) {
		// Hex on stdout, for tools/disasm.py. The resource layout is
		// lp_res.c's business, so going through it rather than parsing
		// the archive again in Python keeps one implementation of it.
		const uint8_t *p = LP_ResScript(dumpscript);
		int n;

		if (!p)
			return 1;
		// Whole resource including its little-endian length prefix, so
		// the listing's offsets are the same numbers the opcode trace
		// prints.
		n = p[0] | (p[1] << 8);
		for (i = 0; i < n; i++)
			printf("%02x", p[i]);
		printf("\n");
		return 0;
	}

	if (dumproom >= 0) {
		// The same hex dump for a room resource. Object code and local
		// scripts are offsets into this block, and those are the
		// numbers the opcode trace prints for them -- so a listing of
		// this is directly comparable with a trace line, which a
		// listing of an extracted object block would not be.
		const uint8_t *p = LP_ResRoom(dumproom);
		int n;

		if (!p)
			return 1;
		n = p[0] | (p[1] << 8);
		for (i = 0; i < n; i++)
			printf("%02x", p[i]);
		printf("\n");
		return 0;
	}

	if (dumprooms) {
		// Renderer check only -- no VM, no scripts.
		return dump_rooms(dumprooms) ? 0 : 1;
	}

	if (trace)
		mm_host_trace_open(trace);

	extern int mm_watch_var;
	if (getenv("MM_WATCH_VAR"))
		mm_watch_var = atoi(getenv("MM_WATCH_VAR"));
	if (getenv("MM_TRACE_ACTOR"))
		mm_host_trace_actor = atoi(getenv("MM_TRACE_ACTOR"));

	mm_vm_init();
	mm_init_global_data();
	mm_init_actors();
	if (midilog)
		mm_host_midi_log_open(midilog);
	mm_sound_init();

	// The boot script. Everything else the game does follows from it, so
	// this single call is the whole of M1's exit criterion: run it and see
	// how far the interpreter gets before it meets an opcode it does not
	// know, or diverges from ScummVM.
	if (playmusic) {
		// Drive the music driver directly, without the game deciding
		// when. The intro plays only effects, so this is the way to see
		// the note translation working on real track data.
		int f;

		mm_sound_start(playmusic);
		for (f = 0; f < frames; f++) {
			mm_host_midi_frame();
			mm_sound_frame();
		}
		mm_host_midi_log_close();
		return 0;
	}

	printf("running boot script...\n");
	mm_run_script(1, 0, 0, NULL);

	printf("boot script returned after %llu opcodes\n",
	       (unsigned long long) mm_host_opcode_count());

	// Then step frames. Almost every beat of the intro is an o2_delay, so
	// without a frame loop the game simply sits still after boot.
	if (replay && !mm_replay_load(replay))
		return 1;

	// Which band the camera mode draws. The desktop has no controller
	// port, so the device is an environment knob in the hp_print.c style;
	// unset means the pad band, and a screenshot run sets it to see the
	// mouse one.
	mm_loopycam_set_mouse(getenv("MM_INPUT_MOUSE") != NULL);

	printf("stepping %d frames...\n", frames);
	for (i = 0; i < frames; i++) {
		mm_host_midi_frame();
		// The cartridge's cadence, which is the NES's own: 60 jiffies a
		// second over 15 steps is 4 a step, dealt here too so the same
		// replay meets the same timed world on both platforms -- under
		// the old 1-a-step timebase the desktop ran game time four
		// times slow and no route ever met Weird Ed's hunger patrol.
		mm_set_frame_jiffies(4);
		mm_step_frame();

		// The cartridge composes every frame, which consumes the object
		// draw queue as it fills. Headless runs skipped that, so the
		// queue sat collecting entries until a pickup's clear threw
		// them away -- and the one screenshot at exit drew whatever
		// happened to survive. Consuming per frame keeps the composed
		// tables exactly as the hardware would have them, for free: the
		// queue is almost always empty.
		mm_update_room_objects();
		run_clicks(i);

		if (mm_replay_active()) {
			// The replay drives the cursor, so the virtual mouse
			// has to be republished after it moves -- the game
			// hit-tests from this, not from the cursor directly.
			mm_replay_frame(i);
			mm_update_virtual_mouse();
			if (mm_replay_finished())
				break;
		}

		// The camera mode's render half. The cartridge captures from
		// the frame it composes anyway; a headless run composes
		// nothing, so an armed print would wait forever without this
		// stand-in. One extra compose per frame, and only while the
		// mode is active in a replay.
		if (mm_loopycam_active()) {
			static uint8_t camfb[MM_SCREEN_W * MM_SCREEN_H];

			memset(camfb, MM_SLOT_NES_BASE + MM_NES_BLACK,
			       sizeof camfb);
			mm_draw_screen(camfb, MM_SCREEN_W);
			mm_loopycam_after_compose(camfb, MM_SCREEN_W);
		}
	}

	//
	// Sprite-path check.
	//
	// The intro's establishing shot has no actors in it, so the costume
	// renderer would otherwise go untested until much later. This stages a
	// scene the game does reach -- the kids on the mansion porch -- by
	// placing actors directly rather than waiting for a script to do it.
	//
	if (testactor) {
		const uint8_t *room = LP_ResRoom(1);   // mansion exterior
		int n;

		if (room) {
			mm.room_ptr = room;
			mm.current_room = 1;
			mm_write_var(MM_VAR_ROOM, 1);
			mm_gfx_room_changed(room);
			mm_load_costume_set(0);

			// This bypasses mm_start_scene, so the room-change
			// housekeeping it normally does has to happen here --
			// including the wipe, which is skipped rather than run:
			// this is one staged frame, not an entrance.
			mm.objects_dirty = 1;
			mm.room_reveal = MM_NUM_STRIPS;

			for (n = 0; n < 3; n++) {
				struct mm_actor *a = &mm.actors[1 + n];

				a->room = 1;
				a->visible = 1;
				a->x = (int16_t) (12 + n * 8);
				a->y = 40;
				a->elevation = 0;
				a->facing = 180;
				mm_costume_decode_data(a, 0);
			}
			printf("staged 3 actors in room 1\n");
		}
	}

	if (screenshot) {
		// One full 256x240 frame, exactly what the Loopy would present:
		// background, actors composited against the z-plane, message
		// line. Rendering here rather than per-frame keeps the VM
		// timing identical to a headless run.
		static uint8_t fb[MM_SCREEN_W * MM_SCREEN_H];

		memset(fb, MM_SLOT_NES_BASE + MM_NES_BLACK, sizeof fb);
		mm_draw_screen(fb, MM_SCREEN_W);
		// The reticle is drawn over the compose, exactly as the
		// cartridge's render loop layers it.
		mm_loopycam_draw_overlay(fb, MM_SCREEN_W);

		{
			int a;

			printf("sentence: \"%s\" (verb %d, obj1 %d, prep %d, "
			       "obj2 %d)\n", mm.sentence_text,
			       (int) mm_read_var(MM_VAR_SENTENCE_VERB),
			       (int) mm_read_var(MM_VAR_SENTENCE_OBJECT1),
			       (int) mm_read_var(MM_VAR_SENTENCE_PREPOSITION),
			       (int) mm_read_var(MM_VAR_SENTENCE_OBJECT2));
			printf("room %d, camera %d, lights %d, "
			       "user_state %02X, user_put %d\n",
			       mm.current_room, mm_camera_x(),
			       (int) mm_read_var(MM_VAR_CURRENT_LIGHTS),
			       mm.user_state, mm.user_put);

			// The verb table is script-built, so "why is the
			// interface blank" is always one of two questions:
			// the state bits, above, or the table, here.
			for (a = 1; a < mm_verb_count(); a++) {
				int vx, vy;

				if (!mm_verb_id(a))
					continue;
				mm_verb_position(a, &vx, &vy);
				printf("  verb %2d id %2d at %3d,%-3d %s "
				       "\"%s\"\n", a, mm_verb_id(a), vx, vy,
				       mm_verb_active(a) ? "on " : "off",
				       mm_verb_name(a));
			}
			for (a = 0; a < MM_NUM_ACTORS; a++) {
				struct mm_actor *ac = &mm.actors[a];

				if (ac->room || ac->costume)
					printf("  actor %2d room %2d costume %2d "
					       "pos %d,%d vis %d curpos %04X\n",
					       a, ac->room, ac->costume, ac->x,
					       ac->y, ac->visible, ac->cost_curpos);
			}
		}

		if (mm_host_write_png(screenshot, fb, MM_SCREEN_W, MM_SCREEN_H,
		                      MM_SCREEN_W))
			printf("wrote %s (room %d)\n", screenshot,
			       mm.current_room);
	}

	if (dumpobjects) {
		int n = mm_num_objects_in_room();
		int k;

		printf("room %d object table (%d entries):\n", mm.current_room, n);
		for (k = 1; k <= n; k++) {
			const struct mm_object *o = mm_object_at(k);
			const uint8_t *name;

			if (!o)
				continue;
			// The name is what makes this table usable for
			// writing a replay: "obj 278" says nothing, "sign"
			// says where to point the cursor.
			name = mm_object_or_actor_name(o->obj_nr);
			// walk_x/walk_y is where an actor stands to use the
			// object, and it is what a "go to" aims at -- not the
			// object's own position, which is usually on scenery.
			printf("  [%2d] obj %3d at %3d,%3d %2dx%-2d  "
			       "walk %d,%d dir %d  state %2d owner %2d  "
			       "\"%s\"\n",
			       k, o->obj_nr, o->x_pos, o->y_pos, o->width,
			       o->height, o->walk_x, o->walk_y, o->actordir,
			       mm_get_state(o->obj_nr),
			       mm_get_owner(o->obj_nr),
			       name ? (const char *) name : "");
			{
				// Which verbs the object answers to. 255 is
				// the catch-all entry.
				int e, verb, offset;

				printf("       verbs:");
				for (e = 0; mm_object_verb_entry(o->obj_nr, e,
				                                 &verb, &offset); e++)
					printf(" %d@%02X", verb, offset);
				// An object with a parent is only hit-testable
				// while the parent's state matches -- that is
				// how the game hides what is inside a closed
				// cabinet. Without this, "the verb table lists
				// Get and Get says I can't pick that up" has no
				// visible explanation.
				if (o->parent) {
					const struct mm_object *p =
					    mm_object_at(o->parent);

					printf("  in obj %d (state %d)",
					       p ? p->obj_nr : 0, o->parentstate);
				}
				printf("\n");
			}
		}

		// The boxes matter as much as the objects when aiming a
		// scripted click: a walk target outside every box gets pulled
		// onto the nearest one, so a coordinate that looks right can
		// send the actor somewhere else entirely.
		printf("room %d walkboxes (%d):\n", mm.current_room,
		       mm_get_num_boxes());
		for (k = 0; k < mm_get_num_boxes(); k++) {
			struct mm_box_coords c;

			if (!mm_get_box_coords(k, &c))
				continue;
			printf("  box %2d  x %3d-%-3d / %3d-%-3d  y %3d-%-3d  "
			       "flags %02X\n", k, c.ulx, c.urx, c.llx, c.lrx,
			       c.uy, c.ly, mm_get_box_flags(k));
		}
	}

	if (mm_replay_active())
		replay_ok = mm_replay_report(golden);

	if (savetest && !save_round_trip(savetest - 1)) {
		mm_host_midi_log_close();
		mm_host_trace_close();
		return 1;
	}

	mm_host_midi_log_close();
	mm_host_trace_close();
	return replay_ok ? 0 : 1;
}
