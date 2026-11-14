#!/usr/bin/env python3
# LoopyManiac
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
"""The one way into the user's copy of the game.

    from mm_rom import load
    label, prg = load(path)          # a file, or a directory to search

    python3 tools/mm_rom.py [PATH]   # say what PATH holds (default ../nes)

The game is identified by the MD5 and CRC32 of its 256 KB PRG; file names
do not matter. It may be

  - an iNES `.nes` file, the form most dumps come in: the 16-byte header
    (and a trainer, if the header declares one) is dropped, and the PRG it
    describes is what is checked;
  - a headerless PRG (`.unh`, `.prg`, or any other name);
  - either of those inside a `.zip`.

Given a directory, every file in it is tried, and the first that is the
game wins. A refusal says what each candidate turned out to be, and names
any archive the standard library cannot open, so that a dump left packed
is not simply "not found". Standard library only.
"""
import hashlib
import os
import sys
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)

from nesrom_tables import ROM_CRC32, ROM_MD5, ROM_SIZE  # noqa: E402

GAME = "Maniac Mansion (USA) for the NES"
DEFAULT_DIR = os.path.join(REPO, "..", "nes")

INES_MAGIC = b"NES\x1a"
INES_HEADER = 16
TRAINER = 512

# Archives that need more than the standard library: named in the refusal.
UNREAD_ARCHIVES = (".7z", ".rar", ".gz", ".xz", ".bz2", ".tar", ".zst")

# Anything bigger is not this game in any form, and is not read whole.
MAX_CANDIDATE = 4 * 1024 * 1024

# Names worth a line in a refusal even when they turn out not to be the
# game; other files (screenshots, text) are passed over silently.
ROMISH = (".nes", ".unh", ".prg", ".unf", ".unif", ".bin", ".rom")


class RomError(SystemExit):
    """A problem with the ROM image; the message says exactly what. A
    SystemExit, so a tool that does not catch it stops with the message."""


def prg_of(data):
    """-> (PRG bytes, note) for an image as it was found: an iNES image's
    PRG, or the image itself when it has no header. The note says what was
    done to it, for the report."""
    if data[:4] != INES_MAGIC or len(data) < INES_HEADER:
        return data, ""
    banks = data[4]
    # NES 2.0 keeps the high bits of the PRG size in byte 9's low nibble.
    if (data[7] & 0x0C) == 0x08:
        banks |= (data[9] & 0x0F) << 8
    start = INES_HEADER + (TRAINER if data[6] & 0x04 else 0)
    prg = data[start:start + banks * 16384]
    return prg, "iNES header removed"


def identify(prg):
    """-> True when prg is a clean dump of the game."""
    if len(prg) != ROM_SIZE:
        return False
    return (hashlib.md5(prg).hexdigest() == ROM_MD5
            and zlib.crc32(prg) & 0xFFFFFFFF == ROM_CRC32)


def describe(raw, prg):
    """What an image that is not the game seems to be, for the refusal."""
    md5 = hashlib.md5(prg).hexdigest()
    crc = zlib.crc32(prg) & 0xFFFFFFFF
    if raw[:4] == INES_MAGIC:
        kind = "an NES image"
    else:
        kind = "%d bytes with no iNES header" % len(raw)
    if len(prg) == ROM_SIZE:
        return ("%s with a 256 KB PRG, md5 %s crc32 %08X: the right size, but "
                "not a clean dump of %s -- another region, a translation, a "
                "hack or a bad dump?" % (kind, md5, crc, GAME))
    return "%s, PRG of %d bytes: not this game" % (kind, len(prg))


def candidates(path):
    """-> ([(label, read)], [unreadable archive names]) for a file or a
    directory: plain files, and every member of a .zip."""
    if os.path.isdir(path):
        names = [os.path.join(path, n) for n in sorted(os.listdir(path))]
        names = [n for n in names if os.path.isfile(n)]
    else:
        names = [path]
    found, unread = [], []
    for name in names:
        label = os.path.basename(name)
        low = label.lower()
        if low.endswith(".zip"):
            try:
                with zipfile.ZipFile(name) as z:
                    members = [i.filename for i in z.infolist()
                               if not i.is_dir() and i.file_size <= MAX_CANDIDATE]
            except (zipfile.BadZipFile, OSError):
                unread.append(label)
                continue
            for m in members:
                def read(p=name, m=m):
                    with zipfile.ZipFile(p) as z:
                        return z.read(m)
                found.append(("%s:%s" % (label, m), m.lower(), read))
        elif low.endswith(UNREAD_ARCHIVES):
            unread.append(label)
        elif os.path.getsize(name) <= MAX_CANDIDATE:
            def read(p=name):
                with open(p, "rb") as f:
                    return f.read()
            found.append((label, low, read))
    return found, unread


def load(path=None):
    """-> (label, PRG bytes) of the game in path, a file or a directory
    (default ../nes beside the repository). Raises RomError, naming what was
    found, when it is not there."""
    path = os.path.abspath(path or DEFAULT_DIR)
    if not os.path.exists(path):
        raise RomError(
            "game ROM not found: %s\n"
            "  Put your dump of %s in ../nes beside the repository\n"
            "  (any name; a .nes file, a headerless PRG, or either in a .zip),\n"
            "  or point NESROM at the file or the directory that holds it." % (path, GAME))
    images, unread = candidates(path)
    report = []
    for label, low, read in images:
        try:
            raw = read()
        except (OSError, RuntimeError, ValueError, zipfile.BadZipFile) as e:
            report.append((label, "could not be read (%s)" % e))
            continue
        prg, note = prg_of(raw)
        if identify(prg):
            return (label + (" (%s)" % note if note else "")), prg
        if raw[:4] == INES_MAGIC or low.endswith(ROMISH) or len(raw) == ROM_SIZE:
            report.append((label, describe(raw, prg)))
    lines = ["no clean dump of %s in %s" % (GAME, path),
             "  expected a 256 KB PRG with md5 %s crc32 %08X" % (ROM_MD5, ROM_CRC32),
             "  (a .nes file, a headerless PRG, or either inside a .zip)"]
    if report:
        lines.append("  found:")
        lines += ["    %s: %s" % r for r in report]
    else:
        lines.append("  found: nothing that looks like an NES image")
    if unread:
        lines.append("  archives the build cannot open (extract the ROM from them first):")
        lines += ["    %s" % n for n in unread]
    raise RomError("\n".join(lines))


def main(argv):
    label, prg = load(argv[0] if argv else None)
    print("%s: %s, %d-byte PRG, crc32 %08X" % (label, GAME, len(prg), ROM_CRC32))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
