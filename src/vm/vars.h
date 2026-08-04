//
// Copyright (C) 2026 Derek Quenneville
//
// This program is free software: you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation, either version 2 of the License, or (at your option)
// any later version. This program is distributed WITHOUT ANY WARRANTY.
//
//
// Well-known SCUMM variable numbers for version 2.
//
// Transcribed from ScummEngine_v2::setupScummVars() in engines/scumm/vars.cpp.
// These are fixed by the game's own scripts, so unlike most of ScummVM's
// per-version tables there is nothing to select at runtime -- they are
// constants.
//
// Variables 14, 15 and 16 are deliberately absent: v1 and later treat those
// three as indirect, where the variable's value names the variable actually
// being accessed. See mm_read_var().
//

#ifndef __MM_VARS_H__
#define __MM_VARS_H__

#define MM_VAR_EGO                  0
#define MM_VAR_CAMERA_POS_X         2
#define MM_VAR_HAVE_MSG             3
#define MM_VAR_ROOM                 4
#define MM_VAR_OVERRIDE             5
#define MM_VAR_MACHINE_SPEED        6
#define MM_VAR_CHARCOUNT            7
#define MM_VAR_ACTIVE_VERB          8
#define MM_VAR_ACTIVE_OBJECT1       9
#define MM_VAR_ACTIVE_OBJECT2      10
#define MM_VAR_NUM_ACTOR           11
#define MM_VAR_CURRENT_LIGHTS      12
#define MM_VAR_CURRENTDRIVE        13
#define MM_VAR_MUSIC_TIMER         17
#define MM_VAR_VERB_ALLOWED        18
#define MM_VAR_ACTOR_RANGE_MIN     19
#define MM_VAR_ACTOR_RANGE_MAX     20
#define MM_VAR_CURSORSTATE         21
#define MM_VAR_CAMERA_MIN_X        23
#define MM_VAR_CAMERA_MAX_X        24
#define MM_VAR_TIMER_NEXT          25
#define MM_VAR_SENTENCE_VERB       26
#define MM_VAR_SENTENCE_OBJECT1    27
#define MM_VAR_SENTENCE_OBJECT2    28
#define MM_VAR_SENTENCE_PREPOSITION 29
#define MM_VAR_VIRT_MOUSE_X        30
#define MM_VAR_VIRT_MOUSE_Y        31
#define MM_VAR_CLICK_AREA          32
#define MM_VAR_CLICK_VERB          33
#define MM_VAR_CLICK_OBJECT        35
#define MM_VAR_ROOM_RESOURCE       36
#define MM_VAR_LAST_SOUND          37
#define MM_VAR_BACKUP_VERB         38
#define MM_VAR_KEYPRESS            39
#define MM_VAR_CUTSCENEEXIT_KEY    40
#define MM_VAR_TALK_ACTOR          41

// Click areas, from ScummVM's enum ClickArea in verbs.h. VAR_CLICK_AREA tells
// the game's own verb script which part of the screen was hit, so these are not
// ours to choose -- they are an interface to code inside the game.
//
// Three of these five were wrong until the character-select screen forced a
// line-by-line comparison against upstream. Scene and sentence happened to be
// right, which is why the intro and the sentence line worked and hid it; a verb
// click was announcing itself as an inventory click, and an inventory click as
// a value the game has no case for at all.
enum {
	MM_CLICK_VERB      = 1,
	MM_CLICK_SCENE     = 2,
	MM_CLICK_INVENTORY = 3,
	MM_CLICK_KEY       = 4,
	MM_CLICK_SENTENCE  = 5
};

// Object state bits, from ScummVM's object.h.
enum {
	MM_OBJ_STATE_PICKUPABLE = 1,
	MM_OBJ_STATE_UNTOUCHABLE = 2,
	MM_OBJ_STATE_LOCKED = 4,
	MM_OBJ_STATE_INTRINSIC = 8
};

#endif
