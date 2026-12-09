#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
"""mm_cost.py: what composing a frame costs on the console, by where the
draw code lives.

LoopyMSE charges nothing for a data access, so it cannot say whether code is
faster in work RAM (MM_HOT, src/mm.h), on-chip (MM_ONCHIP) or left in the
cartridge. LoopyAttorney's tools/lp_cost.py can: it interprets SH-1 code out
of an ELF and charges every fetch and access what a console was measured to
charge, tracking work RAM's open row. This runs mm_draw_screen in it from
RAM dumps of real frames (platform/lp_main.c, LP_COST_DUMP): as built, and
with each routine in PLACED moved somewhere else (back to the cartridge, or
out of it), in two passes:

    as dumped       the frame as the game drew it; nearly always the room
                    comes from its cache and no strip is drawn
    room redrawn    the same frame with the room cache cleared first, as on
                    a room change or a scroll step, so every strip is drawn

A placement is modelled, not relinked: the code stays where it is and its
fetches and literal-pool reads are charged as the other memory would be.
Code "moved to work RAM" is charged as sitting in .ramtext's rows.

    tools/mm_cost.py obj/LoopyManiac.elf serial-log [--lp-cost DIR]

The log is LoopyMSE's --verbose output (or just its "[Serial] port0 tx"
lines). The ELF must be the build that made the dump. To make one:

    make clean
    make AUTOPILOT=test/inputs/win-jeff.txt \\
         LOGICDEFS='-DLP_COST_DUMP=600 -DLP_COST_EVERY=600 -DLP_COST_DUMPS=12'

run it through scripts/capture.ps1 for about eleven minutes (the verbose
log slows LoopyMSE down a great deal), keep the log's serial lines, and
`make clean` before building the cartridge again. About four minutes here.

Measured 2026-11-07 over 12 frames: the placement before b4069da averaged
27.5 ms a frame and 64.7 with the room redrawn; after it, 19.1 and 45.5.
"""

import argparse
import os
import sys

# The routines whose placement is in question: MM_HOT and MM_ONCHIP
# (src/mm.h), and libgcc's variable shift.
PLACED = ('mm_draw_room', 'mm_draw_actor', 'mm_gfx_draw_strip',
          'mm_gfx_draw_strip_mask', 'mm_draw_verbs', 'mm_draw_char',
          '__ashrsi3')

# On-chip RAM is 1008 bytes and LP_CopyRam takes 112, so a trial placement
# there, in a build with nothing else on-chip, must stay under 896.
ONCHIP_ROOM = 896


# Where a LoopyAttorney checkout's tools/ might be, relative to this repo, when
# neither --lp-cost nor $LP_COST_DIR says: cloned side by side, or each repo
# in a folder of its own project's name.
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LP_COST_GUESSES = (
    os.path.join(REPO, '..', 'loopy-attorney', 'tools'),
    os.path.join(REPO, '..', '..', 'LoopyAttorney', 'loopy-attorney', 'tools'),
)


def load_lp_cost(where):
    tried = [where] if where else [os.path.normpath(p) for p in LP_COST_GUESSES]
    for d in tried:
        if os.path.isfile(os.path.join(d, 'lp_cost.py')):
            sys.path.insert(0, d)
            import lp_cost
            return lp_cost
    raise SystemExit("no lp_cost.py in %s; pass --lp-cost DIR (a LoopyAttorney "
                     "checkout's tools/) or set LP_COST_DIR" % ' or '.join(tried))


def make_cpu_class(lp):
    class Placed(lp.Cpu):
        """The model's CPU, with some code ranges charged as if they lived
        somewhere other than where the ELF put them."""

        # Where code moved into work RAM would sit: .ramtext opens .data,
        # in the first rows (tools/loopy.ld).
        WORK_ROW = 0

        def place(self, rom=(), onchip=(), work=()):
            self.as_rom = list(rom)
            self.as_onchip = list(onchip)
            self.as_work = list(work)
            self.onchip_code.extend(self.as_onchip)

        @staticmethod
        def inside(ranges, a):
            a &= 0x0FFFFFFF
            return any(lo <= a < hi for lo, hi in ranges)

        def code_kind(self, pc):
            if self.inside(self.as_rom, pc):
                return 'rom'
            return super().code_kind(pc)

        def fetch_cost(self, pc):
            # Cartridge code moved into work RAM: fetches open its row.
            if self.inside(self.as_work, pc):
                hit = self.row == self.WORK_ROW
                self.row = self.WORK_ROW
                return 'dram', lp.COST['dram_hit'] if hit else lp.COST['dram_miss']
            return super().fetch_cost(pc)

        def access_cost(self, kind, a, size, write):
            # The routine's own literal pool moves with it.
            units = 2 if size == 4 else 1
            if kind in ('dram', 'onchip') and self.inside(self.as_rom, a):
                return units * lp.COST['rom']
            if kind in ('dram', 'rom') and self.inside(self.as_onchip, a):
                return lp.COST['onchip']
            if kind in ('rom', 'onchip') and self.inside(self.as_work, a):
                hit = self.row == self.WORK_ROW
                self.row = self.WORK_ROW
                return (lp.COST['dram_hit'] if hit else lp.COST['dram_miss']) \
                    + (units - 1) * lp.COST['dram_hit']
            return super().access_cost(kind, a, size, write)

    return Placed


