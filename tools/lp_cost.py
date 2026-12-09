#!/usr/bin/env python3
# Loopy Attorney
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# A copy, unchanged below this note, of LoopyAttorney's tools/lp_cost.py at
# its commit 5a31a72. LoopyAttorney's is the original: its cost table was
# measured on a console with that project's BENCH=mem ROM, and a re-measure
# lands there first. Here tools/mm_cost.py uses it as a library (Elf, the
# CPU, the memory map) to cost this game's frames. Everything the docstring
# names -- platform/lp_bench_mem.c, src/aa_gen/aa_bench.h, the decode and
# check commands -- is LoopyAttorney's and not in this repository.
"""lp_cost.py: what a routine costs on the console, worked out on the PC.

LoopyMSE charges nothing for a data access or a DMA, so it cannot say where
a console's cycles go. This is a small SH-1 interpreter that runs routines
straight out of a built ELF and charges every instruction fetch and every
data access what the console was measured to charge (platform/lp_bench_mem.c,
the BENCH=mem ROM; the table is COST below). It tracks the open work RAM row,
since crossing rows is most of the difference between the two.

It is a cost model, not an emulator: no interrupts (their share is a flat
factor, measured), no VDP beyond its memory, the DMA controller's channel 0
done at once and charged by the table. It answers "which is cheaper, and by
how much": where a hot loop should live, what a change to it is worth.

    lp_cost.py check MEM_ELF            the bench's own probes against the
                                        console's photograph of them
    lp_cost.py decode ELF BENCH_H       the decoders on the picture the
                                        console timed, against its times
    lp_cost.py decode ELF BENCH_H --onchip SYM[,SYM...]
                                        the same with those routines' code
                                        fetched as if from on-chip RAM
    lp_cost.py call ELF FUNC ARG... [--set SYM=VALUE[:SIZE]]
                                        any routine, as built and with its
                                        code on-chip
    lp_cost.py copytest ELF             LP_CopyRam (platform/lp_onchip.s)
                                        against a plain copy; check.sh
    lp_cost.py frame ELF LOG            one frame of the game, from the
                                        RAM an LP_COST_DUMP build sent
                                        over serial under LoopyMSE

ELF is a build of this repository; BENCH_H is src/aa_gen/aa_bench.h (made
from the user's ROM by tools/aa_bench_gen.py).
"""

import argparse
import bisect
import re
import struct
import sys

CLOCK_HZ = 16_000_000

# Measured on a console (BENCH=mem, 2026-10-26), in CPU cycles. The probes'
# lines decompose as: an instruction fetched from on-chip RAM takes one
# cycle and leaves the bus free half the time (it fetches two at once), so
# an access from there costs half a cycle more than its own time; a fetch
# from outside takes the bus for its own time and the access follows it.
COST = {
    'rom': 3.0,             # 16-bit read, data or fetch (lines 1, 11, 12)
    'sram': 3.0,            # line 15
    'dram_hit': 1.0,        # read in the open row (lines 2, 6, 10)
    'dram_miss': 3.0,       # read or write in another row (lines 5, 7, 9)
    'dram_whit': 2.0,       # write in the open row (line 8)
    'onchip': 1.0,          # line 14
    'periph': 3.0,          # the CPU's own registers (the Megadoc's table)
    'vdp_reg_r': 4.0,       # line 16
    'vdp_reg_w': 3.5,       # not measured: as palette and OAM writes
    'bm_r': 5.2, 'bm_r_fast': 4.3,      # lines 17, 18
    'bm_w': 3.7, 'bm_w_fast': 2.75,     # lines 19, 20
    'tile_r': 7.1, 'tile_w': 5.5,       # lines 22, 23
    'pal_w': 3.55, 'oam_w': 3.55,       # lines 24, 25
    'pal_r': 5.0, 'oam_r': 5.0,         # not measured
    'sound': 3.0,
}
# A 16-bit DMA transfer, by source and destination (lines 26-29).
DMA_COST = {
    ('dram', 'dram'): 7.45, ('rom', 'dram'): 5.2,
    ('dram', 'bm'): 4.4, ('dram', 'bm_fast'): 3.4,
}
# Interrupts and refresh: line 3, 16 nops and a 5-cycle loop end, read
# 1.35 against the 1.3125 that has no time taken out of it.
OVERHEAD = 1.35 / 1.3125

ROM_BASE, DRAM_BASE, ONCHIP_BASE = 0x0E000000, 0x09000000, 0x0F000000
SENTINEL = 0x0D00_0000      # an address nothing maps: a return to it ends a run

M32 = 0xFFFFFFFF


def s8(v):
    return v - 0x100 if v & 0x80 else v


def s12(v):
    return v - 0x1000 if v & 0x800 else v


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


