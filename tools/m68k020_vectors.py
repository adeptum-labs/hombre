#!/usr/bin/env python3
#
# The Hombre Operating System.
# Copyright © 2026 Adam Waldenberg and Adeptum AB.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
# Website: https://www.adeptum.se
# Contact: info@adeptum.se
#

"""68020 reference results, taken from an emulated A1200 in FS-UAE.

    m68k020_vectors.py generate [group...]   list the cases of the groups
    m68k020_vectors.py capture [group...]    run them and write the fixtures

Without groups, all of them. capture puts the cases on a boot disk with
tools/m68k/vecrun020.s, runs it in FS-UAE under Xvfb and writes
tests/fixtures/m68k020/<group>.txt from what comes back on the serial port.
The cases come from a seeded generator, so a second capture gives the same
files.
"""

import argparse
import os
import random
import re
import signal
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build" / "m68k020"
FIXTURES = ROOT / "tests" / "fixtures" / "m68k020"
RUNNER = ROOT / "tools" / "m68k" / "vecrun020.s"

CODE = 0x10000
STACK = 0x47F00
SENTINEL_VECTOR = 47  # TRAP #15, which fills everything around the code
CODE_WORDS = 11
ADF_BYTES = 901120

EDGES = [0, 1, 2, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF, 0x10000,
         0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFFE, 0x12345678]


def u32(v):
    return v & 0xFFFFFFFF


def signed(v, bits):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v >> (bits - 1) else v


def longs(v):
    return [(v >> 16) & 0xFFFF, v & 0xFFFF]


class Case:
    """One instruction (or a few) with the state it starts from."""

    def __init__(self, rng):
        self.rng = rng
        self.code = []
        self.d = [self.value() for _ in range(8)]
        self.a = [0x40200 + 0x400 * i for i in range(7)] + [STACK]
        self.sr = 0x2700 | rng.randrange(32)
        self.windows = {}
        # CCR bits the manual leaves undefined: when the instruction ends,
        # when it takes an exception, and when it ends with V set.
        self.undef = 0
        self.undef_trap = 0
        self.undef_overflow = None

    def value(self):
        if self.rng.random() < 0.5:
            return self.rng.choice(EDGES)
        return self.rng.getrandbits(32)

    def window(self, at, length):
        """Random bytes at [at, at + length), which the result lists."""
        length += length & 1
        self.windows[at] = bytearray(self.rng.randbytes(length))

    def poke(self, at, data):
        """Puts bytes into the window that holds the address."""
        for start, bytes_ in self.windows.items():
            if start <= at and at + len(data) <= start + len(bytes_):
                bytes_[at - start:at - start + len(data)] = data
                return
        raise ValueError(f"no window at {at:08X}")


def move_op(size):
    return {1: 0x1000, 2: 0x3000, 4: 0x2000}[size]


def size_code(size):
    return {1: 0, 2: 1, 4: 2}[size]


# --- groups -----------------------------------------------------------------

def harness(rng, n):
    c = Case(rng)
    if n % 2 == 0:
        c.code = [0x203C] + longs(c.value())  # move.l #imm,d0
    else:
        c.code = [0xD041]  # add.w d1,d0
    return c


def index_value(c, index_is_a, reg, long_index, wanted):
    """Sets the index register so that it reads as wanted."""
    if long_index:
        value = u32(wanted)
    else:
        value = (c.rng.getrandbits(16) << 16) | (wanted & 0xFFFF)
    (c.a if index_is_a else c.d)[reg] = value


def pick_index(rng):
    index_is_a = rng.random() < 0.4
    reg = rng.randrange(1, 6)
    return index_is_a, reg, rng.random() < 0.5, rng.randrange(4)


def ea_instruction(c, mode_reg, ext):
    """A load, a store or LEA through the operand; returns its size."""
    kind = c.rng.randrange(3)
    size = c.rng.choice([1, 2, 4])
    if kind == 2 and mode_reg == 0x3B:
        kind = 0  # nothing stores through the pc
    if kind == 0:
        c.code = [move_op(size) | (7 << 9) | mode_reg] + ext  # move <ea>,d7
    elif kind == 1:
        c.code = [0x4DC0 | mode_reg] + ext  # lea <ea>,a6
    else:
        mode, reg = mode_reg >> 3, mode_reg & 7
        c.code = [move_op(size) | (reg << 9) | (mode << 6) | 7] + ext  # move d7,<ea>
    return size


