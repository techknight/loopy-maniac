#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
"""Disassemble SCUMM v2 bytecode out of build/mmres.bin.

    tools/disasm.py 7                 global script 7
    tools/disasm.py 7 0x30 0x60       from offset 0x30, at most 0x60 bytes
    tools/disasm.py --room 3          room 3: objects, entry/exit code, scripts
    tools/disasm.py --room 3 0x0815   room 3's resource from one offset
    tools/disasm.py --object 452      every verb script of object 452
    tools/disasm.py --map             every exit from every room, and its verb
    tools/disasm.py --grep "VAR[85] ="   every instruction matching, game-wide

The opcode trace says *which* instruction diverged; this says what that
instruction actually is. Written when the character-select screen turned out to
hinge on what script 7 compares findObject's result against -- a question the
trace cannot answer, because it records opcodes and not operands.

Object scripts are the reason for --room and --object. A room object's code
block is an offset *into the room resource*, and that is the number the trace
prints: "script 452 @ 0x0815" is offset 0x0815 of room 3, not of anything
belonging to object 452 alone. So the room is dumped whole and listed at the
offsets the trace already gave you.

Argument decoding follows the v2 rules: bits 0x80/0x40/0x20 of the opcode say
whether each of the first three operands is a variable index or an immediate.
The operand shapes are transcribed from the handlers in src/vm/, which are
themselves transcribed from ScummVM -- and an opcode whose shape is not known
stops the listing rather than guessing, so a wrong length shows up as a gap
instead of silently desynchronising everything after it.

Every offset here is the one the trace prints, which is one past the opcode
byte: the interpreter fetches the opcode before it records where it was. That
is off by one from a hex dump and exactly right for the job -- an address in
this listing can be pasted into a trace search, and a jump target names a line
that is actually in the listing.
"""

import struct
import subprocess
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from opcodes_v2 import OPCODES  # noqa: E402

ARCHIVE = "build/mmres.bin"
MMHOST = "./mmhost"

# Room header, from src/object.c. Kept in the same terms as the C so the two
# can be read side by side.
ROOM_NUM_OBJECTS = 0x14
ROOM_EXCD_OFFS = 0x18
ROOM_ENCD_OFFS = 0x1A
ROOM_OBJECT_TABLE = 28
OBCD_HEADER_BIAS = 2
OBCD_NAME_OFFSET = 14
OBCD_VERB_TABLE = 15

NUM_ROOMS = 55
NUM_GLOBAL_SCRIPTS = 200

# ---------------------------------------------------------------------------
# Operand shapes
#
# One entry per handler, in the order the handler fetches. The tokens:
#
#   R    result variable       (one byte, a variable index)
#   RI   indirect result       (one byte, indexes a variable holding the index)
#   V    variable index        (one byte)
#   b    literal byte
#   w    literal word, little-endian
#   B1/B2/B3   var-or-direct byte, gated by opcode bit 0x80/0x40/0x20
#   W1/W2/W3   var-or-direct word, same gating
#   j    relative jump, two signed bytes
#   s    inline message (v1/v2 encoding, control codes 4-7 take an argument)
#   z    inline NUL-terminated name
#
# Anything whose length depends on what it read has a function instead.
# ---------------------------------------------------------------------------

