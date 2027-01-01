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

#include "jit.hpp"

#include "../idle_pace.hpp"
#include "../log.hpp"
#include "decode.hpp"
#include "fpu.hpp"
#include "frame.hpp"
#include "idle.hpp"
#include "lanes.hpp"
#include "ops020.hpp"
#include "pace.hpp"
#include "timing.hpp"
#include "x86_emit.hpp"

namespace hombre::m68k {

namespace {

using namespace hombre::x86;

constexpr i32 kOffD = __builtin_offsetof(CpuState, d);
constexpr i32 kOffA = __builtin_offsetof(CpuState, a);
constexpr i32 kOffPc = __builtin_offsetof(CpuState, pc);
constexpr i32 kOffSr = __builtin_offsetof(CpuState, sr);
constexpr i32 kOffExit = __builtin_offsetof(CpuState, exit);
constexpr i32 kOffFault = __builtin_offsetof(CpuState, fault_addr);
constexpr i32 kOffTrap = __builtin_offsetof(CpuState, trap_number);
constexpr i32 kOffUsp = __builtin_offsetof(CpuState, usp);
constexpr i32 kOffFpu = __builtin_offsetof(CpuState, fpu);
constexpr i32 kOffFpuUsed = kOffFpu + __builtin_offsetof(FpuState, used);
constexpr i32 kOffFpuPending = kOffFpu + __builtin_offsetof(FpuState, pending);
constexpr i32 kOffSsp = __builtin_offsetof(CpuState, ssp);
constexpr i32 kOffBanked = __builtin_offsetof(CpuState, banked);
constexpr i32 kOffStopped = __builtin_offsetof(CpuState, stopped);

// Room kept free for the code that ends a block, and the least room a
// region must have for blocks beyond the shared routines.
constexpr usize kTailBytes = 16;
constexpr usize kMinBlockBytes = 1024;

// The longest instruction: a 68020's opcode and two operands with a full
// extension word and two long displacements each.
constexpr u32 kMaxInsnBytes = 22;
// How often a block is made again because its bytes changed while it was
// being made, before the change is left to a flush.
constexpr u32 kMaxRemakes = 8;
// A block's cycles are held in a u16; bit 15 goes to code in chip RAM.
constexpr u32 kPaceCostLimit = 0x7FFF;

// Above this the rel32 jumps inside the region could not reach.
constexpr usize kMaxRegionBytes = 0x40000000;

constexpr u32 kNoAddressMask = 0xFFFFFFFF;

constexpr u32 kCcrX = 0x10;
constexpr u32 kCcrZ = 0x04;
// T, S, the interrupt mask and the CCR: the bits of SR a 68000 has. A 68020
// has a second trace bit and the M bit as well.
constexpr u32 kSrBits = 0xA71F;
constexpr u32 kSrBits020 = 0xF71F;
constexpr i32 kOffInsnPc = __builtin_offsetof(CpuState, insn_pc);

i32 dreg(u32 n) {
    return kOffD + static_cast<i32>(4 * n);
}

i32 areg(u32 n) {
    return kOffA + static_cast<i32>(4 * n);
}

// D0-D7 then A0-A7, the order of a MOVEM mask.
i32 any_reg(u32 n) {
    return n < 8 ? dreg(n) : areg(n - 8);
}

unsigned bits_of(Size s) {
    switch (s) {
    case Size::Byte: return 8;
    case Size::Word: return 16;
    default: return 32;
    }
}

u32 bytes_of(Size s) {
    return bits_of(s) / 8;
}

u32 size_index(Size s) {
    switch (s) {
    case Size::Byte: return 0;
    case Size::Word: return 1;
    default: return 2;
    }
}

Size size_of_index(u32 index) {
    return index == 0 ? Size::Byte : (index == 1 ? Size::Word : Size::Long);
}

// Bit k of entry c is set when condition c holds for the CCR nibble k.
constexpr u32 cond_table(u32 cond) {
    u32 table = 0;
    for (u32 ccr = 0; ccr < 16; ++ccr) {
        if (cond_holds(cond, ccr)) {
            table |= 1u << ccr;
        }
    }
    return table;
}

constexpr u32 kCondTable[16] = {
    cond_table(0),  cond_table(1),  cond_table(2),  cond_table(3),
    cond_table(4),  cond_table(5),  cond_table(6),  cond_table(7),
    cond_table(8),  cond_table(9),  cond_table(10), cond_table(11),
    cond_table(12), cond_table(13), cond_table(14), cond_table(15)};

// --- the window ---------------------------------------------------------
//
// An access that reaches a byte of the window each task has its own of goes
// to a routine here, which has a helper make it byte by byte.

static_assert(__builtin_offsetof(detail::ChainState, cpu) == 0);

// Where the byte at the offset at in guest memory is for this processor: one
// of its own through its window pointer, any other in guest memory.
u8* window_byte(const detail::ChainState& chain, u8* base, u32 at) {
    const u32 offset = at - chain.window_at;
    return window_own(offset) ? chain.window + offset : base + at;
}

u32 helper_window_read(detail::ChainState* chain, u8* base, u32 at, u32 bytes) {
    u32 value = 0;
    for (u32 i = 0; i < bytes; ++i) {
        value = value << 8 | __atomic_load_n(window_byte(*chain, base, at + i), __ATOMIC_RELAXED);
    }
    return value;
}

void helper_window_write(detail::ChainState* chain, u8* base, u32 at, u32 value, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        const u32 offset = at + i - chain->window_at;
        if (window_own(offset)) {
            chain->written |= 1u << offset;
        }
        __atomic_store_n(window_byte(*chain, base, at + i),
                         static_cast<u8>(value >> (8 * (bytes - 1 - i))), __ATOMIC_RELAXED);
    }
}

// A change of a processor's own byte, which no other processor reaches.
u32 helper_window_update(detail::ChainState* chain, u8* base, u32 at, u32 keep, u32 flip) {
    const u32 old = helper_window_read(chain, base, at, 1);
    helper_window_write(chain, base, at, (old & keep) ^ flip, 1);
    return old;
}

// The low bytes of a value.
u32 low_bytes(u32 value, u32 bytes) {
    return bytes == 4 ? value : value & ((1u << (8 * bytes)) - 1);
}

// CAS of a processor's own bytes: they take update if they equal compare.
u32 helper_window_cas(detail::ChainState* chain, u8* base, u32 at, u32 compare, u32 update,
                      u32 bytes) {
    const u32 old = helper_window_read(chain, base, at, bytes);
    if (old == low_bytes(compare, bytes)) {
        helper_window_write(chain, base, at, update, bytes);
    }
    return old;
}

template <typename F>
u64 helper_address(F* fn) {
    return reinterpret_cast<u64>(fn);
}

// The registers a helper may change that translated code keeps across an
// access. Pushing the seven leaves the stack 16-byte aligned for the call.
constexpr Reg kKeptAcrossAccess[] = {RDX, RSI, RDI, R8, R9, R10, R11};

// The start of a routine that calls a helper.
void emit_helper_enter(Emitter& e) {
    for (Reg r : kKeptAcrossAccess) {
        e.push(r);
    }
}

// The end of a helper call made in the middle of a routine.
void emit_helper_leave(Emitter& e) {
    for (u32 i = sizeof kKeptAcrossAccess / sizeof kKeptAcrossAccess[0]; i > 0; --i) {
        e.pop(kKeptAcrossAccess[i - 1]);
    }
}

// The start of a window routine, with the offset in guest memory in RCX: the
// first three arguments of its helper are the ChainState, the guest memory
// base and that offset.
void emit_window_enter(Emitter& e) {
    emit_helper_enter(e);
    e.mov_rr(RDX, RCX, 32);
    e.mov_rr(RDI, RBX, 64);
    e.mov_rr(RSI, R12, 64);
}

// The call of the helper and the return. A result comes back zero-extended in
// EAX.
void emit_helper_call(Emitter& e, u64 helper) {
    e.call_abs(helper);
    e.mov_rr(RAX, RAX, 32);
    emit_helper_leave(e);
    e.ret();
}

usize emit_window_read(Emitter& e, u32 n) {
    const usize at = e.size();
    emit_window_enter(e);
    e.mov_ri(RCX, n, 32);
    emit_helper_call(e, helper_address(helper_window_read));
    return at;
}

usize emit_window_write(Emitter& e, u32 n) {
    const usize at = e.size();
    emit_window_enter(e);
    e.mov_rr(RCX, RAX, 32);
    e.mov_ri(R8, n, 32);
    emit_helper_call(e, helper_address(helper_window_write));
    return at;
}

usize emit_window_update(Emitter& e) {
    const usize at = e.size();
    emit_window_enter(e);
    e.mov_rr(RCX, R10, 32);
    e.mov_rr(R8, R11, 32);
    emit_helper_call(e, helper_address(helper_window_update));
    return at;
}

usize emit_window_cas(Emitter& e, u32 n) {
    const usize at = e.size();
    emit_window_enter(e);
    e.mov_rr(RCX, R10, 32);
    e.mov_rr(R8, R11, 32);
    e.mov_ri(R9, n, 32);
    emit_helper_call(e, helper_address(helper_window_cas));
    return at;
}

// Sends an access of n bytes at the offset in RCX to the routine if it reaches
// one of the processor's own bytes: if it starts less than n below ThisTask or
// below the nest counts, and not past them.
void emit_window_check(Emitter& e, u32 n, u32 window, usize routine) {
    const auto compare = [&e](u32 with) {
        e.alu_ri(Alu::Cmp, RCX, static_cast<i32>(with), 32);
    };
    compare(window - (n - 1));
    const usize below = e.jcc_rel32(Cc::B);
    compare(window + 4);
    e.jcc_to(Cc::B, routine);
    compare(window + kWindowNestCounts - (n - 1));
    const usize between = e.jcc_rel32(Cc::B);
    compare(window + kWindowBytes);
    e.jcc_to(Cc::B, routine);
    e.patch(below);
    e.patch(between);
}

// --- hardware -----------------------------------------------------------
//
// An access that starts in the hardware's range goes to a routine here, in
// place of guest memory, which calls the hooks.

// A change of a register byte, a read and a write: hardware has no locked
// exchange.
u32 helper_hardware_update(const HardwareHooks* hardware, u32 address, u32 keep, u32 flip) {
    const u32 old = hardware->read(hardware->ctx, address, 1);
    hardware->write(hardware->ctx, address, 1, ((old & keep) ^ flip) & 0xFF);
    return old;
}

// CAS of a register: hardware has no locked exchange.
u32 helper_hardware_cas(const HardwareHooks* hardware, u32 address, u32 compare, u32 update,
                        u32 bytes) {
    const u32 old = low_bytes(hardware->read(hardware->ctx, address, bytes), bytes);
    if (old == low_bytes(compare, bytes)) {
        hardware->write(hardware->ctx, address, bytes, low_bytes(update, bytes));
    }
    return old;
}

// A 68020's word or long at an odd address reaches the hardware as it does
// the bus: a byte, then for a long the word in the middle, then the last byte.
u32 helper_hardware_read_split(const HardwareHooks* hardware, u32 address, u32 bytes) {
    u32 value = hardware->read(hardware->ctx, address, 1) & 0xFF;
    if (bytes == 4) {
        value = (value << 16) | (hardware->read(hardware->ctx, address + 1, 2) & 0xFFFF);
    }
    return (value << 8) | (hardware->read(hardware->ctx, address + bytes - 1, 1) & 0xFF);
}

void helper_hardware_write_split(const HardwareHooks* hardware, u32 address, u32 bytes,
                                 u32 value) {
    hardware->write(hardware->ctx, address, 1, (value >> (8 * (bytes - 1))) & 0xFF);
    if (bytes == 4) {
        hardware->write(hardware->ctx, address + 1, 2, (value >> 8) & 0xFFFF);
    }
    hardware->write(hardware->ctx, address + bytes - 1, 1, value & 0xFF);
}

// Inside a hardware routine, with the address in RCX: jumps to the returned
// patch offset when it is even.
usize emit_even_test(Emitter& e) {
    e.mov_rr(RDX, RCX, 32);
    e.alu_ri(Alu::And, RDX, 1, 32);
    return e.jcc_rel32(Cc::E);
}

usize emit_hardware_read(Emitter& e, const HardwareHooks& hardware, u32 n, bool unaligned) {
    const usize at = e.size();
    emit_helper_enter(e);
    if (unaligned && n > 1) {
        const usize even = emit_even_test(e);
        e.mov_rr(RSI, RCX, 32);
        e.mov_ri(RDI, reinterpret_cast<u64>(&hardware), 64);
        e.mov_ri(RDX, n, 32);
        emit_helper_call(e, helper_address(helper_hardware_read_split));
        e.patch(even);
    }
    e.mov_rr(RSI, RCX, 32);
    e.mov_ri(RDI, reinterpret_cast<u64>(hardware.ctx), 64);
    e.mov_ri(RDX, n, 32);
    emit_helper_call(e, helper_address(hardware.read));
    return at;
}

usize emit_hardware_write(Emitter& e, const HardwareHooks& hardware, u32 n, bool unaligned) {
    const usize at = e.size();
    emit_helper_enter(e);
    if (unaligned && n > 1) {
        const usize even = emit_even_test(e);
        e.mov_rr(RSI, RCX, 32);
        e.mov_rr(RCX, RAX, 32);
        e.mov_ri(RDI, reinterpret_cast<u64>(&hardware), 64);
        e.mov_ri(RDX, n, 32);
        emit_helper_call(e, helper_address(helper_hardware_write_split));
        e.patch(even);
    }
    e.mov_rr(RSI, RCX, 32);
    e.mov_rr(RCX, RAX, 32);
    if (n < 4) {
        // A register keeps the bytes above those written.
        e.alu_ri(Alu::And, RCX, n == 1 ? 0xFF : 0xFFFF, 32);
    }
    e.mov_ri(RDI, reinterpret_cast<u64>(hardware.ctx), 64);
    e.mov_ri(RDX, n, 32);
    emit_helper_call(e, helper_address(hardware.write));
    return at;
}

usize emit_hardware_update(Emitter& e, const HardwareHooks& hardware) {
    const usize at = e.size();
    emit_helper_enter(e);
    e.mov_rr(RSI, RCX, 32);
    e.mov_ri(RDI, reinterpret_cast<u64>(&hardware), 64);
    e.mov_rr(RDX, R10, 32);
    e.mov_rr(RCX, R11, 32);
    emit_helper_call(e, helper_address(helper_hardware_update));
    return at;
}

usize emit_hardware_cas(Emitter& e, const HardwareHooks& hardware, u32 n) {
    const usize at = e.size();
    emit_helper_enter(e);
    e.mov_rr(RSI, RCX, 32);
    e.mov_ri(RDI, reinterpret_cast<u64>(&hardware), 64);
    e.mov_rr(RDX, R10, 32);
    e.mov_rr(RCX, R11, 32);
    e.mov_ri(R8, n, 32);
    emit_helper_call(e, helper_address(helper_hardware_cas));
    return at;
}

// Sends an access that starts in the hardware's range, at the offset in RCX,
// to the routine.
void emit_hardware_check(Emitter& e, const HardwareHooks& hardware, usize routine) {
    e.alu_ri(Alu::Cmp, RCX, static_cast<i32>(hardware.start), 32);
    const usize below = e.jcc_rel32(Cc::B);
    e.alu_ri(Alu::Cmp, RCX, static_cast<i32>(hardware.end), 32);
    e.jcc_to(Cc::B, routine);
    e.patch(below);
}

// --- the code watch -----------------------------------------------------
//
// A store below the code limit first tests the page mark of its first and last
// byte. A hit calls the helper, which tests the word marks and remembers that
// translated code was written over.

struct CodeWatch {
    const u8* pages = nullptr;
    u64 jit = 0;
    usize store = 0;
    u32 limit = 0xFFFFFFFF;
};

// Tests the mark byte of the page the address is in and jumps to the returned
// patch offset when its bit is set. The address stays in its register.
usize emit_code_page_test(Emitter& e, const u8* pages, Reg address) {
    e.mov_rr(RDX, address, 32);
    e.shift_i(Shift::Shr, RDX, 12, 32);
    e.mov_rr(RAX, RDX, 32);
    e.shift_i(Shift::Shr, RAX, 3, 32);
    e.mov_ri(RDI, reinterpret_cast<u64>(pages), 64);
    e.mov_load_idx(RAX, RDI, RAX, 8);
    e.movzx(RAX, RAX, 8);
    e.mov_rr(RCX, RDX, 32);
    e.alu_ri(Alu::And, RCX, 7, 32);
    e.shift_cl(Shift::Shr, RAX, 32);
    e.alu_ri(Alu::And, RAX, 1, 32);
    e.alu_rr(Alu::Or, RAX, RAX, 32);
    return e.jcc_rel32(Cc::NE);
}

// A store of n bytes at the address in RCX, with its value in EAX: below the
// code limit, if either end reaches a page the translator marked, the helper
// tests the words and may set the chain's code_written. The store goes on
// with RCX and EAX as they were.
void emit_code_store_check(Emitter& e, u32 n, const CodeWatch& watch) {
    e.push(RAX);
    e.push(RSI);
    e.push(RDI);
    e.push(RDX);
    e.mov_rr(RSI, RCX, 32);
    e.alu_ri(Alu::Cmp, RSI, static_cast<i32>(watch.limit), 32);
    const usize above = e.jcc_rel32(Cc::AE);
    const usize first = emit_code_page_test(e, watch.pages, RSI);
    usize last = 0;
    usize within = 0;
    if (n > 1) {
        // The last byte lies on another page only in a store across the end
        // of one.
        constexpr i32 kPageBytes = static_cast<i32>(Jit::CodeMarks::kPageBytes);
        e.mov_rr(RAX, RSI, 32);
        e.alu_ri(Alu::And, RAX, kPageBytes - 1, 32);
        e.alu_ri(Alu::Cmp, RAX, kPageBytes - static_cast<i32>(n), 32);
        within = e.jcc_rel32(Cc::BE);
        e.mov_rr(RAX, RSI, 32);
        e.alu_ri(Alu::Add, RAX, static_cast<i32>(n - 1), 32);
        last = emit_code_page_test(e, watch.pages, RAX);
    }
    const usize none = e.jmp_rel32();
    e.patch(first);
    if (last != 0) {
        e.patch(last);
    }
    emit_helper_enter(e);
    e.mov_rr(RCX, RSI, 32);
    e.mov_ri(RSI, watch.jit, 64);
    e.mov_ri(RDX, n, 32);
    e.mov_rr(RDI, RBX, 64);
    e.call_abs(watch.store);
    emit_helper_leave(e);
    e.patch(none);
    if (within != 0) {
        e.patch(within);
    }
    e.patch(above);  // past the helper, as a page test that misses
    e.mov_rr(RCX, RSI, 32);
    e.pop(RDX);
    e.pop(RDI);
    e.pop(RSI);
    e.pop(RAX);
}

// --- from block to block --------------------------------------------------
//
// A block that ends at an address calls the routine here and jumps to what it
// returns: the next block, or a return to run_chain. The routine only goes on
// where run_chain would do nothing but enter the next block, after the same
// checks. All else it leaves to run_chain, which makes them again: an event, a
// block that is dropped, not translated or not at its first place in the
// table, one that starts a loop that only waits, a trace, a store to the
// window or to code, blocks added, a look at the chip bus's clock.

constexpr u32 kSlotHash = 0x9E3779B1u;

// Takes the guest address in EAX and returns the host address in RAX.
// Clobbers everything the blocks do.
usize emit_next(Emitter& e, const detail::NextBlock& next) {
    using detail::ChainState;
    constexpr i32 kLeft = __builtin_offsetof(ChainState, next_left);
    const usize leave = e.size();
    e.alu_rr(Alu::Xor, RAX, RAX, 32);
    e.ret();

    usize ends[8]{};
    u32 end_count = 0;
    const auto end_if = [&](Cc cc) { ends[end_count++] = e.jcc_rel32(cc); };
    const auto in_jit = [&](u64 at) { return static_cast<i32>(at - next.jit); };

    const usize at = e.size();
    e.mov_store(RBX, kOffPc, RAX, 32);
    e.mov_load(RSI, RBX, kLeft, 64);
    e.alu_ri(Alu::Sub, RSI, 1, 64);
    end_if(Cc::B);
    e.mov_ri(R8, next.jit, 64);
    // Whatever is set of all this ends the chain. An odd address is the fault
    // of run_chain's caller, and never a slot's that was dropped, which reads
    // as one.
    e.mov_load(RCX, RBX, kOffExit, 32);
    e.alu_rm(Alu::Or, RCX, RBX, __builtin_offsetof(ChainState, written), 32);
    e.movzx_load(RDX, RBX, __builtin_offsetof(ChainState, code_written), 8);
    e.alu_rr(Alu::Or, RCX, RDX, 32);
    e.movzx_load(RDX, R8, in_jit(next.stale), 8);
    e.alu_rr(Alu::Or, RCX, RDX, 32);
    e.mov_load(RDX, RBX, next.events, 32);
    e.alu_rm(Alu::And, RDX, RBX, __builtin_offsetof(ChainState, next_events), 32);
    e.alu_rr(Alu::Or, RCX, RDX, 32);
    e.movzx_load(RDX, RBX, kOffSr, 16);
    e.alu_ri(Alu::And, RDX, 0xC000, 32);
    e.alu_rr(Alu::Or, RCX, RDX, 32);
    e.mov_rr(RDX, RAX, 32);
    e.alu_ri(Alu::And, RDX, 1, 32);
    e.alu_rr(Alu::Or, RCX, RDX, 32);
    end_if(Cc::NE);
    e.mov_load(R10, RBX, next.raw, 64);
    e.mov_rr(RCX, R10, 64);
    e.shift_i(Shift::Shr, RCX, 48, 64);
    e.alu_ri(Alu::Cmp, RCX, static_cast<i32>(kBusLookChip), 32);
    end_if(Cc::AE);

    // The slot in ECX, eight times it in EDI, the entry in RDX.
    e.mov_rr(RCX, RAX, 32);
    e.shift_i(Shift::Shr, RCX, 1, 32);
    e.mov_ri(RDX, kSlotHash, 32);
    e.imul_rr(RCX, RDX, 32);
    e.shift_i(Shift::Shr, RCX, static_cast<u8>(32 - next.slot_bits), 32);
    e.mov_rr(RDI, RCX, 32);
    e.shift_i(Shift::Shl, RDI, 3, 32);
    e.mov_load_idx(RDX, R8, RDI, 64, in_jit(next.cache));
    e.mov_rr(R9, RDX, 64);
    e.shift_i(Shift::Shr, R9, 32, 64);
    e.alu_rr(Alu::Cmp, R9, RAX, 32);
    end_if(Cc::NE);
    e.alu_rr(Alu::Or, RDX, RDX, 32);  // an empty slot has no offset
    end_if(Cc::E);
    // Looked at after the entry, as it is counted up before the entry is
    // written.
    e.mov_load(R9, R8, in_jit(next.published), 64);
    e.alu_rm(Alu::Cmp, R9, RBX, __builtin_offsetof(ChainState, next_published), 64);
    end_if(Cc::NE);
    e.mov_load_idx(R9, R8, RCX, 8, in_jit(next.idle));
    e.alu_rr(Alu::Or, R9, R9, 8);
    end_if(Cc::NE);

    e.mov_store(RBX, kLeft, RSI, 64);
    e.mov_ri(RSI, 1, 32);
    e.alu_mr(Alu::Add, RBX, next.entered, RSI, 64);
    e.alu_rr(Alu::Add, RCX, RCX, 32);
    e.mov_load_idx(RCX, R8, RCX, 16, in_jit(next.costs));
    e.movzx(RCX, RCX, 16);
    e.alu_mr(Alu::Add, RBX, next.ran_cycles, RCX, 64);
    e.mov_load_idx(RCX, R8, RDI, 64, in_jit(next.lanes));
    e.alu_rm(Alu::And, RCX, RBX, __builtin_offsetof(ChainState, next_lanes), 64);
    e.alu_rr(Alu::Add, R10, RCX, 64);
    e.mov_store(RBX, next.raw, R10, 64);
    e.mov_ri(RAX, next.exec, 64);
    e.alu_rr(Alu::Add, RAX, RDX, 64);
    e.ret();

    for (u32 i = 0; i < end_count; ++i) {
        e.patch(ends[i]);
    }
    e.mov_ri(RAX, next.exec + leave, 64);
    e.ret();
    return at;
}

// --- the shared routines ------------------------------------------------

// Merges the CCR bits in ECX into sr under mask. With sticky_z, Z can only
// be cleared: it stays set only if it was set before and ECX has it set.
void emit_ccr_merge(Emitter& e, u32 mask, bool sticky_z) {
    e.movzx_load(RDX, RBX, kOffSr, 16);
    if (sticky_z) {
        e.mov_rr(RAX, RDX, 32);
        e.alu_ri(Alu::Or, RAX, static_cast<i32>(~kCcrZ), 32);
        e.alu_rr(Alu::And, RCX, RAX, 32);
    }
    e.alu_ri(Alu::And, RDX, static_cast<i32>(~mask), 32);
    e.alu_rr(Alu::Or, RDX, RCX, 32);
    e.mov_store(RBX, kOffSr, RDX, 16);
}

// Called right after an x86 instruction whose flags match the 68000's (a
// call leaves the flags alone): sets N, Z, V and C from SF, ZF, OF and CF,
// and X from CF when asked. Clobbers RAX, RCX and RDX.
usize emit_ccr_from_flags(Emitter& e, bool set_x, bool sticky_z) {
    const usize at = e.size();
    // SETcc and MOVZX leave the flags as they are, so CF is there for the ADC.
    e.setcc(Cc::S, RAX);
    e.setcc(Cc::E, RDX);
    e.setcc(Cc::O, RCX);
    e.movzx(RAX, RAX, 8);
    e.movzx(RDX, RDX, 8);
    e.movzx(RCX, RCX, 8);
    e.alu_rr(Alu::Adc, RCX, RCX, 32);  // V in bit 1, C in bit 0
    e.alu_rr(Alu::Add, RAX, RAX, 32);
    e.alu_rr(Alu::Or, RAX, RDX, 32);
    e.shift_i(Shift::Shl, RAX, 2, 32);  // N in bit 3, Z in bit 2
    e.alu_rr(Alu::Or, RCX, RAX, 32);
    if (set_x) {
        e.mov_rr(RAX, RCX, 32);
        e.shift_i(Shift::Shl, RAX, 4, 32);
        e.alu_ri(Alu::And, RAX, static_cast<i32>(kCcrX), 32);
        e.alu_rr(Alu::Or, RCX, RAX, 32);
    }
    emit_ccr_merge(e, set_x ? 0x1F : 0x0F, sticky_z);
    e.ret();
    return at;
}

// For shifts and rotates: N and Z from the flags of an OR of the result
// with itself, C from R10D and V from R11D (each 0 or 1), X from C when
// asked. Clobbers RAX, RCX and RDX.
usize emit_ccr_shift(Emitter& e, bool set_x) {
    const usize at = e.size();
    e.pushfq();
    e.pop(RAX);
    e.mov_rr(RCX, RAX, 32);
    e.shift_i(Shift::Shr, RCX, 4, 32);
    e.alu_ri(Alu::And, RCX, 0x0C, 32);
    e.alu_rr(Alu::Or, RCX, R10, 32);
    e.mov_rr(RAX, R11, 32);
    e.alu_rr(Alu::Add, RAX, RAX, 32);
    e.alu_rr(Alu::Or, RCX, RAX, 32);
    if (set_x) {
        e.mov_rr(RAX, R10, 32);
        e.shift_i(Shift::Shl, RAX, 4, 32);
        e.alu_rr(Alu::Or, RCX, RAX, 32);
    }
    emit_ccr_merge(e, set_x ? 0x1F : 0x0F, false);
    e.ret();
    return at;
}

// Ends the run with a fault at the address in R8D, for the instruction at
// R15D. Reached by a jump from any depth of calls: the stack is unwound
// from RBP.
usize emit_fault(Emitter& e, const detail::Prelude& p, ExitReason why, u32 vector) {
    const usize at = e.size();
    e.mov_rr(RSP, RBP, 64);
    e.mov_store(RBX, kOffFault, R8, 32);
    e.mov_store(RBX, kOffPc, R15, 32);
    e.mov_ri(RAX, vector, 32);
    e.mov_store(RBX, kOffTrap, RAX, 32);
    e.mov_ri(RAX, static_cast<u32>(why), 32);
    e.mov_store(RBX, kOffExit, RAX, 32);
    e.alu_rr(Alu::Xor, RAX, RAX, 32);
    e.jmp_to(p.leave);
    return at;
}

// Alignment, hardware, then bounds, of an access of n bytes at R8D. Leaves
// the masked address, the offset into guest memory, in RCX. An access of the
// hardware goes to its routine. unaligned, a 68020's, skips the alignment. One
// that reaches past memory goes to outside, or without it is a bus error.
void emit_access_check(Emitter& e, const detail::Prelude& p, u32 n, u32 mask,
                       const HardwareHooks& hardware, usize hardware_routine,
                       bool unaligned = false, usize outside = 0) {
    if (n > 1 && !unaligned) {
        e.mov_rr(RCX, R8, 32);
        e.alu_ri(Alu::And, RCX, 1, 32);
        e.jcc_to(Cc::NE, p.address_error);
    }
    e.mov_rr(RCX, R8, 32);
    if (mask != kNoAddressMask) {
        e.alu_ri(Alu::And, RCX, static_cast<i32>(mask), 32);
    }
    if (hardware.present()) {
        emit_hardware_check(e, hardware, hardware_routine);
    }
    e.alu_ri(Alu::Add, RCX, static_cast<i32>(n), 64);
    e.alu_rr(Alu::Cmp, RCX, R13, 64);
    e.jcc_to(Cc::A, outside != 0 ? outside : p.bus_error);
    e.alu_ri(Alu::Sub, RCX, static_cast<i32>(n), 64);
}

// The start of a counted access routine, for an access at R8D that takes the
// chip bus accesses times: if it reaches what on_chip_bus says and the chain is
// charged for that, they are added to its chip lane, raw bytes from its state.
// The routine that makes the access must be emitted next. Clobbers RCX.
usize emit_chip_count(Emitter& e, u32 accesses, u32 mask, i32 raw) {
    const auto compare = [&e](u32 with) {
        e.alu_ri(Alu::Cmp, RCX, static_cast<i32>(with), 32);
    };
    const usize charge = e.size();
    compare(kJitStubEnd);
    const usize stubs = e.jcc_rel32(Cc::B);
    compare(kHardwareStart);
    const usize below = e.jcc_rel32(Cc::B);
    compare(kHardwareEnd);
    const usize above = e.jcc_rel32(Cc::AE);
    compare(kCustomStart);
    const usize before_custom = e.jcc_rel32(Cc::B);
    compare(kCustomEnd);
    const usize after_custom = e.jcc_rel32(Cc::AE);
    e.patch(below);
    e.patch(above);
    e.mov_ri(RCX, lanes(0, 0, accesses), 64);
    e.alu_mr(Alu::Add, RBX, raw, RCX, 64);
    const usize counted = e.jmp_rel32();
    const usize at = e.size();
    e.mov_rr(RCX, R8, 32);
    if (mask != kNoAddressMask) {
        e.alu_ri(Alu::And, RCX, static_cast<i32>(mask), 32);
    }
    e.alu_rm(Alu::Cmp, RCX, RBX, __builtin_offsetof(detail::ChainState, chip_data_end), 32);
    e.jcc_to(Cc::B, charge);
    e.patch(counted);
    e.patch(stubs);
    e.patch(before_custom);
    e.patch(after_custom);
    return at;
}

// For a write of n bytes at R8D that reaches past memory: returns from the
// access routine with nothing stored if the hook lets it be lost, or ends the
// run with a bus error.
usize emit_write_outside(Emitter& e, const detail::Prelude& p, const HardwareHooks& hardware,
                         u32 n) {
    const usize at = e.size();
    emit_helper_enter(e);
    e.mov_rr(RSI, R8, 32);
    e.mov_ri(RDI, reinterpret_cast<u64>(hardware.ctx), 64);
    e.mov_ri(RDX, n, 32);
    e.call_abs(helper_address(hardware.write_lost));
    e.movzx(RAX, RAX, 8);
    emit_helper_leave(e);
    e.alu_rr(Alu::Or, RAX, RAX, 32);
    e.jcc_to(Cc::E, p.bus_error);
    e.ret();
    return at;
}

// For TAS, BCHG, BCLR and BSET: the byte at the address in R8D becomes
// (byte AND R10D) XOR R11D, and EAX gets it as it was. One locked exchange
// does both, so no other processor's access can come between; a processor's
// own byte of the window needs none. Clobbers RCX and RDX.
usize emit_update_byte(Emitter& e, const detail::Prelude& p, u32 mask, u32 window,
                       usize own_routine, const HardwareHooks& hardware,
                       usize hardware_routine, const CodeWatch& watch) {
    const usize at = e.size();
    emit_access_check(e, p, 1, mask, hardware, hardware_routine);
    if (watch.pages != nullptr) {
        emit_code_store_check(e, 1, watch);
    }
    if (window != 0) {
        emit_window_check(e, 1, window, own_routine);
    }
    e.mov_load_idx(RAX, R12, RCX, 8);
    const usize again = e.size();
    e.mov_rr(RDX, RAX, 32);
    e.alu_rr(Alu::And, RDX, R10, 32);
    e.alu_rr(Alu::Xor, RDX, R11, 32);
    e.lock_cmpxchg_idx(R12, RCX, RDX, 8);  // reloads AL if the byte changed
    e.jcc_to(Cc::NE, again);
    e.movzx(RAX, RAX, 8);
    e.ret();
    return at;
}

// For CAS: the n bytes at the address in R8D, which is even for a word or a
// long, take R11D if they equal R10D, and EAX gets them as they were. One
// locked exchange does both. Clobbers RCX and RDX.
usize emit_cas(Emitter& e, const detail::Prelude& p, u32 n, u32 mask, u32 window,
               usize own_routine, const HardwareHooks& hardware, usize hardware_routine,
               const CodeWatch& watch) {
    const usize at = e.size();
    emit_access_check(e, p, n, mask, hardware, hardware_routine, true);
    if (watch.pages != nullptr) {
        emit_code_store_check(e, n, watch);
    }
    if (window != 0) {
        emit_window_check(e, n, window, own_routine);
    }
    e.mov_rr(RDX, R11, 32);
    e.mov_rr(RAX, R10, 32);
    if (n > 1) {
        e.bswap(RDX, 8 * n);
        e.bswap(RAX, 8 * n);
    }
    // Equal or not, the accumulator ends up with what was there.
    e.lock_cmpxchg_idx(R12, RCX, RDX, 8 * n);
    if (n > 1) {
        e.bswap(RAX, 8 * n);
    }
    if (n < 4) {
        e.movzx(RAX, RAX, 8 * n);
    }
    e.ret();
    return at;
}

// The entry used from C++:
//   u32 enter(CpuState* cpu, u8* base, u64 size, const u8* block)
// returns 0, or the opcode the block stopped at for run() to carry out: an
// A-line one, or a CAS or CAS2 that needs the other processors paused. Six pushes keep the
// stack 16-byte aligned at every call made from block level. With a window,
// given as its offset in guest memory, the access routines look for it, and
// cpu is the first part of a ChainState. With hardware, they send its range to
// the hooks. They keep its functions and ctx, and its address for a change of
// a byte, so it must stay where it is. unaligned lets words and longs lie at
// odd addresses.
void emit_prelude(Emitter& e, detail::Prelude& p, u32 mask, u32 window,
                  const HardwareHooks& hardware, const CodeWatch& watch, const detail::NextBlock& next,
                  bool unaligned) {
    p.enter = e.size();
    e.push(RBX);
    e.push(RBP);
    e.push(R12);
    e.push(R13);
    e.push(R14);
    e.push(R15);
    e.mov_rr(RBX, RDI, 64);
    e.mov_rr(R12, RSI, 64);
    e.mov_rr(R13, RDX, 64);
    e.mov_rr(RBP, RSP, 64);
    e.call_r(RCX);
    p.leave = e.size();
    e.pop(R15);
    e.pop(R14);
    e.pop(R13);
    e.pop(R12);
    e.pop(RBP);
    e.pop(RBX);
    e.ret();

    p.bus_error = emit_fault(e, p, ExitReason::BusError, 2);
    p.address_error = emit_fault(e, p, ExitReason::AddressError, 3);

    // A helper that ended the run has set the exit already.
    p.helper_exit = e.size();
    e.mov_rr(RSP, RBP, 64);
    e.alu_rr(Alu::Xor, RAX, RAX, 32);
    e.jmp_to(p.leave);

    p.next = emit_next(e, next);
    p.next_end = e.size();

    usize window_read[3]{};
    usize window_write[3]{};
    usize window_update = 0;
    usize window_cas[3]{};
    if (window != 0) {
        for (u32 i = 0; i < 3; ++i) {
            window_read[i] = emit_window_read(e, 1u << i);
            window_write[i] = emit_window_write(e, 1u << i);
            window_cas[i] = emit_window_cas(e, 1u << i);
        }
        window_update = emit_window_update(e);
    }

    usize hardware_read[3]{};
    usize hardware_write[3]{};
    usize hardware_update = 0;
    usize hardware_cas[3]{};
    if (hardware.present()) {
        for (u32 i = 0; i < 3; ++i) {
            hardware_read[i] = emit_hardware_read(e, hardware, 1u << i, unaligned);
            hardware_write[i] = emit_hardware_write(e, hardware, 1u << i, unaligned);
            hardware_cas[i] = emit_hardware_cas(e, hardware, 1u << i);
        }
        hardware_update = emit_hardware_update(e, hardware);
    }

    // The 68000's chip bus is a word wide, the 68020's a long.
    const u32 long_accesses = unaligned ? 1 : 2;
    const auto count_chip = [&](u32 accesses) {
        return emit_chip_count(e, accesses, mask, next.raw);
    };

    // Reads return the value zero-extended in EAX; writes store EAX. Both
    // take the address in R8D and clobber RCX, and a write EAX.
    for (u32 i = 0; i < 3; ++i) {
        const u32 n = 1u << i;
        p.read_counted[i] = count_chip(n == 4 ? long_accesses : 1);
        p.read[i] = e.size();
        emit_access_check(e, p, n, mask, hardware, hardware_read[i], unaligned);
        if (window != 0) {
            emit_window_check(e, n, window, window_read[i]);
        }
        e.mov_load_idx(RAX, R12, RCX, 8 * n);
        if (n == 1) {
            e.movzx(RAX, RAX, 8);
        } else if (n == 2) {
            e.bswap(RAX, 16);
            e.movzx(RAX, RAX, 16);
        } else {
            e.bswap(RAX, 32);
        }
        e.ret();
    }
    for (u32 i = 0; i < 3; ++i) {
        const u32 n = 1u << i;
        const usize outside = hardware.present() && hardware.write_lost != nullptr
                                  ? emit_write_outside(e, p, hardware, n)
                                  : 0;
        p.write_counted[i] = count_chip(n == 4 ? long_accesses : 1);
        p.write[i] = e.size();
        emit_access_check(e, p, n, mask, hardware, hardware_write[i], unaligned, outside);
        if (watch.pages != nullptr) {
            emit_code_store_check(e, n, watch);
        }
        if (window != 0) {
            emit_window_check(e, n, window, window_write[i]);
        }
        if (n > 1) {
            e.bswap(RAX, 8 * n);
        }
        e.mov_store_idx(R12, RCX, RAX, 8 * n);
        e.ret();
    }
    // A change of memory reads it and writes it.
    p.update_byte_counted = count_chip(2);
    p.update_byte = emit_update_byte(e, p, mask, window, window_update, hardware,
                                     hardware_update, watch);
    for (u32 i = 0; i < 3; ++i) {
        p.cas_counted[i] = count_chip(2);
        p.cas[i] = emit_cas(e, p, 1u << i, mask, window, window_cas[i], hardware,
                            hardware_cas[i], watch);
    }

    p.ccr_nzvc = emit_ccr_from_flags(e, false, false);
    p.ccr_nzvcx = emit_ccr_from_flags(e, true, false);
    p.ccr_extend = emit_ccr_from_flags(e, true, true);
    p.ccr_shift = emit_ccr_shift(e, false);
    p.ccr_shift_x = emit_ccr_shift(e, true);
    p.end = e.size();
}

// --- helpers called from generated code -------------------------------
//
// Plain SysV functions: the CpuState comes first and the result is in EAX.
// Generated code calls them from block level through mov rax, imm64; call
// rax, with the stack 16-byte aligned. They touch no guest memory; the
// translated code reads and writes the operands through the checked
// access routines.

constexpr u32 kCcrN = 0x08;
constexpr u32 kCcrV = 0x02;
constexpr u32 kCcrC = 0x01;

void set_ccr(CpuState* cpu, u32 ccr) {
    cpu->sr = static_cast<u16>((cpu->sr & ~0x1Fu) | ccr);
}

// The exception exits that stop after the instruction, as the 68000 stacks
// the address of the next one.
u32 take_exception(CpuState* cpu, ExitReason why, u32 vector, u32 next_pc) {
    cpu->exit = why;
    cpu->trap_number = vector;
    cpu->pc = next_pc;
    return 1;
}

// ABCD: dst + src + X. SBCD: dst - src - X; NBCD is SBCD from 0. The
// binary result is corrected by 6 in each digit that carried (or, adding,
// came out above 9). V is set where the correction turned bit 7 on
// (adding) or off (subtracting), N is bit 7 of the result, and Z is only
// ever cleared.
u32 helper_bcd(CpuState* cpu, u32 src, u32 dst, u32 subtract) {
    const u32 x = (cpu->sr & kCcrX) != 0 ? 1 : 0;
    src &= 0xFF;
    dst &= 0xFF;
    u32 result;
    u32 carry;
    u32 overflow;
    if (subtract == 0) {
        const u32 sum = dst + src + x;
        const u32 binary_carry = ((dst & src) | (~sum & dst) | (~sum & src)) & 0x88;
        const u32 decimal_carry = (((sum + 0x66) ^ sum) & 0x110) >> 1;
        const u32 digits = binary_carry | decimal_carry;
        result = sum + (digits - (digits >> 2));
        carry = (binary_carry | (sum & ~result)) >> 7 & 1;
        overflow = (~sum & result) >> 7 & 1;
    } else {
        const u32 diff = dst - src - x;
        const u32 borrow = ((~dst & src) | (diff & ~dst) | (diff & src)) & 0x88;
        result = diff - (borrow - (borrow >> 2));
        carry = (borrow | (~diff & result)) >> 7 & 1;
        overflow = (diff & ~result) >> 7 & 1;
    }
    result &= 0xFF;
    u32 ccr = (carry != 0 ? kCcrX | kCcrC : 0) | (overflow != 0 ? kCcrV : 0) |
              ((result & 0x80) != 0 ? kCcrN : 0);
    if (result == 0) {
        ccr |= cpu->sr & kCcrZ;
    }
    set_ccr(cpu, ccr);
    return result;
}

// ROXL and ROXR of a bits-wide value (kind: bits, plus 0x100 for left)
// through X, by count modulo 64. C is the last bit out, or X for a count
// of 0; X takes the last bit out; V is cleared.
u32 helper_rox(CpuState* cpu, u32 value, u32 count, u32 kind) {
    const u32 bits = kind & 0xFF;
    const bool left = (kind & 0x100) != 0;
    const u32 mask = bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1;
    const u32 msb = 1u << (bits - 1);
    u32 v = value & mask;
    u32 x = (cpu->sr & kCcrX) != 0 ? 1 : 0;
    // A rotation through X comes back round after bits + 1 single turns.
    const u32 turns = (count & 63) % (bits + 1);
    for (u32 i = 0; i < turns; ++i) {
        const u32 out = left ? (v & msb) != 0 : v & 1;
        v = left ? ((v << 1) | x) & mask : (v >> 1) | (x != 0 ? msb : 0);
        x = out;
    }
    set_ccr(cpu, (x != 0 ? kCcrX | kCcrC : 0) | ((v & msb) != 0 ? kCcrN : 0) |
                     (v == 0 ? kCcrZ : 0));
    return v;
}

// DIVU and DIVS of D[kind & 7] by a word (kind bit 8: signed). The
// quotient goes to the low word and the remainder, with the sign of the
// dividend, to the high word. A quotient too large for 16 bits leaves the
// register alone, sets V, clears C and keeps N and Z. Division by zero
// ends the run.
u32 helper_divide(CpuState* cpu, u32 divisor, u32 kind, u32 next_pc) {
    const u32 reg = kind & 7;
    const bool is_signed = (kind & 0x100) != 0;
    const u32 dividend = cpu->d[reg];
    const u32 x = cpu->sr & kCcrX;
    divisor &= 0xFFFF;
    if (divisor == 0) {
        set_ccr(cpu, x);
        return take_exception(cpu, ExitReason::DivideByZero, 5, next_pc);
    }
    u32 quotient;
    u32 remainder;
    bool overflow;
    if (is_signed) {
        const i64 n = static_cast<__INT32_TYPE__>(dividend);
        const i64 d = static_cast<__INT16_TYPE__>(divisor);
        const i64 q = n / d;
        overflow = q < -32768 || q > 32767;
        quotient = static_cast<u32>(q);
        remainder = static_cast<u32>(n % d);
    } else {
        quotient = dividend / divisor;
        remainder = dividend % divisor;
        overflow = quotient > 0xFFFF;
    }
    if (overflow) {
        set_ccr(cpu, (cpu->sr & (kCcrX | kCcrN | kCcrZ)) | kCcrV);
        return 0;
    }
    quotient &= 0xFFFF;
    cpu->d[reg] = (remainder << 16) | quotient;
    set_ccr(cpu, x | ((quotient & 0x8000) != 0 ? kCcrN : 0) | (quotient == 0 ? kCcrZ : 0));
    return 0;
}

// MULL: the 32-bit product into Dl, or the 64-bit one into Dh:Dl, with the
// CCR the operation sets.
u32 helper_mul_long(CpuState* cpu, u32 source, u32 spec) {
    const MulDivSpec s = muldiv_spec(static_cast<u16>(spec));
    const MulLong result = mul_long(source, cpu->d[s.low], s.is_signed, s.wide, cpu->sr & 0x1F);
    cpu->d[s.low] = result.low;
    if (s.wide) {
        cpu->d[s.high] = result.high;
    }
    set_ccr(cpu, result.ccr);
    return 0;
}

// DIVL: the quotient into Dq and, in the wide form or when Dr names another
// register, the remainder into Dr. Division by zero ends the run.
u32 helper_div_long(CpuState* cpu, u32 divisor, u32 spec, u32 next_pc) {
    const MulDivSpec s = muldiv_spec(static_cast<u16>(spec));
    const DivLong result =
        div_long(divisor, cpu->d[s.low], cpu->d[s.high], s.is_signed, s.wide, cpu->sr & 0x1F);
    if (result.zero) {
        set_ccr(cpu, result.ccr);
        return take_exception(cpu, ExitReason::DivideByZero, 5, next_pc);
    }
    set_ccr(cpu, result.ccr);
    if (result.overflow) {
        return 0;
    }
    cpu->d[s.low] = result.quotient;
    if (s.wide || s.low != s.high) {
        cpu->d[s.high] = result.remainder;
    }
    return 0;
}

// CHK: the run ends when the word in D[reg] is below 0 (N set) or above
// the bound (N cleared).
u32 helper_chk(CpuState* cpu, u32 bound, u32 reg, u32 next_pc) {
    const i64 value = static_cast<__INT16_TYPE__>(cpu->d[reg & 7]);
    const i64 limit = static_cast<__INT16_TYPE__>(bound);
    const u32 kept = cpu->sr & (kCcrX | kCcrN);
    const u32 zero = value == 0 ? kCcrZ : 0;
    if (value < 0) {
        set_ccr(cpu, (kept & kCcrX) | kCcrN | zero);
        return take_exception(cpu, ExitReason::Chk, 6, next_pc);
    }
    if (value > limit) {
        set_ccr(cpu, (kept & kCcrX) | zero);
        return take_exception(cpu, ExitReason::Chk, 6, next_pc);
    }
    set_ccr(cpu, kept | zero);
    return 0;
}

// CHK.L: CHK of a signed 32-bit value against a signed 32-bit bound.
u32 helper_chk_long(CpuState* cpu, u32 bound, u32 reg, u32 next_pc) {
    const i64 value = static_cast<__INT32_TYPE__>(cpu->d[reg & 7]);
    const i64 limit = static_cast<__INT32_TYPE__>(bound);
    const u32 kept = cpu->sr & (kCcrX | kCcrN);
    const u32 zero = value == 0 ? kCcrZ : 0;
    if (value < 0) {
        set_ccr(cpu, (kept & kCcrX) | kCcrN | zero);
        return take_exception(cpu, ExitReason::Chk, 6, next_pc);
    }
    if (value > limit) {
        set_ccr(cpu, (kept & kCcrX) | zero);
        return take_exception(cpu, ExitReason::Chk, 6, next_pc);
    }
    set_ccr(cpu, kept | zero);
    return 0;
}

// CHK2 and CMP2 of the register reg_spec() names against the two bounds.
// spec_size carries that extension word and the size's index above it. Sets
// the CCR, and takes Chk when CHK2 finds the value out of bounds.
u32 helper_bounds(CpuState* cpu, u32 lower, u32 upper, u32 spec_size, u32 next_pc) {
    const RegSpec reg = reg_spec(static_cast<u16>(spec_size));
    const Size size = size_of_index(spec_size >> 16);
    const u32 value = reg.address ? cpu->a[reg.reg] : cpu->d[reg.reg];
    const Bounds bounds = check_bounds(value, lower, upper, size, reg.address, cpu->sr & 0x1F);
    set_ccr(cpu, bounds.ccr);
    if (reg.flag && bounds.out) {
        return take_exception(cpu, ExitReason::Chk, 6, next_pc);
    }
    return 0;
}

// PACK: the low byte of dst_value becomes the packed pair; the rest is kept.
u32 helper_pack(CpuState*, u32 word, u32 dst_value, u32 adjust) {
    return (dst_value & 0xFFFFFF00u) | pack_bcd(word, adjust);
}

// UNPK: the low word of dst_value becomes the unpacked pair; the rest is kept.
u32 helper_unpack(CpuState*, u32 byte, u32 dst_value, u32 adjust) {
    return (dst_value & 0xFFFF0000u) | unpack_bcd(byte, adjust);
}

// Where a bit field starts and how wide it is, from the extension word or
// the registers it names. A width of 0 is 32.
void field_extent(const CpuState& cpu, const FieldSpec& s, u32& offset, u32& width) {
    offset = s.offset_in_reg ? cpu.d[s.offset] : s.offset;
    width = s.width_in_reg ? cpu.d[s.width] & 31 : s.width;
    if (width == 0) {
        width = 32;
    }
}

// The bit field group on memory: window holds the bytes the field reaches,
// the first in bits 39-32, and what is returned is what they become. The
// translated code reads and writes them.
u64 helper_bitfield_mem(CpuState* cpu, u64 window, u32 opcode, u32 spec) {
    const FieldSpec s = field_spec(static_cast<u16>(spec));
    u32 offset = 0;
    u32 width = 0;
    field_extent(*cpu, s, offset, width);
    const FieldOp op = field_op_of(static_cast<u16>(opcode));
    const FieldWindow result =
        field_in_memory(op, window, offset & 7, width, offset, cpu->d[s.reg], cpu->sr & 0x1F);
    set_ccr(cpu, result.ccr);
    if (op == FieldOp::Extu || op == FieldOp::Exts || op == FieldOp::Ffo) {
        cpu->d[s.reg] = result.result;
    }
    return result.window;
}

// The bit field group on a data register. The opcode names the operation and
// the register that holds the field; the extension word names the result or
// inserted register and where the offset and width come from.
u32 helper_bitfield_reg(CpuState* cpu, u32 opcode, u32 spec) {
    const FieldSpec s = field_spec(static_cast<u16>(spec));
    u32 offset = 0;
    u32 width = 0;
    field_extent(*cpu, s, offset, width);
    const FieldOp op = field_op_of(static_cast<u16>(opcode));
    const u32 reg = opcode & 7;
    const FieldResult result =
        field_in_register(op, cpu->d[reg], offset, width, cpu->d[s.reg], cpu->sr & 0x1F);
    set_ccr(cpu, result.ccr);
    if (op == FieldOp::Extu || op == FieldOp::Exts || op == FieldOp::Ffo) {
        cpu->d[s.reg] = result.result;
    } else if (op != FieldOp::Tst) {
        cpu->d[reg] = result.value;
    }
    return 0;
}

// The bits a 68040 has in CACR, the enables of its two caches, and in the
// registers of transparent translation.
constexpr u32 kCacr040 = 0x80008000;
constexpr u32 kTransparentBits = 0xFFFFE364;

// MOVEC: moves between the general register spec_dir names and a control
// register. Bit 16 of spec_dir, the low bit of the opcode, is set when the
// general register goes to the control register. SFC and DFC keep three
// bits, CACR its E and F bits, and a CACR write that asks for a clear has
// the translator check which blocks' source bytes changed, dropping all
// translations without the code watch. A 68040 has no such bits in CACR, and
// clears its caches with CINV and CPUSH. Each of its registers keeps the bits
// the manual defines.
u32 helper_movec(CpuState* cpu, Jit* jit, u32 spec_dir) {
    const ControlSpec spec = control_spec(static_cast<u16>(spec_dir));
    u32& general = spec.address ? cpu->a[spec.reg] : cpu->d[spec.reg];
    const bool to_control = (spec_dir & 0x10000) != 0;
    ControlRegs& control = jit->control();
    const bool is040 = jit->cpu_model() == CpuModel::M68040;
    auto move = [&](u32& reg, u32 kept = ~0u) {
        if (to_control) {
            __atomic_store_n(&reg, general & kept, __ATOMIC_RELAXED);
        } else {
            general = reg;
        }
    };
    switch (spec.control) {
    case 0x000:
    case 0x001: {
        u32& reg = spec.control == 0x000 ? control.sfc : control.dfc;
        if (to_control) {
            __atomic_store_n(&reg, general & 7, __ATOMIC_RELAXED);
        } else {
            general = reg;
        }
        break;
    }
    case 0x002:
        if (is040) {
            move(control.cacr, kCacr040);
        } else if (to_control) {
            __atomic_store_n(&control.cacr, general & 3, __ATOMIC_RELAXED);
            if ((general & 0x0C) != 0) {
                jit->cache_cleared();
            }
        } else {
            general = control.cacr & 3;
        }
        break;
    case 0x003: move(control.tc, 0xC000); break;
    case 0x004: move(control.itt0, kTransparentBits); break;
    case 0x005: move(control.itt1, kTransparentBits); break;
    case 0x006: move(control.dtt0, kTransparentBits); break;
    case 0x007: move(control.dtt1, kTransparentBits); break;
    case 0x805: move(control.mmusr, 0xFFFFFFF7); break;
    case 0x806: move(control.urp, 0xFFFFFE00); break;
    case 0x807: move(control.srp, 0xFFFFFE00); break;
    case 0x800:
        if (to_control) {
            cpu->usp = general;
        } else {
            general = cpu->usp;
        }
        break;
    case 0x801: move(control.vbr); break;
    case 0x802: move(control.caar); break;
    case 0x803: move(control.msp); break;
    case 0x804:
        // With banked stacks ISP is the supervisor stack pointer, which A7
        // is wherever MOVEC runs.
        if (cpu->banked != 0) {
            move(cpu->a[7]);
        } else {
            move(control.isp);
        }
        break;
    default: break;
    }
    return 0;
}

// CINV and CPUSH of the instruction cache.
u32 helper_cache_cleared(CpuState*, Jit* jit) {
    jit->cache_cleared();
    return 0;
}

// PTEST: MMUSR says that the address is resident in the page at itself.
u32 helper_ptest(CpuState*, Jit* jit, u32 address) {
    __atomic_store_n(&jit->control().mmusr, (address & 0xFFFFF000) | 1, __ATOMIC_RELAXED);
    return 0;
}

// The floating-point helpers. The operands are in the chain's buffer, which
// the block fills before and empties after.
u32* float_operand(CpuState* cpu) {
    return reinterpret_cast<detail::ChainState*>(cpu)->operand;
}

u32 helper_float_start(CpuState* cpu) {
    fpu::start(cpu->fpu);
    return 0;
}

u32 helper_float_operate(CpuState* cpu, u32 command, u32 pc) {
    fpu::operate(cpu->fpu, command, float_operand(cpu), pc);
    return 0;
}

u32 helper_float_store(CpuState* cpu, u32 command, u32 k, u32 pc) {
    fpu::store(cpu->fpu, command, k, float_operand(cpu), pc);
    return 0;
}

// Whether the condition holds, in the first long of the buffer. One that
// takes its exception does it before the instruction has done anything.
u32 helper_float_condition(CpuState* cpu, u32 predicate, u32 pc) {
    const fpu::Condition holds = fpu::condition(cpu->fpu, predicate, pc);
    if (holds == fpu::Condition::Unordered) {
        return take_exception(cpu, ExitReason::Trap, 48, pc);
    }
    float_operand(cpu)[0] = static_cast<u32>(holds);
    return 0;
}

// How many longs FSAVE stores.
u32 helper_float_save(CpuState* cpu) {
    return fpu::save(cpu->fpu, float_operand(cpu));
}

// How many longs the frame has that starts with the buffer's first, or 0.
u32 helper_float_frame(CpuState* cpu) {
    return fpu::frame_longs(float_operand(cpu)[0]);
}

u32 helper_float_restore(CpuState* cpu) {
    fpu::restore(cpu->fpu, float_operand(cpu));
    return 0;
}

// --- one instruction --------------------------------------------------

// Emits the code of one instruction at a time into a block.
//
// Register use inside an instruction: ESI the source value, EDI the
// destination value or result, R8D the address of the memory access, R10D
// and R11D temporaries, RAX, RCX and RDX scratch for the shared routines.
class Translator {
public:
    // counts_chip: the block's lanes leave out its accesses to chip memory, so
    // it counts them as it makes them.
    Translator(Emitter& e, const detail::Prelude& p, CpuModel model, Jit* jit, bool counts_chip)
        : e_(e), p_(p), model_(model), jit_(jit), counts_chip_(counts_chip),
          sr_bits_(from_68020(model) ? kSrBits020 : kSrBits) {}