def ea_brief(rng, n):
    c = Case(rng)
    index_is_a, reg, long_index, scale = pick_index(rng)
    index = rng.randrange(-64, 64)
    disp = rng.randrange(-128, 128)
    index_value(c, index_is_a, reg, long_index, index)
    target = c.a[0] + (index << scale) + disp
    c.window(target - 8 & ~1, 20)
    ext = (index_is_a << 15) | (reg << 12) | (long_index << 11) | (scale << 9) | (disp & 0xFF)
    ea_instruction(c, 0x30, [ext])
    return c


def full_operand(c, indirect):
    """An operand with a full extension word; returns (mode_reg, words)."""
    rng = c.rng
    while True:
        index_is_a, reg, long_index, scale = pick_index(rng)
        base_suppressed = rng.random() < 0.2
        index_suppressed = rng.random() < 0.2
        pc_based = rng.random() < 0.15
        bd_size = rng.choice([1, 2, 3])
        post = False
        od_size = 0
        if indirect:
            post = not index_suppressed and rng.random() < 0.5
            od_size = rng.choice([1, 2, 3])
        if pc_based:
            bd_size = 3
        elif base_suppressed and bd_size != 3 and (index_suppressed or not long_index
                                                   or scale != 0 or post):
            continue
        break

    index = 0 if index_suppressed else rng.randrange(-64, 64)
    scaled = index << scale
    target = 0x42000 + rng.randrange(0, 0x200)
    pointer_at = 0x44000 + rng.randrange(0, 0x200)
    # What base, displacement and a pre-index must add up to.
    wanted = pointer_at if indirect else target
    before = 0 if post else scaled

    # The address of the extension word: one opcode word comes before it.
    pc_base = CODE + 2
    base_value = c.a[0]
    bd = 0
    if bd_size == 2:
        bd = rng.randrange(-0x100, 0x100)
    if pc_based:
        bd = u32(wanted - (0 if base_suppressed else pc_base) - before)
    elif bd_size == 3 and (base_suppressed or rng.random() < 0.5):
        bd = u32(wanted - (0 if base_suppressed else base_value) - before)
    elif not base_suppressed:
        c.a[0] = u32(wanted - bd - before)
    else:
        # Only the index is left to carry the address: long, unscaled.
        index = u32(wanted - bd)
        scaled = index

    if not index_suppressed:
        index_value(c, index_is_a, reg, long_index, index)

    outer = 0
    if indirect:
        if od_size == 2:
            outer = rng.randrange(-0x100, 0x100)
        elif od_size == 3:
            outer = rng.getrandbits(32)
        pointer = u32(target - outer - (scaled if post else 0))
        c.window(pointer_at - 4 & ~1, 12)
        c.poke(pointer_at, struct.pack(">I", pointer))
    c.window(target - 8 & ~1, 20)

    iis = (od_size + (4 if post else 0)) if indirect else 0
    ext = ((index_is_a << 15) | (reg << 12) | (long_index << 11) | (scale << 9) | 0x100
           | (base_suppressed << 7) | (index_suppressed << 6) | (bd_size << 4) | iis)
    words = [ext]
    if bd_size == 2:
        words.append(bd & 0xFFFF)
    elif bd_size == 3:
        words += longs(u32(bd))
    if od_size == 2:
        words.append(outer & 0xFFFF)
    elif od_size == 3:
        words += longs(u32(outer))
    return (0x3B if pc_based else 0x30), words


def ea_full(rng, n):
    c = Case(rng)
    mode_reg, words = full_operand(c, False)
    ea_instruction(c, mode_reg, words)
    return c


def ea_indirect(rng, n):
    c = Case(rng)
    mode_reg, words = full_operand(c, True)
    ea_instruction(c, mode_reg, words)
    return c