SHAPES = {
    # Assignment and arithmetic
    "o5_move": "R W1",
    "o2_assignVarByte": "R b",
    "o2_assignVarWordIndirect": "RI W1",
    "o2_add": "R W1",
    "o2_subtract": "R W1",
    "o2_addIndirect": "RI W1",
    "o2_subIndirect": "RI W1",
    "o5_increment": "R",
    "o5_decrement": "R",

    # Comparisons. All of them read a variable index, a value and a jump.
    "o2_isGreater": "V W1 j",
    "o2_isGreaterEqual": "V W1 j",
    "o2_isLess": "V W1 j",
    "o2_isLessEqual": "V W1 j",
    "o5_isEqual": "V W1 j",
    "o5_isNotEqual": "V W1 j",
    "o5_equalZero": "V j",
    "o5_notEqualZero": "V j",
    "o5_jumpRelative": "j",

    # Bit variables pack their index into a literal word.
    "o2_setBitVar": "w B1 B2",
    "o2_getBitVar": "R w B1",

    # Flow
    "o5_breakHere": "",
    "o5_stopObjectCode": "",
    "o2_dummy": "",
    "o5_isScriptRunning": "R B1",
    "o2_startScript": "B1",
    "o2_stopScript": "B1",
    "o2_chainScript": "B1",
    "o2_waitForMessage": "",
    "o2_waitForActor": "B1",
    "o2_waitForSentence": "",
    "o2_cutscene": "",
    "o2_endCutscene": "",
    "o2_restart": "",
    "o5_delayVariable": "V",
    "o2_stopSentence": "",

    # Actors
    "o2_putActor": "B1 B2 B3",
    "o2_walkActorTo": "B1 B2 B3",
    "o2_putActorInRoom": "B1 B2",
    "o2_putActorAtObject": "B1 W2",
    "o2_getActorElevation": "R B1",
    "o2_setActorElevation": "B1 B2",
    "o5_getActorRoom": "R B1",
    "o5_getActorCostume": "R B1",
    "o5_getActorMoving": "R B1",
    "o2_getActorX": "R B1",
    "o2_getActorY": "R B1",
    "o5_getActorFacing": "R B1",
    "o2_getActorWalkBox": "R B1",
    "o5_animateActor": "B1 B2",
    "o5_faceActor": "B1 W2",
    "o5_actorFollowCamera": "B1",
    "o5_walkActorToActor": "B1 B2 b",
    "o2_walkActorToObject": "B1 W2",
    "o2_actorFromPos": "R B1 B2",
    "o5_getDist": "R W1 W2",
    "o5_getClosestObjActor": "R W1",
    "o2_switchCostumeSet": "b",

    # Objects
    "o5_getObjectOwner": "R W1",
    "o2_setOwnerOf": "W1 B2",
    "o2_pickupObject": "W1",
    "o2_drawObject": "W1 B2 B3",
    "o2_findObject": "R B1 B2",
    "o2_getObjPreposition": "R W1",
    "o2_setObjPreposition": "W1 b",
    "o2_ifClassOfIs": "W1 B2 j",
    # ScummVM reads the new name out of the instruction stream and steps the
    # script pointer past it. Ours records it as a no-op, but the bytes are
    # still there and still have to be counted.
    "o5_setObjectName": "W1 z",

    # Object state. All sixteen name their object the same way -- v2's
    # getActiveObject() is a var-or-direct word, not the sentence's object,
    # which is easy to assume from the name and wrong by two bytes.
    "o2_setStateIntrinsicOn": "W1",
    "o2_setStateIntrinsicOff": "W1",
    "o2_setStateLocked": "W1",
    "o2_setStateUnlocked": "W1",
    "o2_setStateUntouchable": "W1",
    "o2_setStateTouchable": "W1",
    "o2_setStatePickupable": "W1",
    "o2_setStateUnpickupable": "W1",
    "o2_ifStateIntrinsicOn": "W1 j",
    "o2_ifStateIntrinsicOff": "W1 j",
    "o2_ifStateLocked": "W1 j",
    "o2_ifStateUnlocked": "W1 j",
    "o2_ifStateUntouchable": "W1 j",
    "o2_ifStateTouchable": "W1 j",
    "o2_ifStatePickupable": "W1 j",
    "o2_ifStateUnpickupable": "W1 j",

    # Rooms and camera
    "o5_loadRoom": "B1",
    "o2_panCameraTo": "B1",
    "o2_setCameraAt": "B1",
    "o2_lights": "B1 b b",
    "o2_resourceRoutines": "B1 b",
    "o3_setBoxFlags": "B1 b",
    "o2_cursorCommand": "W1",
    "o2_drawSentence": "",

    # Sound
    "o5_startMusic": "B1",
    "o5_stopMusic": "",
    "o5_startSound": "B1",
    "o5_stopSound": "B1",
    "o5_isSoundRunning": "R B1",

    # Text
    "o5_print": "B1 s",
    "o5_printEgo": "s",

    # Misc
    "o5_getRandomNr": "R B1",
    "o4_saveLoadGame": "R B1",
    "o2_beginOverride": "b w",
}