    // Returns true if the instruction ends the block.
    bool insn(const Insn& in, u32 pc);

    // Whether the instruction last translated stores to guest memory.
    bool stored() const { return stored_; }

    // Leaves the block for next if the chain has stored to translated code:
    // what follows in the block may be what it overwrote. RBX points at the
    // chain's state, which starts with the CpuState.
    //
    // A 68000 has already prefetched the next instruction's opcode word, so
    // a store to that one word alone does not change what runs next: its old
    // translation stands for this block.
    void leave_if_code_written(u32 next) {
        e_.mov_load(RAX, RBX, __builtin_offsetof(detail::ChainState, code_written), 8);
        e_.movzx(RAX, RAX, 8);
        e_.alu_ri(Alu::Cmp, RAX, 0, 32);
        const usize keep = e_.jcc_rel32(Cc::E);
        if (model_ == CpuModel::M68000) {
            e_.mov_load(RAX, RBX, __builtin_offsetof(detail::ChainState, code_low), 32);
            e_.alu_ri(Alu::Cmp, RAX, static_cast<i32>(next), 32);
            const usize below = e_.jcc_rel32(Cc::B);
            e_.mov_load(RAX, RBX, __builtin_offsetof(detail::ChainState, code_high), 32);
            e_.alu_ri(Alu::Cmp, RAX, static_cast<i32>(next + 2u), 32);
            const usize within = e_.jcc_rel32(Cc::BE);
            e_.patch(below);
            end_at(next);
            e_.patch(within);
            e_.patch(keep);
            return;
        }
        end_at(next);
        e_.patch(keep);
    }