def misaligned(rng, n):
    c = Case(rng)
    at = 0x42001 + 2 * rng.randrange(64)
    c.a[0] = at
    size = rng.choice([2, 4])
    kind = rng.randrange(6)
    if kind == 0:
        c.code = [move_op(size) | (7 << 9) | 0x10]  # move (a0),d7
        c.window(at - 3, 16)
    elif kind == 1:
        c.code = [move_op(size) | 0x0080 | 7]  # move d7,(a0)
        c.window(at - 3, 16)
    elif kind == 2:
        c.code = [0xD150 | (size_code(size) - 1) << 6]  # add d0,(a0)
        c.window(at - 3, 16)
    elif kind == 3:
        c.code = [move_op(size) | (7 << 9) | 0x18]  # move (a0)+,d7
        c.window(at - 3, 16)
    elif kind == 4:
        c.code = [0x48E0 | ((size == 4) << 6), 0xC000]  # movem d0-d1,-(a0)
        c.window(at - 11, 20)
    else:
        c.code = [0x4CD0 | ((size == 4) << 6), 0x000C]  # movem (a0),d2-d3
        c.window(at - 3, 16)
    return c


def bcc_long(rng, n):
    c = Case(rng)
    cond = rng.randrange(16)
    disp = 2 * rng.randrange(8, 0x400)
    if rng.random() < 0.5:
        disp = -disp
    c.code = [0x60FF | (cond << 8)] + longs(u32(disp))
    if cond == 1:  # bsr pushes
        c.window(STACK - 4, 8)
    return c


def extb(rng, n):
    c = Case(rng)
    c.code = [0x49C0 | rng.randrange(8)]
    return c


def move_ccr(rng, n):
    c = Case(rng)
    if rng.random() < 0.5:
        c.code = [0x42C0 | rng.randrange(8)]
    else:
        c.code = [0x42D0]  # move ccr,(a0)
        c.window(c.a[0] - 4, 12)
    return c


def tst_cmpi(rng, n):
    c = Case(rng)
    size = rng.choice([2, 4])
    bits = size_code(size) << 6
    imm = [c.value() & 0xFFFF] if size == 2 else longs(c.value())
    kind = rng.randrange(4)
    if kind == 0:
        reg = rng.randrange(7)
        c.a[reg] = c.value()
        c.code = [0x4A08 | bits | reg]  # tst an
    elif kind == 1:
        c.code = [0x4A3C | bits] + imm  # tst #imm
    else:
        target = 0x12000 + 2 * rng.randrange(64)
        c.window(target - 4, 12)
        if kind == 2:
            c.code = [0x4A3A | bits, (target - (CODE + 2)) & 0xFFFF]  # tst d16(pc)
        else:
            at = CODE + 2 + 2 * len(imm)
            c.code = [0x0C3A | bits] + imm + [(target - at) & 0xFFFF]  # cmpi #imm,d16(pc)
            if rng.random() < 0.5:
                c.poke(target, (imm[0].to_bytes(2, "big") if size == 2
                                else struct.pack(">HH", *imm)))
    return c


def link_rtd(rng, n):
    c = Case(rng)
    if n % 2 == 0:
        reg = rng.randrange(7)
        disp = -4 * rng.randrange(0, 64)
        c.a[reg] = c.value()
        c.code = [0x4808 | reg] + longs(u32(disp))
        c.window(STACK - 4, 8)
    else:
        disp = 4 * rng.randrange(2, 32)
        c.code = [0x4E74, disp]
        c.window(STACK, 8)
        c.poke(STACK, struct.pack(">I", CODE + 0x200 + 2 * rng.randrange(64)))
    return c


def chk_long(rng, n):
    c = Case(rng)
    if rng.random() < 0.5:
        bound = rng.randrange(0, 1000)
        c.d[1] = bound
        c.d[0] = u32(rng.randrange(-100, 1100))
    c.code = [0x4101]  # chk.l d1,d0
    c.undef = 0x0F
    c.undef_trap = 0x07
    return c


def trapcc(rng, n):
    c = Case(rng)
    cond = rng.randrange(16)
    form = rng.choice([2, 3, 4])
    c.code = [0x50F8 | (cond << 8) | form]
    if form == 2:
        c.code.append(rng.getrandbits(16))
    elif form == 3:
        c.code += longs(rng.getrandbits(32))
    return c


def mull(rng, n):
    c = Case(rng)
    is_signed = rng.random() < 0.5
    wide = rng.random() < 0.5
    low = rng.randrange(8)
    high = rng.choice([r for r in range(8) if r != low])
    source = rng.randrange(8)
    c.code = [0x4C00 | source, (low << 12) | (is_signed << 11) | (wide << 10) | high]
    return c