# Sub-opcode names, for the handlers with their own little tables.
ACTOR_OPS = {1: "sound", 2: "palette", 3: "name", 4: "costume", 5: "talkcolor"}
ROOM_OPS = {1: "camera limits", 2: "room colour"}
SENTENCE_OPS = {0: "queue", 1: "run", 2: "show"}


class Stream:
    """The instruction stream, with the opcode's argument bits in hand."""

    def __init__(self, code, pos):
        self.code = code
        self.i = pos
        self.opcode = 0

    def byte(self):
        v = self.code[self.i]
        self.i += 1
        return v

    def word(self):
        v = struct.unpack_from("<H", self.code, self.i)[0]
        self.i += 2
        return v

    def sword(self):
        v = struct.unpack_from("<h", self.code, self.i)[0]
        self.i += 2
        return v

    def vod(self, mask, word):
        if self.opcode & mask:
            return "VAR[%d]" % self.byte()
        return str(self.sword() if word else self.byte())

    def message(self):
        """One v1/v2 message, as decode_parse_string() consumes it."""
        out = []
        while True:
            c = self.byte()
            if c == 0:
                break
            space = c & 0x80
            c &= 0x7F
            if c < 8:
                arg = self.byte() if c > 3 else None
                out.append("{%d}" % c if arg is None else "{%d:%d}" % (c, arg))
            elif 32 <= c < 127:
                out.append(chr(c))
            else:
                out.append("\\x%02x" % c)
            if space:
                out.append(" ")
        return '"%s"' % "".join(out)

    def name(self):
        """A NUL-terminated inline name."""
        out = []
        while True:
            c = self.byte()
            if c == 0:
                break
            out.append(chr(c) if 32 <= c < 127 else "\\x%02x" % c)
        return '"%s"' % "".join(out)


def shape_operands(st, shape):
    args = []
    for tok in shape.split():
        if tok == "R":
            args.append("VAR[%d] =" % st.byte())
        elif tok == "RI":
            args.append("VAR[VAR[%d]] =" % st.byte())
        elif tok == "V":
            args.append("VAR[%d]" % st.byte())
        elif tok == "b":
            args.append(str(st.byte()))
        elif tok == "w":
            args.append(str(st.word()))
        elif tok[0] in "BW":
            mask = {"1": 0x80, "2": 0x40, "3": 0x20}[tok[1]]
            args.append(st.vod(mask, tok[0] == "W"))
        elif tok == "j":
            rel = st.sword()
            args.append("-> %04X" % (st.i + rel + 1))
        elif tok == "s":
            args.append(st.message())
        elif tok == "z":
            args.append(st.name())
        else:
            raise KeyError(tok)
    return args


# ---------------------------------------------------------------------------
# The handlers whose length depends on what they read
# ---------------------------------------------------------------------------

def op_actorOps(st):
    args = [st.vod(0x80, False), st.vod(0x40, False)]
    sub = st.byte()
    args.append("%s(%d)" % (ACTOR_OPS.get(sub, "?"), sub))
    if sub == 3:
        args.append(st.name())
    return args


def op_verbOps(st):
    verb = st.byte()
    if verb == 0:
        return ["delete", "slot", st.vod(0x80, False)]
    if verb == 0xFF:
        return ["mode", "verb %d" % st.byte(), "state %d" % st.byte()]
    x = st.byte()
    y = st.byte()
    slot = st.vod(0x80, False)
    prep = st.byte()
    return ["new verb %d" % verb, "slot", slot, "at %d,%d" % (x * 8, y * 8),
            "prep %d" % prep, st.name()]


