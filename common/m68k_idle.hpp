/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Website: https://www.adeptum.se
 * Contact: info@adeptum.se
 */

#pragma once

#include "m68k_cpu.hpp"
#include "m68k_decode.hpp"
#include "types.hpp"

// Loops that only wait: a program that polls the beam, a hardware port or a
// flag another task sets runs a test and a branch back to it until the test
// comes out differently. Such a loop is recognised from the two instructions
// alone, and its outcome can be worked out without running it.

namespace hombre::m68k {

// Whether a condition holds for a CCR nibble (C bit 0, V 1, Z 2, N 3).
constexpr bool cond_holds(u32 cond, u32 ccr) {
    const bool c = (ccr & 1) != 0;
    const bool v = (ccr & 2) != 0;
    const bool z = (ccr & 4) != 0;
    const bool n = (ccr & 8) != 0;
    switch (cond) {
    case 0: return true;
    case 1: return false;
    case 2: return !c && !z;
    case 3: return c || z;
    case 4: return !c;
    case 5: return c;
    case 6: return !z;
    case 7: return z;
    case 8: return !v;
    case 9: return v;
    case 10: return !n;
    case 11: return n;
    case 12: return n == v;
    case 13: return n != v;
    case 14: return !z && n == v;
    default: return z || n != v;
    }
}

// A loop that only waits: a block of one test and a Bcc back to the test,
// which changes nothing but the condition codes.
struct IdleLoop {
    u32 pc;      // the test's address, the block's start
    Insn test;
    u8 cond;     // the Bcc's condition, 2 to 15
};

// One operand of the test, worked out with the registers: a value (an
// immediate or a register), or the address of the memory it reads.
struct IdleOperand {
    bool memory;
    u32 value;   // the value, or the address under the mask
};

namespace detail {

// The modes a waiting test may read memory through: those that leave every
// register as it is and need no index.
inline bool idle_memory(Mode mode) {
    return mode == Mode::AbsW || mode == Mode::AbsL || mode == Mode::AnInd ||
           mode == Mode::AnDisp;
}

inline bool idle_data(Mode mode) {
    return mode == Mode::Dn || idle_memory(mode);
}

inline bool idle_test(const Insn& test, u32 cond) {
    switch (test.op) {
    case Op::CMP:
        return test.dst.mode == Mode::Dn &&
               (idle_data(test.src.mode) || test.src.mode == Mode::Imm ||
                (test.src.mode == Mode::An && test.size != Size::Byte));
    case Op::CMPI:
        return test.src.mode == Mode::Imm && idle_data(test.dst.mode);
    case Op::TST:
        return idle_data(test.dst.mode);
    case Op::BTST:
        // BTST sets Z alone: only NE and EQ look at nothing else.
        return (test.src.mode == Mode::Imm || test.src.mode == Mode::Dn) &&
               idle_data(test.dst.mode) && (cond == 6 || cond == 7);
    default:
        return false;
    }
}

inline bool idle_operand(const Ea& ea, Size size, const CpuState& cpu, u32 address_mask,
                         IdleOperand& out) {
    switch (ea.mode) {
    case Mode::Dn: out = {false, cpu.d[ea.reg]}; return true;
    case Mode::An: out = {false, cpu.a[ea.reg]}; return true;
    case Mode::Imm: out = {false, ea.value}; return true;
    case Mode::None: out = {false, 0}; return true;
    case Mode::AbsW:
    case Mode::AbsL: out = {true, ea.value & address_mask}; break;
    case Mode::AnInd: out = {true, cpu.a[ea.reg] & address_mask}; break;
    case Mode::AnDisp: out = {true, (cpu.a[ea.reg] + ea.value) & address_mask}; break;
    default: return false;
    }
    // An odd word or long would fault rather than wait.
    return size == Size::Byte || (out.value & 1) == 0;
}

}

// Whether test, at pc, and branch, at branch_at right after it, make a loop
// that only waits, which out then describes.
inline bool idle_loop_of(u32 pc, const Insn& test, const Insn& branch, u32 branch_at,
                         IdleLoop& out) {
    if (branch.op != Op::Bcc || branch.cond < 2 || branch_at + 2 + branch.dst.value != pc ||
        branch_at != pc + 2u * test.words || !detail::idle_test(test, branch.cond)) {
        return false;
    }
    out = IdleLoop{pc, test, branch.cond};
    return true;
}

// The test's operands with the registers as cpu has them; false when a word
// or long it reads is at an odd address.
inline bool idle_operands(const IdleLoop& loop, const CpuState& cpu, u32 address_mask,
                          IdleOperand& src, IdleOperand& dst) {
    return detail::idle_operand(loop.test.src, loop.test.size, cpu, address_mask, src) &&
           detail::idle_operand(loop.test.dst, loop.test.size, cpu, address_mask, dst);
}

// The bytes of an operand the test reads.
inline u32 idle_read_bytes(const IdleLoop& loop) {
    switch (loop.test.size) {
    case Size::Byte: return 1;
    case Size::Word: return 2;
    default: return 4;
    }
}

// Whether the loop goes round again when the test's operands have the values
// src and dst; TST looks at dst alone.
inline bool idle_loop_keeps(const IdleLoop& loop, u32 src, u32 dst) {
    if (loop.test.op == Op::BTST) {
        const u32 bits = loop.test.dst.mode == Mode::Dn ? 32 : 8;
        const bool z = ((dst >> (src % bits)) & 1) == 0;
        return cond_holds(loop.cond, z ? 4 : 0);
    }
    const u32 bytes = idle_read_bytes(loop);
    const u32 mask = bytes == 4 ? ~0u : (1u << (bytes * 8)) - 1;
    const u32 msb = 1u << (bytes * 8 - 1);
    const u32 d = dst & mask;
    if (loop.test.op == Op::TST) {
        const u32 ccr = ((d & msb) != 0 ? 8u : 0u) | (d == 0 ? 4u : 0u);
        return cond_holds(loop.cond, ccr);
    }
    const u32 s = src & mask;
    const u32 result = (d - s) & mask;
    const bool c = s > d;
    const bool v = ((d ^ s) & (d ^ result) & msb) != 0;
    const bool n = (result & msb) != 0;
    const bool z = result == 0;
    const u32 ccr = (n ? 8u : 0u) | (z ? 4u : 0u) | (v ? 2u : 0u) | (c ? 1u : 0u);
    return cond_holds(loop.cond, ccr);
}

// Longer loops that only wait: straight-line code from a first instruction up
// to a branch back to it, whose other branches all leave the loop. A turn
// reads memory, may overwrite data registers with what it worked out from
// that this turn, and may store constants; it reads no register a turn
// before it wrote. So a turn that goes round again with memory as it was
// leaves everything as the turn before it did, and it can be worked out
// without running it.
inline constexpr u32 kIdleRunInsns = 32;

struct IdleRun {
    u32 pc;     // the first instruction's address
    u32 end;    // the address right after the branch back
    u32 count;  // instructions, the branch back last
    Insn insns[kIdleRunInsns];
};

// What a turn of a longer loop does: go round again, leave the loop, or
// what it reads or stores cannot be worked out here.
enum class IdleTurn : u8 { Round, Leaves, Unknown };

namespace detail {

inline u32 run_bytes(Size size) {
    switch (size) {
    case Size::Byte: return 1;
    case Size::Word: return 2;
    case Size::Long: return 4;
    default: return 0;
    }
}

// The flags a condition looks at: C 1, V 2, Z 4, N 8.
constexpr u32 cond_flags(u32 cond) {
    switch (cond) {
    case 0:
    case 1: return 0;
    case 2:
    case 3: return 5;
    case 4:
    case 5: return 1;
    case 6:
    case 7: return 4;
    case 8:
    case 9: return 2;
    case 10:
    case 11: return 8;
    case 12:
    case 13: return 10;
    default: return 14;
    }
}

inline bool run_source(const Ea& ea, Size size) {
    return idle_data(ea.mode) || ea.mode == Mode::Imm || (ea.mode == Mode::An && size != Size::Byte);
}

// What one instruction of a longer loop does with the data registers and
// the flags. read and read_bytes: the register it reads and how much, the
// source's first, then the destination's; writes: the bytes it writes of
// dst's register; flags: those it sets. False for an instruction no longer
// loop may have.
struct RunUse {
    i32 read[2];
    u32 read_bytes[2];
    i32 write;
    u32 write_bytes;
    u32 flags;
    bool stores;
};

inline bool run_use(const Insn& in, RunUse& use) {
    use = RunUse{{-1, -1}, {0, 0}, -1, 0, 15, false};
    const u32 bytes = run_bytes(in.size);
    const bool dst_dn = in.dst.mode == Mode::Dn;
    const auto read_src = [&](u32 n) {
        if (in.src.mode == Mode::Dn) {
            use.read[0] = in.src.reg;
            use.read_bytes[0] = n;
        }
    };
    const auto read_dst = [&](u32 n) {
        if (dst_dn) {
            use.read[1] = in.dst.reg;
            use.read_bytes[1] = n;
        }
    };
    const auto write_dst = [&](u32 n) {
        use.write = in.dst.reg;
        use.write_bytes = n;
    };
    switch (in.op) {
    case Op::NOP:
        use.flags = 0;
        return true;
    case Op::TST:
        read_dst(bytes);
        return idle_data(in.dst.mode);
    case Op::CMP:
        read_src(bytes);
        read_dst(bytes);
        return dst_dn && run_source(in.src, in.size);
    case Op::CMPI:
        read_dst(bytes);
        return in.src.mode == Mode::Imm && idle_data(in.dst.mode);
    case Op::BTST:
        // The bit number is taken modulo 8 or 32.
        read_src(1);
        read_dst(4);
        use.flags = 4;
        return (in.src.mode == Mode::Imm || in.src.mode == Mode::Dn) && idle_data(in.dst.mode);
    case Op::MOVE:
        if (dst_dn) {
            read_src(bytes);
            write_dst(bytes);
            return run_source(in.src, in.size);
        }
        use.stores = true;
        return in.src.mode == Mode::Imm && idle_memory(in.dst.mode);
    case Op::MOVEQ:
        write_dst(4);
        return dst_dn;
    case Op::CLR:
        if (dst_dn) {
            write_dst(bytes);
            return true;
        }
        use.stores = true;
        return idle_memory(in.dst.mode);
    case Op::ADD:
    case Op::SUB:
    case Op::AND:
    case Op::OR:
    case Op::EOR:
        read_src(bytes);
        read_dst(bytes);
        write_dst(bytes);
        return dst_dn && run_source(in.src, in.size);
    case Op::ADDI:
    case Op::SUBI:
    case Op::ANDI:
    case Op::ORI:
    case Op::EORI:
    case Op::ADDQ:
    case Op::SUBQ:
        read_dst(bytes);
        write_dst(bytes);
        return dst_dn && in.src.mode == Mode::Imm;
    default:
        return false;
    }
}

// The address a memory operand of a turn names; false for no such operand.
inline bool run_address(const Ea& ea, const CpuState& cpu, u32 address_mask, u32& out) {
    switch (ea.mode) {
    case Mode::AbsW:
    case Mode::AbsL: out = ea.value & address_mask; return true;
    case Mode::AnInd: out = cpu.a[ea.reg] & address_mask; return true;
    case Mode::AnDisp: out = (cpu.a[ea.reg] + ea.value) & address_mask; return true;
    default: return false;
    }
}

inline bool overlaps(u32 a, u32 a_bytes, u32 b, u32 b_bytes) {
    return u64{a} < u64{b} + b_bytes && u64{b} < u64{a} + a_bytes;
}

inline u32 logic_ccr(u32 r, u32 msb) {
    return ((r & msb) != 0 ? 8u : 0u) | (r == 0 ? 4u : 0u);
}

inline u32 add_ccr(u32 d, u32 s, u32 r, u32 mask, u32 msb) {
    const bool c = u64{d} + s > mask;
    const bool v = (~(d ^ s) & (d ^ r) & msb) != 0;
    return logic_ccr(r, msb) | (v ? 2u : 0u) | (c ? 1u : 0u);
}

inline u32 sub_ccr(u32 d, u32 s, u32 r, u32 msb) {
    const bool c = s > d;
    const bool v = ((d ^ s) & (d ^ r) & msb) != 0;
    return logic_ccr(r, msb) | (v ? 2u : 0u) | (c ? 1u : 0u);
}

}

// Whether the code at pc, decoded from code with the address mask, makes a
// longer loop that only waits, which out then describes.
inline bool idle_run_at(const GuestMemory& code, u32 pc, u32 address_mask, IdleRun& out) {
    out = IdleRun{};
    out.pc = pc;
    u32 at = pc;
    u32 exits[kIdleRunInsns];
    u32 exit_count = 0;
    bool closed = false;
    while (out.count < kIdleRunInsns && !closed) {
        Insn in{};
        if (!decode(code, at & address_mask, in)) {
            return false;
        }
        const u32 next = at + 2u * in.words;
        if (in.op == Op::Bcc || in.op == Op::BRA) {
            const u32 target = at + 2 + in.dst.value;
            if (target == pc) {
                closed = true;
            } else if (in.op == Op::Bcc) {
                exits[exit_count++] = target;
            } else {
                return false;
            }
        } else {
            detail::RunUse use{};
            if (!detail::run_use(in, use)) {
                return false;
            }
        }
        out.insns[out.count++] = in;
        at = next;
    }
    if (!closed || out.count < 2) {
        return false;
    }
    out.end = at;
    for (u32 i = 0; i < exit_count; ++i) {
        if (exits[i] - pc < out.end - pc) {
            return false;  // a branch into the loop: no straight line
        }
    }
    // No register is read before this turn wrote it, if any turn does; every
    // branch looks only at flags this turn set.
    u32 written_anywhere = 0;
    for (u32 i = 0; i < out.count; ++i) {
        detail::RunUse use{};
        if (detail::run_use(out.insns[i], use) && use.write >= 0) {
            written_anywhere |= 1u << use.write;
        }
    }
    u32 written[8]{};
    u32 flags = 0;
    for (u32 i = 0; i < out.count; ++i) {
        const Insn& in = out.insns[i];
        if (in.op == Op::Bcc) {
            if ((detail::cond_flags(in.cond) & ~flags) != 0) {
                return false;
            }
            continue;
        }
        if (in.op == Op::BRA) {
            continue;
        }
        detail::RunUse use{};
        (void)detail::run_use(in, use);
        for (u32 k = 0; k < 2; ++k) {
            const i32 r = use.read[k];
            if (r >= 0 && (written_anywhere >> r & 1) != 0 && written[r] < use.read_bytes[k]) {
                return false;
            }
        }
        if (use.write >= 0 && written[use.write] < use.write_bytes) {
            written[use.write] = use.write_bytes;
        }
        flags |= use.flags;
    }
    return true;
}

// Works out one turn of run from cpu's registers. read(address, bytes,
// value) gives memory, false when it cannot; store(address, bytes) says
// whether a store of a constant there may be left out while the loop
// waits. A turn that reads what it stores, or stores into itself, is not
// worked out.
template <typename Read, typename Store>
IdleTurn idle_run_turn(const IdleRun& run, const CpuState& cpu, u32 address_mask, Read&& read,
                       Store&& store) {
    // The stores first: their addresses depend on address registers only,
    // which no turn changes.
    u32 store_at[kIdleRunInsns];
    u32 store_bytes[kIdleRunInsns];
    u32 stores = 0;
    for (u32 i = 0; i < run.count; ++i) {
        const Insn& in = run.insns[i];
        detail::RunUse use{};
        if (in.op == Op::Bcc || in.op == Op::BRA || !detail::run_use(in, use) || !use.stores) {
            continue;
        }
        const u32 bytes = detail::run_bytes(in.size);
        u32 address = 0;
        if (!detail::run_address(in.dst, cpu, address_mask, address) ||
            (bytes > 1 && (address & 1) != 0) ||
            detail::overlaps(address, bytes, run.pc, run.end - run.pc) || !store(address, bytes)) {
            return IdleTurn::Unknown;
        }
        store_at[stores] = address;
        store_bytes[stores] = bytes;
        ++stores;
    }
    u32 d[8];
    for (u32 r = 0; r < 8; ++r) {
        d[r] = cpu.d[r];
    }
    const auto value = [&](const Ea& ea, u32 bytes, u32& out) {
        switch (ea.mode) {
        case Mode::Dn: out = d[ea.reg]; return true;
        case Mode::An: out = cpu.a[ea.reg]; return true;
        case Mode::Imm: out = ea.value; return true;
        default: break;
        }
        u32 address = 0;
        if (!detail::run_address(ea, cpu, address_mask, address) ||
            (bytes > 1 && (address & 1) != 0)) {
            return false;
        }
        for (u32 k = 0; k < stores; ++k) {
            if (detail::overlaps(address, bytes, store_at[k], store_bytes[k])) {
                return false;
            }
        }
        return static_cast<bool>(read(address, bytes, out));
    };
    u32 ccr = 0;
    for (u32 i = 0; i < run.count; ++i) {
        const Insn& in = run.insns[i];
        const bool last = i + 1 == run.count;
        if (in.op == Op::BRA) {
            return IdleTurn::Round;
        }
        if (in.op == Op::Bcc) {
            const bool taken = cond_holds(in.cond, ccr);
            if (last) {
                return taken ? IdleTurn::Round : IdleTurn::Leaves;
            }
            if (taken) {
                return IdleTurn::Leaves;
            }
            continue;
        }
        if (in.op == Op::NOP) {
            continue;
        }
        u32 bytes = detail::run_bytes(in.size);
        if (in.op == Op::MOVEQ || (in.op == Op::BTST && in.dst.mode == Mode::Dn)) {
            bytes = 4;
        }
        const u32 mask = bytes == 4 ? ~0u : (1u << (bytes * 8)) - 1;
        const u32 msb = 1u << (bytes * 8 - 1);
        u32 s = 0;
        u32 t = 0;
        const bool stores_here = (in.op == Op::MOVE || in.op == Op::CLR) && in.dst.mode != Mode::Dn;
        if (in.src.mode != Mode::None && !value(in.src, in.op == Op::BTST ? 1 : bytes, s)) {
            return IdleTurn::Unknown;
        }
        const bool reads_dst = in.op != Op::MOVE && in.op != Op::MOVEQ && in.op != Op::CLR;
        if (reads_dst && !value(in.dst, bytes, t)) {
            return IdleTurn::Unknown;
        }
        s &= in.op == Op::MOVEQ ? ~0u : mask;
        t &= mask;
        u32 r = 0;
        switch (in.op) {
        case Op::TST: ccr = detail::logic_ccr(t, msb); continue;
        case Op::CMP:
        case Op::CMPI: ccr = detail::sub_ccr(t, s, (t - s) & mask, msb); continue;
        case Op::BTST:
            // Z alone: N, V and C stay as they were.
            ccr = (ccr & ~4u) | (((t >> (s % (bytes * 8))) & 1) == 0 ? 4u : 0u);
            continue;
        case Op::MOVE:
        case Op::MOVEQ: r = s; ccr = detail::logic_ccr(r & mask, msb); break;
        case Op::CLR: r = 0; ccr = 4; break;
        case Op::ADD:
        case Op::ADDI:
        case Op::ADDQ:
            r = (t + s) & mask;
            ccr = detail::add_ccr(t, s, r, mask, msb);
            break;
        case Op::SUB:
        case Op::SUBI:
        case Op::SUBQ:
            r = (t - s) & mask;
            ccr = detail::sub_ccr(t, s, r, msb);
            break;
        case Op::AND:
        case Op::ANDI: r = t & s; ccr = detail::logic_ccr(r, msb); break;
        case Op::OR:
        case Op::ORI: r = t | s; ccr = detail::logic_ccr(r, msb); break;
        case Op::EOR:
        case Op::EORI: r = t ^ s; ccr = detail::logic_ccr(r, msb); break;
        default: return IdleTurn::Unknown;
        }
        if (!stores_here) {
            d[in.dst.reg] = (d[in.dst.reg] & ~mask) | (r & mask);
        }
    }
    return IdleTurn::Leaves;
}

}