def divl(rng, n):
    c = Case(rng)
    is_signed = rng.random() < 0.5
    wide = rng.random() < 0.4
    quotient = rng.randrange(8)
    remainder = rng.randrange(8)
    if wide:
        remainder = rng.choice([r for r in range(8) if r != quotient])
    source = rng.randrange(8)
    if rng.random() < 0.5:
        c.d[source] = u32(rng.choice([0, 1, 2, 3, 7, -1, -2, -7, 1000, 0x10000]))
    if wide and rng.random() < 0.5 and remainder != source:
        c.d[remainder] = u32(rng.choice([0, 1, -1, 2]))
    c.code = [0x4C40 | source, (quotient << 12) | (is_signed << 11) | (wide << 10) | remainder]
    c.undef_trap = 0x0E
    c.undef_overflow = 0x0C
    return c


def bounds(rng, n):
    c = Case(rng)
    size = rng.choice([1, 2, 4])
    check = rng.random() < 0.5
    is_a = rng.random() < 0.4
    reg = rng.randrange(1, 6)
    mask = (1 << (8 * size)) - 1
    small = rng.random() < 0.7
    pick = (lambda: u32(rng.randrange(-120, 120))) if small else c.value
    lower, upper, value = pick() & mask, pick() & mask, pick()
    if rng.random() < 0.2:
        value = u32(signed(rng.choice([lower, upper]), 8 * size))
    (c.a if is_a else c.d)[reg] = value
    c.window(c.a[0], 8)
    c.poke(c.a[0], lower.to_bytes(size, "big") + upper.to_bytes(size, "big"))
    c.code = [0x00D0 | (size_code(size) << 9),
              (is_a << 15) | (reg << 12) | (check << 11)]
    c.undef = 0x0A
    c.undef_trap = 0x0A
    return c


def pack_unpk(rng, n):
    c = Case(rng)
    unpack = rng.random() < 0.5
    memory = rng.random() < 0.6
    source = rng.randrange(8)
    dest = rng.randrange(8)
    c.code = [0x8140 + (0x40 if unpack else 0) | (dest << 9) | (memory << 3) | source,
              rng.getrandbits(16)]
    if not memory:
        return c
    reads = 1 if unpack else 2
    writes = 2 if unpack else 1
    if 7 in (source, dest):
        # Nothing below where A7 ends up survives the sentinel's frame.
        down = (2 * reads if source == 7 else 0) + (2 * writes if dest == 7 else 0)
        c.window(STACK - down, down)
    for reg in {source, dest} - {7}:
        c.window(c.a[reg] - 8, 8)
    return c


def field_word(c, with_register, memory):
    rng = c.rng
    reg = rng.randrange(8) if with_register else 0
    offset_in_reg = rng.random() < 0.5
    width_in_reg = rng.random() < 0.5
    if offset_in_reg:
        offset = rng.randrange(8)
        c.d[offset] = u32(rng.randrange(-100, 100) if memory or rng.random() < 0.7
                          else c.value())
    else:
        offset = rng.randrange(32)
    if width_in_reg:
        width = rng.randrange(8)
        if not (offset_in_reg and width == offset):
            c.d[width] = c.value() if rng.random() < 0.5 else rng.randrange(33)
    else:
        width = rng.randrange(32)
    return (reg << 12) | (offset_in_reg << 11) | (offset << 6) | (width_in_reg << 5) | width


def bf_reg(rng, n):
    c = Case(rng)
    kind = n % 8
    ext = field_word(c, kind in (1, 3, 5, 7), False)
    c.code = [0xE8C0 | (kind << 8) | rng.randrange(8), ext]
    return c


def bf_mem(rng, n):
    c = Case(rng)
    kind = n % 8
    c.a[0] = 0x42000 + rng.randrange(64)
    ext = field_word(c, kind in (1, 3, 5, 7), True)
    c.window(c.a[0] - 16 & ~1, 40)
    c.code = [0xE8D0 | (kind << 8), ext]
    return c


def cas(rng, n):
    c = Case(rng)
    size = rng.choice([1, 2, 4])
    compare, update = rng.randrange(8), rng.randrange(8)
    c.a[0] = 0x42000 + (rng.randrange(64) & ~(size - 1))
    c.window(c.a[0] - 4 & ~1, 12)
    if rng.random() < 0.5:
        c.poke(c.a[0], (c.d[compare] & ((1 << (8 * size)) - 1)).to_bytes(size, "big"))
    c.code = [{1: 0x0AD0, 2: 0x0CD0, 4: 0x0ED0}[size], (update << 6) | compare]
    return c


