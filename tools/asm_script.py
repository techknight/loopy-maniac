#!/usr/bin/env python3
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.
#
# This program is distributed in the hope that it will be useful, but WITHOUT
# ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
# FITNESS FOR A PARTICULAR PURPOSE.

"""Assemble a SCUMM v2 global script from a small line-based source.

The game's own scripts live in the NES ROM and are carried into the archive
verbatim; this exists for the scripts the ROM never had -- custom scenes
injected by extract_nes.py --script-dir (the Purple Tentacle's sticker scene
is the first). The output is a complete script resource: the little-endian
u16 total-length prefix and two pad bytes, then bytecode from offset 4,
exactly the shape src/vm/script.c expects (MM_RESOURCE_HEADER_SIZE) and
mmhost --dumpscript measures by.

The opcode encodings are transcribed from src/vm/script_v2.c and verified
against tools/disasm.py, which should always be run on the result:

    python3 tools/disasm.py 199

Only the opcodes a cutscene needs are supported; add more as scenes need
them, with the byte layout taken from the interpreter, not from memory.

Source syntax, one statement per line, '#' comments:

    cutscene                        endcutscene
    override -> LABEL               label LABEL
    follow-camera ACTOR             stop-script N
    print ACTOR "text"              print-ego "text"
    wait-message                    wait-actor ACTOR
    walk-to ACTOR X Y               walk-to-object ACTOR OBJ
    put-in-room ACTOR ROOM          anim ACTOR FRAME
    delay JIFFIES                   start-sound N
    set VAR[N] = VALUE              set-owner OBJ OWNER
    set-bit BASE VAR[N] VALUE       set-bit BASE INDEX VALUE
    stop                            (o5_stopObjectCode, ends the script)

Strings: {1} is a line break within a page, {3} a page break, '^' is the
charset's ellipsis. 0xFF bytes are forbidden (the ROM text encoding has no
escape; 0xFF would decode as a character plus a space).
"""

import re
import sys


class AsmError(Exception):
    pass


def encode_string(text, line_no):
    out = bytearray()
    i = 0
    while i < len(text):
        c = text[i]
        if c == "{":
            j = text.index("}", i)
            code = int(text[i + 1:j])
            if code not in (1, 2, 3):
                raise AsmError("line %d: control code %d unsupported"
                               % (line_no, code))
            out.append(code)
            i = j + 1
            continue
        b = ord(c)
        if b < 8 or b > 0x7E:
            raise AsmError("line %d: character %r not encodable"
                           % (line_no, c))
        out.append(b)
        i += 1
    out.append(0)
    return bytes(out)


VAR_RE = re.compile(r"^VAR\[(\d+)\]$")


def operand(token):
    """Return (is_var, value) for a byte/word operand token."""
    m = VAR_RE.match(token)
    if m:
        return True, int(m.group(1))
    return False, int(token)


def assemble(source):
    """Two passes: emit with label placeholders, then patch the words."""
    body = bytearray()
    labels = {}
    fixups = []  # (offset of LE16 to patch, label, position after the word)

    for line_no, raw in enumerate(source.splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue

        m = re.match(r'^print\s+(\S+)\s+"(.*)"$', line)
        if m:
            actor = m.group(1)
            is_var, val = operand(actor)
            body.append(0x14 | (0x80 if is_var else 0))
            body.append(val)
            body += encode_string(m.group(2), line_no)
            continue
        m = re.match(r'^print-ego\s+"(.*)"$', line)
        if m:
            body.append(0xD8)
            body += encode_string(m.group(1), line_no)
            continue

        parts = line.split()
        op = parts[0]

        if op == "cutscene":
            body.append(0x40)
        elif op == "endcutscene":
            body.append(0xC0)
        elif op == "label":
            labels[parts[1]] = len(body)
        elif op == "override":
            # o2_beginOverride expects to be followed by a literal
            # 3-byte jump (18 lo hi); pressing B rewinds to that jump.
            if parts[1] != "->":
                raise AsmError("line %d: override -> LABEL" % line_no)
            body.append(0x58)
            body.append(0x18)
            fixups.append((len(body), parts[2], len(body) + 2, line_no))
            body += b"\x00\x00"
        elif op == "follow-camera":
            is_var, val = operand(parts[1])
            body.append(0x52 | (0x80 if is_var else 0))
            body.append(val)
        elif op == "stop-script":
            body.append(0x62)
            body.append(int(parts[1]))
        elif op == "wait-message":
            body.append(0xAE)
        elif op == "wait-actor":
            # Re-executes by rewinding 2 bytes, so the operand must stay
            # one byte: no VAR form.
            body.append(0x3B)
            body.append(int(parts[1]))
        elif op == "walk-to":
            body.append(0x1E)
            body.append(int(parts[1]))
            body.append(int(parts[2]))
            body.append(int(parts[3]))
        elif op == "walk-to-object":
            obj = int(parts[2])
            body.append(0x36)
            body.append(int(parts[1]))
            body += obj.to_bytes(2, "little")
        elif op == "put-in-room":
            body.append(0x2D)
            body.append(int(parts[1]))
            body.append(int(parts[2]))
        elif op == "anim":
            body.append(0x11)
            body.append(int(parts[1]))
            body.append(int(parts[2]))
        elif op == "delay":
            jiffies = int(parts[1])
            body.append(0x2E)
            body += (0xFFFFFF - jiffies).to_bytes(3, "little")
        elif op == "start-sound":
            body.append(0x1C)
            body.append(int(parts[1]))
        elif op == "set":
            # set VAR[N] = VALUE  (literal word only)
            m = re.match(r"^set\s+VAR\[(\d+)\]\s*=\s*(-?\d+)$", line)
            if not m:
                raise AsmError("line %d: set VAR[N] = value" % line_no)
            body.append(0x1A)
            body.append(int(m.group(1)))
            body += (int(m.group(2)) & 0xFFFF).to_bytes(2, "little")
        elif op == "set-owner":
            body.append(0x29)
            body += int(parts[1]).to_bytes(2, "little")
            body.append(int(parts[2]))
        elif op == "set-bit":
            base = int(parts[1])
            is_var, idx = operand(parts[2])
            body.append(0x1B | (0x80 if is_var else 0))
            body += base.to_bytes(2, "little")
            body.append(idx)
            body.append(int(parts[3]))
        elif op == "stop":
            body.append(0x00)
        else:
            raise AsmError("line %d: unknown statement %r" % (line_no, op))

    for offset, label, after, line_no in fixups:
        if label not in labels:
            raise AsmError("line %d: undefined label %r" % (line_no, label))
        rel = labels[label] - after
        body[offset:offset + 2] = (rel & 0xFFFF).to_bytes(2, "little")

    total = len(body) + 4
    return total.to_bytes(2, "little") + b"\x00\x00" + bytes(body)


def assemble_file(path):
    with open(path, "r", encoding="ascii") as f:
        return assemble(f.read())


if __name__ == "__main__":
    blob = assemble_file(sys.argv[1])
    sys.stdout.buffer.write(blob)