class Elf:
    def __init__(self, path):
        with open(path, 'rb') as f:
            self.data = data = f.read()
        if data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 2:
            raise SystemExit(f'{path}: not a 32-bit big-endian ELF')
        (_, _, _, _, phoff, shoff, _, _, phentsize, phnum, shentsize, shnum,
         shstrndx) = struct.unpack_from('>HHIIIIIHHHHHH', data, 16)
        self.segments = []
        for i in range(phnum):
            (ptype, off, vaddr, paddr, filesz, memsz, _, _) = struct.unpack_from(
                '>IIIIIIII', data, phoff + i * phentsize)
            if ptype == 1:
                self.segments.append((vaddr, paddr, data[off:off + filesz], memsz))
        sections = []
        for i in range(shnum):
            sections.append(struct.unpack_from('>IIIIIIIIII', data, shoff + i * shentsize))
        self.symbols = {}
        self.funcs = []
        for sh in sections:
            if sh[1] != 2:      # SHT_SYMTAB
                continue
            strtab = sections[sh[6]]
            for j in range(sh[5] // 16):
                name_off, value, size, info, _, _ = struct.unpack_from(
                    '>IIIBBH', data, sh[4] + j * 16)
                s = strtab[4] + name_off
                name = data[s:data.index(b'\0', s)].decode()
                if not name:
                    continue
                self.symbols.setdefault(name, (value, size))
                if info & 0xF == 2 and size:
                    self.funcs.append((value, size, name))
        self.funcs.sort()

    def sym(self, name):
        for n in (name, '_' + name):
            if n in self.symbols:
                return self.symbols[n]
        raise SystemExit(f'no symbol {name}')


class Cpu:
    def __init__(self, elf):
        self.rom = bytearray(4 << 20)
        self.dram = bytearray(512 << 10)
        self.onchip = bytearray(1 << 10)
        self.sram = bytearray(128 << 10)
        self.vdp = bytearray(1 << 20)
        self.periph = bytearray(1 << 9)       # 0x05FFFE00-0x05FFFFFF
        for vaddr, paddr, blob, memsz in elf.segments:
            for a in {vaddr, paddr}:
                self.poke(a, blob)
        self.elf = elf
        self.r = [0] * 16
        self.pr = self.gbr = self.vbr = self.mach = self.macl = 0
        self.sr = 0xF0
        self.row = -1
        self.cycles = 0.0
        self.dma_cycles = 0.0
        self.insns = 0
        self.onchip_code = []       # (start, end) code ranges fetched as on-chip
        self.by_func = {}
        self.starts = [f[0] for f in elf.funcs]
        self.acc = []
        self.split = {}             # cycles by what they were spent on
        self.by_pc = None           # a dict to count each address's runs in
        self.bios_calls = {}        # BIOS entry points called, uncharged
        self.slot_pcrel = 0

    # -- memory -----------------------------------------------------------

    def area(self, a):
        a &= 0x0FFFFFFF
        top = a >> 24
        if top == 0xE:
            return self.rom, a & 0x3FFFFF, 'rom'
        if top == 0x9:
            return self.dram, a & 0x7FFFF, 'dram'
        if top == 0xF:
            return self.onchip, a & 0x3FF, 'onchip'
        if top == 0x2:
            return self.sram, a & 0x1FFFF, 'sram'
        if top == 0xC:
            return self.vdp, a & 0xFFFFF, 'vdp'
        if top == 0x5:
            return self.periph, a & 0x1FF, 'periph'
        if top == 0x4:
            return None, 0, 'sound'
        raise RuntimeError(f'access to unmapped {a:08X} at pc {self.pc:08X}')

    def poke(self, a, blob):
        mem, off, _ = self.area(a)
        mem[off:off + len(blob)] = blob

    def peek(self, a, n):
        mem, off, _ = self.area(a)
        return bytes(mem[off:off + n])

    def rd(self, a, size):
        a &= M32
        if a & (size - 1):
            raise RuntimeError(f'misaligned {size}-byte read {a:08X} at pc {self.pc:08X}')
        mem, off, kind = self.area(a)
        self.acc.append((kind, a, size, False))
        if mem is None:
            return 0
        if size == 1:
            return mem[off]
        if size == 2:
            return (mem[off] << 8) | mem[off + 1]
        return int.from_bytes(mem[off:off + 4], 'big')

    def wr(self, a, size, v):
        a &= M32
        if a & (size - 1):
            raise RuntimeError(f'misaligned {size}-byte write {a:08X} at pc {self.pc:08X}')
        mem, off, kind = self.area(a)
        self.acc.append((kind, a, size, True))
        if mem is None:
            return
        mem[off:off + size] = (v & ((1 << (8 * size)) - 1)).to_bytes(size, 'big')
        if kind == 'periph' and (a & 0x1FF) == 0x14E and v & 1:
            self.dma0()

    # -- costs ------------------------------------------------------------

    def fast_bm(self):
        return self.vdp[0x5E001] & 1

    def access_cost(self, kind, a, size, write):
        units = 2 if size == 4 else 1
        if kind == 'dram':
            row = (a & 0x7FFFF) >> 10
            hit = row == self.row
            self.row = row
            if write:
                c = COST['dram_whit'] if hit else COST['dram_miss']
                return c + (units - 1) * COST['dram_whit']
            c = COST['dram_hit'] if hit else COST['dram_miss']
            return c + (units - 1) * COST['dram_hit']
        if kind == 'onchip':
            return COST['onchip']
        if kind == 'vdp':
            off = a & 0xFFFFF
            if off < 0x40000:
                fast = self.fast_bm()
                key = ('bm_w' if write else 'bm_r') + ('_fast' if fast else '')
            elif off < 0x50000:
                key = 'tile_w' if write else 'tile_r'
            elif off < 0x51000:
                key = 'oam_w' if write else 'oam_r'
            elif off < 0x52000:
                key = 'pal_w' if write else 'pal_r'
            else:
                key = 'vdp_reg_w' if write else 'vdp_reg_r'
            return units * COST[key]
        return units * COST[kind]

    def fetch_cost(self, pc):
        kind = self.code_kind(pc)
        if kind == 'onchip':
            return 'onchip', 0.0
        if kind == 'dram':
            row = (pc & 0x7FFFF) >> 10
            hit = row == self.row
            self.row = row
            return 'dram', COST['dram_hit'] if hit else COST['dram_miss']
        return kind, COST[kind]

    def code_kind(self, pc):
        for lo, hi in self.onchip_code:
            if lo <= pc < hi:
                return 'onchip'
        return self.area(pc)[2]

    def dma0(self):
        p = self.periph
        sar = int.from_bytes(p[0x140:0x144], 'big')
        dar = int.from_bytes(p[0x144:0x148], 'big')
        tcr = int.from_bytes(p[0x14A:0x14C], 'big') or 0x10000
        chcr = int.from_bytes(p[0x14E:0x150], 'big')
        size = 2 if chcr & 0x08 else 1
        dm, sm = (chcr >> 14) & 3, (chcr >> 12) & 3
        _, _, sk = self.area(sar)
        _, _, dk = self.area(dar)
        if dk == 'vdp' and (dar & 0xFFFFF) < 0x40000:
            dk = 'bm_fast' if self.fast_bm() else 'bm'
        per = DMA_COST.get((sk, dk))
        saved = self.acc
        self.acc = []
        cost = 0.0
        for i in range(tcr):
            v = self.rd(sar, size)
            self.wr(dar, size, v)
            if per is None:
                for k, a, s, w in self.acc:
                    cost += self.access_cost(k, a, s, w)
            self.acc.clear()
            sar = (sar + (size if sm == 1 else -size if sm == 2 else 0)) & M32
            dar = (dar + (size if dm == 1 else -size if dm == 2 else 0)) & M32
        if per is not None:
            cost = per * tcr
            if dk == 'dram':
                self.row = (dar & 0x7FFFF) >> 10
        self.acc = saved
        self.dma_cycles += cost
        self.cycles += cost
        p[0x140:0x144] = sar.to_bytes(4, 'big')
        p[0x144:0x148] = dar.to_bytes(4, 'big')
        p[0x14A:0x14C] = b'\0\0'
        p[0x14F] |= 0x02        # TE

    # -- running ----------------------------------------------------------

    @property
    def t(self):
        return self.sr & 1

    @t.setter
    def t(self, v):
        self.sr = (self.sr & ~1) | (1 if v else 0)

    def call(self, func, *args, limit=200_000_000):
        """Run func(args) to its return; the cycles it took, with the
        interrupt share added."""
        if isinstance(func, str):
            func = self.elf.sym(func)[0]
        for i, v in enumerate(args[:4]):
            self.r[4 + i] = v & M32
        self.r[15] = self.elf.sym('__stack_end')[0] if '__stack_end' in self.elf.symbols \
            else DRAM_BASE + (512 << 10)
        # The fifth argument on is on the stack, the fifth lowest.
        extra = args[4:]
        self.r[15] -= 4 * len(extra)
        for i, v in enumerate(extra):
            self.poke(self.r[15] + 4 * i, (v & M32).to_bytes(4, 'big'))
        self.pr = SENTINEL
        self.pc = func
        c0 = self.cycles
        self.run(limit)
        return (self.cycles - c0) * OVERHEAD

    def run(self, limit):
        target = None           # a delayed branch's destination
        load_dest = -1
        n = 0
        while True:
            pc = self.pc
            if pc == SENTINEL and target is None:
                return
            if (pc >> 24) & 0xF == 0 and target is None:
                # The console's BIOS (its own ROM at 0): not here. Its
                # calls return at once, uncharged, and are counted.
                self.bios_calls[pc] = self.bios_calls.get(pc, 0) + 1
                self.pc = self.pr
                continue
            if n >= limit:
                raise RuntimeError('instruction limit')
            n += 1
            in_slot = target is not None
            fk, fcost = self.fetch_cost(pc)
            op = int.from_bytes(self.peek(pc, 2), 'big')
            self.acc = []
            issue, srcs, ldst, branch = self.execute(op, pc, in_slot)
            data = 0.0
            split = self.split
            for kind, a, size, w in self.acc:
                c = self.access_cost(kind, a, size, w)
                data += c
                key = f'{"write" if w else "read"} {kind}'
                if kind == 'dram':
                    key += ' (other row)' if c >= COST['dram_miss'] else ''
                split[key] = split.get(key, 0.0) + c
            stall = 1 if (load_dest >= 0 and load_dest in srcs) else 0
            load_dest = ldst
            if fk == 'onchip':
                t = max(float(issue), 0.5 + data if data else 0.0) + stall
            elif branch:
                # A taken branch throws away the prefetch: each extra state
                # is another fetch, at the destination.
                t = fcost + data + (issue - 1) * fcost
            else:
                t = max(float(issue), fcost + data)
                if stall and fcost <= 1:
                    t += stall
            fkey = f'fetch {fk}' + (' (other row)' if fk == 'dram' and fcost >= COST['dram_miss'] else '')
            fetched = fcost * (issue if branch else 1)
            split[fkey] = split.get(fkey, 0.0) + fetched
            split['execute'] = split.get('execute', 0.0) + t - fetched - data
            self.cycles += t
            self.insns += 1
            if self.by_pc is not None:
                self.by_pc[pc] = self.by_pc.get(pc, 0) + 1
            i = bisect.bisect_right(self.starts, pc) - 1
            if i >= 0:
                f = self.elf.funcs[i]
                key = f[2] if pc < f[0] + f[1] else f'?{pc:08X}'
            else:
                key = f'?{pc:08X}'
            self.by_func[key] = self.by_func.get(key, 0.0) + t
            if in_slot:
                self.pc = target
                target = None
            elif isinstance(branch, tuple):     # delayed: run the slot first
                target = branch[0]
                self.pc = (pc + 2) & M32
            elif branch:
                self.pc = branch
            else:
                self.pc = (pc + 2) & M32

    def execute(self, op, pc, in_slot):
        """Do one instruction. Returns (states, source registers, register a
        load wrote or -1, branch): branch is a destination taken at once, a
        1-tuple of one taken after the delay slot, or 0."""
        r = self.r
        n = (op >> 8) & 15
        m = (op >> 4) & 15
        hi = op >> 12
        lo = op & 15
        if hi == 0x6:
            v = r[m]
            if lo == 0:
                r[n] = s8(self.rd(v, 1)) & M32
                return 1, (m,), n, 0
            if lo == 1:
                r[n] = s16(self.rd(v, 2)) & M32
                return 1, (m,), n, 0
            if lo == 2:
                r[n] = self.rd(v, 4)
                return 1, (m,), n, 0
            if lo == 3:
                r[n] = v
                return 1, (m,), -1, 0
            if lo in (4, 5, 6):
                size = (1, 2, 4)[lo - 4]
                x = self.rd(v, size)
                if n != m:
                    r[m] = (v + size) & M32
                r[n] = (s8(x) if size == 1 else s16(x) if size == 2 else x) & M32
                return 1, (m,), n, 0
            if lo == 7:
                r[n] = ~v & M32
            elif lo == 8:
                r[n] = (v & 0xFFFF0000) | ((v & 0xFF) << 8) | ((v >> 8) & 0xFF)
            elif lo == 9:
                r[n] = ((v << 16) | (v >> 16)) & M32
            elif lo == 0xA:
                res = (0 - v - self.t)
                self.t = 1 if (v or self.t) else 0
                r[n] = res & M32
            elif lo == 0xB:
                r[n] = (-v) & M32
            elif lo == 0xC:
                r[n] = v & 0xFF
            elif lo == 0xD:
                r[n] = v & 0xFFFF
            elif lo == 0xE:
                r[n] = s8(v & 0xFF) & M32
            else:
                r[n] = s16(v & 0xFFFF) & M32
            return 1, (m,), -1, 0
        if hi == 0x7:
            r[n] = (r[n] + s8(op & 0xFF)) & M32
            return 1, (n,), -1, 0
        if hi == 0xE:
            r[n] = s8(op & 0xFF) & M32
            return 1, (), -1, 0
        if hi == 0x2:
            a, b = r[n], r[m]
            if lo <= 2:
                self.wr(a, (1, 2, 4)[lo], b)
                return 1, (n, m), -1, 0
            if 4 <= lo <= 6:
                size = (1, 2, 4)[lo - 4]
                a = (a - size) & M32
                self.wr(a, size, b)
                r[n] = a
                return 1, (n, m), -1, 0
            if lo == 7:
                q = a >> 31
                mm = b >> 31
                self.sr = (self.sr & ~0x301) | (q << 8) | (mm << 9) | (q ^ mm)
                return 1, (n, m), -1, 0
            if lo == 8:
                self.t = (a & b) == 0
                return 1, (n, m), -1, 0
            if lo == 9:
                r[n] = a & b
            elif lo == 0xA:
                r[n] = a ^ b
            elif lo == 0xB:
                r[n] = a | b
            elif lo == 0xC:
                x = a ^ b
                self.t = any(((x >> s) & 0xFF) == 0 for s in (0, 8, 16, 24))
                return 1, (n, m), -1, 0
            elif lo == 0xD:
                r[n] = ((b << 16) | (a >> 16)) & M32
            elif lo == 0xE:
                self.macl = (a & 0xFFFF) * (b & 0xFFFF) & M32
                return 3, (n, m), -1, 0
            elif lo == 0xF:
                self.macl = (s16(a & 0xFFFF) * s16(b & 0xFFFF)) & M32
                return 3, (n, m), -1, 0
            else:
                raise RuntimeError(f'illegal {op:04X} at {pc:08X}')
            return 1, (n, m), -1, 0
        if hi == 0x3:
            a, b = r[n], r[m]
            if lo == 0:
                self.t = a == b
            elif lo == 2:
                self.t = a >= b
            elif lo == 3:
                self.t = (a - (1 << 32) if a >> 31 else a) >= (b - (1 << 32) if b >> 31 else b)
            elif lo == 6:
                self.t = a > b
            elif lo == 7:
                self.t = (a - (1 << 32) if a >> 31 else a) > (b - (1 << 32) if b >> 31 else b)
            elif lo == 8:
                r[n] = (a - b) & M32
            elif lo == 0xC:
                r[n] = (a + b) & M32
            elif lo == 0xA:
                res = a - b - self.t
                self.t = res < 0
                r[n] = res & M32
            elif lo == 0xE:
                res = a + b + self.t
                self.t = res > M32
                r[n] = res & M32
            elif lo == 4:
                self.div1(n, m)
            elif lo == 0xB:
                res = (a - b) & M32
                sa, sb, sr_ = a >> 31, b >> 31, res >> 31
                self.t = sa != sb and sr_ != sa
                r[n] = res
            elif lo == 0xF:
                res = (a + b) & M32
                sa, sb, sr_ = a >> 31, b >> 31, res >> 31
                self.t = sa == sb and sr_ != sa
                r[n] = res
            else:
                raise RuntimeError(f'not an SH-1 instruction {op:04X} at {pc:08X}')
            return 1, (n, m), -1, 0
        if hi == 0x4:
            return self.group4(op, n, m, lo, pc)
        if hi == 0x5:
            r[n] = self.rd((r[m] + (op & 15) * 4) & M32, 4)
            return 1, (m,), n, 0
        if hi == 0x1:
            self.wr((r[n] + (op & 15) * 4) & M32, 4, r[m])
            return 1, (n, m), -1, 0
        if hi == 0x8:
            sub = n
            d = op & 0xFF
            if sub == 0x0:
                self.wr((r[m] + (op & 15)) & M32, 1, r[0])
                return 1, (0, m), -1, 0
            if sub == 0x1:
                self.wr((r[m] + (op & 15) * 2) & M32, 2, r[0])
                return 1, (0, m), -1, 0
            if sub == 0x4:
                r[0] = s8(self.rd((r[m] + (op & 15)) & M32, 1)) & M32
                return 1, (m,), 0, 0
            if sub == 0x5:
                r[0] = s16(self.rd((r[m] + (op & 15) * 2) & M32, 2)) & M32
                return 1, (m,), 0, 0
            if sub == 0x8:
                self.t = r[0] == (s8(d) & M32)
                return 1, (0,), -1, 0
            if sub in (0x9, 0xB):
                take = self.t if sub == 0x9 else not self.t
                if in_slot:
                    raise RuntimeError(f'branch in a delay slot at {pc:08X}')
                if take:
                    return 3, (), -1, (pc + 4 + s8(d) * 2) & M32
                return 1, (), -1, 0
            raise RuntimeError(f'not an SH-1 instruction {op:04X} at {pc:08X}')
        if hi == 0x9:
            if in_slot:
                self.slot_pcrel += 1
            r[n] = s16(self.rd((pc + 4 + (op & 0xFF) * 2) & M32, 2)) & M32
            return 1, (), n, 0
        if hi == 0xD:
            if in_slot:
                self.slot_pcrel += 1
            r[n] = self.rd(((pc & ~3) + 4 + (op & 0xFF) * 4) & M32, 4)
            return 1, (), n, 0
        if hi == 0xA:
            return 2, (), -1, ((pc + 4 + s12(op & 0xFFF) * 2) & M32,)
        if hi == 0xB:
            self.pr = (pc + 4) & M32
            return 2, (), -1, ((pc + 4 + s12(op & 0xFFF) * 2) & M32,)
        if hi == 0xC:
            return self.groupC(op, n, pc)
        if hi == 0x0:
            return self.group0(op, n, m, lo, pc)
        raise RuntimeError(f'not an SH-1 instruction {op:04X} at {pc:08X}')

    def div1(self, n, m):
        # The SH-1 programming manual's DIV1: subtract when the old Q
        # equals M, add when not; the new Q is the shifted-out bit with
        # the borrow or carry folded in, inverted when M is set.
        r = self.r
        old_q = (self.sr >> 8) & 1
        mm = (self.sr >> 9) & 1
        q0 = r[n] >> 31
        rn = ((r[n] << 1) | self.t) & M32
        if old_q == mm:
            res = rn - r[m]
        else:
            res = rn + r[m]
        out = 1 if (res < 0 or res > M32) else 0
        q = q0 ^ out ^ mm
        r[n] = res & M32
        self.sr = (self.sr & ~0x301) | (q << 8) | (mm << 9) | (1 if q == mm else 0)

    def group4(self, op, n, m, lo, pc):
        r = self.r
        low8 = op & 0xFF
        v = r[n]
        simple = {
            0x00: lambda: ((v << 1) & M32, v >> 31),
            0x20: lambda: ((v << 1) & M32, v >> 31),
            0x01: lambda: (v >> 1, v & 1),
            0x21: lambda: (((v >> 1) | (v & 0x80000000)), v & 1),
            0x04: lambda: (((v << 1) | (v >> 31)) & M32, v >> 31),
            0x05: lambda: (((v >> 1) | ((v & 1) << 31)), v & 1),
            0x24: lambda: (((v << 1) | self.t) & M32, v >> 31),
            0x25: lambda: (((v >> 1) | (self.t << 31)), v & 1),
        }
        if low8 in simple:
            res, t = simple[low8]()
            r[n] = res
            self.t = t
            return 1, (n,), -1, 0
        shifts = {0x08: lambda: (v << 2) & M32, 0x09: lambda: v >> 2,
                  0x18: lambda: (v << 8) & M32, 0x19: lambda: v >> 8,
                  0x28: lambda: (v << 16) & M32, 0x29: lambda: v >> 16}
        if low8 in shifts:
            r[n] = shifts[low8]()
            return 1, (n,), -1, 0
        if low8 == 0x11:
            self.t = not (v >> 31)
            return 1, (n,), -1, 0
        if low8 == 0x15:
            self.t = (not (v >> 31)) and v != 0
            return 1, (n,), -1, 0
        if low8 == 0x0B:        # JSR
            self.pr = (pc + 4) & M32
            return 2, (n,), -1, (v,)
        if low8 == 0x2B:        # JMP
            return 2, (n,), -1, (v,)
        if low8 == 0x1B:        # TAS.B
            x = self.rd(v, 1)
            self.t = x == 0
            self.wr(v, 1, x | 0x80)
            return 4, (n,), -1, 0
        if low8 in (0x0E, 0x1E, 0x2E):
            if low8 == 0x0E:
                self.sr = v & 0x3F3
            elif low8 == 0x1E:
                self.gbr = v
            else:
                self.vbr = v
            return 1, (n,), -1, 0
        if low8 in (0x0A, 0x1A, 0x2A):
            if low8 == 0x0A:
                self.mach = v
            elif low8 == 0x1A:
                self.macl = v
            else:
                self.pr = v
            return 1, (n,), -1, 0
        if low8 in (0x02, 0x12, 0x22, 0x03, 0x13, 0x23):
            val = {0x02: self.mach, 0x12: self.macl, 0x22: self.pr,
                   0x03: self.sr, 0x13: self.gbr, 0x23: self.vbr}[low8]
            a = (v - 4) & M32
            self.wr(a, 4, val)
            r[n] = a
            return (2 if low8 & 1 else 1), (n,), -1, 0
        if low8 in (0x06, 0x16, 0x26, 0x07, 0x17, 0x27):
            x = self.rd(v, 4)
            r[n] = (v + 4) & M32
            if low8 == 0x06:
                self.mach = x
            elif low8 == 0x16:
                self.macl = x
            elif low8 == 0x26:
                self.pr = x
            elif low8 == 0x07:
                self.sr = x & 0x3F3
            elif low8 == 0x17:
                self.gbr = x
            else:
                self.vbr = x
            return (3 if low8 & 1 else 1), (n,), -1, 0
        if lo == 0xF:           # MAC.W
            a = s16(self.rd(r[n], 2))
            b = s16(self.rd(r[m], 2))
            r[n] = (r[n] + 2) & M32
            r[m] = (r[m] + 2) & M32
            acc = ((self.mach << 32) | self.macl) + a * b
            self.mach = (acc >> 32) & M32
            self.macl = acc & M32
            return 3, (n, m), -1, 0
        raise RuntimeError(f'not an SH-1 instruction {op:04X} at {pc:08X}')

    def groupC(self, op, n, pc):
        r = self.r
        d = op & 0xFF
        if n in (0, 1, 2):
            size = (1, 2, 4)[n]
            self.wr((self.gbr + d * size) & M32, size, r[0])
            return 1, (0,), -1, 0
        if n in (4, 5, 6):
            size = (1, 2, 4)[n - 4]
            x = self.rd((self.gbr + d * size) & M32, size)
            r[0] = (s8(x) if size == 1 else s16(x) if size == 2 else x) & M32
            return 1, (), 0, 0
        if n == 7:
            r[0] = ((pc & ~3) + 4 + d * 4) & M32
            return 1, (), -1, 0
        if n == 8:
            self.t = (r[0] & d) == 0
            return 1, (0,), -1, 0
        if n == 9:
            r[0] &= d
        elif n == 0xA:
            r[0] ^= d
        elif n == 0xB:
            r[0] |= d
        elif n in (0xC, 0xD, 0xE, 0xF):
            a = (self.gbr + r[0]) & M32
            x = self.rd(a, 1)
            if n == 0xC:
                self.t = (x & d) == 0
            else:
                self.wr(a, 1, x & d if n == 0xD else x ^ d if n == 0xE else x | d)
            return 3, (0,), -1, 0
        else:
            raise RuntimeError(f'unsupported {op:04X} at {pc:08X} (TRAPA?)')
        return 1, (0,), -1, 0

    def group0(self, op, n, m, lo, pc):
        r = self.r
        if op == 0x0009:
            return 1, (), -1, 0
        if op == 0x000B:
            return 2, (), -1, (self.pr,)
        if op == 0x0008:
            self.t = 0
            return 1, (), -1, 0
        if op == 0x0018:
            self.t = 1
            return 1, (), -1, 0
        if op == 0x0028:
            self.mach = self.macl = 0
            return 1, (), -1, 0
        if op == 0x0019:
            self.sr &= ~0x301
            return 1, (), -1, 0
        low8 = op & 0xFF
        if low8 in (0x02, 0x12, 0x22):
            r[n] = {0x02: self.sr, 0x12: self.gbr, 0x22: self.vbr}[low8]
            return 1, (), -1, 0
        if low8 in (0x0A, 0x1A, 0x2A):
            r[n] = {0x0A: self.mach, 0x1A: self.macl, 0x2A: self.pr}[low8]
            return 1, (), -1, 0
        if low8 == 0x29:
            r[n] = self.t
            return 1, (), -1, 0
        if lo in (4, 5, 6):
            size = (1, 2, 4)[lo - 4]
            self.wr((r[0] + r[n]) & M32, size, r[m])
            return 1, (0, n, m), -1, 0
        if lo in (0xC, 0xD, 0xE):
            size = (1, 2, 4)[lo - 0xC]
            x = self.rd((r[0] + r[m]) & M32, size)
            r[n] = (s8(x) if size == 1 else s16(x) if size == 2 else x) & M32
            return 1, (0, m), n, 0
        raise RuntimeError(f'not an SH-1 instruction {op:04X} at {pc:08X}')


# -- the bench's own probes -------------------------------------------------

PHOTO = {   # line: console value (cycles an instruction), 2026-10-26
    1: 4.08, 2: 1.39, 3: 1.35, 4: 5.18, 5: 6.65, 6: 1.90, 7: 3.96, 8: 2.97,
    9: 3.96, 10: 2.96, 11: 3.96, 12: 7.08, 13: 7.26, 14: 1.87, 15: 3.96,
    16: 5.00, 17: 6.22, 18: 5.27, 19: 4.66, 20: 3.66, 21: 3.69, 22: 8.11,
    23: 6.46, 24: 4.51, 25: 4.51,
}


def check(args):
    elf = Elf(args.elf)
    code_dram = elf.sym('code_dram')[0]
    fb = elf.sym('framebuffer')[0]
    dram, dram2 = fb + 0x4000, fb + 0x4000 + 1024
    spare = 0x0C000000 + 2 * 256 * 224
    rom_data, onchip_data = 0x0E100000, 0x0F000200
    sram, vcount = 0x02000000, None
    vcount = 0x0C058000 + 2 * 3     # VDP.VCOUNT? any VDP register reads alike
    tile, pal, oam = 0x0C040000 + 2 * 0x7FFF, 0x0C051000 + 2 * 255, 0x0C050000 + 4 * 0x7F + 2
    lines = [
        (1, 'nop', 'rom', 0, 0), (2, 'nop', 'dram', 0, 0), (3, 'nop', 'onchip', 0, 0),
        (4, 'rd16', 'rom', dram, 0), (5, 'rd16', 'dram', dram, 0),
        (6, 'rd16', 'onchip', dram, 0), (7, 'rd16x2', 'onchip', dram, dram2),
        (8, 'wr16', 'onchip', dram, 0), (9, 'wr16x2', 'onchip', dram, dram2),
        (10, 'rd32', 'onchip', dram, 0), (11, 'rd16', 'onchip', rom_data, 0),
        (12, 'rd32', 'onchip', rom_data, 0), (13, 'rd16', 'rom', rom_data, 0),
        (14, 'rd16', 'onchip', onchip_data, 0), (15, 'rd8', 'onchip', sram, 0),
        (16, 'rd16', 'onchip', vcount, 0),
        (17, 'rd16', 'onchip', spare, 0, 0), (18, 'rd16', 'onchip', spare, 0, 1),
        (19, 'wr16', 'onchip', spare, 0, 0), (20, 'wr16', 'onchip', spare, 0, 1),
        (21, 'wr16', 'onchip', spare, 0, 3),
        (22, 'rd16', 'onchip', tile, 0), (23, 'wr16', 'onchip', tile, 0),
        (24, 'wr16', 'onchip', pal, 0), (25, 'wr16', 'onchip', oam, 0),
    ]
    iters = 64
    worst = 0.0
    print('line  model  console  off')
    for line in lines:
        num, probe, where, a, b = line[:5]
        mode = line[5] if len(line) > 5 else 0
        cpu = Cpu(elf)
        cpu.vdp[0x5E001] = mode
        start, _ = elf.sym(f'lp_bm_{probe}')
        end, _ = elf.sym(f'lp_bm_{probe}_end')
        blob = cpu.peek(start, end - start)
        at = {'rom': start, 'dram': code_dram, 'onchip': ONCHIP_BASE}[where]
        cpu.poke(at, blob)
        cyc = cpu.call(at, a, iters, b, 0x1234)
        per = cyc / (iters * 16)
        off = per / PHOTO[num] - 1
        worst = max(worst, abs(off))
        print(f'{num:4}  {per:5.2f}  {PHOTO[num]:7.2f}  {off:+5.1%}')
    print(f'worst {worst:.1%}')
    return 0 if worst <= args.tolerance else 1


# -- the decoders on the console's picture -----------------------------------

# BENCH=inflate on a console (2026-09-21, notes: hardware-checklist item 1):
# ms per run of one 49,664-byte picture.
CONSOLE_MS = {'aa_inflate': 283.4, 'LP_LzDecode': 94.8, 'memcpy': 20.8}


def c_array(text, name):
    m = re.search(r'%s\[\]\s*=\s*\{(.*?)\};' % re.escape(name), text, re.S)
    if not m:
        raise SystemExit(f'no array {name}')
    return bytes(int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]+', m.group(1)))


def decode(args):
    elf = Elf(args.elf)
    text = open(args.bench_h).read()
    packed = c_array(text, 'aa_bench_packed')
    lzss = c_array(text, 'aa_bench_lzss')
    raw_len = int(re.search(r'AA_BENCH_RAW_LEN\s+(\d+)', text).group(1))
    onchip = [s for s in (args.onchip or '').split(',') if s]
    # Where the old bench kept them: the input in the cartridge, the output
    # (and the copy's source) in work RAM.
    src_rom = ROM_BASE + 0x3F0000 - len(packed) - len(lzss) - 16 & ~3
    lz_rom = src_rom + len(packed) + 3 & ~3
    out = DRAM_BASE + 0x40000
    good = DRAM_BASE + 0x58000
    status = 0
    for func in ('aa_inflate', 'LP_LzDecode', 'memcpy'):
        cpu = Cpu(elf)
        for s in onchip:
            a, size = elf.sym(s)
            cpu.onchip_code.append((a, a + size))
        cpu.poke(src_rom, packed)
        cpu.poke(lz_rom, lzss)
        if args.counts:
            cpu.by_pc = {}
        if func == 'aa_inflate':
            cyc = cpu.call(func, src_rom, len(packed), out, raw_len + 1)
            got = cpu.r[0]
            ok = got == raw_len
        elif func == 'LP_LzDecode':
            cyc = cpu.call(func, out, lz_rom, raw_len)
            ok = True
        else:
            cyc = cpu.call(func, out, good, raw_len)
            ok = True
        ms = cyc / CLOCK_HZ * 1000
        ref = CONSOLE_MS[func]
        print(f'{func:12} {ms:7.1f} ms  console {ref:6.1f}  {ms / ref - 1:+6.1%}'
              f'  {cpu.insns:9,} insns{"" if ok else "  WRONG OUTPUT"}')
        if args.profile:
            tot = sum(cpu.by_func.values())
            for k, v in sorted(cpu.by_func.items(), key=lambda kv: -kv[1])[:8]:
                print(f'    {k:28} {v / tot:6.1%}')
            print('    spent on:')
            for k, v in sorted(cpu.split.items(), key=lambda kv: -kv[1]):
                if v / tot >= 0.005:
                    print(f'      {k:26} {v / tot:6.1%}')
        if args.counts:
            with open(f'{args.counts}.{func}.txt', 'w') as f:
                for pc in sorted(cpu.by_pc):
                    f.write(f'{pc:08x} {cpu.by_pc[pc]}\n')
        if cpu.slot_pcrel:
            print(f'    note: {cpu.slot_pcrel} PC-relative loads in delay slots')
        if not ok:
            status = 1
    return status


def value(elf, text):
    """A number, a symbol, or symbol+offset."""
    m = re.fullmatch(r'([A-Za-z_][\w.]*)?([+-](?:0x[0-9a-fA-F]+|\d+))?', text)
    if m and m.group(1):
        return elf.sym(m.group(1))[0] + int(m.group(2) or '0', 0)
    return int(text, 0)


def call(args):
    """One routine with the given arguments, once with its code where the
    ELF put it and once fetched from on-chip RAM."""
    elf = Elf(args.elf)
    vals = [value(elf, a) for a in args.args]
    results = []
    for onchip in (False, True):
        cpu = Cpu(elf)
        for s in args.set or []:
            name, _, rest = s.partition('=')
            v, _, size = rest.partition(':')
            cpu.poke(value(elf, name), int(v, 0).to_bytes(int(size or '4'), 'big'))
        func = elf.sym(args.func)[0]
        if args.copy_to:
            # Position-independent code only: no literal pool outside it.
            end = value(elf, args.copy_end) if args.copy_end else func + elf.sym(args.func)[1]
            at = value(elf, args.copy_to)
            cpu.poke(at, cpu.peek(func, end - func))
            func = at
        if onchip:
            for s in [args.func] + [x for x in (args.onchip or '').split(',') if x]:
                a, size = elf.sym(s)
                cpu.onchip_code.append((a, a + size))
            if args.copy_to:
                cpu.onchip_code.append((func, func + 0x400))
        cyc = cpu.call(func, *vals)
        results.append(cyc)
        where = 'on-chip' if onchip else 'as built'
        print(f'{where:8} {cyc:12,.0f} cycles  {cyc / CLOCK_HZ * 1000:8.3f} ms'
              f'  {cpu.insns:,} insns  DMA {cpu.dma_cycles * OVERHEAD:,.0f}')
        if args.profile:
            tot = sum(cpu.split.values())
            for k, v in sorted(cpu.split.items(), key=lambda kv: -kv[1]):
                if v / tot >= 0.005:
                    print(f'      {k:26} {v / tot:6.1%}')
    print(f'on-chip saves {1 - results[1] / results[0]:.1%}')
    return 0


TX = re.compile(rb'\[Serial\] port0 tx ([0-9A-Fa-f]{2})')

# One frame of the game's main loop (platform/lp_main.c), less the flip,
# which only waits for the screen.
FRAME_CALLS = ('LP_FbClear', 'LP_GameStep', 'LP_StripDraw', 'LP_TextBlit',
               'LP_VideoBlit')


def dumps(log):
    """The dumps (platform/lp_main.c, LP_COST_DUMP) out of a LoopyMSE
    --verbose serial log: a list of {address: bytes}, one a frame."""
    data = bytes(int(m.group(1), 16) for m in TX.finditer(open(log, 'rb').read()))
    out = []
    blocks = {}
    at = 0
    while True:
        nxt = data.find(b'COSTDUMP ', at)
        end = data.find(b'COSTEND\n', at)
        if end >= 0 and (nxt < 0 or end < nxt):
            out.append(blocks)
            blocks = {}
            at = end + 8
            continue
        if nxt < 0:
            break
        eol = data.index(b'\n', nxt)
        _, addr, n = data[nxt:eol].split()
        addr, n = int(addr, 16), int(n)
        body = data[eol + 1:eol + 1 + n]
        if len(body) != n:
            raise SystemExit(f'{log}: block at {addr:08X} has {len(body)} of {n} bytes')
        blocks[addr] = body
        at = eol + 1 + n
    if not out:
        raise SystemExit(f'{log}: no whole COSTDUMP')
    return out


def dump_blocks(log):
    """The first dump in a log."""
    return dumps(log)[0]


def frame(args):
    elf = Elf(args.elf)
    every = dumps(args.log)
    if len(every) > 1:
        totals = []
        for i, blocks in enumerate(every):
            totals.append(run_frame(elf, blocks, args, quiet=True))
            print(f'dump {i}: {totals[-1] / CLOCK_HZ * 1000:6.2f} ms')
        print(f'mean {sum(totals) / len(totals) / CLOCK_HZ * 1000:.2f} ms,'
              f' worst {max(totals) / CLOCK_HZ * 1000:.2f}; dump {args.dump} in full:')
    run_frame(elf, every[args.dump], args)
    return 0


def run_frame(elf, blocks, args, quiet=False):
    cpu = Cpu(elf)
    for addr, body in blocks.items():
        cpu.poke(addr, body)
    cpu.vdp[0x5E001] = 0 if args.slow_bitmap else 1
    for s in [x for x in (args.onchip or '').split(',') if x]:
        a, size = elf.sym(s)
        cpu.onchip_code.append((a, a + size))
    if args.counts:
        cpu.by_pc = {}
    total = 0.0
    calls = []
    for name in FRAME_CALLS:
        before = dict(cpu.by_func)
        if name == 'LP_StripDraw':
            cpu.call('LP_GameCtx')
            ctx = cpu.r[0]
            cpu.call('LP_GameGlobals')
            glob = cpu.r[0]
            before = dict(cpu.by_func)
            cyc = cpu.call(name, ctx, glob)
        elif name == 'LP_GameStep':
            cyc = cpu.call(name, 0, 0)
        else:
            cyc = cpu.call(name)
        total += cyc
        own = {k: (v - before.get(k, 0.0)) * OVERHEAD for k, v in cpu.by_func.items()
               if v - before.get(k, 0.0) > 0}
        calls.append((name, cyc, own))
    if quiet:
        return total
    print(f'frame: {total:,.0f} cycles, {total / CLOCK_HZ * 1000:.2f} ms'
          f' (a field is 16.7)')
    for name, cyc, own in calls:
        print(f'  {name:14} {cyc / CLOCK_HZ * 1000:7.2f} ms')
        for k, v in sorted(own.items(), key=lambda kv: -kv[1])[:args.top]:
            if v / CLOCK_HZ * 1000 >= 0.05:
                print(f'      {k:30} {v / CLOCK_HZ * 1000:7.2f} ms')
    if args.counts:
        with open(args.counts, 'w') as f:
            for pc in sorted(cpu.by_pc):
                f.write(f'{pc:08x} {cpu.by_pc[pc]}\n')
    print('spent on:')
    tot = sum(cpu.split.values())
    for k, v in sorted(cpu.split.items(), key=lambda kv: -kv[1]):
        if v / tot >= 0.01:
            print(f'  {k:26} {v / tot:6.1%}')
    if cpu.bios_calls:
        print('  BIOS calls, not charged:',
              ', '.join(f'{a:08X} x{n}' for a, n in sorted(cpu.bios_calls.items())))
    print('by routine, the whole frame:')
    tot = {}
    for _, _, own in calls:
        for k, v in own.items():
            tot[k] = tot.get(k, 0.0) + v
    for k, v in sorted(tot.items(), key=lambda kv: -kv[1])[:args.top]:
        a = elf.symbols.get(k, (0, 0))
        where = {0xE: 'rom', 0x9: 'work', 0xF: 'onchip'}.get((a[0] >> 24) & 0xF, '?')
        print(f'  {k:30} {v / CLOCK_HZ * 1000:7.2f} ms  {v / total:6.1%}'
              f'  {where:6} {a[1]:5} B')
    return total


def copytest(args):
    """LP_CopyRam, run in the interpreter, against a plain copy: every even
    length to 200 and some long ones, the source and destination at four
    offsets; nothing outside the destination may change, and the stack
    must come back where it was."""
    import os
    import random
    if not os.path.exists(args.elf):
        print(f'lp_cost: no {args.elf}, copy test skipped')
        return 0
    elf = Elf(args.elf)
    rng = random.Random(7)
    src = bytes(rng.randrange(256) for _ in range(60000))
    lengths = list(range(0, 202, 2)) + [256, 1000, 2048, 49152, 57344]
    bad = 0
    for n in lengths:
        for so, do in ((0, 0), (2, 0), (0, 2), (6, 10)):
            cpu = Cpu(elf)
            s, d = DRAM_BASE + 0x10000 + so, DRAM_BASE + 0x30000 + do
            cpu.poke(DRAM_BASE + 0x10000, src[:n + 16])
            cpu.poke(d - 32, b'\xEE' * (n + 64))
            cpu.call('LP_CopyRam', d, s, n)
            want = b'\xEE' * 32 + src[so:so + n] + b'\xEE' * 32
            if cpu.peek(d - 32, n + 64) != want or cpu.r[15] != elf.sym('__stack_end')[0]:
                bad += 1
                print(f'lp_cost: LP_CopyRam wrong for {n} bytes at offsets {so}, {do}')
    print(f'lp_cost: LP_CopyRam right in {len(lengths) * 4 - bad} of {len(lengths) * 4} cases')
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    sub = ap.add_subparsers(dest='cmd', required=True)
    c = sub.add_parser('check')
    c.add_argument('elf')
    c.add_argument('--tolerance', type=float, default=0.10)
    d = sub.add_parser('decode')
    d.add_argument('elf')
    d.add_argument('bench_h')
    d.add_argument('--onchip')
    d.add_argument('--profile', action='store_true')
    d.add_argument('--counts', metavar='PREFIX',
                   help='write how often each address ran to PREFIX.<routine>.txt')
    k = sub.add_parser('call')
    k.add_argument('elf')
    k.add_argument('func')
    k.add_argument('args', nargs='*', help='numbers, symbols or symbol+offset')
    k.add_argument('--set', action='append', metavar='SYM=VALUE[:SIZE]',
                   help='store VALUE (SIZE bytes, default 4) at SYM first')
    k.add_argument('--onchip', help='more routines to fetch from on-chip RAM')
    k.add_argument('--copy-to', metavar='ADDR',
                   help='run a copy of the routine from ADDR instead')
    k.add_argument('--copy-end', metavar='SYM',
                   help='where the routine ends, if its symbol has no size')
    k.add_argument('--profile', action='store_true')
    t = sub.add_parser('copytest')
    t.add_argument('elf')
    f = sub.add_parser('frame')
    f.add_argument('elf', help='the ELF of the build that made the dump')
    f.add_argument('log', help="LoopyMSE's --verbose log with an LP_COST_DUMP in it")
    f.add_argument('--onchip', help='routines to fetch as if from on-chip RAM')
    f.add_argument('--slow-bitmap', action='store_true',
                   help='the bitmap without its fast mode')
    f.add_argument('--top', type=int, default=25)
    f.add_argument('--counts', metavar='FILE',
                   help='write how often each address ran to FILE')
    f.add_argument('--dump', type=int, default=0,
                   help='which dump to show in full, when the log has several')
    args = ap.parse_args()
    return {'check': check, 'decode': decode, 'call': call,
            'copytest': copytest, 'frame': frame}[args.cmd](args)


if __name__ == '__main__':
    sys.exit(main())