def cas2(rng, n):
    c = Case(rng)
    size = rng.choice([2, 4])
    regs = rng.sample(range(8), 4)  # the two Dc and the two Du
    first = 0x42000 + 4 * rng.randrange(16)
    second = 0x44000 + 4 * rng.randrange(16)
    c.a[1], c.a[2] = first, second
    c.window(first - 4, 12)
    c.window(second - 4, 12)
    outcome = rng.randrange(3)  # both match, the first differs, the second does
    mask = (1 << (8 * size)) - 1
    if outcome != 1:
        c.poke(first, (c.d[regs[0]] & mask).to_bytes(size, "big"))
    if outcome != 2:
        c.poke(second, (c.d[regs[1]] & mask).to_bytes(size, "big"))
    c.code = [0x0CFC if size == 2 else 0x0EFC,
              0x9000 | (regs[2] << 6) | regs[0],
              0xA000 | (regs[3] << 6) | regs[1]]
    return c


def movec_moves(rng, n):
    c = Case(rng)
    if n % 2 == 0:
        control = rng.choice([0x000, 0x001, 0x800])  # sfc, dfc, usp
        source, dest = rng.randrange(8), rng.randrange(8)
        c.code = [0x4E7B, (source << 12) | control, 0x4E7A, (dest << 12) | control]
    else:
        size = rng.choice([1, 2, 4])
        is_a = rng.random() < 0.4
        reg = rng.randrange(1, 6)
        to_memory = rng.random() < 0.5
        c.window(c.a[0] - 4, 12)
        c.code = [0x0E10 | (size_code(size) << 6),
                  (is_a << 15) | (reg << 12) | (to_memory << 11)]
    return c


def frames(rng, n):
    c = Case(rng)
    kind = n % 8
    if kind == 0:
        c.code = [0x4E40 | rng.randrange(15)]  # trap #n
    elif kind == 1:
        c.code = [0xF200 | rng.randrange(64), 0]  # line F
    elif kind == 2:
        c.sr &= ~0x2000
        c.code = [0x46C0]  # move d0,sr in user mode
    elif kind == 3:
        c.d[0] = u32(-1)
        c.d[1] = 10
        c.code = [0x4181]  # chk.w d1,d0
        c.undef_trap = 0x07
    elif kind == 4:
        c.d[0] = 20
        c.window(c.a[0], 8)
        c.poke(c.a[0], struct.pack(">II", 1, 10))
        c.code = [0x04D0, 0x0800]  # chk2.l (a0),d0
        c.undef_trap = 0x0A
    elif kind == 5:
        c.d[1] = 0
        c.code = [0x80C1]  # divu.w d1,d0
        c.undef_trap = 0x0F
    elif kind == 6:
        c.sr |= 0x02
        c.code = [0x4E76]  # trapv
    else:
        c.code = [0x50FC]  # trapt
    return c


GROUPS = {
    "harness": (harness, 16, "moves and adds"),
    "ea_brief": (ea_brief, 64, "scaled brief index words"),
    "ea_full": (ea_full, 64, "full extension words"),
    "ea_indirect": (ea_indirect, 64, "memory indirect operands"),
    "misaligned": (misaligned, 64, "words and longs at odd addresses"),
    "bcc_long": (bcc_long, 16, "branches with 32-bit displacements"),
    "extb": (extb, 32, "EXTB.L"),
    "move_ccr": (move_ccr, 32, "MOVE from CCR"),
    "tst_cmpi": (tst_cmpi, 32, "the 68020 modes of TST and CMPI"),
    "link_rtd": (link_rtd, 16, "LINK.L and RTD"),
    "chk_long": (chk_long, 64, "CHK.L"),
    "trapcc": (trapcc, 32, "TRAPcc"),
    "mull": (mull, 128, "MULU.L and MULS.L"),
    "divl": (divl, 128, "DIVU.L and DIVS.L"),
    "bounds": (bounds, 128, "CHK2 and CMP2"),
    "pack_unpk": (pack_unpk, 64, "PACK and UNPK"),
    "bf_reg": (bf_reg, 128, "bit fields in registers"),
    "bf_mem": (bf_mem, 128, "bit fields in memory"),
    "cas": (cas, 64, "CAS"),
    "cas2": (cas2, 32, "CAS2"),
    "movec_moves": (movec_moves, 32, "MOVEC and MOVES"),
    "frames": (frames, 32, "exception frames"),
}