def op_roomOps(st):
    args = [st.vod(0x80, False), st.vod(0x40, False)]
    sub = st.byte()
    args.append("%s(%d)" % (ROOM_OPS.get(sub & 0x1F, "?"), sub & 0x1F))
    return args


def op_doSentence(st):
    verb = st.vod(0x80, False)
    # 0xFC and 0xFB stop reading here: they clear the queue rather than
    # describing a sentence, and no operands follow.
    if verb in ("252", "251"):
        return ["clear" if verb == "252" else "reset"]
    args = [verb, st.vod(0x40, True), st.vod(0x20, True)]
    sub = st.byte()
    args.append("%s(%d)" % (SENTENCE_OPS.get(sub, "?"), sub))
    return args


def op_setVarRange(st):
    # One "VAR[n] = v" per variable, rather than the range the opcode actually
    # encodes, because the range form is invisible to the search this whole
    # project finds things with: "VAR[59..62] =" does not contain "VAR[59]", so
    # neither --grep nor a plain grep over build/dis can answer "who writes
    # this variable" for any of the four keypad codes. That cost a written-down
    # fact. The dungeon's inner door was recorded here as opening on 0000
    # because nothing in the game ever sets its combination -- and script 102
    # sets it, to one of four numbers, every time Dr Fred plays a repaired
    # arcade machine. The search said one hit and it was the read; the write
    # was three characters outside the needle.
    #
    # Every range in this game is exactly four wide -- the telephone, the wall
    # safe, the laboratory door and the police radio -- so this costs no
    # legibility. A wider one would wrap, which is the cheaper failure.
    first = st.byte()
    count = st.byte()
    values = []
    for _ in range(count):
        values.append(st.sword() if st.opcode & 0x80 else st.byte())
    return ["   ".join("VAR[%d] = %s" % (first + i, v)
                       for i, v in enumerate(values))]


def op_pseudoRoom(st):
    val = st.byte()
    out = []
    while True:
        j = st.byte()
        if j == 0:
            break
        out.append(str(j))
    return ["%d ->" % val, " ".join(out)]


def op_delay(st):
    d = st.byte() | (st.byte() << 8) | (st.byte() << 16)
    return ["%d jiffies" % (0xFFFFFF - d)]


def op_loadRoomWithEgo(st):
    obj = st.vod(0x80, True)
    room = st.vod(0x40, False)
    x = st.byte()
    y = st.byte()
    x = x - 256 if x > 127 else x
    y = y - 256 if y > 127 else y
    return [obj, "room", room, "walk %d,%d" % (x, y)]


SPECIAL = {
    "o2_actorOps": op_actorOps,
    "o2_verbOps": op_verbOps,
    "o2_roomOps": op_roomOps,
    "o2_doSentence": op_doSentence,
    "o5_setVarRange": op_setVarRange,
    "o5_pseudoRoom": op_pseudoRoom,
    "o2_delay": op_delay,
    "o2_loadRoomWithEgo": op_loadRoomWithEgo,
}