    // Leaves the block for the guest address target.
    void end_at(u32 target) {
        e_.mov_ri(RAX, target, 32);
        go_on();
    }

private:
    void end_reg(Reg target) {
        if (target != RAX) {
            e_.mov_rr(RAX, target, 32);
        }
        go_on();
    }

    // Leaves the block for the guest address in EAX. Each block has a jump of
    // its own, which the processor learns the target of.
    void go_on() {
        e_.call_to(p_.next);
        e_.jmp_r(RAX);
    }

    // Ends the run with pc at the given address and the vector of the
    // exception the 68000 would take (0 for none) in trap_number.
    bool stop(ExitReason why, u32 at, u32 vector) {
        exception_site();
        e_.mov_ri(RAX, at, 32);
        e_.mov_store(RBX, kOffPc, RAX, 32);
        e_.mov_ri(RAX, vector, 32);
        e_.mov_store(RBX, kOffTrap, RAX, 32);
        e_.mov_ri(RAX, static_cast<u32>(why), 32);
        e_.mov_store(RBX, kOffExit, RAX, 32);
        e_.alu_rr(Alu::Xor, RAX, RAX, 32);
        e_.ret();
        return true;
    }

    // Keeps the address of the instruction for the exception it may end the
    // run with. Clobbers RAX.
    void exception_site() {
        e_.mov_ri(RAX, pc_, 32);
        e_.mov_store(RBX, kOffInsnPc, RAX, 32);
    }

    // The faulting-instruction address the fault routines report.
    void fault_pc() {
        if (!pc_loaded_) {
            e_.mov_ri(R15, pc_, 32);
            pc_loaded_ = true;
        }
    }

    // counted is false for a byte that comes over the bus with the one before.
    void read_mem(Size s, bool counted = true) {
        fault_pc();
        e_.call_to((counts_chip_ && counted ? p_.read_counted : p_.read)[size_index(s)]);
    }

    void write_mem(Size s, bool counted = true) {
        fault_pc();
        stored_ = true;
        e_.call_to((counts_chip_ && counted ? p_.write_counted : p_.write)[size_index(s)]);
    }

    void add_r8(u32 value) {
        if (value != 0) {
            e_.alu_ri(Alu::Add, R8, static_cast<i32>(value), 32);
        }
    }

    void index(const Ea& ea) {
        const u32 r = (ea.ext >> 12) & 7;
        e_.mov_load(RCX, RBX, (ea.ext & 0x8000) != 0 ? areg(r) : dreg(r), 32);
        if ((ea.ext & 0x0800) == 0) {
            e_.movsx(RCX, RCX, 16);
        }
        if (from_68020(model_)) {
            const u32 scale = (ea.ext >> 9) & 3;
            if (scale != 0) {
                e_.shift_i(Shift::Shl, RCX, static_cast<u8>(scale), 32);
            }
        }
        e_.alu_rr(Alu::Add, R8, RCX, 32);
    }

    // The long at the address in R8D, into R8D.
    void read_long() {
        read_mem(Size::Long);
        e_.mov_rr(R8, RAX, 32);
    }

    // The address of a 68020 full index word, from the base in R8D: the
    // base displacement, the index, any memory indirection and the outer
    // displacement.
    void full_index(const Ea& ea) {
        if ((ea.ext & 0x80) != 0) {
            e_.alu_rr(Alu::Xor, R8, R8, 32);
        }
        add_r8(ea.value);
        const bool index_suppressed = (ea.ext & 0x40) != 0;
        const u32 iis = ea.ext & 7;
        if (iis == 0) {
            if (!index_suppressed) {
                index(ea);
            }
            return;
        }
        if (iis < 4) {
            if (!index_suppressed) {
                index(ea);
            }
            read_long();
        } else {
            read_long();
            index(ea);
        }
        add_r8(ea.outer);
    }

    // (An)+ and -(An) of a byte move A7 by two to keep it even.
    static u32 increment(const Ea& ea, Size s) {
        return s == Size::Byte && ea.reg == 7 ? 2 : bytes_of(s);
    }

    // The address of a memory operand into R8D, with the side effect of
    // (An)+ and -(An). ext_pc is where the operand's extension word sits.
    void address(const Ea& ea, Size s, u32 ext_pc) {
        switch (ea.mode) {
        case Mode::AnInd:
            e_.mov_load(R8, RBX, areg(ea.reg), 32);
            break;
        case Mode::AnPost:
            e_.mov_load(R8, RBX, areg(ea.reg), 32);
            e_.mov_rr(RCX, R8, 32);
            e_.alu_ri(Alu::Add, RCX, static_cast<i32>(increment(ea, s)), 32);
            e_.mov_store(RBX, areg(ea.reg), RCX, 32);
            break;
        case Mode::AnPre:
            e_.mov_load(R8, RBX, areg(ea.reg), 32);
            e_.alu_ri(Alu::Sub, R8, static_cast<i32>(increment(ea, s)), 32);
            e_.mov_store(RBX, areg(ea.reg), R8, 32);
            break;
        case Mode::AnDisp:
            e_.mov_load(R8, RBX, areg(ea.reg), 32);
            add_r8(ea.value);
            break;
        case Mode::AnIndex:
            e_.mov_load(R8, RBX, areg(ea.reg), 32);
            if (from_68020(model_) && (ea.ext & 0x0100) != 0) {
                full_index(ea);
            } else {
                index(ea);
                add_r8(ea.value);
            }
            break;
        case Mode::AbsW:
        case Mode::AbsL:
            e_.mov_ri(R8, ea.value, 32);
            break;
        case Mode::PcDisp:
            e_.mov_ri(R8, ext_pc + ea.value, 32);
            break;
        case Mode::PcIndex:
            if (from_68020(model_) && (ea.ext & 0x0100) != 0) {
                e_.mov_ri(R8, ext_pc, 32);
                full_index(ea);
            } else {
                e_.mov_ri(R8, ext_pc + ea.value, 32);
                index(ea);
            }
            break;
        default:
            break;
        }
    }

    void widen(Reg r, Size s) {
        if (s != Size::Long) {
            e_.movzx(r, r, bits_of(s));
        }
    }

    // The operand's value, zero-extended to 32 bits, into out. A memory
    // operand leaves its address in R8D.
    void read(const Ea& ea, Size s, Reg out, u32 ext_pc) {
        switch (ea.mode) {
        case Mode::Dn:
            e_.mov_load(out, RBX, dreg(ea.reg), 32);
            widen(out, s);
            return;
        case Mode::An:
            e_.mov_load(out, RBX, areg(ea.reg), 32);
            widen(out, s);
            return;
        case Mode::Imm:
            e_.mov_ri(out, ea.value, 32);
            return;
        default:
            address(ea, s, ext_pc);
            read_mem(s);
            e_.mov_rr(out, RAX, 32);
            return;
        }
    }

    // Stores the low part of val. With have_address, a memory operand's
    // address is already in R8D from the read before.
    void write(const Ea& ea, Size s, Reg val, u32 ext_pc, bool have_address) {
        switch (ea.mode) {
        case Mode::Dn:
            e_.mov_store(RBX, dreg(ea.reg), val, bits_of(s));
            return;
        case Mode::An:
            e_.mov_store(RBX, areg(ea.reg), val, 32);
            return;
        default:
            if (!have_address) {
                address(ea, s, ext_pc);
            }
            e_.mov_rr(RAX, val, 32);
            write_mem(s);
            return;
        }
    }

    // The byte at the address in R8D becomes (byte AND R10D) XOR R11D in one
    // locked access; EAX gets it as it was.
    void update_byte() {
        fault_pc();
        stored_ = true;
        e_.call_to(counts_chip_ ? p_.update_byte_counted : p_.update_byte);
    }

    void logic_flags(Reg r, Size s) {
        e_.alu_rr(Alu::Or, r, r, bits_of(s));
        e_.call_to(p_.ccr_nzvc);
    }

    // CF = X.
    void load_x() {
        e_.mov_load(RCX, RBX, kOffSr, 16);
        e_.shift_i(Shift::Shr, RCX, 5, 16);
    }

    // EAX = 1 if the condition holds, else 0, with ZF set when it does not.
    void condition(u32 cond) {
        e_.movzx_load(RCX, RBX, kOffSr, 16);
        e_.alu_ri(Alu::And, RCX, 15, 32);
        e_.mov_ri(RAX, kCondTable[cond & 15], 32);
        e_.shift_cl(Shift::Shr, RAX, 32);
        e_.alu_ri(Alu::And, RAX, 1, 32);
    }

    void push_imm(u32 value) {
        e_.mov_load(R8, RBX, areg(7), 32);
        e_.alu_ri(Alu::Sub, R8, 4, 32);
        e_.mov_ri(RAX, value, 32);
        write_mem(Size::Long);
        e_.mov_store(RBX, areg(7), R8, 32);
    }

    void push_reg(Reg r) {
        e_.mov_load(R8, RBX, areg(7), 32);
        e_.alu_ri(Alu::Sub, R8, 4, 32);
        e_.mov_rr(RAX, r, 32);
        write_mem(Size::Long);
        e_.mov_store(RBX, areg(7), R8, 32);
    }

    // dst = dst op src with the given CCR routine; CMP stores nothing.
    void binary(const Insn& in, Alu op, usize ccr) {
        read(in.src, in.size, RSI, src_pc_);
        read(in.dst, in.size, RDI, dst_pc_);
        e_.alu_rr(op, RDI, RSI, bits_of(in.size));
        e_.call_to(ccr);
        if (op != Alu::Cmp) {
            write(in.dst, in.size, RDI, dst_pc_, true);
        }
    }

    // ADDX and SUBX: Z is only ever cleared.
    void extended(const Insn& in, Alu op) {
        read(in.src, in.size, RSI, src_pc_);
        read(in.dst, in.size, RDI, dst_pc_);
        load_x();
        e_.alu_rr(op, RDI, RSI, bits_of(in.size));
        e_.call_to(p_.ccr_extend);
        write(in.dst, in.size, RDI, dst_pc_, true);
    }

    // ADDA, SUBA, CMPA and ADDQ/SUBQ to An: the whole register, with the
    // source sign-extended from a word.
    void address_arith(const Insn& in, Alu op) {
        read(in.src, in.size, RSI, src_pc_);
        if (in.size == Size::Word) {
            e_.movsx(RSI, RSI, 16);
        }
        e_.mov_load(RDI, RBX, areg(in.dst.reg), 32);
        e_.alu_rr(op, RDI, RSI, 32);
        if (op == Alu::Cmp) {
            e_.call_to(p_.ccr_nzvc);
        } else {
            e_.mov_store(RBX, areg(in.dst.reg), RDI, 32);
        }
    }

    void negate(const Insn& in, bool extend) {
        read(in.dst, in.size, RDI, dst_pc_);
        e_.mov_ri(RSI, 0, 32);
        if (extend) {
            load_x();
            e_.alu_rr(Alu::Sbb, RSI, RDI, bits_of(in.size));
            e_.call_to(p_.ccr_extend);
        } else {
            e_.alu_rr(Alu::Sub, RSI, RDI, bits_of(in.size));
            e_.call_to(p_.ccr_nzvcx);
        }
        write(in.dst, in.size, RSI, dst_pc_, true);
    }

    void clear(const Insn& in) {
        e_.mov_ri(RSI, 0, 32);
        write(in.dst, in.size, RSI, dst_pc_, false);
        e_.mov_load(RCX, RBX, kOffSr, 16);
        e_.alu_ri(Alu::And, RCX, ~0x0F, 32);
        e_.alu_ri(Alu::Or, RCX, static_cast<i32>(kCcrZ), 32);
        e_.mov_store(RBX, kOffSr, RCX, 16);
    }

    void multiply(const Insn& in, bool is_signed) {
        read(in.src, Size::Word, RSI, src_pc_);
        e_.mov_load(RDI, RBX, dreg(in.dst.reg), 32);
        if (is_signed) {
            e_.movsx(RSI, RSI, 16);
            e_.movsx(RDI, RDI, 16);
        } else {
            e_.movzx(RDI, RDI, 16);
        }
        e_.imul_rr(RDI, RSI, 32);
        e_.mov_store(RBX, dreg(in.dst.reg), RDI, 32);
        logic_flags(RDI, Size::Long);
    }

    void multiply_long(const Insn& in) {
        read(in.src, Size::Long, RSI, src_pc_);
        e_.mov_ri(RDX, in.extra[0], 32);
        call_helper(helper_address(helper_mul_long));
    }

    // ASL, ASR, LSL, LSR, ROL and ROR of a register (count 1-8 or Dn modulo
    // 64) or of a memory word (count 1). The shifts run on 64-bit registers
    // so every count up to 63 gives the 68000 result: left shifts with the
    // operand at the top, right shifts with it at the bottom.
    void shift(const Insn& in) {
        const unsigned w = bits_of(in.size);
        const bool by_register = in.src.mode == Mode::Dn;
        read(in.dst, in.size, RDI, dst_pc_);
        if (by_register) {
            e_.mov_load(RCX, RBX, dreg(in.src.reg), 32);
        } else {
            e_.mov_ri(RCX, in.src.mode == Mode::Imm ? in.src.value : 1, 32);
        }
        const bool left = in.op == Op::ASL || in.op == Op::LSL;
        if (left) {
            e_.shift_i(Shift::Shl, RDI, static_cast<u8>(64 - w), 64);
            if (in.op == Op::ASL) {
                e_.mov_rr(R11, RDI, 64);
            }
        } else if (in.op == Op::ASR) {
            if (w < 32) {
                e_.movsx(RDI, RDI, w);
            }
            e_.movsx(RDI, RDI, 32);
        }
        e_.alu_ri(Alu::And, RCX, 63, 32);  // also clears CF for a count of 0
        switch (in.op) {
        case Op::ASL:
        case Op::LSL:
            e_.shift_cl(Shift::Shl, RDI, 64);
            e_.setcc(Cc::B, R10);
            e_.movzx(R10, R10, 8);
            if (in.op == Op::ASL) {
                // V: the bits shifted through the top were not all alike.
                e_.mov_rr(RDX, RDI, 64);
                e_.shift_cl(Shift::Sar, RDX, 64);
                e_.alu_rr(Alu::Cmp, RDX, R11, 64);
                e_.setcc(Cc::NE, R11);
                e_.movzx(R11, R11, 8);
            } else {
                e_.mov_ri(R11, 0, 32);
            }
            e_.shift_i(Shift::Shr, RDI, static_cast<u8>(64 - w), 64);
            break;
        case Op::LSR:
        case Op::ASR:
            e_.shift_cl(in.op == Op::LSR ? Shift::Shr : Shift::Sar, RDI, 64);
            e_.setcc(Cc::B, R10);
            e_.movzx(R10, R10, 8);
            e_.mov_ri(R11, 0, 32);
            e_.mov_rr(RDI, RDI, 32);
            if (w < 32) {
                e_.movzx(RDI, RDI, w);
            }
            break;
        default: {
            // ROL and ROR: C is the bit that came round last, if any did.
            e_.shift_cl(in.op == Op::ROL ? Shift::Rol : Shift::Ror, RDI, w);
            e_.mov_rr(R10, RDI, 32);
            if (in.op == Op::ROR) {
                e_.shift_i(Shift::Shr, R10, static_cast<u8>(w - 1), 32);
            }
            e_.alu_ri(Alu::And, R10, 1, 32);
            e_.alu_rr(Alu::Or, RCX, RCX, 32);
            e_.setcc(Cc::NE, RAX);
            e_.movzx(RAX, RAX, 8);
            e_.alu_rr(Alu::And, R10, RAX, 32);
            e_.mov_ri(R11, 0, 32);
            break;
        }
        }
        const bool rotate = in.op == Op::ROL || in.op == Op::ROR;
        if (rotate) {
            logic_shift(w, p_.ccr_shift);
        } else if (!by_register) {
            logic_shift(w, p_.ccr_shift_x);
        } else {
            // X stays as it was when the count is 0.
            e_.alu_rr(Alu::Or, RCX, RCX, 32);
            const usize zero = e_.jcc_rel32(Cc::E);
            logic_shift(w, p_.ccr_shift_x);
            const usize done = e_.jmp_rel32();
            e_.patch(zero);
            logic_shift(w, p_.ccr_shift);
            e_.patch(done);
        }
        write(in.dst, in.size, RDI, dst_pc_, true);
    }

    void logic_shift(unsigned w, usize routine) {
        e_.alu_rr(Alu::Or, RDI, RDI, w);
        e_.call_to(routine);
    }

    // TAS: N and Z from the byte as it was, then bit 7 set. On memory the two
    // are one locked access.
    void test_and_set(const Insn& in) {
        if (in.dst.mode == Mode::Dn) {
            read(in.dst, Size::Byte, RDI, dst_pc_);
            logic_flags(RDI, Size::Byte);
            e_.alu_ri(Alu::Or, RDI, 0x80, 32);
            write(in.dst, Size::Byte, RDI, dst_pc_, true);
            return;
        }
        address(in.dst, Size::Byte, dst_pc_);
        e_.mov_ri(R10, 0x7F, 32);
        e_.mov_ri(R11, 0x80, 32);
        update_byte();
        e_.mov_rr(RDI, RAX, 32);
        logic_flags(RDI, Size::Byte);
    }

    // CAS: the operand takes Du if it equals Dc, else Dc takes the operand;
    // the flags are those of comparing the two. A word or long at an odd
    // address, or a long that crosses a cache line, where a locked exchange
    // would lock the whole bus, ends the block, for run() to do with the
    // other processors paused, with the address in fault_addr.
    void compare_and_swap(const Insn& in) {
        const CasSpec s = cas_spec(in.extra[0]);
        address(in.dst, in.size, dst_pc_);
        fault_pc();
        if (in.size != Size::Byte) {
            e_.mov_rr(RCX, R8, 32);
            e_.alu_ri(Alu::And, RCX, 1, 32);
            const usize odd = e_.jcc_rel32(Cc::NE);
            usize locked = 0;
            if (in.size == Size::Long) {
                // An even long crosses when it starts 62 bytes into a line.
                e_.mov_rr(RCX, R8, 32);
                e_.alu_rr(Alu::Add, RCX, R12, 64);
                e_.alu_ri(Alu::And, RCX, 63, 32);
                e_.alu_ri(Alu::Cmp, RCX, 62, 32);
                locked = e_.jcc_rel32(Cc::NE);
            } else {
                locked = e_.jmp_rel32();
            }
            e_.patch(odd);
            e_.mov_store(RBX, kOffFault, R8, 32);
            leave_for_run(in.opcode);
            e_.patch(locked);
        }
        e_.mov_load(R10, RBX, dreg(s.compare), 32);
        e_.mov_load(R11, RBX, dreg(s.update), 32);
        stored_ = true;
        e_.call_to((counts_chip_ ? p_.cas_counted : p_.cas)[size_index(in.size)]);
        e_.mov_rr(RDI, RAX, 32);
        e_.alu_rr(Alu::Cmp, RDI, R10, bits_of(in.size));
        e_.call_to(p_.ccr_nzvc);
        // After a match this is what Dc holds already.
        e_.mov_store(RBX, dreg(s.compare), RDI, bits_of(in.size));
    }

    // Ends the block at this instruction and hands its opcode to run().
    void leave_for_run(u16 opcode) {
        e_.mov_ri(RAX, pc_, 32);
        e_.mov_store(RBX, kOffPc, RAX, 32);
        e_.mov_ri(RAX, opcode, 32);
        e_.ret();
    }

    // ECX = the bit number of BTST, BCHG, BCLR or BSET, modulo the width.
    void bit_number(const Insn& in, u32 width) {
        if (in.src.mode == Mode::Imm) {
            e_.mov_ri(RCX, in.src.value & (width - 1), 32);
        } else {
            e_.mov_load(RCX, RBX, dreg(in.src.reg), 32);
            e_.alu_ri(Alu::And, RCX, static_cast<i32>(width - 1), 32);
        }
    }

    // Z = the inverse of the bit of EDI that ECX numbers.
    void z_from_bit() {
        e_.mov_rr(RAX, RDI, 32);
        e_.shift_cl(Shift::Shr, RAX, 32);
        e_.alu_ri(Alu::And, RAX, 1, 32);
        e_.alu_ri(Alu::Xor, RAX, 1, 32);
        e_.shift_i(Shift::Shl, RAX, 2, 32);
        e_.mov_load(RDX, RBX, kOffSr, 16);
        e_.alu_ri(Alu::And, RDX, static_cast<i32>(~kCcrZ), 32);
        e_.alu_rr(Alu::Or, RDX, RAX, 32);
        e_.mov_store(RBX, kOffSr, RDX, 16);
    }

    // BCHG, BCLR and BSET on memory. Programs take locks with them, so the
    // read and the write are one locked access, as for TAS.
    void change_memory_bit(const Insn& in) {
        address(in.dst, Size::Byte, dst_pc_);
        bit_number(in, 8);
        // What update_byte takes: the bits it keeps and then flips.
        e_.mov_ri(R11, 1, 32);
        e_.shift_cl(Shift::Shl, R11, 32);
        if (in.op == Op::BCHG) {
            e_.mov_ri(R10, 0xFF, 32);
        } else {
            e_.mov_rr(R10, R11, 32);
            e_.alu_ri(Alu::Xor, R10, -1, 32);
        }
        if (in.op == Op::BCLR) {
            e_.mov_ri(R11, 0, 32);
        }
        update_byte();
        e_.mov_rr(RDI, RAX, 32);
        bit_number(in, 8);
        z_from_bit();
    }

    // BTST, BCHG, BCLR and BSET: the bit number is taken modulo 32 on a
    // register and modulo 8 on memory; Z is the inverse of the old bit.
    void bit(const Insn& in) {
        if (in.op != Op::BTST && in.dst.mode != Mode::Dn) {
            change_memory_bit(in);
            return;
        }
        const u32 w = in.dst.mode == Mode::Dn ? 32 : 8;
        read(in.dst, in.size, RDI, dst_pc_);
        bit_number(in, w);
        z_from_bit();
        if (in.op == Op::BTST) {
            return;
        }
        e_.mov_ri(RAX, 1, 32);
        e_.shift_cl(Shift::Shl, RAX, 32);
        if (in.op == Op::BCHG) {
            e_.alu_rr(Alu::Xor, RDI, RAX, 32);
        } else if (in.op == Op::BSET) {
            e_.alu_rr(Alu::Or, RDI, RAX, 32);
        } else {
            e_.alu_ri(Alu::Xor, RAX, -1, 32);
            e_.alu_rr(Alu::And, RDI, RAX, 32);
        }
        write(in.dst, in.size, RDI, dst_pc_, true);
    }