def make_cases(group):
    make, count, _ = GROUPS[group]
    rng = random.Random(f"68020 {group}")
    return [make(rng, n) for n in range(count)]


def hexregs(regs):
    return " ".join(f"{u32(v):08X}" for v in regs)


def describe(n, c):
    lines = [f"case {n}",
             "code " + " ".join(f"{w:04X}" for w in c.code),
             f"init d {hexregs(c.d)} a {hexregs(c.a)} sr {c.sr:04X}"]
    lines += [f"mem {at:08X} {bytes(data).hex().upper()}" for at, data in
              sorted(c.windows.items())]
    return lines


def generate(groups):
    BUILD.mkdir(parents=True, exist_ok=True)
    for group in groups:
        lines = []
        for n, c in enumerate(make_cases(group)):
            lines += describe(n, c) + ["end"]
        path = BUILD / f"{group}.cases"
        path.write_text("\n".join(lines) + "\n")
        print(path)


# --- running them -----------------------------------------------------------

def table_of(cases):
    out = bytearray(struct.pack(">I", len(cases)))
    for c in cases:
        assert 0 < len(c.code) <= CODE_WORDS
        out += struct.pack(">H", len(c.code))
        out += struct.pack(f">{CODE_WORDS}H", *(c.code + [0] * (CODE_WORDS - len(c.code))))
        out += struct.pack(">16I", *(u32(v) for v in c.d + c.a))
        out += struct.pack(">HH", c.sr, len(c.windows))
        for at, data in sorted(c.windows.items()):
            out += struct.pack(">IH", at, len(data)) + data
    return bytes(out)


def assemble(table):
    """The boot disk that runs the table."""
    obj = BUILD / "vecrun020.o"
    elf = BUILD / "vecrun020.elf"
    boot = BUILD / "boot.bin"
    text = BUILD / "text.bin"

    def build(payload_bytes):
        subprocess.run(["m68k-linux-gnu-as", "-m68020", "--defsym",
                        f"PAYLOAD_BYTES={payload_bytes}", "-o", str(obj), str(RUNNER)],
                       check=True)
        subprocess.run(["m68k-linux-gnu-ld", "-Ttext=0x100000", "--section-start=.boot=0",
                        "-e", "0x100000", "-o", str(elf), str(obj)], check=True)
        for section, path in ((".boot", boot), (".text", text)):
            subprocess.run(["m68k-linux-gnu-objcopy", "-O", "binary", "-j", section,
                            str(elf), str(path)], check=True)
        return text.read_bytes()

    payload = build(0x1000) + table
    size = (len(payload) + 511) & ~511
    payload = build(size) + table
    block = bytearray(boot.read_bytes().ljust(1024, b"\0"))
    assert len(block) == 1024
    total = 0
    for (word,) in struct.iter_unpack(">I", block):
        total += word
        total = (total & 0xFFFFFFFF) + (total >> 32)
    block[4:8] = struct.pack(">I", u32(~total))
    disk = bytes(block) + payload.ljust(size, b"\0")
    assert len(disk) <= ADF_BYTES
    adf = BUILD / "vectors.adf"
    adf.write_bytes(disk.ljust(ADF_BYTES, b"\0"))
    return adf


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def run_disk(adf, kickstart, timeout):
    """Boots the disk and returns the lines it sends."""
    port = free_port()
    base = BUILD / "fsuae"
    base.mkdir(parents=True, exist_ok=True)
    config = BUILD / "vectors.fs-uae"
    settings = ["[fs-uae]", "amiga_model = A1200", "cpu = 68020", "accuracy = 1",
                f"base_dir = {base}", f"floppy_drive_0 = {adf}",
                f"serial_port = tcp://127.0.0.1:{port}/wait"]
    if kickstart:
        settings.append(f"kickstart_file = {kickstart}")
    config.write_text("\n".join(settings) + "\n")
    with open(BUILD / "fsuae.log", "wb") as log:
        # A session of its own, so that ending it ends Xvfb and FS-UAE and
        # nothing else.
        emulator = subprocess.Popen(["xvfb-run", "-a", "fs-uae", str(config)], stdout=log,
                                    stderr=subprocess.STDOUT, start_new_session=True)
    try:
        deadline = time.monotonic() + timeout
        link = None
        while link is None:
            try:
                link = socket.create_connection(("127.0.0.1", port), timeout=1)
            except OSError:
                if emulator.poll() is not None or time.monotonic() > deadline:
                    raise SystemExit("FS-UAE never opened its serial port, see "
                                     f"{BUILD / 'fsuae.log'}")
                time.sleep(0.2)
        received = bytearray()
        link.settimeout(1)
        while b"DONE\n" not in received:
            if time.monotonic() > deadline:
                raise SystemExit(f"no answer from FS-UAE after {timeout} s: "
                                 f"{received.count(10)} lines, last "
                                 f"{bytes(received[-200:])!r}")
            try:
                chunk = link.recv(65536)
            except TimeoutError:
                continue
            if not chunk:
                raise SystemExit("FS-UAE closed the serial port")
            received += chunk
        link.close()
    finally:
        if emulator.poll() is None:
            os.killpg(emulator.pid, signal.SIGTERM)
            try:
                emulator.wait(timeout=10)
            except subprocess.TimeoutExpired:
                os.killpg(emulator.pid, signal.SIGKILL)
                emulator.wait()
    return received.decode("ascii", "replace").split("\n")