def walk(code, start, limit=None):
    """Yield (offset, opcode, name, args) until the code stops.

    `start` is a trace offset, so the opcode byte is one earlier. An args of
    None means the shape is unknown or the code ran off the end -- both stop
    the walk, because guessing a length silently desynchronises everything
    after it.
    """
    st = Stream(code, start - 1)
    end = len(code) if limit is None else min(len(code), start - 1 + limit)

    targets = set()        # branch destinations this listing has been given
    seen = set()           # instruction offsets already decoded

    while True:
        while st.i < end:
            off = st.i + 1
            if off in seen:
                break      # fell into code the listing already has
            seen.add(off)
            st.opcode = st.byte()
            name = OPCODES.get(st.opcode, "?")

            try:
                if name in SPECIAL:
                    args = SPECIAL[name](st)
                elif name in SHAPES:
                    args = shape_operands(st, SHAPES[name])
                else:
                    yield off, st.opcode, name, None
                    return
            except (IndexError, struct.error):
                yield off, st.opcode, name, None
                return

            yield off, st.opcode, name, args

            # Only the "j" shape renders a destination, and it renders it as
            # the whole argument, so this cannot pick up an address out of
            # anything that merely contains an arrow.
            for a in args:
                if a.startswith("-> "):
                    try:
                        targets.add(int(a[3:], 16))
                    except ValueError:
                        pass

            # Two ways for a script to end, and a listing that runs *straight*
            # past either decodes the text that follows as instructions.
            # `stopScript 0` is the second one: nought means the running
            # script, so it stops this one, and script 59 ends that way rather
            # than with stopObjectCode.
            if name == "o5_stopObjectCode":
                break
            if name == "o2_stopScript" and args == ["0"]:
                break

        # But stopping there outright is how this tool lost eighty bytes of
        # script 150. A script can end in the middle of itself and carry on at
        # a label below the terminator -- script 150's countdown does exactly
        # that, and the half the listing never printed is the half that turns
        # the flashlight off. Resuming at a *branch destination* is safe in the
        # way running on blindly is not: it is somewhere the game itself jumps,
        # so it is code by construction rather than by assumption.
        nxt = [t for t in targets if t not in seen and start <= t <= end]
        if not nxt:
            return
        st.i = min(nxt) - 1


def decode(code, start, limit=None, indent=""):
    """List instructions until the code stops or the limit is reached."""
    for off, op, name, args in walk(code, start, limit):
        if args is None:
            print("%s%04X  %02X  %-24s  <cannot decode, stopping>"
                  % (indent, off, op, name))
            return
        print("%s%04X  %02X  %-24s  %s"
              % (indent, off, op, name, " ".join(args)))


# ---------------------------------------------------------------------------
# Resources
# ---------------------------------------------------------------------------

def dump(kind, nr):
    """Ask the harness for a resource, so lp_res.c stays the only reader."""
    out = subprocess.run([MMHOST, ARCHIVE, "--dump%s" % kind, str(nr)],
                         capture_output=True, text=True)
    if out.returncode != 0:
        raise SystemExit("mmhost --dump%s %d failed: %s"
                         % (kind, nr, out.stderr.strip()))
    # The harness prints an archive banner first; the hex is the last line.
    lines = out.stdout.strip().splitlines()
    try:
        return bytes.fromhex(lines[-1]) if lines else b""
    except ValueError:
        raise SystemExit("no %s %d in the archive" % (kind, nr))


def room_objects(room):
    """Every object in a room resource: number, name and verb table."""
    n = room[ROOM_NUM_OBJECTS]
    table = ROOM_OBJECT_TABLE
    out = []
    for i in range(n):
        obcd = struct.unpack_from("<H", room, table + 2 * n + 2 * i)[0]
        hdr = obcd - OBCD_HEADER_BIAS
        obj_nr = struct.unpack_from("<H", room, hdr + 6)[0]
        # The name offset is read from the unbiased block, not the header.
        name_at = obcd + room[obcd + OBCD_NAME_OFFSET]
        name = []
        j = name_at
        while j < len(room) and room[j]:
            name.append(chr(room[j] & 0x7F))
            j += 1
        verbs = []
        v = obcd + OBCD_VERB_TABLE
        while v + 1 < len(room) and room[v]:
            verbs.append((room[v], room[v + 1]))
            v += 2
        out.append({"nr": obj_nr, "obcd": obcd, "name": "".join(name),
                    "verbs": verbs})
    return out


