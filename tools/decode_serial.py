#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Recover the cartridge's debug output from a LoopyMSE capture.
#
#   ./tools/decode_serial.py /path/to/cap_out.txt
#
# The Loopy's debug channel is SCI0, and there is no way to see it under
# emulation the way a serial cable sees it on hardware -- LoopyMSE models the
# port as write-only and never assembles the bytes into anything. It does log
# each one, though, as it is clocked out:
#
#   [Serial] port0 tx 4C
#
# so the whole of what LP_DebugPrint() wrote is recoverable from the emulator's
# own stdout, which scripts/capture.ps1 already redirects to cap_out.txt. That
# is every line of the boot report, the frame-rate counter, the [debug] script
# events, and -- in an autopilot build -- the replay's own narration.
#
# This is the only way to see what the cartridge thinks it is doing while it
# runs in the emulator. The alternative is reading screenshots.

import re
import sys

TX = re.compile(rb"\[Serial\] port0 tx ([0-9A-Fa-f]{2})")


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: decode_serial.py <cap_out.txt>")

    out = bytearray()
    with open(sys.argv[1], "rb") as f:
        for line in f:
            m = TX.search(line)
            if m:
                out.append(int(m.group(1), 16))

    # latin-1 because the game's own strings are not ASCII: the SCUMM control
    # codes survive into the [debug] print lines as bytes above 0x7F, and
    # decoding as UTF-8 would fail on them rather than showing them.
    sys.stdout.write(out.decode("latin-1").replace("\r\n", "\n"))


if __name__ == "__main__":
    main()