    // MOVEM. The -(An) form takes its mask reversed (bit 0 is A7) and
    // stores A7 first, downwards; a stored An is its value before the
    // instruction. In the (An)+ form the final address wins over a value
    // loaded into An. Words load sign-extended into data registers too.
    void movem(const Insn& in) {
        const u32 n = bytes_of(in.size);
        if (in.dst.mode == Mode::Imm) {
            const u32 mask = in.dst.value;
            if (in.src.mode == Mode::AnPost) {
                e_.mov_load(R8, RBX, areg(in.src.reg), 32);
            } else {
                address(in.src, in.size, src_pc_);
            }
            for (u32 i = 0; i < 16; ++i) {
                if ((mask >> i & 1) == 0) {
                    continue;
                }
                read_mem(in.size);
                if (in.size == Size::Word) {
                    e_.movsx(RAX, RAX, 16);
                }
                e_.mov_store(RBX, any_reg(i), RAX, 32);
                add_r8(n);
            }
            if (in.src.mode == Mode::AnPost) {
                e_.mov_store(RBX, areg(in.src.reg), R8, 32);
            }
            return;
        }
        const u32 mask = in.src.value;
        if (in.dst.mode == Mode::AnPre) {
            e_.mov_load(R8, RBX, areg(in.dst.reg), 32);
            for (u32 i = 0; i < 16; ++i) {
                if ((mask >> i & 1) == 0) {
                    continue;
                }
                e_.alu_ri(Alu::Sub, R8, static_cast<i32>(n), 32);
                e_.mov_load(RAX, RBX, any_reg(15 - i), 32);
                write_mem(in.size);
            }
            e_.mov_store(RBX, areg(in.dst.reg), R8, 32);
            return;
        }
        address(in.dst, in.size, dst_pc_);
        for (u32 i = 0; i < 16; ++i) {
            if ((mask >> i & 1) == 0) {
                continue;
            }
            e_.mov_load(RAX, RBX, any_reg(i), 32);
            write_mem(in.size);
            add_r8(n);
        }
    }

    // LINK An,#d: push An, An = SP, SP += d. LINK A7 pushes the decremented
    // A7.
    void link(const Insn& in) {
        const u32 r = in.src.reg;
        e_.mov_load(R8, RBX, areg(7), 32);
        e_.alu_ri(Alu::Sub, R8, 4, 32);
        if (r == 7) {
            e_.mov_rr(RAX, R8, 32);
        } else {
            e_.mov_load(RAX, RBX, areg(r), 32);
        }
        write_mem(Size::Long);
        e_.mov_store(RBX, areg(r), R8, 32);
        e_.mov_rr(RAX, R8, 32);
        add_value(RAX, in.dst.value);
        e_.mov_store(RBX, areg(7), RAX, 32);
    }

    // UNLK An: SP = An, An = pop. UNLK A7 leaves A7 = the popped value.
    void unlink(const Insn& in) {
        const u32 r = in.dst.reg;
        e_.mov_load(R8, RBX, areg(r), 32);
        read_mem(Size::Long);
        e_.alu_ri(Alu::Add, R8, 4, 32);
        e_.mov_store(RBX, areg(7), R8, 32);
        e_.mov_store(RBX, areg(r), RAX, 32);
    }

    void add_value(Reg r, u32 value) {
        if (value != 0) {
            e_.alu_ri(Alu::Add, r, static_cast<i32>(value), 32);
        }
    }

    // EXG: swaps two whole registers and sets no flags.
    void exchange(const Insn& in) {
        const i32 a = in.src.mode == Mode::Dn ? dreg(in.src.reg) : areg(in.src.reg);
        const i32 b = in.dst.mode == Mode::Dn ? dreg(in.dst.reg) : areg(in.dst.reg);
        e_.mov_load(RSI, RBX, a, 32);
        e_.mov_load(RDI, RBX, b, 32);
        e_.mov_store(RBX, a, RDI, 32);
        e_.mov_store(RBX, b, RSI, 32);
    }

    // A branch if the condition in EAX holds, and on to the next instruction
    // if it does not.
    void branch_if_true(u32 target) {
        const usize not_taken = e_.jcc_rel32(Cc::E);
        end_at(target);
        e_.patch(not_taken);
        end_at(next_);
    }

    // The rest of DBcc and FDBcc after the condition: while it does not hold,
    // the counter goes down and the branch is taken until it is -1.
    void count_and_branch(u32 counter_reg, u32 target) {
        const usize holds = e_.jcc_rel32(Cc::NE);
        const i32 counter = dreg(counter_reg);
        e_.mov_load(RSI, RBX, counter, 32);
        e_.alu_ri(Alu::Sub, RSI, 1, 16);
        e_.mov_store(RBX, counter, RSI, 16);
        e_.alu_ri(Alu::Cmp, RSI, -1, 16);
        const usize expired = e_.jcc_rel32(Cc::E);
        end_at(target);
        e_.patch(holds);
        e_.patch(expired);
        end_at(next_);
    }

    bool branch(const Insn& in) {
        const u32 target = pc_ + 2 + in.dst.value;
        switch (in.op) {
        case Op::BRA:
            end_at(target);
            return true;
        case Op::BSR:
            push_imm(next_);
            end_at(target);
            return true;
        case Op::Bcc: {
            condition(in.cond);
            branch_if_true(target);
            return true;
        }
        default: {  // DBcc
            condition(in.cond);
            count_and_branch(in.src.reg, target);
            return true;
        }
        }
    }

    void call_helper(u64 fn) {
        e_.mov_rr(RDI, RBX, 64);
        e_.call_abs(fn);
    }

    // After a helper that may end the run.
    void leave_if_stopped() {
        e_.alu_rr(Alu::Or, RAX, RAX, 32);
        e_.jcc_to(Cc::NE, p_.helper_exit);
    }

    // The privileged instructions end the run with S clear.
    void require_supervisor() {
        e_.mov_load(RCX, RBX, kOffSr, 16);
        e_.alu_ri(Alu::And, RCX, 0x2000, 32);
        const usize supervisor = e_.jcc_rel32(Cc::NE);
        stop(ExitReason::Privilege, pc_, 8);
        e_.patch(supervisor);
    }

    // ABCD, SBCD and NBCD. A memory destination's address survives the
    // helper call in R14.
    void decimal(const Insn& in) {
        if (in.op == Op::NBCD) {
            read(in.dst, Size::Byte, RSI, dst_pc_);
            e_.mov_ri(RDX, 0, 32);
        } else {
            read(in.src, Size::Byte, RSI, src_pc_);
            read(in.dst, Size::Byte, RDX, dst_pc_);
        }
        e_.mov_rr(R14, R8, 32);
        e_.mov_ri(RCX, in.op == Op::ABCD ? 0 : 1, 32);
        call_helper(helper_address(helper_bcd));
        e_.mov_rr(RDI, RAX, 32);
        e_.mov_rr(R8, R14, 32);
        write(in.dst, Size::Byte, RDI, dst_pc_, true);
    }

    void rotate_extend(const Insn& in) {
        read(in.dst, in.size, RSI, dst_pc_);
        if (in.src.mode == Mode::Dn) {
            e_.mov_load(RDX, RBX, dreg(in.src.reg), 32);
        } else {
            e_.mov_ri(RDX, in.src.mode == Mode::Imm ? in.src.value : 1, 32);
        }
        e_.mov_rr(R14, R8, 32);
        e_.mov_ri(RCX, bits_of(in.size) | (in.op == Op::ROXL ? 0x100u : 0u), 32);
        call_helper(helper_address(helper_rox));
        e_.mov_rr(RDI, RAX, 32);
        e_.mov_rr(R8, R14, 32);
        write(in.dst, in.size, RDI, dst_pc_, true);
    }

    void divide(const Insn& in) {
        exception_site();
        read(in.src, Size::Word, RSI, src_pc_);
        e_.mov_ri(RDX, in.dst.reg | (in.op == Op::DIVS ? 0x100u : 0u), 32);
        e_.mov_ri(RCX, next_, 32);
        call_helper(helper_address(helper_divide));
        leave_if_stopped();
    }

    void divide_long(const Insn& in) {
        exception_site();
        read(in.src, Size::Long, RSI, src_pc_);
        e_.mov_ri(RDX, in.extra[0], 32);
        e_.mov_ri(RCX, next_, 32);
        call_helper(helper_address(helper_div_long));
        leave_if_stopped();
    }

    void check(const Insn& in) {
        exception_site();
        read(in.src, in.size, RSI, src_pc_);
        e_.mov_ri(RDX, in.dst.reg, 32);
        e_.mov_ri(RCX, next_, 32);
        call_helper(helper_address(in.size == Size::Long ? helper_chk_long : helper_chk));
        leave_if_stopped();
    }

    // CHK2 and CMP2: the two bounds at the operand, then the register the
    // instruction word names.
    void bounds_check(const Insn& in) {
        address(in.src, in.size, src_pc_);
        read_mem(in.size);
        e_.mov_rr(RSI, RAX, 32);
        add_r8(bytes_of(in.size));
        read_mem(in.size);
        e_.mov_rr(RDX, RAX, 32);
        exception_site();
        e_.mov_ri(RCX, in.extra[0] | (size_index(in.size) << 16), 32);
        e_.mov_ri(R8, next_, 32);
        call_helper(helper_address(helper_bounds));
        leave_if_stopped();
    }

    // PACK and UNPK of two data registers or two predecrement operands.
    void pack_unpk(const Insn& in) {
        const bool packed = in.op == Op::PACK;
        if (in.src.mode == Mode::Dn) {
            e_.mov_load(RSI, RBX, dreg(in.src.reg), 32);
            e_.mov_load(RDX, RBX, dreg(in.dst.reg), 32);
            e_.mov_ri(RCX, in.extra[0], 32);
            call_helper(helper_address(packed ? helper_pack : helper_unpack));
            e_.mov_store(RBX, dreg(in.dst.reg), RAX, 32);
            return;
        }
        if (packed) {
            address(in.src, Size::Byte, src_pc_);
            read_mem(Size::Byte);
            e_.mov_rr(R10, RAX, 32);
            address(in.src, Size::Byte, src_pc_);
            read_mem(Size::Byte);
            e_.shift_i(Shift::Shl, RAX, 8, 32);
            e_.alu_rr(Alu::Or, RAX, R10, 32);
            e_.mov_rr(RSI, RAX, 32);
            e_.mov_ri(RDX, 0, 32);
            e_.mov_ri(RCX, in.extra[0], 32);
            call_helper(helper_address(helper_pack));
            address(in.dst, Size::Byte, dst_pc_);
            write_mem(Size::Byte);
            return;
        }
        address(in.src, Size::Byte, src_pc_);
        read_mem(Size::Byte);
        e_.mov_rr(RSI, RAX, 32);
        e_.mov_ri(RDX, 0, 32);
        e_.mov_ri(RCX, in.extra[0], 32);
        call_helper(helper_address(helper_unpack));
        e_.mov_rr(R10, RAX, 32);
        address(in.dst, Size::Byte, dst_pc_);
        write_mem(Size::Byte);
        e_.mov_rr(RAX, R10, 32);
        e_.shift_i(Shift::Shr, RAX, 8, 32);
        address(in.dst, Size::Byte, dst_pc_);
        write_mem(Size::Byte);
    }

    void bit_field(const Insn& in) {
        if (in.dst.mode == Mode::Dn) {
            e_.mov_ri(RSI, in.opcode, 32);
            e_.mov_ri(RDX, in.extra[0], 32);
            call_helper(helper_address(helper_bitfield_reg));
            return;
        }
        memory_bit_field(in);
    }

    // R11D = the bytes a field reaches, 1 to 5, when a register has a say in
    // it. Clobbers RCX.
    void field_bytes(const FieldSpec& s) {
        if (s.offset_in_reg) {
            e_.mov_load(R11, RBX, dreg(s.offset), 32);
            e_.alu_ri(Alu::And, R11, 7, 32);
        } else {
            e_.mov_ri(R11, s.offset & 7, 32);
        }
        if (s.width_in_reg) {
            // The low five bits, with 0 for 32.
            e_.mov_load(RCX, RBX, dreg(s.width), 32);
            e_.alu_ri(Alu::Sub, RCX, 1, 32);
            e_.alu_ri(Alu::And, RCX, 31, 32);
            e_.alu_ri(Alu::Add, RCX, 1, 32);
            e_.alu_rr(Alu::Add, R11, RCX, 32);
        } else {
            e_.alu_ri(Alu::Add, R11, s.width == 0 ? 32 : s.width, 32);
        }
        e_.alu_ri(Alu::Add, R11, 7, 32);
        e_.shift_i(Shift::Shr, R11, 3, 32);
    }

    // A field in memory. Its bytes are gathered into R10, the helper changes
    // them there, and an instruction that writes puts them back; R14 keeps
    // the first one's address. The read and the write are separate accesses,
    // as on a 68020.
    void memory_bit_field(const Insn& in) {
        const FieldSpec s = field_spec(in.extra[0]);
        const bool fixed = !s.offset_in_reg && !s.width_in_reg;
        const u32 count = ((s.offset & 7) + (s.width == 0 ? 32 : s.width) + 7) >> 3;

        address(in.dst, Size::Byte, dst_pc_);
        if (s.offset_in_reg) {
            // The offset is signed and may reach either way.
            e_.mov_load(RCX, RBX, dreg(s.offset), 32);
            e_.shift_i(Shift::Sar, RCX, 3, 32);
            e_.alu_rr(Alu::Add, R8, RCX, 32);
        } else {
            add_r8(s.offset >> 3);
        }
        e_.mov_rr(R14, R8, 32);
        fault_pc();  // ahead of the accesses, some of which may be skipped
        if (!fixed) {
            field_bytes(s);
        }

        // Runs access for each byte of the field, with its address in R8D. The
        // processor takes the field in one bus access, so the first byte alone
        // counts as one.
        constexpr u32 kFirstShift = 32;
        auto each_byte = [&](auto access) {
            for (u32 i = 0; i < (fixed ? count : 5u); ++i) {
                usize past = 0;
                if (!fixed && i != 0) {
                    e_.alu_ri(Alu::Cmp, R11, i, 32);
                    past = e_.jcc_rel32(Cc::BE);
                }
                access(kFirstShift - 8 * i);
                if (past != 0) {
                    e_.patch(past);
                }
                add_r8(1);
            }
        };

        e_.alu_rr(Alu::Xor, R10, R10, 32);
        each_byte([&](u32 shift) {
            read_mem(Size::Byte, shift == kFirstShift);
            if (shift != 0) {
                e_.shift_i(Shift::Shl, RAX, static_cast<u8>(shift), 64);
            }
            e_.alu_rr(Alu::Or, R10, RAX, 64);
        });
        e_.mov_rr(RSI, R10, 64);
        e_.mov_ri(RDX, in.opcode, 32);
        e_.mov_ri(RCX, in.extra[0], 32);
        call_helper(helper_address(helper_bitfield_mem));

        const FieldOp op = field_op_of(in.opcode);
        if (op == FieldOp::Tst || op == FieldOp::Extu || op == FieldOp::Exts ||
            op == FieldOp::Ffo) {
            return;
        }
        e_.mov_rr(R10, RAX, 64);
        e_.mov_rr(R8, R14, 32);
        if (!fixed) {
            field_bytes(s);  // the registers are as they were
        }
        each_byte([&](u32 shift) {
            e_.mov_rr(RAX, R10, 64);
            if (shift != 0) {
                e_.shift_i(Shift::Shr, RAX, static_cast<u8>(shift), 64);
            }
            write_mem(Size::Byte, shift == kFirstShift);
        });
    }

    // MOVEP: every other byte from the address on, high byte first.
    void move_peripheral(const Insn& in) {
        const u32 n = bytes_of(in.size);
        if (in.dst.mode == Mode::Dn) {
            address(in.src, in.size, src_pc_);
            for (u32 i = 0; i < n; ++i) {
                read_mem(Size::Byte);
                if (i == 0) {
                    e_.mov_rr(R10, RAX, 32);
                } else {
                    e_.shift_i(Shift::Shl, R10, 8, 32);
                    e_.alu_rr(Alu::Or, R10, RAX, 32);
                }
                add_r8(2);
            }
            e_.mov_store(RBX, dreg(in.dst.reg), R10, bits_of(in.size));
            return;
        }
        address(in.dst, in.size, dst_pc_);
        e_.mov_load(R10, RBX, dreg(in.src.reg), 32);
        for (u32 i = 0; i < n; ++i) {
            e_.mov_rr(RAX, R10, 32);
            if (i + 1 < n) {
                e_.shift_i(Shift::Shr, RAX, static_cast<u8>(8 * (n - 1 - i)), 32);
            }
            write_mem(Size::Byte);
            add_r8(2);
        }
    }

    // MOVE16: a line of 16 bytes, aligned, by way of the chain's buffer. The
    // registers move after both accesses, and once when they are the same.
    void move_line(const Insn& in) {
        const auto line = [&](const Ea& ea, u32 ext_pc) {
            if (ea.mode == Mode::AnPost) {
                e_.mov_load(R8, RBX, areg(ea.reg), 32);
            } else {
                address(ea, Size::Long, ext_pc);
            }
            e_.alu_ri(Alu::And, R8, ~15, 32);
        };
        line(in.src, src_pc_);
        for (u32 i = 0; i < 4; ++i) {
            read_mem(Size::Long);
            e_.mov_store(RBX, operand_at(i), RAX, 32);
            add_r8(4);
        }
        line(in.dst, dst_pc_);
        for (u32 i = 0; i < 4; ++i) {
            e_.mov_load(RAX, RBX, operand_at(i), 32);
            write_mem(Size::Long);
            add_r8(4);
        }
        const auto advance = [&](const Ea& ea) {
            if (ea.mode == Mode::AnPost) {
                e_.mov_load(RCX, RBX, areg(ea.reg), 32);
                e_.alu_ri(Alu::Add, RCX, 16, 32);
                e_.mov_store(RBX, areg(ea.reg), RCX, 32);
            }
        };
        advance(in.src);
        if (in.dst.reg != in.src.reg || in.src.mode != in.dst.mode) {
            advance(in.dst);
        }
    }

    // CINV and CPUSH write nothing back and drop no data: memory is what the
    // caches hold. Without the instruction cache's bit there is nothing to do.
    void clear_caches(const Insn& in) {
        if ((in.opcode & 0x80) != 0) {
            e_.mov_ri(RSI, reinterpret_cast<u64>(jit_), 64);
            call_helper(helper_address(helper_cache_cleared));
        }
    }

    // Ends the run with the exception a floating-point instruction left, the
    // vector in EAX.
    void take_float_exception(u32 at) {
        e_.mov_store(RBX, kOffTrap, RAX, 32);
        exception_site();
        e_.mov_ri(RAX, at, 32);
        e_.mov_store(RBX, kOffPc, RAX, 32);
        e_.mov_ri(RAX, static_cast<u32>(ExitReason::Trap), 32);
        e_.mov_store(RBX, kOffExit, RAX, 32);
        e_.alu_rr(Alu::Xor, RAX, RAX, 32);
        e_.ret();
    }

    // What every floating-point instruction starts with but FSAVE and
    // FRESTORE: the exception the one before it left is taken first.
    void float_exception_first() {
        e_.mov_load(RAX, RBX, kOffFpuPending, 32);
        e_.alu_rr(Alu::Or, RAX, RAX, 32);
        const usize none = e_.jcc_rel32(Cc::E);
        take_float_exception(pc_);
        e_.patch(none);
    }

    // The registers as after a reset, for an instruction that reaches them
    // without a helper.
    void float_registers_ready() {
        e_.mov_load(RAX, RBX, kOffFpuUsed, 32);
        e_.alu_rr(Alu::Or, RAX, RAX, 32);
        const usize ready = e_.jcc_rel32(Cc::NE);
        call_helper(helper_address(helper_float_start));
        e_.patch(ready);
    }

    // Longs between memory from the address in R8D up and the chain's buffer.
    // R8D is after them then.
    void load_longs(u32 first, u32 count) {
        for (u32 i = first; i < first + count; ++i) {
            read_mem(Size::Long);
            e_.mov_store(RBX, operand_at(i), RAX, 32);
            add_r8(4);
        }
    }
    void store_longs(u32 first, u32 count) {
        for (u32 i = first; i < first + count; ++i) {
            e_.mov_load(RAX, RBX, operand_at(i), 32);
            write_mem(Size::Long);
            add_r8(4);
        }
    }

    // The address of an operand of so many longs into R8D, with (An)+ and
    // -(An) moving by all of them.
    void address_longs(const Ea& ea, u32 count, u32 ext_pc) {
        if (ea.mode != Mode::AnPost && ea.mode != Mode::AnPre) {
            address(ea, Size::Long, ext_pc);
            return;
        }
        const i32 bytes = static_cast<i32>(4 * count);
        e_.mov_load(R8, RBX, areg(ea.reg), 32);
        e_.mov_rr(RCX, R8, 32);
        e_.alu_ri(ea.mode == Mode::AnPost ? Alu::Add : Alu::Sub, RCX, bytes, 32);
        e_.mov_store(RBX, areg(ea.reg), RCX, 32);
        if (ea.mode == Mode::AnPre) {
            e_.mov_rr(R8, RCX, 32);
        }
    }

    // FMOVE to a register, and all the arithmetic.
    void float_operate(const Insn& in) {
        float_exception_first();
        if (in.src.mode == Mode::None) {
            // A register or a constant: nothing to fetch.
        } else if (in.size != Size::None) {
            read(in.src, in.size, RAX, src_pc_);
            e_.mov_store(RBX, operand_at(0), RAX, 32);
        } else {
            load_float_operand(in, float_format_bytes(float_command(in.extra[0]).format) / 4);
        }
        e_.mov_ri(RSI, in.extra[0], 32);
        e_.mov_ri(RDX, pc_, 32);
        call_helper(helper_address(helper_float_operate));
    }

    void load_float_operand(const Insn& in, u32 longs) {
        if (in.src.mode == Mode::Imm) {
            const u32 parts[3] = {in.src.value, in.src.outer, in.imm_low};
            for (u32 i = 0; i < longs; ++i) {
                e_.mov_ri(RAX, parts[i], 32);
                e_.mov_store(RBX, operand_at(i), RAX, 32);
            }
            return;
        }
        address_longs(in.src, longs, src_pc_);
        load_longs(0, longs);
    }

    // FMOVE from a register. An exception it has is taken at once, after the
    // store, with the operand's address in its frame.
    void float_store(const Insn& in) {
        const FloatCommand command = float_command(in.extra[0]);
        float_exception_first();
        if (command.format == FloatFormat::PackedK) {
            e_.mov_load(RDX, RBX, dreg((in.extra[0] >> 4) & 7), 32);
        } else {
            e_.mov_ri(RDX, command.operation, 32);
        }
        e_.mov_ri(RSI, in.extra[0], 32);
        e_.mov_ri(RCX, pc_, 32);
        call_helper(helper_address(helper_float_store));
        if (in.dst.mode == Mode::Dn) {
            e_.mov_load(RSI, RBX, operand_at(0), 32);
            write(in.dst, in.size, RSI, dst_pc_, false);
            e_.alu_rr(Alu::Xor, R8, R8, 32);
        } else if (in.size != Size::None) {
            address(in.dst, in.size, dst_pc_);
            e_.mov_load(RAX, RBX, operand_at(0), 32);
            write_mem(in.size);
        } else {
            const u32 longs = float_format_bytes(command.format) / 4;
            address_longs(in.dst, longs, dst_pc_);
            store_longs(0, longs);
            e_.alu_ri(Alu::Sub, R8, static_cast<i32>(4 * longs), 32);
        }
        e_.mov_load(RAX, RBX, kOffFpuPending, 32);
        e_.alu_rr(Alu::Or, RAX, RAX, 32);
        const usize none = e_.jcc_rel32(Cc::E);
        e_.mov_store(RBX, kOffFault, R8, 32);
        take_float_exception(next_);
        e_.patch(none);
    }

    // FMOVE and FMOVEM of the control registers: FPCR at the lowest address,
    // then FPSR and FPIAR.
    void float_control(const Insn& in) {
        struct Control {
            u32 bit;
            i32 at;
            u32 writable;
        };
        constexpr Control kControls[3] = {
            {4, kOffFpu + __builtin_offsetof(FpuState, fpcr), fpu::kFpcrBits},
            {2, kOffFpu + __builtin_offsetof(FpuState, fpsr), fpu::kFpsrBits},
            {1, kOffFpu + __builtin_offsetof(FpuState, fpiar), 0xFFFFFFFF},
        };
        const u32 list = (in.extra[0] >> 10) & 7;
        const bool store = (in.extra[0] & 0x2000) != 0;
        const Ea& ea = store ? in.dst : in.src;
        const u32 count = (list & 1) + (list >> 1 & 1) + (list >> 2);
        const bool one_register = ea.mode == Mode::Dn || ea.mode == Mode::An;
        const i32 reg = ea.mode == Mode::Dn ? dreg(ea.reg) : areg(ea.reg);
        float_exception_first();
        float_registers_ready();
        if (store) {
            if (!one_register) {
                address_longs(ea, count, dst_pc_);
            }
            for (const Control& c : kControls) {
                if ((list & c.bit) == 0) {
                    continue;
                }
                e_.mov_load(RAX, RBX, c.at, 32);
                if (one_register) {
                    e_.mov_store(RBX, reg, RAX, 32);
                } else {
                    write_mem(Size::Long);
                    add_r8(4);
                }
            }
            return;
        }
        if (one_register) {
            e_.mov_load(RAX, RBX, reg, 32);
            e_.mov_store(RBX, operand_at(0), RAX, 32);
        } else {
            load_float_operand(in, count);
        }
        u32 at = 0;
        for (const Control& c : kControls) {
            if ((list & c.bit) == 0) {
                continue;
            }
            e_.mov_load(RAX, RBX, operand_at(at++), 32);
            e_.alu_ri(Alu::And, RAX, static_cast<i32>(c.writable), 32);
            e_.mov_store(RBX, c.at, RAX, 32);
        }
    }

    // FMOVEM of the data registers, which go as they are and set nothing. A
    // list in a data register is tested a register at a time.
    void float_movem(const Insn& in) {
        const u32 command = in.extra[0];
        const bool store = (command & 0x2000) != 0;
        const bool dynamic = (command & 0x0800) != 0;
        const Ea& ea = store ? in.dst : in.src;
        const bool down = ea.mode == Mode::AnPre;
        float_exception_first();
        float_registers_ready();
        if (dynamic) {
            e_.mov_load(R14, RBX, dreg((command >> 4) & 7), 32);
        }
        if (down || ea.mode == Mode::AnPost) {
            e_.mov_load(R8, RBX, areg(ea.reg), 32);
        } else {
            address(ea, Size::Long, store ? dst_pc_ : src_pc_);
        }
        fault_pc();  // ahead of the accesses, some of which may be skipped
        // FP0 has the lowest address, and downwards the highest bit is FP7's.
        for (u32 bit = 8; bit-- > 0;) {
            const u32 reg = down ? bit : 7 - bit;
            usize skip = 0;
            if (dynamic) {
                e_.mov_rr(RAX, R14, 32);
                e_.alu_ri(Alu::And, RAX, static_cast<i32>(1u << bit), 32);
                skip = e_.jcc_rel32(Cc::E);
            } else if ((command >> bit & 1) == 0) {
                continue;
            }
            if (down) {
                e_.alu_ri(Alu::Sub, R8, 12, 32);
            }
            const i32 at = kOffFpu + static_cast<i32>(reg * sizeof(FpuRegister));
            for (i32 word = 0; word < 12; word += 4) {
                if (store) {
                    e_.mov_load(RAX, RBX, at + word, 32);
                    write_mem(Size::Long);
                } else {
                    read_mem(Size::Long);
                    if (word == 0) {
                        e_.alu_ri(Alu::And, RAX, static_cast<i32>(0xFFFF0000), 32);
                    }
                    e_.mov_store(RBX, at + word, RAX, 32);
                }
                add_r8(4);
            }
            if (down) {
                e_.alu_ri(Alu::Sub, R8, 12, 32);
            }
            if (dynamic) {
                e_.patch(skip);
            }
        }
        if (down || ea.mode == Mode::AnPost) {
            e_.mov_store(RBX, areg(ea.reg), R8, 32);
        }
    }

    // EAX = 1 if the floating-point condition holds, else 0, with ZF set when
    // it does not.
    void float_condition(const Insn& in) {
        float_exception_first();
        exception_site();
        e_.mov_ri(RSI, in.cond, 32);
        e_.mov_ri(RDX, pc_, 32);
        call_helper(helper_address(helper_float_condition));
        leave_if_stopped();
        e_.mov_load(RAX, RBX, operand_at(0), 32);
        e_.alu_rr(Alu::Or, RAX, RAX, 32);
    }