def notes_before_dumps(lp, log):
    """The last line of serial text before each dump, to say where it is."""
    data = bytes(int(m.group(1), 16) for m in lp.TX.finditer(open(log, 'rb').read()))
    out = []
    at = 0
    while True:
        nxt = data.find(b'COSTDUMP ', at)
        if nxt < 0:
            break
        prev_end = data.rfind(b'COSTEND\n', 0, nxt)
        text = data[prev_end + 8 if prev_end >= 0 else 0:nxt]
        lines = [l.strip() for l in text.replace(b'\r', b'').split(b'\n')]
        lines = [l for l in lines if l and all(32 <= c < 127 for c in l)]
        out.append(lines[-1].decode() if lines else '')
        end = data.find(b'COSTEND\n', nxt)
        if end < 0:
            break
        at = end + 8
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('elf')
    ap.add_argument('log', help="LoopyMSE's --verbose log with LP_COST_DUMP dumps in it")
    ap.add_argument('--lp-cost', default=os.environ.get('LP_COST_DIR'),
                    help="the directory holding LoopyAttorney's lp_cost.py "
                         "(default: $LP_COST_DIR, or a LoopyAttorney "
                         "checkout beside this repo)")
    ap.add_argument('--top', type=int, default=12,
                    help='routines to list in each pass\'s as-built breakdown')
    args = ap.parse_args()

    lp = load_lp_cost(os.path.expanduser(args.lp_cost) if args.lp_cost else None)
    Placed = make_cpu_class(lp)
    elf = lp.Elf(args.elf)
    every = lp.dumps(args.log)
    notes = notes_before_dumps(lp, args.log)

    def span(name):
        a, size = elf.sym(name)
        return (a & 0x0FFFFFFF, (a & 0x0FFFFFFF) + ((size + 3) & ~3))

    def size(names):
        return sum(span(n)[1] - span(n)[0] for n in names)

    def home(name):
        a = elf.sym(name)[0]
        return {0xE: 'rom', 0x9: 'work', 0xF: 'on-chip'}.get((a >> 24) & 0xF, '?')

    print('as built: ' + ', '.join(f'{n} {home(n)}' for n in PLACED))

    # (label, to ROM, to on-chip, to work RAM). Each moves code from where
    # this build put it; a move to where it already is changes nothing.
    placements = [('as built', [], [], [])]
    placements.append(('all of them in ROM', PLACED, [], []))
    for n in PLACED:
        if home(n) != 'rom':
            placements.append((f'{n} in ROM', [n], [], []))
    for n in PLACED:
        if home(n) == 'rom':
            placements.append((f'{n} in work RAM', [], [], [n]))
    if all(home(n) != 'on-chip' for n in PLACED):
        for names in (('mm_gfx_draw_strip', 'mm_gfx_draw_strip_mask'),
                      ('mm_draw_actor',), ('__ashrsi3',), ('mm_draw_char',)):
            if size(names) <= ONCHIP_ROOM:
                placements.append((' + '.join(names) + ' on-chip', [],
                                   list(names), []))
        best_onchip = ['mm_gfx_draw_strip', 'mm_gfx_draw_strip_mask', '__ashrsi3']
        if size(best_onchip) <= ONCHIP_ROOM:
            placements.append(('strips + __ashrsi3 on-chip, verbs + char in work',
                               [], best_onchip, ['mm_draw_verbs', 'mm_draw_char']))

    fb = elf.sym('framebuffer')[0]
    draw = elf.sym('mm_draw_screen')[0]
    cache_strip = elf.sym('room_cache_strip')[0]
    passes = ('as dumped', 'room redrawn')
    ms = {(p, pl[0]): [] for p in passes for pl in placements}
    breakdown = {p: {} for p in passes}

    for i, blocks in enumerate(every):
        where = notes[i] if i < len(notes) else ''
        print(f'dump {i}: {where}')
        for p in passes:
            row = []
            for label, rom, onchip, work in placements:
                cpu = Placed(elf)
                for addr, body in blocks.items():
                    cpu.poke(addr, body)
                if p == 'room redrawn':
                    cpu.poke(cache_strip, b'\xff\xff')      # int16_t -1
                cpu.vdp[0x5E001] = 1
                cpu.place([span(n) for n in rom], [span(n) for n in onchip],
                          [span(n) for n in work])
                t = cpu.call(draw, fb, 256) / lp.CLOCK_HZ * 1000
                ms[(p, label)].append(t)
                row.append(t)
                if label == 'as built':
                    for k, v in cpu.by_func.items():
                        breakdown[p][k] = breakdown[p].get(k, 0.0) + v * lp.OVERHEAD
            print(f'  {p:13} as built {row[0]:6.2f} ms; changes '
                  + ' '.join(f'{t - row[0]:+.2f}' for t in row[1:]))

    n = len(every)
    for p in passes:
        base = sum(ms[(p, 'as built')]) / n
        print(f'\n{p}, over {n} frames: mean, worst, and the mean against as built')
        for label, _, _, _ in placements:
            v = ms[(p, label)]
            mean = sum(v) / n
            print(f'  {label:44} {mean:6.2f} {max(v):6.2f} ms  {mean - base:+6.2f}')
        print(f'  as built, by routine (mean per frame):')
        for k, v in sorted(breakdown[p].items(), key=lambda kv: -kv[1])[:args.top]:
            a = elf.symbols.get(k, (0, 0))
            mem = {0xE: 'rom', 0x9: 'work', 0xF: 'onchip'}.get((a[0] >> 24) & 0xF, '?')
            print(f'    {k:30} {v / n / lp.CLOCK_HZ * 1000:6.2f} ms  {mem:6} {a[1]:5} B')
    return 0


if __name__ == '__main__':
    sys.exit(main())