def result_lines(c, record):
    """The fixture lines for what came back after a case."""
    regs = struct.unpack_from(">16I", record, 2)
    vector, length = struct.unpack_from(">HH", record, 66)
    frame = record[70:70 + length]
    sr, pc = struct.unpack_from(">HI", frame, 0)
    trapped = vector != SENTINEL_VECTOR
    if not trapped:
        pc = u32(pc - 2)  # where the sentinel was met
    lines = [f"final d {hexregs(regs[:8])} a {hexregs(regs[8:])} sr {sr:04X} pc {pc:08X}"]
    at = 70 + length
    for start, data in sorted(c.windows.items()):
        lines.append(f"fmem {start:08X} {record[at:at + len(data)].hex().upper()}")
        at += len(data)
    assert at == len(record), "the record has the wrong length"
    undef = c.undef
    if trapped:
        lines.append(f"trap {vector} {frame.hex().upper()}")
        undef = c.undef_trap
    elif c.undef_overflow is not None and sr & 0x02:
        undef = c.undef_overflow
    lines.append(f"undef {undef:02X}")
    return lines


def capture(groups, kickstart, timeout):
    BUILD.mkdir(parents=True, exist_ok=True)
    FIXTURES.mkdir(parents=True, exist_ok=True)
    for group in groups:
        cases = make_cases(group)
        lines = run_disk(assemble(table_of(cases)), kickstart, timeout)
        # The ROM writes to the serial port too before the disk is read.
        records = [bytes.fromhex(line[1:]) for line in lines
                   if re.fullmatch(r"R[0-9A-F]+", line)]
        if len(records) != len(cases):
            raise SystemExit(f"{group}: {len(records)} results for {len(cases)} cases")
        out = [f"# {group}: {GROUPS[group][2]}, as a 68020 in FS-UAE runs them"]
        for n, (c, record) in enumerate(zip(cases, records)):
            assert struct.unpack_from(">H", record)[0] == n
            out += describe(n, c) + result_lines(c, record) + ["end"]
        (FIXTURES / f"{group}.txt").write_text("\n".join(out) + "\n")
        print(f"{group}: {len(cases)} cases")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("command", choices=["generate", "capture"])
    parser.add_argument("groups", nargs="*", help="default: all")
    parser.add_argument("--kickstart", help="a Kickstart ROM instead of the built-in one")
    parser.add_argument("--timeout", type=int, default=180, help="seconds for one group")
    args = parser.parse_args()
    groups = args.groups or list(GROUPS)
    for group in groups:
        if group not in GROUPS:
            parser.error(f"no group {group}")
    if args.command == "generate":
        generate(groups)
    else:
        capture(groups, args.kickstart, args.timeout)


if __name__ == "__main__":
    sys.exit(main())