    void float_save(const Insn& in) {
        require_supervisor();
        call_helper(helper_address(helper_float_save));
        e_.mov_rr(R14, RAX, 32);
        if (in.dst.mode == Mode::AnPre) {
            e_.shift_i(Shift::Shl, RAX, 2, 32);
            e_.mov_load(R8, RBX, areg(in.dst.reg), 32);
            e_.alu_rr(Alu::Sub, R8, RAX, 32);
            e_.mov_store(RBX, areg(in.dst.reg), R8, 32);
        } else {
            address(in.dst, Size::Long, dst_pc_);
        }
        store_longs(0, 1);
        e_.alu_ri(Alu::Cmp, R14, 1, 32);
        const usize short_frame = e_.jcc_rel32(Cc::E);
        store_longs(1, fpu::kFrameLongs - 1);
        e_.patch(short_frame);
    }

    void float_restore(const Insn& in) {
        require_supervisor();
        const bool up = in.src.mode == Mode::AnPost;
        if (up) {
            e_.mov_load(R8, RBX, areg(in.src.reg), 32);
        } else {
            address(in.src, Size::Long, src_pc_);
        }
        load_longs(0, 1);
        // The buffer's last long keeps the address over the helper.
        constexpr u32 kLast = fpu::kBusyLongs - 1;
        e_.mov_store(RBX, operand_at(kLast), R8, 32);
        call_helper(helper_address(helper_float_frame));
        e_.mov_load(R8, RBX, operand_at(kLast), 32);
        e_.mov_rr(R14, RAX, 32);
        e_.alu_rr(Alu::Or, RAX, RAX, 32);
        const usize known = e_.jcc_rel32(Cc::NE);
        stop(ExitReason::Illegal, pc_, 14);
        e_.patch(known);
        e_.alu_ri(Alu::Cmp, R14, 1, 32);
        const usize short_frame = e_.jcc_rel32(Cc::E);
        load_longs(1, fpu::kFrameLongs - 1);
        e_.alu_ri(Alu::Cmp, R14, static_cast<i32>(fpu::kFrameLongs), 32);
        const usize exception_frame = e_.jcc_rel32(Cc::E);
        load_longs(fpu::kFrameLongs, fpu::kBusyLongs - fpu::kFrameLongs);
        e_.patch(exception_frame);
        e_.patch(short_frame);
        if (up) {
            e_.mov_store(RBX, areg(in.src.reg), R8, 32);
        }
        call_helper(helper_address(helper_float_restore));
    }

    // Where the chain's operand buffer has its long i.
    static i32 operand_at(u32 i) {
        return static_cast<i32>(__builtin_offsetof(detail::ChainState, operand) + 4 * i);
    }

    // ORI, ANDI and EORI to CCR and to SR. Only the bits the processor has
    // in SR can be set.
    void status_immediate(const Insn& in) {
        u32 value = in.src.value;
        Alu op = Alu::Or;
        switch (in.op) {
        case Op::ANDI_CCR: op = Alu::And; value = (value & 0x1F) | 0xFF00; break;
        case Op::EORI_CCR: op = Alu::Xor; value &= 0x1F; break;
        case Op::ORI_CCR: value &= 0x1F; break;
        case Op::ANDI_SR: op = Alu::And; value &= sr_bits_; break;
        case Op::EORI_SR: op = Alu::Xor; value &= sr_bits_; break;
        default: value &= sr_bits_; break;
        }
        e_.mov_load(RDX, RBX, kOffSr, 16);
        e_.alu_ri(op, RDX, static_cast<i32>(value), 32);
        e_.mov_store(RBX, kOffSr, RDX, 16);
    }

    // After a write to SR that S was set for: with banked stacks
    // (CpuState::banked), one that cleared S keeps A7 in ssp and takes the
    // user stack pointer from usp. a and b are free to use.
    void leave_supervisor_stack(Reg a, Reg b) {
        e_.mov_load(a, RBX, kOffBanked, 32);
        e_.alu_rr(Alu::Or, a, a, 32);
        const usize flat = e_.jcc_rel32(Cc::E);
        e_.mov_load(a, RBX, kOffSr, 16);
        e_.alu_ri(Alu::And, a, 0x2000, 32);
        const usize supervisor = e_.jcc_rel32(Cc::NE);
        e_.mov_load(a, RBX, areg(7), 32);
        e_.mov_load(b, RBX, kOffUsp, 32);
        e_.mov_store(RBX, kOffSsp, a, 32);
        e_.mov_store(RBX, areg(7), b, 32);
        e_.patch(flat);
        e_.patch(supervisor);
    }

    Emitter& e_;
    const detail::Prelude& p_;
    const CpuModel model_;
    [[maybe_unused]] Jit* const jit_;  // for the instructions that call into it
    const bool counts_chip_;
    const u32 sr_bits_;                // the bits of SR the processor has
    u32 pc_ = 0;
    u32 next_ = 0;
    u32 src_pc_ = 0;
    u32 dst_pc_ = 0;
    bool pc_loaded_ = false;
    bool stored_ = false;
};

bool Translator::insn(const Insn& in, u32 pc) {
    pc_ = pc;
    next_ = pc + 2u * in.words;
    pc_loaded_ = false;
    stored_ = false;
    // A PC-relative operand counts from the extension word the decoder
    // records for it.
    src_pc_ = pc + in.src.ext_at;
    dst_pc_ = pc + in.dst.ext_at;

    switch (in.op) {
    case Op::MOVE:
        read(in.src, in.size, RSI, src_pc_);
        write(in.dst, in.size, RSI, dst_pc_, false);
        logic_flags(RSI, in.size);
        return false;
    case Op::MOVEA:
        read(in.src, in.size, RSI, src_pc_);
        if (in.size == Size::Word) {
            e_.movsx(RSI, RSI, 16);
        }
        e_.mov_store(RBX, areg(in.dst.reg), RSI, 32);
        return false;
    case Op::MOVEQ:
        e_.mov_ri(RSI, in.src.value, 32);
        e_.mov_store(RBX, dreg(in.dst.reg), RSI, 32);
        logic_flags(RSI, Size::Long);
        return false;
    case Op::LEA:
        address(in.src, Size::Long, src_pc_);
        e_.mov_store(RBX, areg(in.dst.reg), R8, 32);
        return false;
    case Op::PEA:
        address(in.src, Size::Long, src_pc_);
        e_.mov_rr(R10, R8, 32);
        push_reg(R10);
        return false;
    case Op::CLR:
        clear(in);
        return false;
    case Op::EXT:
        e_.mov_load(RSI, RBX, dreg(in.dst.reg), 32);
        if (in.size == Size::Word) {
            e_.movsx(RSI, RSI, 8);
        } else {
            e_.movsx(RSI, RSI, 16);
        }
        e_.mov_store(RBX, dreg(in.dst.reg), RSI, bits_of(in.size));
        logic_flags(RSI, in.size);
        return false;
    case Op::EXTB:
        e_.mov_load(RSI, RBX, dreg(in.dst.reg), 32);
        e_.movsx(RSI, RSI, 8);
        e_.mov_store(RBX, dreg(in.dst.reg), RSI, 32);
        logic_flags(RSI, Size::Long);
        return false;
    case Op::SWAP:
        e_.mov_load(RSI, RBX, dreg(in.dst.reg), 32);
        e_.shift_i(Shift::Rol, RSI, 16, 32);
        e_.mov_store(RBX, dreg(in.dst.reg), RSI, 32);
        logic_flags(RSI, Size::Long);
        return false;
    case Op::EXG:
        exchange(in);
        return false;
    case Op::NOP:
        return false;

    case Op::ADD:
    case Op::ADDI:
        binary(in, Alu::Add, p_.ccr_nzvcx);
        return false;
    case Op::SUB:
    case Op::SUBI:
        binary(in, Alu::Sub, p_.ccr_nzvcx);
        return false;
    case Op::ADDQ:
    case Op::SUBQ: {
        const Alu op = in.op == Op::ADDQ ? Alu::Add : Alu::Sub;
        if (in.dst.mode == Mode::An) {
            address_arith(in, op);
        } else {
            binary(in, op, p_.ccr_nzvcx);
        }
        return false;
    }
    case Op::ADDA:
        address_arith(in, Alu::Add);
        return false;
    case Op::SUBA:
        address_arith(in, Alu::Sub);
        return false;
    case Op::CMPA:
        address_arith(in, Alu::Cmp);
        return false;
    case Op::CMP:
    case Op::CMPI:
    case Op::CMPM:
        binary(in, Alu::Cmp, p_.ccr_nzvc);
        return false;
    case Op::ADDX:
        extended(in, Alu::Adc);
        return false;
    case Op::SUBX:
        extended(in, Alu::Sbb);
        return false;
    case Op::AND:
    case Op::ANDI:
        binary(in, Alu::And, p_.ccr_nzvc);
        return false;
    case Op::OR:
    case Op::ORI:
        binary(in, Alu::Or, p_.ccr_nzvc);
        return false;
    case Op::EOR:
    case Op::EORI:
        binary(in, Alu::Xor, p_.ccr_nzvc);
        return false;
    case Op::NEG:
        negate(in, false);
        return false;
    case Op::NEGX:
        negate(in, true);
        return false;
    case Op::NOT:
        read(in.dst, in.size, RDI, dst_pc_);
        e_.alu_ri(Alu::Xor, RDI, -1, bits_of(in.size));
        e_.call_to(p_.ccr_nzvc);
        write(in.dst, in.size, RDI, dst_pc_, true);
        return false;
    case Op::TST:
        read(in.dst, in.size, RDI, dst_pc_);
        logic_flags(RDI, in.size);
        return false;
    case Op::MULU:
        multiply(in, false);
        return false;
    case Op::MULS:
        multiply(in, true);
        return false;
    case Op::MULL:
        multiply_long(in);
        return false;

    case Op::ASL:
    case Op::ASR:
    case Op::LSL:
    case Op::LSR:
    case Op::ROL:
    case Op::ROR:
        shift(in);
        return false;
    case Op::BTST:
    case Op::BCHG:
    case Op::BCLR:
    case Op::BSET:
        bit(in);
        return false;
    case Op::MOVEM:
        movem(in);
        return false;
    case Op::LINK:
        link(in);
        return false;
    case Op::UNLK:
        unlink(in);
        return false;
    case Op::Scc:
        condition(in.cond);
        e_.mov_ri(RSI, 0, 32);
        e_.alu_rr(Alu::Sub, RSI, RAX, 32);
        write(in.dst, Size::Byte, RSI, dst_pc_, false);
        return false;

    case Op::BRA:
    case Op::BSR:
    case Op::Bcc:
    case Op::DBcc:
        return branch(in);
    case Op::JMP:
        address(in.src, Size::Long, src_pc_);
        end_reg(R8);
        return true;
    case Op::JSR:
        address(in.src, Size::Long, src_pc_);
        e_.mov_rr(R10, R8, 32);
        push_imm(next_);
        end_reg(R10);
        return true;
    case Op::RTS:
        e_.mov_load(R8, RBX, areg(7), 32);
        read_mem(Size::Long);
        e_.alu_ri(Alu::Add, R8, 4, 32);
        e_.mov_store(RBX, areg(7), R8, 32);
        end_reg(RAX);
        return true;
    case Op::RTR:
        e_.mov_load(R8, RBX, areg(7), 32);
        read_mem(Size::Word);
        e_.alu_ri(Alu::And, RAX, 0x1F, 32);
        e_.mov_load(RDX, RBX, kOffSr, 16);
        e_.alu_ri(Alu::And, RDX, 0xFF00, 32);
        e_.alu_rr(Alu::Or, RDX, RAX, 32);
        e_.mov_store(RBX, kOffSr, RDX, 16);
        e_.alu_ri(Alu::Add, R8, 2, 32);
        read_mem(Size::Long);
        e_.alu_ri(Alu::Add, R8, 4, 32);
        e_.mov_store(RBX, areg(7), R8, 32);
        end_reg(RAX);
        return true;
    case Op::RTD:
        e_.mov_load(R8, RBX, areg(7), 32);
        read_mem(Size::Long);
        e_.alu_ri(Alu::Add, R8, 4, 32);
        add_r8(in.dst.value);
        e_.mov_store(RBX, areg(7), R8, 32);
        end_reg(RAX);
        return true;
    case Op::ALine:
        // Back to run(), which calls the native and goes on after the
        // opcode.
        e_.mov_ri(RAX, next_, 32);
        e_.mov_store(RBX, kOffPc, RAX, 32);
        e_.mov_ri(RAX, in.opcode, 32);
        e_.ret();
        return true;

    case Op::ABCD:
    case Op::SBCD:
    case Op::NBCD:
        decimal(in);
        return false;
    case Op::ROXL:
    case Op::ROXR:
        rotate_extend(in);
        return false;
    case Op::DIVU:
    case Op::DIVS:
        divide(in);
        return false;
    case Op::DIVL:
        divide_long(in);
        return false;
    case Op::CHK:
        check(in);
        return false;
    case Op::CMP2:
    case Op::CHK2:
        bounds_check(in);
        return false;
    case Op::PACK:
    case Op::UNPK:
        pack_unpk(in);
        return false;
    case Op::BFTST:
    case Op::BFEXTU:
    case Op::BFCHG:
    case Op::BFEXTS:
    case Op::BFCLR:
    case Op::BFFFO:
    case Op::BFSET:
    case Op::BFINS:
        bit_field(in);
        return false;
    case Op::TAS:
        test_and_set(in);
        return false;
    case Op::CAS:
        compare_and_swap(in);
        return false;
    case Op::CAS2:
        // Two operands, which no one exchange covers.
        leave_for_run(in.opcode);
        return true;
    case Op::MOVEP:
        move_peripheral(in);
        return false;
    case Op::MOVE_FROM_SR:
        // Not privileged on the 68000.
        e_.mov_load(RSI, RBX, kOffSr, 16);
        e_.movzx(RSI, RSI, 16);
        write(in.dst, Size::Word, RSI, dst_pc_, false);
        return false;
    case Op::MOVE_FROM_CCR:
        e_.mov_load(RSI, RBX, kOffSr, 16);
        e_.alu_ri(Alu::And, RSI, 0x1F, 32);
        write(in.dst, Size::Word, RSI, dst_pc_, false);
        return false;
    case Op::MOVE_CCR:
        read(in.src, Size::Word, RSI, src_pc_);
        e_.alu_ri(Alu::And, RSI, 0x1F, 32);
        e_.mov_load(RDX, RBX, kOffSr, 16);
        e_.alu_ri(Alu::And, RDX, 0xFF00, 32);
        e_.alu_rr(Alu::Or, RDX, RSI, 32);
        e_.mov_store(RBX, kOffSr, RDX, 16);
        return false;
    case Op::MOVE_SR:
        require_supervisor();
        read(in.src, Size::Word, RSI, src_pc_);
        e_.alu_ri(Alu::And, RSI, static_cast<i32>(sr_bits_), 32);
        e_.mov_store(RBX, kOffSr, RSI, 16);
        leave_supervisor_stack(RCX, RDX);
        end_at(next_);
        return true;
    case Op::ORI_CCR:
    case Op::ANDI_CCR:
    case Op::EORI_CCR:
        status_immediate(in);
        return false;
    case Op::ORI_SR:
    case Op::ANDI_SR:
    case Op::EORI_SR:
        require_supervisor();
        status_immediate(in);
        if (in.op != Op::ORI_SR) {
            leave_supervisor_stack(RCX, RDX);
        }
        end_at(next_);
        return true;
    case Op::MOVE_USP:
        require_supervisor();
        if (in.src.mode == Mode::An) {
            e_.mov_load(RAX, RBX, areg(in.src.reg), 32);
            e_.mov_store(RBX, kOffUsp, RAX, 32);
        } else {
            e_.mov_load(RAX, RBX, kOffUsp, 32);
            e_.mov_store(RBX, areg(in.dst.reg), RAX, 32);
        }
        return false;
    case Op::MOVEC:
        require_supervisor();
        e_.mov_ri(RSI, reinterpret_cast<u64>(jit_), 64);
        e_.mov_ri(RDX, in.extra[0] | ((in.opcode & 1u) << 16), 32);
        call_helper(helper_address(helper_movec));
        end_at(next_);
        return true;
    case Op::MOVES: {
        require_supervisor();
        const RegSpec spec = reg_spec(in.extra[0]);
        const i32 reg = spec.address ? areg(spec.reg) : dreg(spec.reg);
        if (spec.flag) {
            e_.mov_load(RSI, RBX, reg, 32);
            write(in.dst, in.size, RSI, dst_pc_, false);
        } else {
            read(in.dst, in.size, RSI, dst_pc_);
            if (spec.address) {
                if (in.size != Size::Long) {
                    e_.movsx(RSI, RSI, bits_of(in.size));
                }
                e_.mov_store(RBX, reg, RSI, 32);
            } else {
                e_.mov_store(RBX, reg, RSI, bits_of(in.size));
            }
        }
        return false;
    }
    case Op::TRAP:
        return stop(ExitReason::Trap, next_, 32 + in.count);
    case Op::TRAPcc: {
        // The immediate is for the handler to read; nothing is compared.
        condition(in.cond);
        const usize fails = e_.jcc_rel32(Cc::E);
        stop(ExitReason::Trap, next_, 7);
        e_.patch(fails);
        return false;
    }
    case Op::TRAPV: {
        // stop() notes the instruction on the path that traps.
        e_.mov_load(RCX, RBX, kOffSr, 16);
        e_.alu_ri(Alu::And, RCX, 2, 32);
        const usize clear = e_.jcc_rel32(Cc::E);
        stop(ExitReason::Trap, next_, 7);
        e_.patch(clear);
        return false;
    }
    case Op::RTE:
        require_supervisor();
        if (from_68020(model_)) {
            // The format and vector word comes first: it says how much the
            // frame takes, and a format the model does not have is a format
            // error.
            e_.mov_load(R8, RBX, areg(7), 32);
            e_.alu_ri(Alu::Add, R8, 6, 32);
            read_mem(Size::Word);
            e_.alu_ri(Alu::And, RAX, 0xF000, 32);
            usize pop[16];
            u32 formats = 0;
            for (u32 format = 0; format < 0x10000; format += 0x1000) {
                const u32 bytes = frame_bytes_for_format(static_cast<u16>(format), model_);
                if (bytes == 0) {
                    continue;
                }
                e_.mov_ri(R11, bytes, 32);
                e_.alu_ri(Alu::Cmp, RAX, static_cast<i32>(format), 32);
                pop[formats++] = e_.jcc_rel32(Cc::E);
            }
            stop(ExitReason::Illegal, pc_, 14);
            for (u32 i = 0; i < formats; ++i) {
                e_.patch(pop[i]);
            }
            e_.mov_rr(R14, RAX, 32);
            e_.mov_load(R8, RBX, areg(7), 32);
            read_mem(Size::Word);
            e_.mov_rr(R10, RAX, 32);
            e_.mov_load(R8, RBX, areg(7), 32);
            e_.alu_ri(Alu::Add, R8, 2, 32);
            read_mem(Size::Long);
            e_.mov_load(R8, RBX, areg(7), 32);
            e_.alu_rr(Alu::Add, R8, R11, 32);
            e_.mov_store(RBX, areg(7), R8, 32);
            e_.alu_ri(Alu::And, R10, static_cast<i32>(sr_bits_), 32);
            e_.mov_store(RBX, kOffSr, R10, 16);
            if (model_ == CpuModel::M68040) {
                // Under a throwaway frame lies the one to return through: the
                // RTE runs again, in the state SR now says.
                e_.alu_ri(Alu::Cmp, R14, 0x1000, 32);
                const usize real = e_.jcc_rel32(Cc::NE);
                leave_supervisor_stack(R8, R10);
                end_at(pc_);
                e_.patch(real);
            }
            leave_supervisor_stack(R8, R10);
            end_reg(RAX);
            return true;
        }
        // The 68000 frame an exception handler returns through: SR, then
        // the pc.
        e_.mov_load(R8, RBX, areg(7), 32);
        read_mem(Size::Word);
        e_.mov_rr(R10, RAX, 32);
        e_.alu_ri(Alu::Add, R8, 2, 32);
        read_mem(Size::Long);
        e_.alu_ri(Alu::Add, R8, 4, 32);
        e_.mov_store(RBX, areg(7), R8, 32);
        e_.alu_ri(Alu::And, R10, static_cast<i32>(sr_bits_), 32);
        e_.mov_store(RBX, kOffSr, R10, 16);
        leave_supervisor_stack(R8, R10);
        end_reg(RAX);
        return true;
    case Op::RESET:
        require_supervisor();
        return stop(ExitReason::Reset, next_, 0);
    case Op::STOP:
        require_supervisor();
        e_.mov_ri(RSI, in.src.value & sr_bits_, 32);
        e_.mov_store(RBX, kOffSr, RSI, 16);
        leave_supervisor_stack(RCX, RDX);
        e_.mov_ri(RAX, 1, 32);
        e_.mov_store(RBX, kOffStopped, RAX, 32);
        e_.mov_ri(RAX, next_, 32);
        e_.mov_store(RBX, kOffPc, RAX, 32);
        e_.mov_ri(RAX, static_cast<u32>(ExitReason::Waiting), 32);
        e_.mov_store(RBX, kOffExit, RAX, 32);
        e_.alu_rr(Alu::Xor, RAX, RAX, 32);
        e_.ret();
        return true;
    case Op::MOVE16:
        move_line(in);
        return false;
    case Op::CINV:
    case Op::CPUSH:
        require_supervisor();
        clear_caches(in);
        end_at(next_);
        return true;
    case Op::PFLUSH:
        require_supervisor();
        return false;
    case Op::PTEST:
        require_supervisor();
        e_.mov_load(RDX, RBX, areg(in.src.reg), 32);
        e_.mov_ri(RSI, reinterpret_cast<u64>(jit_), 64);
        call_helper(helper_address(helper_ptest));
        return false;
    case Op::FOP:
        float_operate(in);
        return false;
    case Op::FSTORE:
        float_store(in);
        return false;
    case Op::FMOVE_CTL:
        float_control(in);
        return false;
    case Op::FMOVEM:
        float_movem(in);
        return false;
    case Op::FBcc:
        if (in.cond == 0) {
            // FNOP, which waits for the unit and so for its exception.
            float_exception_first();
            return false;
        }
        float_condition(in);
        branch_if_true(dst_pc_ + in.dst.value);
        return true;
    case Op::FDBcc:
        float_condition(in);
        count_and_branch(in.src.reg, dst_pc_ + in.dst.value);
        return true;
    case Op::FScc:
        float_condition(in);
        e_.mov_ri(RSI, 0, 32);
        e_.alu_rr(Alu::Sub, RSI, RAX, 32);
        write(in.dst, Size::Byte, RSI, dst_pc_, false);
        return false;
    case Op::FTRAPcc: {
        float_condition(in);
        const usize fails = e_.jcc_rel32(Cc::E);
        stop(ExitReason::Trap, next_, 7);
        e_.patch(fails);
        return false;
    }
    case Op::FSAVE:
        float_save(in);
        return false;
    case Op::FRESTORE:
        float_restore(in);
        return false;
    case Op::FLine:
        return stop(ExitReason::Illegal, pc_, 11);
    default:  // Op::Illegal: ILLEGAL and every 68010 and later opcode
        return stop(ExitReason::Illegal, pc_, 4);
    }
}

// Whether the instruction stores through a (d16,An) operand that, with
// ExecBase in An, reaches a nest count, as the inline Forbid, Permit, Disable
// and Enable do. With a window its block ends after it, so that what the count
// says holds before the next instruction.
bool may_store_a_nest_count(const Insn& in) {
    // From the lowest a long may start to the last byte of the counts.
    constexpr u32 kFirst = kWindowInExecBase + kWindowNestCounts - 3;
    constexpr u32 kLast = kWindowInExecBase + kWindowBytes - 1;
    return in.dst.mode == Mode::AnDisp && in.dst.value >= kFirst && in.dst.value <= kLast &&
           in.op != Op::TST && in.op != Op::BTST && in.op != Op::CMPI;
}

using Enter = u32 (*)(CpuState* cpu, u8* base, u64 size, const u8* block);

u32 slot_of(u32 pc, u32 bits) {
    return ((pc >> 1) * kSlotHash) >> (32 - bits);
}

// The exit for an instruction that cannot be fetched: an odd pc, or the
// first of its words that lies outside memory.
void fetch_fault(CpuState& cpu, const GuestMemory& mem, u32 pc, u32 mask) {
    if ((pc & 1) != 0) {
        cpu.exit = ExitReason::AddressError;
        cpu.trap_number = 3;
        cpu.fault_addr = pc;
        return;
    }
    u32 at = pc;
    for (u32 n = 0; n < kMaxInsnBytes / 2 && mem.range_ok(at & mask, 2); ++n) {
        at += 2;
    }
    cpu.exit = ExitReason::BusError;
    cpu.trap_number = 2;
    cpu.fault_addr = at;
}

#if defined(HOMBRE_M68K_TRACE)
// Logs a translated block: its guest pc and its first four opcode words, as
// far as guest memory holds them.
void trace_block(const GuestMemory& mem, u32 pc, u32 mask) {
    LogLine line;
    line.text("m68k: block ").hex(pc).text(":");
    for (u32 n = 0; n < 4; ++n) {
        u32 word = 0;
        if (!mem.read16((pc + 2 * n) & mask, word)) {
            break;
        }
        line.text(" ").hex(word);
    }
    line.send();
}
#endif

// The exits of the exceptions set_exception_hook names.
bool guest_exception(ExitReason why) {
    return why == ExitReason::Illegal || why == ExitReason::Privilege ||
           why == ExitReason::Trap || why == ExitReason::Chk ||
           why == ExitReason::DivideByZero;
}

// The SR bits that call for a trace: T on the 68000, T1 and T0 on the 68020.
constexpr u32 trace_bits(CpuModel model) {
    return from_68020(model) ? 0xC000u : 0x8000u;
}

}

detail::NextBlock Jit::next_block(const CodeRegion& region) const {
    const auto from_chain = [](usize member) {
        return static_cast<i32>(member) - static_cast<i32>(__builtin_offsetof(Core, chain));
    };
    detail::NextBlock next{};
    next.jit = reinterpret_cast<u64>(this);
    next.cache = reinterpret_cast<u64>(cache_);
    next.costs = reinterpret_cast<u64>(pace_cost_);
    next.lanes = reinterpret_cast<u64>(pace_lanes_);
    next.idle = reinterpret_cast<u64>(idle_of_);
    next.stale = reinterpret_cast<u64>(&stale_);
    next.published = reinterpret_cast<u64>(&published_);
    next.exec = reinterpret_cast<u64>(region.exec);
    next.slot_bits = kSlotBits;
    next.events = from_chain(__builtin_offsetof(Core, events));
    next.entered = from_chain(__builtin_offsetof(Core, entered));
    next.ran_cycles = from_chain(__builtin_offsetof(Core, ran_cycles));
    next.raw = from_chain(__builtin_offsetof(Core, raw));
    return next;
}

