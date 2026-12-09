#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Generate tools/nesrom_tables.py from ScummVM Tools' extract_mm_nes.cpp.
#
# The ROM offset tables are ~1400 lines of hand-maintained C data. Transcribing
# them by hand would be both tedious and a reliable source of silent one-byte
# errors, so we parse the original instead and emit exactly what we need: the
# USA romset, plus the LFL layout that says which resources land in which file.
#
# The generated file is checked in, so a normal build does not need the ScummVM
# Tools source at all. Re-run this only when resyncing with upstream:
#
#   python3 tools/gen_tables.py ref/extract_mm_nes.cpp tools/nesrom_tables.py
#
# Source: https://github.com/scummvm/scummvm-tools
#         engines/scumm/extract_mm_nes.cpp  (GPL v2+)

import re
import sys

# ROMset index within each t_resgroup's langs[] array. We only want USA.
USA = 0

# The C source names the seven language arrays with these suffixes, in the
# order they appear in t_romset.
ROMSET_SUFFIXES = ["usa", "eur", "swe", "fra", "ger", "esp", "ita"]


def parse_resource_arrays(text):
    """const struct t_resource NAME[N] = { {0x.., 0x..}, ... };"""
    arrays = {}
    pattern = re.compile(
        r"const\s+struct\s+t_resource\s+(\w+)\s*\[\s*\d*\s*\]\s*=\s*\{(.*?)\}\s*;",
        re.DOTALL,
    )
    for name, body in pattern.findall(text):
        entries = [
            (int(off, 0), int(length, 0))
            for off, length in re.findall(
                r"\{\s*(0x[0-9A-Fa-f]+|\d+)\s*,\s*(0x[0-9A-Fa-f]+|\d+)\s*\}", body
            )
        ]
        arrays[name] = entries
    return arrays


def parse_resource_groups(text):
    """const struct t_resgroup NAME = { NES_TYPE, { usa, eur, ... } };

    Returns {group_name: (res_type, usa_array_name)}.
    """
    groups = {}
    pattern = re.compile(
        r"const\s+struct\s+t_resgroup\s+(\w+)\s*=\s*\{(.*?)\}\s*;", re.DOTALL
    )
    for name, body in pattern.findall(text):
        res_type = re.search(r"\b(NES_[A-Z]+)\b", body)
        if not res_type:
            raise SystemExit("no res_type in group %s" % name)
        # The langs[] initialiser lists the seven arrays in romset order.
        langs = re.findall(r"\b(\w+_(?:%s))\b" % "|".join(ROMSET_SUFFIXES), body)
        if len(langs) != len(ROMSET_SUFFIXES):
            raise SystemExit(
                "group %s: expected %d language arrays, found %d"
                % (name, len(ROMSET_SUFFIXES), len(langs))
            )
        groups[name] = (res_type.group(1), langs[USA])
    return groups


def parse_lfl_entries(text):
    """const struct t_lflentry lfl_NN[] = { {&group, index}, ..., {NULL, 0} };"""
    lfls = {}
    pattern = re.compile(
        r"const\s+struct\s+t_lflentry\s+(lfl_\d+)\s*\[\s*\]\s*=\s*\{(.*?)\}\s*;",
        re.DOTALL,
    )
    for name, body in pattern.findall(text):
        entries = [
            (group, int(index, 0))
            for group, index in re.findall(r"\{\s*&(\w+)\s*,\s*(\d+)\s*\}", body)
        ]
        lfls[name] = entries
    return lfls


def parse_lfl_order(text):
    """const struct t_lfl lfls[] = { {1, lfl_01}, ..., {-1, NULL} };"""
    match = re.search(
        r"const\s+struct\s+t_lfl\s+lfls\s*\[\s*\]\s*=\s*\{(.*?)\}\s*;", text, re.DOTALL
    )
    if not match:
        raise SystemExit("could not find lfls[]")
    return [
        (int(num), name)
        for num, name in re.findall(r"\{\s*(-?\d+)\s*,\s*(lfl_\d+)\s*\}", match.group(1))
    ]


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: gen_tables.py <extract_mm_nes.cpp> <out.py>")

    with open(sys.argv[1], "r", encoding="utf-8", errors="replace") as f:
        text = f.read()

    arrays = parse_resource_arrays(text)
    groups = parse_resource_groups(text)
    lfl_entries = parse_lfl_entries(text)
    lfl_order = parse_lfl_order(text)

    # Resolve each group to its USA table, keyed by res_type so the extractor
    # can dispatch on type alone.
    resources = {}
    for group_name, (res_type, usa_array) in groups.items():
        if usa_array not in arrays:
            raise SystemExit("group %s references unknown array %s" % (group_name, usa_array))
        resources[group_name] = {
            "type": res_type,
            "entries": arrays[usa_array],
        }

    # Flatten the LFL layout into (lfl_number, [(group_name, index), ...]).
    layout = []
    for num, entry_name in lfl_order:
        if entry_name not in lfl_entries:
            raise SystemExit("lfls[] references unknown %s" % entry_name)
        layout.append((num, lfl_entries[entry_name]))

    out = []
    out.append('"""Maniac Mansion (NES, USA) ROM resource tables.')
    out.append("")
    out.append("GENERATED by tools/gen_tables.py -- do not edit by hand.")
    out.append("Derived from ScummVM Tools, engines/scumm/extract_mm_nes.cpp (GPL v2+).")
    out.append("https://github.com/scummvm/scummvm-tools")
    out.append('"""')
    out.append("")
    out.append("# The only ROM this project supports. Both are checked at extract time:")
    out.append("# the MD5 matches ScummVM's kROMsetUSA, the CRC32 matches the tools'")
    out.append("# CheckROM() value for ROMSET_USA.")
    out.append('ROM_MD5 = "3905799e081b80a61d4460b7b733c206"')
    out.append("ROM_CRC32 = 0x0D9F5BD1")
    out.append("ROM_SIZE = 262144")
    out.append("")
    out.append("# group name -> {'type': res_type, 'entries': [(offset, length), ...]}")
    out.append("RESOURCES = {")
    for name in sorted(resources):
        info = resources[name]
        out.append('    "%s": {' % name)
        out.append('        "type": "%s",' % info["type"])
        out.append('        "entries": [')
        for i in range(0, len(info["entries"]), 4):
            chunk = info["entries"][i : i + 4]
            out.append(
                "            "
                + " ".join("(0x%05X, 0x%04X)," % (o, l) for o, l in chunk)
            )
        out.append("        ],")
        out.append("    },")
    out.append("}")
    out.append("")
    out.append("# [(lfl_number, [(group_name, index), ...]), ...] in write order.")
    out.append("LFL_LAYOUT = [")
    for num, entries in layout:
        packed = ", ".join('("%s", %d)' % (g, i) for g, i in entries)
        out.append("    (%d, [%s])," % (num, packed))
    out.append("]")
    out.append("")

    with open(sys.argv[2], "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out))

    print("wrote %s" % sys.argv[2])
    for name in sorted(resources):
        print("  %-16s %-16s %3d entries" % (name, resources[name]["type"], len(resources[name]["entries"])))
    print("  %-16s %-16s %3d files" % ("LFL_LAYOUT", "", len(layout)))


if __name__ == "__main__":
    main()