def list_room(room_nr, room):
    print("room %d: %d bytes, %d objects"
          % (room_nr, len(room), room[ROOM_NUM_OBJECTS]))

    excd = struct.unpack_from("<H", room, ROOM_EXCD_OFFS)[0]
    encd = struct.unpack_from("<H", room, ROOM_ENCD_OFFS)[0]
    for label, offs in (("exit code", excd), ("entry code", encd)):
        if offs:
            print("\n== %s @ %04X ==" % (label, offs + 1))
            decode(room, offs + 1)

    for o in room_objects(room):
        print("\n== object %d \"%s\" @ %04X =="
              % (o["nr"], o["name"], o["obcd"]))
        if not o["verbs"]:
            print("   no verbs")
        for verb, offs in o["verbs"]:
            print("   -- verb %d @ %04X --"
                  % (verb, o["obcd"] + offs + 1))
            decode(room, o["obcd"] + offs + 1, indent="   ")


# Verb names, as script 164 installs them. Only the twelve in the grid: 20, 21
# and 22 are the kid names and exist only while the New Kid menu is up.
VERB_NAMES = {
    1: "Open", 2: "Close", 3: "Give", 4: "Turn On", 5: "Turn Off",
    6: "Fix", 7: "New Kid", 8: "Unlock", 9: "Push", 10: "Pull", 11: "Use",
    12: "Read", 13: "Go To", 14: "Get", 16: "What Is", 255: "any",
}


def room_exits(room_nr, room):
    """Every way out of one room, and what has to be clicked to take it.

    An exit is an o2_loadRoomWithEgo, and the only place it can be found is
    inside somebody's script -- there is no table of them. So each object's
    verb entries are walked, along with the room's own entry and exit code,
    and whatever loads a room is reported with the click that reaches it.
    """
    out = []

    def scan(where, start):
        for off, _op, name, args in walk(room, start):
            if args is None:
                break
            if name == "o2_loadRoomWithEgo":
                out.append((where, args[2], off))
            elif name == "o5_loadRoom":
                out.append((where + " (no ego)", args[0], off))

    excd = struct.unpack_from("<H", room, ROOM_EXCD_OFFS)[0]
    encd = struct.unpack_from("<H", room, ROOM_ENCD_OFFS)[0]
    if excd:
        scan("exit code", excd + 1)
    if encd:
        scan("entry code", encd + 1)

    for o in room_objects(room):
        for verb, offs in o["verbs"]:
            scan("%s obj %d \"%s\"" % (VERB_NAMES.get(verb, "verb %d" % verb),
                                       o["nr"], o["name"].rstrip("@")),
                 o["obcd"] + offs + 1)
    return out


def map_rooms():
    """The room graph, as the scripts describe it."""
    seen = {}
    targets = set()

    for nr in range(NUM_ROOMS):
        try:
            room = dump("room", nr)
        except SystemExit:
            continue
        if len(room) < ROOM_OBJECT_TABLE:
            continue
        exits = room_exits(nr, room)
        seen[nr] = exits
        for _where, dest, _off in exits:
            if dest.isdigit():
                targets.add(int(dest))

    for nr in sorted(seen):
        exits = seen[nr]
        print("room %d" % nr)
        if not exits:
            print("    no exits in its own scripts")
        # Same destination through the same click twice is one exit listed
        # under two verbs; keep both, because which verb works is the thing
        # that is not guessable.
        for where, dest, off in exits:
            print("    -> room %-4s %-40s @ %04X" % (dest, where, off))

    unreachable = [nr for nr in sorted(seen)
                   if nr not in targets and nr not in (0, 1, 45)]
    if unreachable:
        print("\nno room's scripts load these; a global script must:")
        print("   " + " ".join(str(nr) for nr in unreachable))


def find_object(obj_nr):
    """Which room holds an object, and its entry. Scans, because nothing
    outside a loaded room records it."""
    for nr in range(NUM_ROOMS):
        try:
            room = dump("room", nr)
        except SystemExit:
            continue
        if len(room) < ROOM_OBJECT_TABLE:
            continue
        for o in room_objects(room):
            if o["nr"] == obj_nr:
                return nr, room, o
    return None, None, None