bool Jit::init(const CodeRegion& region, Machine& machine) {
    if (region.write == nullptr || region.exec == nullptr || region.bytes > kMaxRegionBytes) {
        return false;
    }
    GuestMemory& mem = machine.mem;
    if (mem.base == nullptr || !mem.range_ok(kReturnStub, 4)) {
        return false;
    }
    Emitter e(region.write, region.bytes);
    detail::Prelude prelude{};
    emit_prelude(e, prelude, kNoAddressMask, 0, HardwareHooks{}, CodeWatch{}, next_block(region),
                 false);
    if (!e.ok() || region.bytes < prelude.end + kMinBlockBytes) {
        return false;
    }
    decode_init();
    machine_ = &machine;
    machine.jit = this;
    region_ = region;
    prelude_ = prelude;
    mem.write16(kHaltStub, 0xA000);
    mem.write16(kHaltStub + 2, 0x4E75);
    mem.write16(kReturnStub, 0xA001);
    mem.write16(kReturnStub + 2, 0x4E75);
    for (NativeSlot& slot : natives_) {
        slot = NativeSlot{nullptr, nullptr, nullptr};
    }
    next_native_ = 2;
    block_limit_ = 64;
    model_ = CpuModel::M68000;
    __atomic_store_n(&clock_hz_, 0u, __ATOMIC_RELAXED);
    control_ = ControlRegs{};
    address_mask_ = kNoAddressMask;
    code_limit_ = mem.size;
    window_ = 0;
    marks_ = nullptr;
    stale_ = 0;
    hardware_epoch_ = 0;
    pace_gen_ = 0;
    hardware_ = HardwareHooks{};
    budget_left_ = 0;
    run_depth_ = 0;
    pace_epoch_us_ = 0;
    pace_cycles_ = 0;
    pace_hz_ = 0;
    pace_paced_ = false;
    aside_us_ = 0;
    aside_mask_ = 0;
    pace_hook_ = nullptr;
    pace_ctx_ = nullptr;
    chip_data_hook_ = nullptr;
    chip_data_ctx_ = nullptr;
    host_ = CoreHost{};
    cores_.clear();
    preempt_hook_ = nullptr;
    preempt_ctx_ = nullptr;
    exception_hook_ = nullptr;
    exception_ctx_ = nullptr;
    native_ = nullptr;
    stop_ = false;
    native_frame_ = NativeFrame{};
    in_block_native_ = false;
    open_ = false;
    attention_hook_ = nullptr;
    attention_ctx_ = nullptr;
    interrupt_hook_ = nullptr;
    interrupt_ctx_ = nullptr;
    idle_ = IdleHooks{};
    flush();
    return true;
}

u64 Jit::fault_exit_for(u64 rip) const {
    const u64 exec = reinterpret_cast<u64>(region_.exec);
    if (exec == 0 || rip < exec + prelude_.helper_exit || rip - exec >= region_.bytes) {
        return 0;
    }
    return exec + prelude_.bus_error;
}

void Jit::set_idle_hooks(const IdleHooks& hooks) {
    idle_ = hooks.halt != nullptr && hooks.wake != nullptr && hooks.now_us != nullptr
                ? hooks
                : IdleHooks{};
}

u16 Jit::add_native(NativeFn fn, void* ctx, const char* name) {
    if (fn == nullptr || next_native_ >= kNatives) {
        return 0;
    }
    natives_[next_native_] = NativeSlot{fn, ctx, name};
    return static_cast<u16>(next_native_++);
}

void Jit::flush() {
    __atomic_fetch_add(&flushes_, 1, __ATOMIC_RELAXED);
    pause_world();
    drop_blocks();
}

void Jit::hardware_changed() {
    __atomic_fetch_add(&hardware_epoch_, 1, __ATOMIC_SEQ_CST);
    wake_idlers();
}

void Jit::pacing_changed() {
    __atomic_fetch_add(&pace_gen_, 1, __ATOMIC_SEQ_CST);
    for (u32 core = 0; core < core_count(); ++core) {
        post_event(core, kLeave);
    }
}

void Jit::memory_written(u32 address, u32 bytes) {
    if (marks_ == nullptr || bytes == 0) {
        return;
    }
    // The bytes were stored before this looks at the marks, and translate
    // marks a block before it looks at the block's bytes again: either this
    // finds the marks, or translate finds what was stored.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (store_touches_code(address & address_mask_, bytes)) {
        // Before the look at who halts: one about to halt in a loop looks at
        // this after it says so, and either sees it or is woken.
        __atomic_store_n(&stale_, kStaleFlush, __ATOMIC_SEQ_CST);
        wake_idlers();
    }
}