#
# Everywhere in the game an instruction matches a substring.
#
def grep_scripts(needles):
    """Disassemble the whole game and print every line matching any needle.

    This is the tool that found the last three engine defects, and each time
    the question had the same shape: who writes this variable, who calls this
    script, who renames this object. None of those can be answered by reading
    one script, because the answer is somewhere in the other two hundred.

    Matching is on the rendered line, so the needle is written the way the
    listing writes it -- "VAR[85] =" for a write, "o2_startScript      103"
    with the listing's spacing for a call, or just "setObjectName" for every
    rename in the game. Lines that cannot be decoded are reported separately:
    a needle that appears past one of those would not be found, and silently
    searching less than the whole game is the one failure that matters here.
    """
    hits = []
    stops = []

    def scan(label, code, start):
        for off, op, name, args in walk(code, start):
            if args is None:
                stops.append("%s: %04X %02X %s" % (label, off, op, name))
                return
            line = "%04X  %02X  %-24s  %s" % (off, op, name, " ".join(args))
            for n in needles:
                if n in line:
                    hits.append("%-28s %s" % (label, line))
                    break

    # A number with no resource behind it is a gap in the archive, not an
    # error: the script and room ranges are both sparse.
    for nr in range(NUM_GLOBAL_SCRIPTS):
        try:
            code = dump("script", nr)
        except SystemExit:
            continue
        if len(code) > 5:
            scan("script %d" % nr, code, 5)

    for nr in range(NUM_ROOMS):
        try:
            room = dump("room", nr)
        except SystemExit:
            continue
        if len(room) < ROOM_OBJECT_TABLE:
            continue
        for label, at in (("excd", ROOM_EXCD_OFFS), ("encd", ROOM_ENCD_OFFS)):
            offs = struct.unpack_from("<H", room, at)[0]
            if offs:
                scan("room %d %s" % (nr, label), room, offs + 1)
        for o in room_objects(room):
            for verb, offs in o["verbs"]:
                scan("room %d obj %d verb %d" % (nr, o["nr"], verb),
                     room, o["obcd"] + offs + 1)

    for h in hits:
        print(h)
    print("\n%d hit%s" % (len(hits), "" if len(hits) == 1 else "s"))
    if stops:
        print("%d place%s the listing could not get past:"
              % (len(stops), "" if len(stops) == 1 else "s"))
        for s in stops:
            print("   ", s)


def main():
    args = sys.argv[1:]
    if not args:
        raise SystemExit(__doc__)

    if args[0] == "--room":
        nr = int(args[1], 0)
        room = dump("room", nr)
        if len(args) > 2:
            start = int(args[2], 0)
            limit = int(args[3], 0) if len(args) > 3 else None
            print("room %d is %d bytes; listing from %04X"
                  % (nr, len(room), start))
            decode(room, start, limit)
        else:
            list_room(nr, room)
        return

    if args[0] == "--map":
        map_rooms()
        return

    if args[0] == "--grep":
        if len(args) < 2:
            raise SystemExit("usage: disasm.py --grep <text> [<text> ...]")
        grep_scripts(args[1:])
        return

    if args[0] == "--object":
        obj_nr = int(args[1], 0)
        nr, room, o = find_object(obj_nr)
        if o is None:
            raise SystemExit("object %d is in no room's table" % obj_nr)
        print("object %d \"%s\" is in room %d, code block at %04X"
              % (obj_nr, o["name"], nr, o["obcd"]))
        if not o["verbs"]:
            print("no verbs")
        for verb, offs in o["verbs"]:
            print("\n== verb %d @ %04X ==" % (verb, o["obcd"] + offs + 1))
            decode(room, o["obcd"] + offs + 1)
        return

    nr = int(args[0], 0)
    start = int(args[1], 0) if len(args) > 1 else 5
    limit = int(args[2], 0) if len(args) > 2 else None
    code = dump("script", nr)
    print("script %d is %d bytes; listing from %04X" % (nr, len(code), start))
    decode(code, start, limit)


if __name__ == "__main__":
    main()