void Jit::cache_cleared() {
    // revalidate_blocks reads this to find a clear that came during its
    // scan: the clear's own exchange finds stale_ taken and is caught there.
    __atomic_fetch_add(&cache_clears_, 1, __ATOMIC_SEQ_CST);
    if (marks_ == nullptr) {
        __atomic_store_n(&stale_, kStaleFlush, __ATOMIC_SEQ_CST);
        wake_idlers();
        return;
    }
    // Only revalidate_blocks wakes waiters, when a block changed: a clear
    // that drops nothing leaves halts in wait loops alone.
    u8 expected = 0;
    (void)__atomic_compare_exchange_n(&stale_, &expected, kStaleRecheck, false,
                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

void Jit::wake_idlers() {
    if (idle_.wake == nullptr) {
        return;
    }
    for (u32 core = 0; core < core_count(); ++core) {
        if (__atomic_load_n(&cores_[core].idling, __ATOMIC_SEQ_CST) != 0) {
            // Stored before the wake: an interrupt taken before the halt
            // looks at the events leaves this for that look.
            __atomic_fetch_or(&cores_[core].events, kWoken, __ATOMIC_SEQ_CST);
            idle_.wake(idle_.ctx, core);
        }
    }
}

void Jit::drop_blocks() {
    __atomic_store_n(&stale_, static_cast<u8>(0), __ATOMIC_RELAXED);
    for (u64& entry : cache_) {
        entry = 0;
    }
    // No processor is in a block now, nor looks at these.
    for (u8& loop : idle_of_) {
        loop = 0;
    }
    idle_count_ = 0;
    __atomic_fetch_add(&dropped_, blocks_, __ATOMIC_RELAXED);
    blocks_ = 0;
    used_ = prelude_.end;
    clear_code_marks();
}

void Jit::drop_written(u32 from, u32 to) {
    // From here to there lie the words of every block dropped.
    u32 low = from;
    u32 high = to;
    for (u32 i = 0; i < kSlots; ++i) {
        const u64 entry = cache_[i];
        if (entry == 0 || entry == kDeadEntry) {
            continue;
        }
        // A block that wraps round the address mask has no range to test.
        const bool wraps = block_end_[i] <= block_start_[i];
        if (wraps || (block_start_[i] < to && from < block_end_[i])) {
            __atomic_store_n(&cache_[i], kDeadEntry, __ATOMIC_RELEASE);
            if (!wraps) {
                low = block_start_[i] < low ? block_start_[i] : low;
                high = block_end_[i] > high ? block_end_[i] : high;
            }
        }
    }
    finish_drop(low, high);
}

void Jit::finish_drop(u32 low, u32 high) {
    // A processor about to halt in a loop dropped just now looks at its
    // entry after it says so: it sees the entry dead, or is woken.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    wake_idlers();
    // A processor still in translated code may be inside a block dropped just
    // now, and must go on seeing stores to its words.
    if (shared() && others_in_translated_code(host_.core(host_.ctx))) {
        return;
    }
    // The words of a dropped block stop being code, not only those stored
    // to: a program that patches its code each frame would have every store
    // to the rest end the chain and come here again.
    if (low < high) {
        unmark_dropped(low, high);
    }
}

// A cache clear asks only for code changed behind the code watch's back: the
// other translations and their wait loops still match their source and stay.
void Jit::revalidate_blocks() {
    const u8 stale = __atomic_load_n(&stale_, __ATOMIC_ACQUIRE);
    if (stale == kStaleFlush) {
        flush();
        return;
    }
    if (stale == 0) {
        return;
    }
    const u64 gen = __atomic_load_n(&cache_clears_, __ATOMIC_SEQ_CST);
    // Slots whose block's source bytes changed, one bit each. A block whose
    // range wraps or that has no copy has no snapshot to match and so changed.
    u8 changed[kSlots / 8]{};
    bool any = false;
    for (u32 i = 0; i < kSlots; ++i) {
        const u64 entry = cache_[i];
        if (entry == 0 || entry == kDeadEntry) {
            continue;
        }
        const u32 start = block_start_[i];
        const u32 end = block_end_[i];
        const u32 copy = copy_at_[i];
        bool differs = end <= start || copy == 0;
        for (u32 k = 0; !differs && k < end - start; ++k) {
            differs = __atomic_load_n(machine_->mem.base + start + k, __ATOMIC_RELAXED) !=
                      region_.write[copy + k];
        }
        if (differs) {
            changed[i >> 3] |= static_cast<u8>(1u << (i & 7));
            any = true;
        }
    }
    if (any) {
        // The other processors leave translated code before their blocks are
        // marked dead, as flush does. A dead slot's idle_of_ stays: the cache
        // entry is checked, so its loop is ignored.
        pause_world();
        u32 low = 0;
        u32 high = 0;
        u32 count = 0;
        bool ranged = false;
        for (u32 i = 0; i < kSlots; ++i) {
            if ((changed[i >> 3] & static_cast<u8>(1u << (i & 7))) == 0) {
                continue;
            }
            __atomic_store_n(&cache_[i], kDeadEntry, __ATOMIC_RELEASE);
            ++count;
            if (block_end_[i] <= block_start_[i]) {
                continue;
            }
            if (!ranged) {
                low = block_start_[i];
                high = block_end_[i];
                ranged = true;
            } else {
                low = block_start_[i] < low ? block_start_[i] : low;
                high = block_end_[i] > high ? block_end_[i] : high;
            }
        }
        __atomic_fetch_add(&dropped_, count, __ATOMIC_RELAXED);
        finish_drop(low, high);
    }
    // The flag is cleared only after the check, so a processor that changed
    // code does not go on chaining with the old translation meanwhile.
    u8 expected = kStaleRecheck;
    if (!__atomic_compare_exchange_n(&stale_, &expected, static_cast<u8>(0), false,
                                     __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        if (expected == kStaleFlush) {
            flush();
        }
        return;
    }
    // A clear that arrived during the check found the flag taken; mark it
    // again so the next turn checks again. A failed exchange means a flush
    // or a recheck is already pending.
    if (__atomic_load_n(&cache_clears_, __ATOMIC_SEQ_CST) != gen) {
        u8 empty = 0;
        (void)__atomic_compare_exchange_n(&stale_, &empty, kStaleRecheck, false,
                                          __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
}

// Words a block still there covers stay marked all along, not cleared and
// marked again: the hardware may store to them meanwhile, from another
// processor, and memory_written must find them marked.
void Jit::unmark_dropped(u32 low, u32 high) {
    // The blocks still there that reach [low, high). With more than fit,
    // every word stays code, which is slower but never stale.
    constexpr u32 kMostKept = 256;
    u32 kept_start[kMostKept];
    u32 kept_end[kMostKept];
    u32 kept = 0;
    for (u32 i = 0; i < kSlots; ++i) {
        const u64 entry = cache_[i];
        if (entry == 0 || entry == kDeadEntry || block_end_[i] <= block_start_[i] ||
            block_start_[i] >= high || block_end_[i] <= low) {
            continue;
        }
        if (kept == kMostKept) {
            return;
        }
        kept_start[kept] = block_start_[i];
        kept_end[kept] = block_end_[i];
        ++kept;
    }
    for (u64 at_page = low / CodeMarks::kPageBytes;
         at_page <= (high - 1) / CodeMarks::kPageBytes && at_page < CodeMarks::kPages; ++at_page) {
        const u32 page = static_cast<u32>(at_page);
        if (!code_page_marked(page)) {
            continue;
        }
        const u16 slot = marks_->page_slot[page];
        if (slot >= marks_->count) {
            continue;
        }
        const u32 base = page * CodeMarks::kPageBytes;
        const u64 page_end = u64{base} + CodeMarks::kPageBytes;
        // The words of the page to clear, as mark_code counts them.
        u8 clear[CodeMarks::kWordMapBytes] = {};
        const auto words = [&](u32 from, u32 to, bool set) {
            from = from > base ? from : base;
            const u32 end = to < page_end ? to : static_cast<u32>(page_end);
            for (u32 word = from & ~1u; word < end; word += 2) {
                const u32 bit = (word - base) / 2;
                const u8 mask = static_cast<u8>(1u << (bit & 7));
                clear[bit >> 3] = static_cast<u8>(set ? clear[bit >> 3] | mask
                                                      : clear[bit >> 3] & ~mask);
            }
        };
        words(low, high, true);
        for (u32 k = 0; k < kept; ++k) {
            if (kept_start[k] < page_end && kept_end[k] > base) {
                words(kept_start[k], kept_end[k], false);
            }
        }
        for (u32 byte = 0; byte < CodeMarks::kWordMapBytes; ++byte) {
            if (clear[byte] != 0) {
                __atomic_fetch_and(&marks_->words[slot][byte], static_cast<u8>(~clear[byte]),
                                   __ATOMIC_RELEASE);
            }
        }
    }
}

void Jit::clear_code_marks() {
    if (marks_ == nullptr || marks_->count == 0) {
        return;
    }
    __builtin_memset(marks_->page_marks, 0, sizeof marks_->page_marks);
    marks_->count = 0;
}

bool Jit::code_page_marked(u32 page) const {
    return page < CodeMarks::kPages &&
           (__atomic_load_n(&marks_->page_marks[page >> 3], __ATOMIC_ACQUIRE) &
            static_cast<u8>(1u << (page & 7))) != 0;
}

// Marks every word of a newly translated block. A page without a word bitmap
// left in the small pool has every word treated as code: a store there ends
// the chain as well, which is slower but never stale.
void Jit::mark_code(u32 start, u32 bytes) {
    if (marks_ == nullptr || bytes == 0) {
        return;
    }
    const u64 first = start / CodeMarks::kPageBytes;
    const u64 last = (static_cast<u64>(start) + bytes - 1) / CodeMarks::kPageBytes;
    const u64 end = static_cast<u64>(start) + bytes;
    for (u64 at_page = first; at_page <= last && at_page < CodeMarks::kPages; ++at_page) {
        const u32 page = static_cast<u32>(at_page);
        const u32 base = page * CodeMarks::kPageBytes;
        const u32 from = start > base ? start : base;
        const u32 to = end < static_cast<u64>(base) + CodeMarks::kPageBytes
                           ? static_cast<u32>(end)
                           : base + CodeMarks::kPageBytes;
        if (!code_page_marked(page)) {
            u16 slot = CodeMarks::kNoSlot;
            if (marks_->count < CodeMarks::kMaxCodePages) {
                slot = static_cast<u16>(marks_->count++);
                __builtin_memset(marks_->words[slot], 0, CodeMarks::kWordMapBytes);
            }
            __atomic_store_n(&marks_->page_slot[page], slot, __ATOMIC_RELAXED);
            __atomic_fetch_or(&marks_->page_marks[page >> 3], static_cast<u8>(1u << (page & 7)),
                              __ATOMIC_RELEASE);
        }
        const u16 slot = marks_->page_slot[page];
        if (slot == CodeMarks::kNoSlot) {
            continue;
        }
        for (u32 word = from & ~1u; word < to; word += 2) {
            const u32 bit = (word - base) / 2;
            __atomic_fetch_or(&marks_->words[slot][bit >> 3],
                              static_cast<u8>(1u << (bit & 7)), __ATOMIC_RELEASE);
        }
    }
}

bool Jit::store_touches_code(u32 address, u32 bytes) const {
    if (address >= code_limit_) {
        return false;
    }
    // The bytes at or above the limit are no code, even in a range that
    // straddles it.
    const u64 end = static_cast<u64>(address) + bytes < code_limit_
                        ? static_cast<u64>(address) + bytes
                        : code_limit_;
    for (u64 at_page = address / CodeMarks::kPageBytes; at_page <= (end - 1) / CodeMarks::kPageBytes;
         ++at_page) {
        const u32 page = static_cast<u32>(at_page);
        if (page >= CodeMarks::kPages) {
            return true;
        }
        if (!code_page_marked(page)) {
            continue;
        }
        const u16 slot = __atomic_load_n(&marks_->page_slot[page], __ATOMIC_RELAXED);
        if (slot >= __atomic_load_n(&marks_->count, __ATOMIC_RELAXED)) {
            return true;
        }
        const u32 base = page * CodeMarks::kPageBytes;
        const u32 from = address > base ? address : base;
        const u32 to = end < static_cast<u64>(base) + CodeMarks::kPageBytes
                           ? static_cast<u32>(end)
                           : base + CodeMarks::kPageBytes;
        for (u32 word = from & ~1u; word < to; word += 2) {
            const u32 bit = (word - base) / 2;
            if ((__atomic_load_n(&marks_->words[slot][bit >> 3], __ATOMIC_RELAXED) &
                 static_cast<u8>(1u << (bit & 7))) != 0) {
                return true;
            }
        }
    }
    return false;
}

void Jit::note_code_store(detail::ChainState* chain, Jit* jit, u32 bytes, u32 address) {
    if (jit->store_touches_code(address, bytes)) {
        chain->code_written = true;
        if (address < chain->code_low) {
            chain->code_low = address;
        }
        const u32 end = address + bytes < address ? 0xFFFFFFFF : address + bytes;
        if (end > chain->code_high) {
            chain->code_high = end;
        }
    }
}

void Jit::set_block_limit(u32 instructions) {
    block_limit_ = instructions == 0 ? 1 : instructions;
    flush();
}

// The limit is in the store checks of the prelude, so they are written again.
void Jit::set_code_limit(u32 bytes) {
    if (machine_ == nullptr) {
        return;  // before init there is no prelude to rewrite
    }
    pause_world();
    code_limit_ = bytes;
    write_prelude(address_mask_, window_);
}

void Jit::set_cpu_model(CpuModel model) {
    if (machine_ == nullptr) {
        return;
    }
    pause_world();
    model_ = model;
    write_prelude(address_mask_, window_);
}

void Jit::set_cpu_clock(u32 hz) {
    __atomic_store_n(&clock_hz_, hz, __ATOMIC_RELAXED);
}

// The mask costs at most one instruction in each of the seven routines that
// reach guest memory, far less than the room kept beyond the prelude for
// blocks, so the prelude written again always fits.
void Jit::set_address_mask(u32 mask) {
    if (machine_ == nullptr) {
        return;  // before init there is no prelude to rewrite
    }
    pause_world();
    // Under another mask the window lies elsewhere.
    write_prelude(mask, window_under(host_, mask));
}

u32 Jit::window_under(const CoreHost& host, u32 mask) const {
    const u32 at = host.window & mask;
    // Below 3 a long that reaches the window would start before memory does.
    return host.window != 0 && at >= 3 && machine_->mem.range_ok(at, kWindowBytes) ? at : 0;
}

void Jit::write_prelude(u32 mask, u32 window) {
    CodeWatch watch{};
    if (marks_ != nullptr) {
        watch.pages = marks_->page_marks;
        watch.jit = reinterpret_cast<u64>(this);
        watch.store = helper_address(&Jit::note_code_store);
        watch.limit = code_limit_;
    }
    Emitter e(region_.write, region_.bytes);
    emit_prelude(e, prelude_, mask, window, hardware_, watch, next_block(region_),
                 from_68020(model_));
    address_mask_ = mask;
    window_ = window;
    drop_blocks();
}

bool Jit::set_code_watch(CodeMarks* marks) {
    if (machine_ == nullptr || marks_ == marks) {
        return machine_ != nullptr;
    }
    pause_world();
    CodeMarks* const old = marks_;
    if (marks != nullptr) {
        __builtin_memset(marks->page_marks, 0, sizeof marks->page_marks);
        marks->count = 0;
    }
    marks_ = marks;
    write_prelude(address_mask_, window_);
    // The store checks take room the blocks need.
    if (region_.bytes < prelude_.end + kMinBlockBytes) {
        marks_ = old;
        write_prelude(address_mask_, window_);  // as it was, which fitted
        return false;
    }
    return true;
}

bool Jit::set_hardware(const HardwareHooks& hardware) {
    if (machine_ == nullptr || hardware.read == nullptr || hardware.write == nullptr ||
        hardware.start >= hardware.end) {
        return false;
    }
    pause_world();
    const HardwareHooks old = hardware_;
    hardware_ = hardware;
    write_prelude(address_mask_, window_);
    // The hardware's routines take room the blocks need.
    if (region_.bytes < prelude_.end + kMinBlockBytes) {
        hardware_ = old;
        write_prelude(address_mask_, window_);  // as it was, which fitted
        return false;
    }
    return true;
}

bool Jit::set_core_host(const CoreHost& host) {
    if (host.core == nullptr || host.may_release == nullptr || host.release == nullptr ||
        host.acquire == nullptr || host.serialize == nullptr || host.relax == nullptr) {
        return false;
    }
    if (host.window != 0 && (host.window_written == nullptr || machine_ == nullptr)) {
        return false;
    }
    const u32 window = machine_ != nullptr ? window_under(host, address_mask_) : 0;
    if (host.window != 0 && window == 0) {
        return false;
    }
    if (!cores_.reserve(host.cores) || !silent_.reserve(host.cores)) {
        return false;
    }
    // No other processor calls the Jit yet, so none has to leave a block.
    if (window != window_) {
        const u32 old = window_;
        write_prelude(address_mask_, window);
        // The window's routines take room the blocks need.
        if (region_.bytes < prelude_.end + kMinBlockBytes) {
            write_prelude(address_mask_, old);  // as it was, which fitted
            return false;
        }
    }
    host_ = host;
    // An interrupt that raises attention from here on posts it to each itself.
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    if (take_event(cores_[0], kAttention)) {
        raise_attention();
    }
    return true;
}

bool Jit::take_event(Core& core, u32 event) {
    return (__atomic_load_n(&core.events, __ATOMIC_RELAXED) & event) != 0 &&
           (__atomic_fetch_and(&core.events, ~event, __ATOMIC_ACQUIRE) & event) != 0;
}

// The event is stored before the look at whether the processor halts, and a
// processor that halts says so before its last look at its events: one of
// the two sees the other.
void Jit::post_event(u32 core, u32 event) {
    if (Core* const c = cores_.get(core); c != nullptr) {
        __atomic_fetch_or(&c->events, event, __ATOMIC_SEQ_CST);
        if (idle_.wake != nullptr && __atomic_load_n(&c->idling, __ATOMIC_SEQ_CST) != 0) {
            idle_.wake(idle_.ctx, core);
        }
    }
}

void Jit::request_resched(u32 core) {
    post_event(core, kResched);
}

void Jit::end_chain_at_permit(u32 nest_counts) {
    if (!shared() && machine_ != nullptr && machine_->mem.range_ok(nest_counts, 2)) {
        cores_[0].permit = machine_->mem.base + nest_counts;
    }
}

void Jit::raise_attention() {
    for (u32 core = 0; core < core_count(); ++core) {
        post_event(core, kAttention);
    }
}

void Jit::raise_attention(u32 core) {
    post_event(shared() ? core : 0, kAttention);
}

void Jit::raise_interrupt(u32 core) {
    post_event(shared() ? core : 0, kInterrupt);
}

bool Jit::in_translated_code(u32 core) const {
    const Core* const c = cores_.get(core);
    return c != nullptr && __atomic_load_n(&c->in_code, __ATOMIC_ACQUIRE) != 0;
}

bool Jit::chain_registers(u32 core, CpuState& out) const {
    const Core* const c = cores_.get(core);
    const bool own = c != nullptr && __atomic_load_n(&c->chaining, __ATOMIC_ACQUIRE) != 0 &&
                     (shared() ? host_.core(host_.ctx) : 0) == core;
    if (!own && !in_translated_code(core)) {
        return false;
    }
    out = cores_[core].chain.cpu;
    return true;
}

// A processor goes into translated code without the lock only while it still
// holds it, so with the caller holding it those that are out stay out.
void Jit::pause_world() {
    if (!shared()) {
        return;
    }
    const u32 own = host_.core(host_.ctx);
    for (u32 core = 0; core < core_count(); ++core) {
        if (core != own && in_translated_code(core)) {
            post_event(core, kLeave);
        }
    }
    wait_for_cores_to_leave(own);
}

// The processors are looked at one after another. One found outside stays out,
// as the caller holds the lock, so the answer holds for them all.
bool Jit::others_in_translated_code(u32 own) const {
    for (u32 core = 0; core < core_count(); ++core) {
        if (core != own && in_translated_code(core)) {
            return true;
        }
    }
    return false;
}

// The wait is counted in what the clock moved between two turns of it, and no
// more than kPauseStepUs of that: time that passed while this processor did
// not run, as in a stopped virtual machine, does not end it.
void Jit::wait_for_cores_to_leave(u32 own) {
    if (!others_in_translated_code(own)) {
        return;
    }
    const bool limited = host_.now_us != nullptr && host_.no_answer != nullptr;
    u64 last = limited ? host_.now_us(host_.ctx) : 0;
    u64 waited = 0;
    while (others_in_translated_code(own)) {
        host_.relax(host_.ctx);
        if (!limited) {
            continue;
        }
        const u64 now = host_.now_us(host_.ctx);
        const u64 step = now > last ? now - last : 0;
        waited += step < kPauseStepUs ? step : kPauseStepUs;
        last = now;
        if (waited >= kPauseLimitUs) {
            for (u32 core = 0; core < core_count(); ++core) {
                silent_.put(core, core != own && in_translated_code(core));
            }
            if (silent_.any()) {
                host_.no_answer(host_.ctx, silent_);
                waited = 0;
            }
        }
    }
}

// Processors that share the Jit look blocks up without the lock while its
// holder adds them: an entry is stored whole, after the code it names and the
// count that includes it.
const u8* Jit::lookup(u32 pc, u32& slot) const {
    for (u32 i = slot_of(pc, kSlotBits), n = 0; n < kSlots; i = (i + 1) & (kSlots - 1), ++n) {
        const u64 entry = __atomic_load_n(&cache_[i], __ATOMIC_ACQUIRE);
        if (entry == 0) {
            return nullptr;
        }
        if (entry != kDeadEntry && entry >> 32 == pc) {
            slot = i;
            return region_.exec + static_cast<u32>(entry);
        }
    }
    return nullptr;
}

const u8* Jit::translate(u32 pc, u32& slot, bool single) {
    CpuState& cpu = machine_->cpu;
    const GuestMemory& mem = machine_->mem;
    // A fetch past the code limit fails as one past guest memory does; data
    // accesses still reach the rest.
    const GuestMemory fetch_mem{mem.base, mem.size < code_limit_ ? mem.size : code_limit_};
    const u32 key = single ? (pc | 1) : pc;
    const u32 limit = single ? 1 : block_limit_;
    if (blocks_ >= kSlots - kSlots / 4) {
        flush();
    }
    u32 remakes = 0;
    for (u32 attempt = 0; attempt < 2;) {
        const usize begin = used_;
        Emitter e(region_.write, region_.bytes - kTailBytes, begin);
        u32 at = pc;
        u32 count = 0;
        u32 cost = 0;
        u64 lane_sum = 0;
        usize good = begin;
        bool ended = false;
        const u32 code_start = pc & address_mask_;
        const bool code_chip = bus_model_ && on_chip_bus(code_start);
        const bool counts_chip = bus_model_ && !code_chip;
        Translator t(e, prelude_, model_, this, counts_chip);
        u32 code_end = code_start;
        // The first two instructions, which may make a loop that only waits.
        Insn first{};
        Insn second{};
        u32 second_at = 0;
        // The last, whose branch may end a longer loop.
        Insn last{};
        // Another processor, or the hardware, may store to the bytes while
        // they are made into a block and before they are marked as code: the
        // store then finds no code there. So they are copied before the first
        // look, the block takes no instruction that might reach past the
        // copy, and the bytes are checked against it once they are marked.
        u32 seen = 0;
        if (marks_ != nullptr && code_start < fetch_mem.size) {
            const u32 left = fetch_mem.size - code_start;
            seen = left < kSeenBytes ? left : kSeenBytes;
            for (u32 k = 0; k < seen; ++k) {
                seen_[k] = __atomic_load_n(mem.base + code_start + k, __ATOMIC_RELAXED);
            }
        }
        const bool seen_short = seen < fetch_mem.size - code_start;
        while (count < limit) {
            if (marks_ != nullptr && count != 0 && seen_short &&
                at - pc + kMaxInsnBytes > seen) {
                break;  // the next instruction might reach past the copy
            }
            Insn in;
            if (!decode(fetch_mem, at & address_mask_, in, model_)) {
                if (count == 0) {
                    fetch_fault(cpu, fetch_mem, at, address_mask_);
                    return nullptr;
                }
                break;  // the next block reports it
            }
            if (count == 0) {
                first = in;
            } else if (count == 1) {
                second = in;
                second_at = at;
            }
            last = in;
            const bool ends = t.insn(in, at);
            // A block that ends here is checked by the chain.
            if (!ends && marks_ != nullptr && t.stored()) {
                t.leave_if_code_written(at + 2u * in.words);
            }
            if (!e.ok()) {
                break;  // the region is full: the block ends before it
            }
            good = e.size();
            ++count;
            const u32 cycles = timing::cycles(in, model_);
            cost = cycles >= kPaceCostLimit - cost ? kPaceCostLimit : cost + cycles;
            lane_sum = lanes_add(lane_sum, insn_lanes(in, model_, code_chip, address_mask_));
            code_end = (at + 2u * in.words) & address_mask_;
            if (ends) {
                ended = true;
                break;
            }
            at += 2u * in.words;
            if (window_ != 0 && may_store_a_nest_count(in)) {
                break;
            }
        }
        if (count == 0) {
            if (attempt == 0 && used_ != prelude_.end) {
                flush();
                ++attempt;
                continue;
            }
            cpu.exit = ExitReason::Unimplemented;  // one instruction is larger than the region
            return nullptr;
        }
        usize end = good;
        if (!ended) {
            Emitter tail(region_.write, region_.bytes, good);
            Translator(tail, prelude_, model_, this, counts_chip).end_at(at);
            end = tail.size();
        }
        used_ = end;
        // A loop that only waits is named by its first block, which counts
        // the loop's code as its own: a store to any of it drops the block.
        IdleEntry found{};
        bool waits = false;
        if (count == 2 && ended && idle_loop_of(pc, first, second, second_at, found.loop)) {
            found.end = second_at + 2u * second.words;
            waits = true;
        } else if (ended && count <= kIdleRunInsns &&
                   (last.op == Op::Bcc || last.op == Op::BRA || last.op == Op::DBcc) &&
                   idle_run_at(fetch_mem, pc, address_mask_, found.run, model_)) {
            for (u32 i = 0; i < found.run.count; ++i) {
                found.run.turn_lanes = lanes_add(
                    found.run.turn_lanes,
                    insn_lanes(found.run.insns[i], model_, code_chip, address_mask_));
            }
            found.end = found.run.end;
            found.longer = true;
            waits = true;
        } else if (ended && (last.op == Op::BSR || last.op == Op::JSR) &&
                   idle_call_loop_at(fetch_mem, pc, address_mask_, found.end, model_)) {
            found.calls = true;
            waits = true;
        }
        waits = waits && !single;
        found.pc = pc;
        // A loop that runs over the end of the address range is left alone,
        // and so is one that reaches past the copy.
        const u32 loop_end = found.end & address_mask_;
        waits = waits && loop_end > code_start && found.end - pc == loop_end - code_start &&
                (marks_ == nullptr || !seen_short || loop_end - code_start <= seen);
        if (waits && loop_end > code_end) {
            code_end = loop_end;
        }
        if (marks_ != nullptr && code_end > code_start) {
            mark_code(code_start, code_end - code_start);
            // Marked before this look, as memory_written looks at the marks
            // after the store: either the store finds them, or this finds
            // what was stored, and the block is made again from it.
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            bool same = true;
            for (u32 k = 0; same && k < code_end - code_start; ++k) {
                same = __atomic_load_n(mem.base + code_start + k, __ATOMIC_RELAXED) == seen_[k];
            }
            if (!same && ++remakes < kMaxRemakes) {
                used_ = begin;
                continue;
            }
            if (!same) {
                // Still changing: the block runs once as it is, as if it ran
                // before the store, and is dropped with the rest after it.
                __atomic_store_n(&stale_, kStaleFlush, __ATOMIC_SEQ_CST);
            }
        }
        u32 copy = 0;
        if (marks_ != nullptr && code_end > code_start) {
            const u32 len = code_end - code_start;
            if (len <= seen && used_ + len <= region_.bytes - kTailBytes) {
                // The copy holds the bytes the block was made from, in seen_,
                // which its code matches; the check above already found
                // whether memory still holds them.
                __builtin_memcpy(region_.write + used_, seen_, len);
                copy = static_cast<u32>(used_);
                used_ += len;
            }
        }
        u32 i = slot_of(key, kSlotBits);
        while (cache_[i] != 0 && cache_[i] != kDeadEntry) {
            i = (i + 1) & (kSlots - 1);
        }
        const bool reused = cache_[i] == kDeadEntry;
        block_start_[i] = code_start;
        block_end_[i] = code_end;
        copy_at_[i] = copy;
        // A processor without the lock may still look at the slot's old
        // loop; it finds the entry changed before it halts.
        u8 idle = 0;
        if (waits) {
            const u32 entry = idle_loop_entry();
            if (entry < kIdleLoops) {
                idle_loops_[entry] = found;
                idle = static_cast<u8>(entry + 1);
            }
        }
        __atomic_store_n(&idle_of_[i], idle, __ATOMIC_RELEASE);
        __atomic_store_n(&pace_cost_[i], static_cast<u16>(cost), __ATOMIC_RELAXED);
        // A block's clock lanes keep to the range its table cycles do.
        const u64 plain = lane_sum & kLanePlain;
        const u64 stretch = (lane_sum & kLaneStretch) >> 24;
        lane_sum = (lane_sum & kLaneChip) | (plain > kPaceCostLimit ? kPaceCostLimit : plain) |
                   (stretch > kPaceCostLimit ? kPaceCostLimit : stretch) << 24;
        __atomic_store_n(&pace_lanes_[i], lane_sum, __ATOMIC_RELAXED);
        slot = i;
        __atomic_store_n(&published_, published_ + 1, __ATOMIC_RELEASE);
        __atomic_store_n(&cache_[i], static_cast<u64>(key) << 32 | static_cast<u32>(begin),
                         __ATOMIC_RELEASE);
        if (!reused) {
            ++blocks_;
        }
#if defined(HOMBRE_M68K_TRACE)
        trace_block(mem, pc, address_mask_);
#endif
        return region_.exec + begin;
    }
    return nullptr;
}

bool Jit::changed_flow(u32 pc) const {
    const GuestMemory& mem = machine_->mem;
    const GuestMemory fetch_mem{mem.base, mem.size < code_limit_ ? mem.size : code_limit_};
    Insn in;
    if (!decode(fetch_mem, pc & address_mask_, in, model_)) {
        return true;
    }
    return machine_->cpu.pc != pc + 2u * in.words;
}

u32 Jit::idle_loop_entry() {
    if (idle_count_ < kIdleLoops) {
        return idle_count_++;
    }
    static_assert(kIdleLoops <= 255, "idle_of_ holds one more than an index in a byte");
    bool used[kIdleLoops]{};
    for (u32 i = 0; i < kSlots; ++i) {
        if (cache_[i] != 0 && cache_[i] != kDeadEntry && idle_of_[i] != 0) {
            used[idle_of_[i] - 1] = true;
        }
    }
    for (u32 entry = 0; entry < kIdleLoops; ++entry) {
        if (!used[entry]) {
            // A processor may still be in the dropped block, reading it.
            pause_world();
            return entry;
        }
    }
    return kIdleLoops;
}

void Jit::run_native(const NativeSlot& slot) {
    const char* const outer = native_;
    native_ = slot.name;
    slot.fn(slot.ctx, *machine_);
    native_ = outer;
}

bool Jit::call_native(u16 id) {
    if (machine_ == nullptr || id < 2 || id >= kNatives || natives_[id].fn == nullptr) {
        return false;
    }
    const NativeSlot slot = natives_[id];
#ifdef HOMBRE_TRACE_NATIVES
    CpuState& cpu = machine_->cpu;
    LogLine()
        .text("call ")
        .text(slot.name != nullptr ? slot.name : "?")
        .text(" d1=")
        .hex(cpu.d[1])
        .text(" d2=")
        .hex(cpu.d[2])
        .text(" d3=")
        .hex(cpu.d[3])
        .text(" a0=")
        .hex(cpu.a[0])
        .text(" a1=")
        .hex(cpu.a[1])
        .send();
#endif
    const bool outer = in_block_native_;
    in_block_native_ = false;
    run_native(slot);
    in_block_native_ = outer;
#ifdef HOMBRE_TRACE_NATIVES
    LogLine().text("  -> d0=").hex(cpu.d[0]).send();
#endif
    return true;
}

bool Jit::continue_at(u32 pc) {
    if (!in_block_native_) {
        return false;
    }
    Core& core = own_core();
    core.continue_pc = pc;
    core.continued = true;
    return true;
}

// CAS2, and a CAS that no locked exchange fits, with the other
// processors out of translated code so that nothing comes between the reads
// and the writes. pc is at the instruction.
void Jit::swap_paused(u32 opcode) {
    CpuState& cpu = machine_->cpu;
    const GuestMemory& mem = machine_->mem;
    pause_world();
    Insn in;
    if (!decode(mem, cpu.pc & address_mask_, in, model_) || in.opcode != opcode) {
        // Written over since: drop the old block, whose writer may still be
        // waiting for the lock to do it, and run what is there now.
        __atomic_store_n(&stale_, kStaleFlush, __ATOMIC_SEQ_CST);
        return;
    }
    const bool pair = in.op == Op::CAS2;
    const u32 operands = pair ? 2 : 1;
    const u32 bytes = bytes_of(in.size);
    CasSpec spec[2]{};
    u32 at[2]{};
    u8* where[2]{};
    u32 old[2]{};
    for (u32 i = 0; i < operands; ++i) {
        spec[i] = cas_spec(in.extra[i]);
        const u32 address = !pair ? cpu.fault_addr
                            : spec[i].address ? cpu.a[spec[i].reg]
                                              : cpu.d[spec[i].reg];
        at[i] = address & address_mask_;
        const u64 end = u64{at[i]} + bytes;
        const bool hardware =
            hardware_.present() && at[i] < hardware_.end && end > hardware_.start;
        if (!hardware && end <= mem.size) {
            where[i] = mem.base + at[i];
        } else if (!hardware && own_core().limit != 0 && machine_->reach.fn != nullptr) {
            // The private memory of the task's program.
            where[i] = machine_->reach.fn(machine_->reach.ctx, at[i], bytes);
        }
        if (where[i] == nullptr) {
            cpu.exit = ExitReason::BusError;
            cpu.trap_number = 2;
            cpu.fault_addr = address;
            cpu.insn_pc = cpu.pc;
            return;
        }
        for (u32 k = 0; k < bytes; ++k) {
            old[i] = old[i] << 8 | __atomic_load_n(where[i] + k, __ATOMIC_RELAXED);
        }
    }
    u32 ccr = 0;
    bool equal = true;
    for (u32 i = 0; i < operands && equal; ++i) {
        ccr = compare_ccr(old[i], cpu.d[spec[i].compare], 8 * bytes, cpu.sr & 0x1F);
        equal = (ccr & kCcrZBit) != 0;
    }
    set_ccr(&cpu, ccr);
    if (equal) {
        bool own = false;
        for (u32 i = 0; i < operands; ++i) {
            const u32 value = cpu.d[spec[i].update];
            for (u32 k = 0; k < bytes; ++k) {
                __atomic_store_n(where[i] + k,
                                 static_cast<u8>(value >> (8 * (bytes - 1 - k))),
                                 __ATOMIC_RELAXED);
                own = own || (window_ != 0 && window_own(at[i] + k - window_));
            }
            memory_written(at[i], bytes);
        }
        if (own && shared()) {
            host_.window_written(host_.ctx);
        }
    } else {
        // The first operand last: it wins when both name one register.
        for (u32 i = operands; i > 0; --i) {
            u32& d = cpu.d[spec[i - 1].compare];
            d = (d - low_bytes(d, bytes)) | old[i - 1];
        }
    }
    cpu.pc += 2u * in.words;
}

void Jit::dispatch(u32 opcode) {
    CpuState& cpu = machine_->cpu;
    if ((opcode & 0xF000) != 0xA000) {
        swap_paused(opcode);
        return;
    }
    const u32 id = opcode & 0x0FFF;
    const u32 resume = cpu.pc;
    if (id == 0 || id == 1) {
        cpu.pc = resume - 2;
        cpu.exit = id == 0 ? ExitReason::Halt : ExitReason::Returned;
        return;
    }
    const NativeSlot slot = natives_[id];
    if (slot.fn == nullptr) {
        LogLine().text("native: unknown A-line id ").dec(id).send();
        cpu.pc = resume - 2;
        cpu.exit = ExitReason::Unimplemented;
        cpu.trap_number = 10;
        return;
    }
#ifdef HOMBRE_TRACE_NATIVES
    // Built with -DHOMBRE_TRACE_NATIVES: every native call is logged with
    // its argument registers and its result.
    LogLine()
        .text("call ")
        .text(slot.name != nullptr ? slot.name : "?")
        .text(" d1=")
        .hex(cpu.d[1])
        .text(" d2=")
        .hex(cpu.d[2])
        .text(" d3=")
        .hex(cpu.d[3])
        .text(" a0=")
        .hex(cpu.a[0])
        .text(" a1=")
        .hex(cpu.a[1])
        .send();
#endif
    const bool outer = in_block_native_;
    in_block_native_ = true;
    run_native(slot);
    in_block_native_ = outer;
#ifdef HOMBRE_TRACE_NATIVES
    LogLine().text("  -> d0=").hex(cpu.d[0]).send();
#endif
    // A native that went on elsewhere did so last, with nothing that could
    // switch tasks after it, so the flag of the processor the task is on now
    // is this opcode's.
    Core& core = own_core();
    const bool continued = core.continued;
    core.continued = false;
    if (cpu.exit == ExitReason::None) {
        cpu.pc = continued ? core.continue_pc : resume;
    }
}

// A block may be written over code the processor has run before, even after
// it serialized for an earlier one: the count tells it of each. One processor
// alone sees its own writes.
void Jit::serialize_for_new_code(Core& core) {
    const u64 published = __atomic_load_n(&published_, __ATOMIC_ACQUIRE);
    if (shared() && core.published != published) {
        host_.serialize(host_.ctx);
        core.published = published;
    }
}

// Runs blocks from code on, on the processor's own copy of the registers and
// without the lock if the host lets this run go on without it, until
// something needs the lock or the host: a native, an exit, the end of the
// budget, a block not yet translated, an event or the permit the chain is to
// end at. A block that is cached is found without the lock. A chain that may
// halt its processor looks, every kIdleTurns turns of a loop that only
// waits, at whether to.
void Jit::run_chain(const u8* code, u32 slot, u64& count, u64 max_blocks, bool single) {
    CpuState& cpu = machine_->cpu;
    u8* const base = machine_->mem.base;
    const u64 size = machine_->mem.size;
    const Enter enter =
        reinterpret_cast<Enter>(reinterpret_cast<usize>(region_.exec + prelude_.enter));
    Core& core = own_core();
    // A watched block runs alone with the lock held, and the block of a task
    // already told to stop is its last.
    const bool watched = kBlockWatch && block_watch_ != nullptr;
    const bool stopping = stop_;
    const bool release = !watched && open_ && shared() && host_.may_release(host_.ctx);
    // In a run that is not open, a resched waits for the hook of an open one.
    const u32 wanted = kAttention | kLeave | (open_ ? kResched | kInterrupt : 0);
    // What the chain needs of the Jit is taken now: without the lock the
    // shared objects are other tasks'.
    u64 left = budget_left_;
    // A halt runs no blocks, so a run with a budget never halts, nor one
    // that keeps the lock from other processors, nor one inside a native
    // that is not open: what called it may hold something.
    const bool may_idle = idle_.halt != nullptr && open_ && !watched && !stopping &&
                          (release || !shared()) && max_blocks == ~0ull &&
                          left >= kUnlimitedBlocks &&
                          (idle_.may_halt == nullptr || idle_.may_halt(idle_.ctx));
    // A metered chain charges its blocks' chip bus time to the task's clock,
    // and a paced one the processor's own clock time too; without one the
    // task starts fresh if it is metered later.
    const u32 hz = __atomic_load_n(&clock_hz_, __ATOMIC_RELAXED);
    const u32 pace_gen = __atomic_load_n(&pace_gen_, __ATOMIC_ACQUIRE);
    const bool paced = pace_hook_ != nullptr && hz != 0 && idle_.now_us != nullptr &&
                       pace_hook_(pace_ctx_);
    const bool metered = paced || (bus_model_ && hz != 0 && idle_.now_us != nullptr);
    core.pace.hz = 0;
    core.pace_live = false;
    core.raw = 0;
    core.weight = 0;
    core.paced = paced;
    core.lane_mask = paced ? ~u64{0} : metered ? kLaneChip : 0;
    if (metered) {
        if (pace_paced_ != paced) {
            // A clock charged all lanes while paced must not be a lead for a
            // chain charged the chip lane only, and the other way round.
            pace_epoch_us_ = 0;
            aside_us_ = 0;
        }
        const u64 now = idle_.now_us(idle_.ctx);
        core.pace = PaceClock{pace_epoch_us_, pace_cycles_, pace_hz_};
        pace_start(core.pace, hz, now);
        if (aside_us_ != 0 && ((cpu.sr >> 8) & 7) <= aside_mask_) {
            pace_settle(core.pace, now);
            core.pace.cycles += aside_us_ * hz / 1000000;
            aside_us_ = 0;
        }
        (void)pace_look(core.pace, now, ~u64{0});
        core.pace_live = may_idle && idle_.pace != nullptr;
    } else {
        pace_epoch_us_ = 0;
        aside_us_ = 0;
    }
    // The task's clock is charged paced or not from here on, so a chain of
    // the other kind starts it fresh rather than keeping the other's lead.
    pace_paced_ = paced;
    const bool charges_chip_data = metered && !paced && chip_data_hook_ != nullptr &&
                                   chip_data_hook_(chip_data_ctx_);
    // Fixed for the chain: whether it meters, and the lanes it charges.
    const bool meter = core.pace.hz != 0;
    const u64 lane_mask = core.lane_mask;
    u32 idle_turns = 0;
    // The loop the chain is in, one more than its index, and its first
    // block: the chain stays in it while every block it runs starts inside
    // it, or for a loop that calls a subroutine while it comes back to the
    // first within kIdleCallBlocks blocks, and goes round each time it comes
    // back to the first.
    u8 idle_in = 0;
    u32 idle_blocks = 0;
    u32 idle_slot = 0;
    const u8* idle_code = nullptr;
    // The last chain may have been another task's at the same address.
    core.idle_pc = 0;
    // The window in guest memory, which holds the running task's own bytes
    // while the lock is held.
    u8* const window = window_ != 0 ? base + window_ : nullptr;
    const u8* const permit = core.permit;
    core.permit = nullptr;
    detail::ChainState& chain = core.chain;
    chain = detail::ChainState{cpu, window, window_, 0, false, 0xFFFFFFFF, 0,
                               wanted, 0, meter ? lane_mask : 0, 0,
                               meter && charges_chip_data ? kChipBytes : 0};
    __atomic_store_n(&core.chaining, 1u, __ATOMIC_RELEASE);
    (void)take_event(core, kLeave);  // asked for by a pause that is over
    if (__atomic_load_n(&pace_gen_, __ATOMIC_SEQ_CST) != pace_gen) {
        // A change of the pace hook's answer between asking it and taking
        // kLeave would have its kLeave taken here: post it again so the
        // chain still ends after its first block.
        __atomic_fetch_or(&core.events, kLeave, __ATOMIC_SEQ_CST);
    }
    if (release) {
        if (window != nullptr) {
            for (u32 i = 0; i < kWindowBytes; ++i) {
                if (window_own(i)) {
                    core.own[i] = window[i];
                }
            }
            chain.window = core.own;
        }
        __atomic_store_n(&core.in_code, 1u, __ATOMIC_RELEASE);
        host_.release(host_.ctx);
    }
    u32 aline = 0;
    do {
        serialize_for_new_code(core);
        ++count;
        ++core.entered;
        --left;
        const u32 entered = chain.cpu.pc;
        const u16 cost = __atomic_load_n(&pace_cost_[slot], __ATOMIC_RELAXED);
        __atomic_store_n(&core.ran_cycles, core.ran_cycles + cost, __ATOMIC_RELAXED);
        if (paced) {
            __atomic_store_n(&core.ran_paced_cycles, core.ran_paced_cycles + cost,
                             __ATOMIC_RELAXED);
        }
        if (meter) {
            core.raw += __atomic_load_n(&pace_lanes_[slot], __ATOMIC_RELAXED) & lane_mask;
            if (paced) {
                core.weight += cost;
            }
        }
        // The blocks after this one that are entered from it, without coming
        // back here: none in a loop that only waits, or where each block is
        // looked at.
        const bool chains = !watched && !stopping && !single && !paced && permit == nullptr &&
                            idle_in == 0 &&
                            __atomic_load_n(&idle_of_[slot], __ATOMIC_ACQUIRE) == 0;
        const u64 more = !chains ? 0 : max_blocks - count < left ? max_blocks - count : left;
        chain.next_left = more;
        chain.next_published = shared() ? core.published
                                        : __atomic_load_n(&published_, __ATOMIC_RELAXED);
        aline = enter(&chain.cpu, base, core.limit != 0 ? core.limit : size, code);
        count += more - chain.next_left;
        left -= more - chain.next_left;
        if (may_idle && !chains) {
            if (aline != 0 || chain.cpu.exit != ExitReason::None) {
                idle_in = 0;
            } else {
                if (idle_in == 0) {
                    const u8 idle = __atomic_load_n(&idle_of_[slot], __ATOMIC_ACQUIRE);
                    if (idle != 0 && idle_loops_[idle - 1].pc == entered) {
                        idle_in = idle;
                        idle_slot = slot;
                        idle_code = code;
                    }
                }
                if (idle_in != 0) {
                    const IdleEntry& loop = idle_loops_[idle_in - 1];
                    const u32 pc = chain.cpu.pc;
                    if (loop.calls) {
                        idle_blocks = pc == loop.pc ? 0 : idle_blocks + 1;
                    }
                    if (loop.calls ? idle_blocks > kIdleCallBlocks
                                   : pc - loop.pc >= loop.end - loop.pc) {
                        idle_in = 0;
                    } else if (pc == loop.pc && ++idle_turns >= kIdleTurns) {
                        idle_turns = 0;
                        idle_wait(core, idle_slot, idle_code, loop, chain.cpu, wanted, hz);
                    }
                }
            }
            if (idle_in == 0) {
                idle_turns = 0;
                idle_blocks = 0;
                core.idle_pc = 0;
            }
        }
        if (meter && (core.weight >= kPaceCheckCycles || (core.raw >> 48) >= kBusLookChip)) {
            pace_chain_look(core, wanted);
        }
    } while (aline == 0 && chain.cpu.exit == ExitReason::None && chain.written == 0 &&
             !chain.code_written && __atomic_load_n(&stale_, __ATOMIC_ACQUIRE) == 0 &&
             !watched && !stopping && count != max_blocks &&
             left != 0 && (__atomic_load_n(&core.events, __ATOMIC_RELAXED) & wanted) == 0 &&
             (permit == nullptr || (permit[0] & permit[1]) != 0xFF) &&
             !single && (chain.cpu.sr & trace_bits(model_)) == 0 &&
             (code = lookup(chain.cpu.pc, slot)) != nullptr);
    bool gone = false;
    if (release) {
        // Cleared before the wait for the lock: its holder may be waiting for
        // this.
        __atomic_store_n(&core.in_code, 0u, __ATOMIC_RELEASE);
        gone = !host_.acquire(host_.ctx);
        chain.window = window;
    }
    cpu = chain.cpu;
    __atomic_store_n(&core.chaining, 0u, __ATOMIC_RELEASE);
    budget_left_ = left;
    if (core.pace.hz != 0) {
        pace_fold(core);
        pace_epoch_us_ = core.pace.epoch_us;
        pace_cycles_ = core.pace.cycles;
        pace_hz_ = core.pace.hz;
    }
    core.pace.hz = 0;
    core.pace_live = false;
    if (chain.written != 0 && !gone) {
        // Only what was stored to: the host may have changed the rest.
        for (u32 i = 0; release && i < kWindowBytes; ++i) {
            if ((chain.written >> i & 1) != 0) {
                window[i] = core.own[i];
            }
        }
        host_.window_written(host_.ctx);
    }
    if (chain.code_written) {
        // The chain has the lock again, which translating takes too.
        drop_written(chain.code_low, chain.code_high);
    }
    // A task removed, or told to stop, while it was without the lock does
    // nothing more, not even call the native its chain ended at.
    if (gone || (stop_ && !stopping && cpu.exit == ExitReason::None)) {
        cpu.exit = ExitReason::Stopped;
    }
    if (aline != 0 && cpu.exit == ExitReason::None) {
        dispatch(aline);
    }
}

void Jit::pace_fold(Core& core) {
    core.pace.cycles += fold_cycles(core.raw, model_, bus_free());
    core.raw = 0;
}

void Jit::set_lead_aside(u32 mask) {
    if (pace_epoch_us_ == 0 || idle_.now_us == nullptr) {
        return;
    }
    const u64 now = idle_.now_us(idle_.ctx);
    const i64 lead = pace_lead_us(PaceClock{pace_epoch_us_, pace_cycles_, pace_hz_}, now);
    if (now == 0 || lead <= 0) {
        return;
    }
    if (aside_us_ == 0 || mask < aside_mask_) {
        aside_mask_ = mask;
    }
    aside_us_ += static_cast<u64>(lead);
    pace_epoch_us_ = now;
    pace_cycles_ = 0;
}

void Jit::pace_chain_look(Core& core, u32 wanted) {
    pace_fold(core);
    core.weight = 0;
    const u64 now = idle_.now_us(idle_.ctx);
    if (now == 0) {
        // A host clock that gives no time leaves nothing to pace by.
        return;
    }
    const u64 until = pace_look(core.pace, now, kPaceAheadUs);
    if (until != 0 && core.pace_live) {
        pace_halt(core, wanted, until);
    }
}

void Jit::pace_halt(Core& core, u32 wanted, u64 until) {
    // Said before the last look at the events: a halt ended by an event
    // that comes later is woken by it.
    __atomic_store_n(&core.idling, 1u, __ATOMIC_SEQ_CST);
    (void)__atomic_fetch_and(&core.events, ~kWoken, __ATOMIC_SEQ_CST);
    bool halted = false;
    while ((__atomic_load_n(&core.events, __ATOMIC_SEQ_CST) & wanted) == 0) {
        if (!idle_.pace(idle_.ctx, &core.events, wanted | kWoken, until)) {
            break;
        }
        halted = true;
        if (idle_.now_us(idle_.ctx) >= until) {
            break;
        }
    }
    __atomic_store_n(&core.idling, 0u, __ATOMIC_RELEASE);
    if (halted) {
        ++core.pace_halts;
    }
}

void Jit::pace_point(bool exact) {
    Core& core = own_core();
    // A hardware access is where time is seen: a chain ahead of the clock, by
    // its clock time paced or by its chip bus time at maximum speed, waits
    // here for the beam and the timers to be where the processor would be.
    if (!core.pace_live) {
        return;
    }
    pace_fold(core);
    core.weight = 0;
    u64 now = idle_.now_us(idle_.ctx);
    if (now == 0) {
        return;
    }
    const u64 until = pace_look(core.pace, now, exact ? kPaceAccessUs : kPaceShortestHaltUs);
    if (until == 0) {
        return;
    }
    if (!exact) {
        pace_halt(core, kLeave, until);
        if ((__atomic_load_n(&core.events, __ATOMIC_SEQ_CST) & kLeave) != 0) {
            return;
        }
        // Still ahead by a halt's length, the halt was refused: the processor
        // that shows the display halts only to its tick. Going on would let
        // the lead grow to a tick, for a later write to wait out, so it waits
        // as for an exact access.
        now = idle_.now_us(idle_.ctx);
        if (now + kPaceShortestHaltUs >= until) {
            return;
        }
    }
    // A poll of the beam sees a line only if its reads come close in time:
    // the wait ends in a spin, as a halt wakes late by more than a line.
    const bool halts = until - now > kPaceSpinUs;
    if (halts) {
        pace_halt(core, kLeave, until - kPaceSpinUs);
    }
    for (u32 i = 0; i < kPaceSpinReads; ++i) {
        now = idle_.now_us(idle_.ctx);
        if (now >= until ||
            (__atomic_load_n(&core.events, __ATOMIC_SEQ_CST) & kLeave) != 0) {
            break;
        }
        __builtin_ia32_pause();
    }
    // A wait of the processor to keep to its clock, as a halt is: a read of
    // the beam after it is not one after the processor was taken away.
    if (!halts) {
        ++core.pace_halts;
    }
}

// The loop's outcome is worked out from the registers and memory as they are:
// only one that would go round again halts. A loop that reads hardware
// halts only for as long as the hardware says every read keeps it waiting;
// one that reads memory only after spinning kIdleSpinUs, since another
// processor's store to it wakes nobody and is seen at the next interrupt.
void Jit::idle_wait(Core& core, u32 slot, const u8* code, const IdleEntry& entry,
                    CpuState& cpu, u32 wanted, u32 hz) {
    if (entry.pc != cpu.pc) {
        return;
    }
    // Before anything the halt rests on: a change after this that comes with
    // hardware_changed either differs here or wakes the halt.
    const u32 epoch = __atomic_load_n(&hardware_epoch_, __ATOMIC_SEQ_CST);
    const u64 now = idle_.now_us(idle_.ctx);
    if (core.idle_pc != entry.pc) {
        core.idle_pc = entry.pc;
        core.idle_since_us = now;
        return;
    }
    if (idle_wait_longer(core, slot, code, entry, cpu, wanted, now, epoch, hz) ||
        idle_wait_calls(core, slot, code, entry, cpu, wanted, now, epoch)) {
        return;
    }
    const IdleLoop& loop = entry.loop;
    IdleOperand src{};
    IdleOperand dst{};
    if (!idle_operands(loop, cpu, address_mask_, src, dst)) {
        return;
    }
    IdleOperand* const read = src.memory ? &src : dst.memory ? &dst : nullptr;
    const u32 bytes = idle_read_bytes(loop);
    u64 until = ~0ull;
    const void* watch = nullptr;
    bool hardware = false;
    if (read != nullptr) {
        const u32 address = read->value;
        const u64 end = u64{address} + bytes;
        if (hardware_.present() && address < hardware_.end && end > hardware_.start) {
            if (hardware_.steady_while == nullptr || address < hardware_.start ||
                end > hardware_.end) {
                return;
            }
            struct Probe {
                const IdleLoop* loop;
                IdleOperand src, dst;
                bool read_is_src;
            };
            Probe probe{&loop, src, dst, read == &src};
            const IdleKeep keep{
                [](const void* ctx, u32 value) {
                    const Probe& p = *static_cast<const Probe*>(ctx);
                    return idle_loop_keeps(*p.loop, p.read_is_src ? value : p.src.value,
                                           p.read_is_src ? p.dst.value : value);
                },
                &probe, idle_loop_bits(loop, cpu)};
            until = hardware_.steady_while(hardware_.ctx, address, bytes, keep);
            if (until == 0) {
                return;
            }
            hardware = true;
        } else {
            // The bytes each task has of its own are not where memory is.
            if (window_ != 0 && address < u64{window_} + kWindowBytes && end > window_) {
                return;
            }
            const GuestMemory& mem = machine_->mem;
            u32 value = 0;
            const bool ok = bytes == 1   ? mem.read8(address, value)
                            : bytes == 2 ? mem.read16(address, value)
                                         : mem.read32(address, value);
            if (!ok) {
                return;
            }
            read->value = value;
            watch = mem.base + address;
        }
    }
    if (!hardware && (!idle_loop_keeps(loop, src.value, dst.value) ||
                      (read != nullptr && now - core.idle_since_us < kIdleSpinUs))) {
        return;
    }
    if (!idle_interrupt_due(wanted, until)) {
        return;
    }
    idle_halt(core, slot, code, loop.pc, wanted, until, watch, epoch, true);
}

namespace {

// One turn of a longer wait with a value for its one hardware read.
IdleTurn idle_turn_with_hardware(const IdleRun& run, const CpuState& cpu, u32 address_mask,
                                 u32 hardware_address, u32 hardware_bytes, u32 value,
                                 const GuestMemory& mem, u32 window) {
    return idle_run_turn(
        run, cpu, address_mask,
        [&](u32 address, u32 bytes, u32& out) {
            if (address == hardware_address && bytes == hardware_bytes) {
                out = value;
                return true;
            }
            if (window != 0 && address < u64{window} + kWindowBytes &&
                u64{address} + bytes > window) {
                return false;
            }
            return bytes == 1   ? mem.read8(address, out)
                   : bytes == 2 ? mem.read16(address, out)
                                : mem.read32(address, out);
        },
        [](u32, u16) { return false; });
}

}

// A longer loop reads memory, or is a delay that reads none, and may read one
// hardware register, which halts for as long as the hardware says every read
// of it keeps the loop going. Its stores are left out while it halts, so only
// those to the interrupt enables are allowed, and only while the hardware
// says a turn leaves them as they are and enables nothing on the way that
// they do not: this is asked anew before each halt, as another task may
// change them. The loop would take a timed interrupt as soon as it is due, so
// the halt ends before the first one can be. A loop that stores to memory
// does not halt, as others write there too.
bool Jit::idle_wait_longer(Core& core, u32 slot, const u8* code, const IdleEntry& entry,
                           CpuState& cpu, u32 wanted, u64 now, u32 epoch, u32 hz) {
    if (core.pace.hz != 0) {
        pace_fold(core);
    }
    if (!entry.longer) {
        return false;
    }
    // A counted wait halts no longer than the turns its counter has left,
    // and the turns that pass while it halts come off the counter.
    const IdleRun& run = entry.run;
    const bool counted = run.counter >= 0;
    const bool db = run.counter_kind == IdleCounterKind::Db;
    const u32 free = bus_free();
    const u64 turn_n = fold_numerator(run.turn_lanes & core.lane_mask, model_, free);
    // A delay, or a loop a DBcc closes, halts for the turns' time: paced, or
    // at maximum speed for the chip bus part only. Without a chip-bus lane,
    // or unpaced in fast RAM, it is not timed and runs on as before.
    const bool timed = core.pace.hz != 0 && core.pace_live && now != 0 && turn_n != 0;
    if (counted && (run.delay || db) && !timed) {
        return true;
    }
    // The cycles charged ahead of the clock are turns of the loop that ran
    // before the halt, or work before the loop: the halt's own time counts as
    // turns only from where those end.
    u64 start = now;
    if (core.pace.hz != 0 && now != 0) {
        const i64 lead = pace_lead_us(core.pace, now);
        if (lead > 0) {
            start += static_cast<u64>(lead);
        }
    }
    u64 counter_value = 0;
    u64 turns = 0;
    u64 counter_bound = ~0ull;
    u64 num = 0;
    if (counted) {
        if (hz == 0) {
            return true;
        }
        num = turn_n;
        if (!run.delay && !db) {
            const u64 clock_turn = u64{run.turn_cycles} * free;
            num = clock_turn > num ? clock_turn : num;
        }
        if (num == 0) {
            return true;
        }
        const u32 bytes = run.counter_bytes;
        const u32 mask = bytes == 4 ? ~0u : (1u << (bytes * 8)) - 1;
        counter_value = cpu.d[run.counter] & mask;
        if (db) {
            // A DBcc counts on through its word until 0xFFFF: from c it goes
            // round c + 1 times.
            ++counter_value;
        } else if (counter_value == 0) {
            counter_value = u64{1} << (bytes * 8);
        }
        const u64 step = run.counter_step;
        if (counter_value % step != 0) {
            return true;
        }
        turns = counter_value / step;
        if (turns <= 1) {
            return true;
        }
        counter_bound = start + mul_div((turns - 1) * num, 1000000, u64{free} * hz);
    }
    // A halt's elapsed time is capped at 100 s, which keeps its product with
    // the free share small.
    constexpr u64 kElapsedCapUs = 100000000;
    const auto spend_turns = [&] {
        if (!counted) {
            return;
        }
        const u32 bytes = run.counter_bytes;
        const u32 mask = bytes == 4 ? ~0u : (1u << (bytes * 8)) - 1;
        const u64 after = idle_.now_us(idle_.ctx);
        const u64 elapsed = after > start ? after - start : 0;
        const u64 clamped = elapsed > kElapsedCapUs ? kElapsedCapUs : elapsed;
        u64 spent = mul_div(clamped * free, hz, num * 1000000);
        if (spent > turns - 1) {
            spent = turns - 1;
        }
        const u64 left = counter_value - spent * run.counter_step;
        // A DBcc's word stands for one turn less than the turns it has left.
        const u32 word = static_cast<u32>(db ? left - 1 : left);
        cpu.d[run.counter] = (cpu.d[run.counter] & ~mask) | (word & mask);
    };
    const GuestMemory& mem = machine_->mem;
    const auto in_hardware = [this](u32 address, u32 bytes) {
        return hardware_.present() && address < hardware_.end &&
               u64{address} + bytes > hardware_.start;
    };
    // The bytes each task has of its own are not where memory is.
    const auto in_window = [this](u32 address, u32 bytes) {
        return window_ != 0 && address < u64{window_} + kWindowBytes &&
               u64{address} + bytes > window_;
    };
    // The one hardware register the turn reads, and whether it stores to one.
    u32 hardware_address = 0;
    u32 hardware_bytes = 0;
    bool hardware_read = false;
    bool hardware_store = false;
    const auto note = [&](const Insn& in, u32 pc, const Ea& ea, u32 bytes, bool store) {
        if (!detail::idle_memory(ea.mode)) {
            return true;
        }
        u32 address = 0;
        if (!detail::run_address(in, ea, pc, cpu, address_mask_, address) ||
            !in_hardware(address, bytes)) {
            return true;
        }
        if (address < hardware_.start || u64{address} + bytes > hardware_.end) {
            return false;  // only part of the range: not a read to halt on
        }
        if (store) {
            hardware_store = true;
            return true;
        }
        if (hardware_read && (address != hardware_address || bytes != hardware_bytes)) {
            return false;
        }
        hardware_read = true;
        hardware_address = address;
        hardware_bytes = bytes;
        return true;
    };
    for (u32 i = 0; i < entry.run.count; ++i) {
        const Insn& in = entry.run.insns[i];
        const u32 bytes = detail::run_bytes(in.size);
        if (in.op == Op::Bcc || in.op == Op::BRA || in.op == Op::DBcc) {
            continue;
        }
        const u32 at = detail::run_insn_pc(entry.run, i);
        if (in.op == Op::MOVE && in.dst.mode != Mode::Dn) {
            if (!note(in, at, in.dst, bytes, true)) {
                return true;
            }
            continue;
        }
        if (!note(in, at, in.src, in.op == Op::BTST ? 1 : bytes, false) ||
            !note(in, at, in.dst, bytes, false)) {
            return true;
        }
    }
    if (hardware_read && hardware_store) {
        return true;
    }
    // What the turn writes to the interrupt enables.
    u16 enables[kIdleRunInsns];
    u32 enable_count = 0;
    const auto read_memory = [&](u32 address, u32 bytes, u32& value) {
        if (in_window(address, bytes)) {
            return false;
        }
        return bytes == 1   ? mem.read8(address, value)
               : bytes == 2 ? mem.read16(address, value)
                            : mem.read32(address, value);
    };
    const auto store_enables = [&](u32 address, u16 value) {
        if (!in_hardware(address, 2) || hardware_.is_interrupt_enables == nullptr ||
            hardware_.quiet_until == nullptr ||
            !hardware_.is_interrupt_enables(hardware_.ctx, address)) {
            return false;
        }
        enables[enable_count++] = value;
        return true;
    };
    // A DBcc counts its word down only on a turn whose condition is false:
    // DBF always counts, and any other condition must leave the turn going
    // round.
    if (!hardware_read && db && entry.run.insns[entry.run.count - 1].cond != 1) {
        const u32 saved = enable_count;
        const IdleTurn condition_turn =
            idle_run_turn(entry.run, cpu, address_mask_, read_memory, store_enables);
        enable_count = saved;
        if (condition_turn != IdleTurn::Round) {
            return true;
        }
    }
    if (hardware_read) {
        if (hardware_.steady_while == nullptr) {
            return true;
        }
        struct Probe {
            const IdleRun* run;
            const CpuState* cpu;
            u32 address_mask;
            u32 address;
            u32 bytes;
            const GuestMemory* mem;
            u32 window;
        };
        Probe probe{&entry.run, &cpu, address_mask_, hardware_address, hardware_bytes, &mem,
                    window_};
        const IdleKeep keep{
            [](const void* ctx, u32 value) {
                const Probe& p = *static_cast<const Probe*>(ctx);
                return idle_turn_with_hardware(*p.run, *p.cpu, p.address_mask, p.address,
                                               p.bytes, value, *p.mem, p.window) ==
                       IdleTurn::Round;
            },
            &probe,
            idle_run_bits(entry.run, [&](const Insn& in, u32 pc, const Ea& ea, u32 bytes) {
                u32 address = 0;
                return in.op != Op::Bcc && in.op != Op::BRA && in.op != Op::DBcc &&
                       detail::idle_memory(ea.mode) &&
                       detail::run_address(in, ea, pc, cpu, address_mask_, address) &&
                       address == hardware_address && bytes == hardware_bytes;
            })};
        u64 until = hardware_.steady_while(hardware_.ctx, hardware_address, hardware_bytes,
                                           keep);
        if (until == 0) {
            return true;
        }
        if (counter_bound < until) {
            until = counter_bound;
        }
        if (!idle_interrupt_due(wanted, until)) {
            return true;
        }
        idle_halt(core, slot, code, entry.pc, wanted, until, nullptr, epoch, true);
        spend_turns();
        return true;
    }
    const IdleTurn turn = idle_run_turn(entry.run, cpu, address_mask_, read_memory,
                                        store_enables);
    if (turn != IdleTurn::Round ||
        (entry.run.reads && now - core.idle_since_us < kIdleSpinUs)) {
        return true;
    }
    u64 until = ~0ull;
    if (enable_count != 0) {
        until = hardware_.quiet_until(hardware_.ctx, enables, enable_count);
        if (until == 0) {
            return true;
        }
    }
    if (counter_bound < until) {
        until = counter_bound;
    }
    if (!idle_interrupt_due(wanted, until)) {
        return true;
    }
    idle_halt(core, slot, code, entry.pc, wanted, until, nullptr, epoch,
              !(counted && run.delay));
    spend_turns();
    return true;
}

// A loop that calls a subroutine is worked out a turn at a time. Its turn
// may read one hardware register, as a longer loop may, and halts for as
// long as the hardware says every read of it keeps the loop going; the
// first turn that reads it says which, as the turn up to that read does not
// depend on the hardware. A turn that reads memory halts only after
// spinning kIdleSpinUs, and none halts past the task's next interrupt.
namespace {

// A turn of a loop that calls a subroutine, worked out on its own: the
// hardware read, once known, gives value, and memory is read as it is.
struct CallProbe {
    const CpuState* cpu;
    const GuestMemory* mem;
    const HardwareHooks* hardware;
    u32 address_mask;
    u32 window;
    bool known;
    u32 address;
    u32 bytes;
    u32 value;
    bool reads_memory;
    CpuModel model;
};

// One turn; one that has not yet learnt which hardware it reads stops at
// the first read of it, which then is known.
IdleTurn call_turn(CallProbe& p) {
    return idle_call_turn(*p.mem, *p.cpu, p.address_mask, [&p](u32 address, u32 bytes, u32& out) {
        const HardwareHooks& hw = *p.hardware;
        if (hw.present() && address < hw.end && u64{address} + bytes > hw.start) {
            if (!p.known && address >= hw.start && u64{address} + bytes <= hw.end) {
                p.known = true;
                p.address = address;
                p.bytes = bytes;
                return false;
            }
            if (!p.known || address != p.address || bytes != p.bytes) {
                return false;
            }
            out = p.value;
            return true;
        }
        if (p.window != 0 && address < u64{p.window} + kWindowBytes &&
            u64{address} + bytes > p.window) {
            return false;
        }
        p.reads_memory = true;
        return bytes == 1   ? p.mem->read8(address, out)
               : bytes == 2 ? p.mem->read16(address, out)
                            : p.mem->read32(address, out);
    }, p.model);
}

}

// A loop that calls a subroutine is worked out a turn at a time. Its turn
// may read one hardware register, as a longer loop may, and halts for as
// long as the hardware says every read of it keeps the loop going; the
// first turn that reads it says which, as the turn up to that read does not
// depend on the hardware. A turn that reads memory halts only after
// spinning kIdleSpinUs, and none halts past the task's next interrupt.
bool Jit::idle_wait_calls(Core& core, u32 slot, const u8* code, const IdleEntry& entry,
                          const CpuState& cpu, u32 wanted, u64 now, u32 epoch) {
    if (!entry.calls) {
        return false;
    }
    CallProbe probe{&cpu, &machine_->mem, &hardware_, address_mask_, window_,
                    false, 0, 0, 0, false, model_};
    u64 until = ~0ull;
    if (call_turn(probe) != IdleTurn::Round) {
        if (!probe.known || hardware_.steady_while == nullptr) {
            return true;
        }
        const IdleKeep keep{
            [](const void* ctx, u32 value) {
                CallProbe& p = *static_cast<CallProbe*>(const_cast<void*>(ctx));
                p.value = value;
                return call_turn(p) == IdleTurn::Round;
            },
            &probe};
        // Not 0 only when the read keeps the loop going now.
        until = hardware_.steady_while(hardware_.ctx, probe.address, probe.bytes, keep);
        if (until == 0) {
            return true;
        }
    }
    if (probe.reads_memory && now - core.idle_since_us < kIdleSpinUs) {
        return true;
    }
    if (!idle_interrupt_due(wanted, until)) {
        return true;
    }
    idle_halt(core, slot, code, entry.pc, wanted, until, nullptr, epoch, true);
    return true;
}

bool Jit::idle_interrupt_due(u32 wanted, u64& until) {
    if ((wanted & kInterrupt) == 0 || hardware_.interrupt_due == nullptr) {
        return true;
    }
    const u64 due = hardware_.interrupt_due(hardware_.ctx);
    if (due == 0) {
        post_event(shared() ? host_.core(host_.ctx) : 0, kInterrupt);
        return false;
    }
    if (due < until) {
        until = due;
    }
    return true;
}

void Jit::idle_halt(Core& core, u32 slot, const u8* code, u32 pc, u32 wanted, u64 until,
                    const void* watch, u32 epoch, bool depends_on_hardware) {
    // Said before the last looks at what could end the halt: a block dropped
    // or code written after them, or an event posted, wakes the processor. A
    // wake of an earlier halt is forgotten before those looks, and one that
    // comes after them is left in the events for the halt's own look.
    __atomic_store_n(&core.idling, 1u, __ATOMIC_SEQ_CST);
    (void)__atomic_fetch_and(&core.events, ~kWoken, __ATOMIC_SEQ_CST);
    const u64 entry = u64{pc} << 32 | static_cast<u32>(code - region_.exec);
    bool halted = false;
    if (__atomic_load_n(&cache_[slot], __ATOMIC_SEQ_CST) == entry &&
        __atomic_load_n(&stale_, __ATOMIC_SEQ_CST) == 0 &&
        (!depends_on_hardware ||
         __atomic_load_n(&hardware_epoch_, __ATOMIC_SEQ_CST) == epoch)) {
        if (core.pace.hz != 0) {
            pace_fold(core);
        }
        halted = idle_.halt(idle_.ctx, &core.events, wanted | kWoken, until, watch);
    }
    __atomic_store_n(&core.idling, 0u, __ATOMIC_RELEASE);
    if (halted && core.pace.hz != 0) {
        pace_settle(core.pace, idle_.now_us(idle_.ctx));
    }
}

void Jit::wait_stopped(u64 max_blocks, u64& count) {
    Core& core = own_core();
    // Same conditions under which a run may halt, as in run_chain.
    const bool may_idle = idle_.halt != nullptr && open_ && !stop_ &&
                          max_blocks == ~0ull && budget_left_ >= kUnlimitedBlocks &&
                          (!shared() || host_.may_release(host_.ctx)) &&
                          (idle_.may_halt == nullptr || idle_.may_halt(idle_.ctx));
    if (!may_idle) {
        // Not allowed to halt: a turn of the loop costs a block of the
        // budget, so a budget ends the wait.
        ++count;
        if (budget_left_ != 0) {
            --budget_left_;
        }
        return;
    }
    u64 until = ~0ull;
    if (!idle_interrupt_due(kInterrupt, until)) {
        return;
    }
    constexpr u32 wanted = kInterrupt | kAttention | kResched | kWoken;
    // No translated code runs while halted, so there is no window copy to
    // make or write back; the host's release and acquire still save and
    // restore the task.
    const bool release = shared();
    if (release) {
        __atomic_store_n(&core.in_code, 1u, __ATOMIC_RELEASE);
        host_.release(host_.ctx);
    }
    __atomic_store_n(&core.idling, 1u, __ATOMIC_SEQ_CST);
    (void)__atomic_fetch_and(&core.events, ~kWoken, __ATOMIC_SEQ_CST);
    (void)idle_.halt(idle_.ctx, &core.events, wanted, until, nullptr);
    __atomic_store_n(&core.idling, 0u, __ATOMIC_RELEASE);
    if (release) {
        __atomic_store_n(&core.in_code, 0u, __ATOMIC_RELEASE);
        if (!host_.acquire(host_.ctx)) {
            machine_->cpu.exit = ExitReason::Stopped;
        }
    }
    if (pace_epoch_us_ != 0 && idle_.now_us != nullptr) {
        PaceClock pace{pace_epoch_us_, pace_cycles_, pace_hz_};
        pace_settle(pace, idle_.now_us(idle_.ctx));
        pace_epoch_us_ = pace.epoch_us;
        pace_cycles_ = pace.cycles;
        pace_hz_ = pace.hz;
    }
}

ExitReason Jit::run(u64 max_blocks, bool open) {
    if (machine_ == nullptr) {
        return ExitReason::Unimplemented;  // not initialised
    }
    CpuState& cpu = machine_->cpu;
    if (run_depth_ == 0) {
        budget_left_ = max_blocks;
    }
    // Until this run's code calls a native, in_block_native_ tells how the
    // native that makes the run was called.
    const bool caller_open = open_;
    open_ = run_depth_ == 0 || (open && caller_open && in_block_native_);
    ++run_depth_;
    cpu.exit = ExitReason::None;
    u64 count = 0;
    while (cpu.exit == ExitReason::None || cpu.exit == ExitReason::Waiting) {
        if (cpu.exit == ExitReason::Waiting) {
            cpu.exit = ExitReason::None;
        }
        if (take_event(own_core(), kAttention) && attention_hook_ != nullptr) {
            attention_hook_(attention_ctx_);
        }
        if (stop_) {
            cpu.exit = ExitReason::Stopped;
        }
        if (cpu.exit != ExitReason::None) {
            break;
        }
        if (count == max_blocks || budget_left_ == 0) {
            if (run_depth_ > 1) {
                LogLine().text("m68k: block budget used up in a call from a native").send();
            }
            cpu.exit = ExitReason::Budget;
            break;
        }
        if (open_) {
            // The hook serves what ended the last chain. It may switch tasks,
            // and this one go on on another processor.
            (void)take_event(own_core(), kResched);
            if (preempt_hook_ != nullptr) {
                preempt_hook_(preempt_ctx_);
                if (cpu.exit != ExitReason::None) {
                    break;
                }
            }
            if (take_event(own_core(), kInterrupt) && interrupt_hook_ != nullptr) {
                const u32 before = cpu.pc;
                interrupt_hook_(interrupt_ctx_);
                // Entering a handler moves pc: that ends a STOP.
                if (cpu.stopped != 0 && cpu.pc != before) {
                    cpu.stopped = 0;
                }
            }
        }
        if constexpr (kBlockWatch) {
            if (block_watch_ != nullptr) {
                block_watch_(block_watch_ctx_, *machine_);
            }
        }
        if (cpu.stopped != 0) {
            wait_stopped(max_blocks, count);
            continue;
        }
        const u8 stale = __atomic_load_n(&stale_, __ATOMIC_ACQUIRE);
        if (stale == kStaleFlush) {
            flush();
        } else if (stale == kStaleRecheck) {
            revalidate_blocks();
        }
        u32 slot = 0;
        const u32 trace_mask = trace_bits(model_);
        const bool single = (cpu.sr & trace_mask) != 0;
        const u32 step_pc = cpu.pc;
        const u16 sr_before = cpu.sr;
        const u8* code = lookup(single ? (cpu.pc | 1) : cpu.pc, slot);
        if (code == nullptr) {
            code = translate(cpu.pc, slot, single);
            if (code == nullptr) {
                break;
            }
        }
        run_chain(code, slot, count, max_blocks, single);
        const ExitReason instr_exit = cpu.exit;
        // An exception of the floating-point unit stands alone: most are taken
        // before their instruction, which is traced once it has run, and the
        // handler of one after a store looks at the trace bits itself.
        const bool float_trap =
            instr_exit == ExitReason::Trap && cpu.trap_number >= 48 && cpu.trap_number <= 54;
        bool delivered = false;
        if (exception_hook_ != nullptr && guest_exception(cpu.exit) &&
            exception_hook_(exception_ctx_)) {
            cpu.exit = ExitReason::None;
            cpu.stopped = 0;
            delivered = single && !float_trap &&
                        (instr_exit == ExitReason::Trap || instr_exit == ExitReason::Chk ||
                         instr_exit == ExitReason::DivideByZero);
        }
        bool traced = single && (instr_exit == ExitReason::None || delivered);
        if (traced && !delivered && from_68020(model_) && (sr_before & 0x8000) == 0) {
            traced = changed_flow(step_pc);
        }
        if (traced) {
            cpu.insn_pc = step_pc;
            cpu.trap_number = 9;
            cpu.exit = ExitReason::Trap;
            if (exception_hook_ != nullptr && exception_hook_(exception_ctx_)) {
                cpu.exit = ExitReason::None;
                cpu.stopped = 0;
            }
        }
    }
    open_ = caller_open;
    if (--run_depth_ == 0) {
        stop_ = false;
    }
    return cpu.exit;
}

ExitReason Jit::call_guest(u32 entry, u64 max_blocks, bool open, u16* returned_sr) {
    if (machine_ == nullptr) {
        return ExitReason::Unimplemented;  // not initialised
    }
    CpuState& cpu = machine_->cpu;
    const u32 caller_pc = cpu.pc;
    const u16 caller_sr = cpu.sr;
    const u32 caller_stopped = cpu.stopped;
    const u32 sp = cpu.a[7] - 4;
    if (!machine_->mem.write32(sp & address_mask_, kReturnStub)) {
        cpu.exit = (sp & 1) != 0 ? ExitReason::AddressError : ExitReason::BusError;
        cpu.trap_number = (sp & 1) != 0 ? 3 : 2;
        cpu.fault_addr = sp;
        return cpu.exit;
    }
    cpu.a[7] = sp;
    cpu.pc = entry;
    cpu.stopped = 0;
    const ExitReason why = run(max_blocks, open);
    if (why == ExitReason::Returned) {
        cpu.exit = ExitReason::None;
        cpu.pc = caller_pc;
        // The called code may run between two instructions of the caller,
        // as an input event's hook does: the flags are the caller's.
        if (returned_sr != nullptr) {
            *returned_sr = cpu.sr;
        }
        cpu.sr = caller_sr;
        cpu.stopped = caller_stopped;
    }
    return why;
}

}
