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

#include "../address_map.hpp"
#include "../types.hpp"

namespace hombre::m68k {

// The processor a Jit translates for.
enum class CpuModel : u8 { M68000, M68020, M68040 };

// Whether the model has what the 68020 brought: its instructions, addressing
// modes, accesses to odd addresses, exception frames and vector base.
constexpr bool from_68020(CpuModel model) {
    return model != CpuModel::M68000;
}

// The control registers MOVEC reaches, caar on a 68020 and those from tc on
// a 68040. Their values are data: the caches they ask for are the host's,
// which stay coherent, and the translation tables are not walked, as every
// address is its own physical one.
struct ControlRegs {
    u32 sfc, dfc, cacr, vbr, caar, msp, isp;
    u32 tc, itt0, itt1, dtt0, dtt1, mmusr, urp, srp;
};

enum class ExitReason : u32 {
    None,
    Halt,
    Returned,
    Budget,
    Illegal,
    Trap,
    DivideByZero,
    Chk,
    BusError,
    AddressError,
    Privilege,
    Unimplemented,
    Break,
    Stopped,
    // A block ended at a STOP; Jit::run consumes it and never returns it.
    Waiting,
    // The program executed RESET; pc is at the next instruction.
    Reset
};

// The enumerator's name, for logs; "?" for a value outside the enum.
constexpr const char* exit_reason_name(ExitReason why) {
    switch (why) {
    case ExitReason::None: return "None";
    case ExitReason::Halt: return "Halt";
    case ExitReason::Returned: return "Returned";
    case ExitReason::Budget: return "Budget";
    case ExitReason::Illegal: return "Illegal";
    case ExitReason::Trap: return "Trap";
    case ExitReason::DivideByZero: return "DivideByZero";
    case ExitReason::Chk: return "Chk";
    case ExitReason::BusError: return "BusError";
    case ExitReason::AddressError: return "AddressError";
    case ExitReason::Privilege: return "Privilege";
    case ExitReason::Unimplemented: return "Unimplemented";
    case ExitReason::Break: return "Break";
    case ExitReason::Stopped: return "Stopped";
    case ExitReason::Waiting: return "Waiting";
    case ExitReason::Reset: return "Reset";
    }
    return "?";
}

// A floating-point data register as FMOVEM.X has it in memory: the sign and
// exponent in the high half of word[0], whose low half is 0, then the mantissa.
struct FpuRegister {
    u32 word[3];
};

// The floating-point unit of a 68040, for the task whose CpuState it is in.
// All zero is the null state, the unit after a reset and of a new task: used
// becomes nonzero, and the registers NaNs, with the first instruction that
// needs them.
//
// An exception that an instruction leaves behind is taken before the next
// one: pending is its vector, and command, source and destination are the
// instruction's command word and operands, which FSAVE puts in its frame.
struct FpuState {
    FpuRegister r[8];
    u32 fpcr;
    u32 fpsr;
    u32 fpiar;
    u32 used;
    u32 pending;
    u32 command;
    FpuRegister source;
    FpuRegister destination;
};

// SR is plain data: S (bit 13) only decides whether the privileged
// instructions run, and A7 is one register whatever S says. usp is the
// user stack pointer that MOVE USP reads and writes, kept apart from A7.
//
// With banked set, A7 is the stack pointer of the mode S gives, as on a
// 68000: what clears S keeps A7 in ssp and takes A7 from usp, and an
// exception taken in user mode keeps A7 in usp and stacks its frame from
// ssp. Exec banks a task's stacks at its first entry into supervisor mode,
// and a boot block's program from its start, as interrupts must not write
// below a user stack pointer the program may point at its data.
struct CpuState {
    u32 d[8];
    u32 a[8];
    u32 usp;
    u32 pc;
    u16 sr;  // the CCR is its low byte; X is bit 4
    ExitReason exit;
    u32 fault_addr;
    u32 trap_number;  // the 68000 vector of the exception the run ended at
    u32 ssp;          // the supervisor stack pointer in user mode, if banked
    u32 banked;
    // The instruction whose exception ended the run. pc is what the exception
    // stacks, which for some is the instruction after it; a 68020's frames
    // name both.
    u32 insn_pc;
    // Nonzero while the processor waits at a STOP; it travels with the
    // task's other state.
    u32 stopped;
    FpuState fpu;  // last, as only a 68040 has it
};

// Where an exception taken now stacks its frame: below A7, or with banked
// stacks in user mode below the supervisor stack pointer.
inline u32 exception_stack(const CpuState& cpu) {
    return cpu.banked != 0 && (cpu.sr & 0x2000) == 0 ? cpu.ssp : cpu.a[7];
}

// After a write to SR: with banked stacks, a write that cleared S makes A7
// the user stack pointer. Called only where S was set before.
inline void leave_supervisor_stack(CpuState& cpu) {
    if (cpu.banked != 0 && (cpu.sr & 0x2000) == 0) {
        cpu.ssp = cpu.a[7];
        cpu.a[7] = cpu.usp;
    }
}

// Big-endian, as the 68000 sees it; word and long accesses need an even address,
// as a 68000's do. Translated code for a 68020 does not come through here.
// Each is one host access, so another processor never sees part of a word, or
// of a long that stays within eight aligned bytes.
struct GuestMemory {
    using HostWord = u16 __attribute__((may_alias));
    // A long may start halfway between two multiples of four.
    using HostLong = u32 __attribute__((may_alias, aligned(2)));

    u8* base;
    u32 size;
    // Where RAM ends. A window of memory that is not RAM, such as an
    // adapter's video memory the guest may reach, follows it when size is
    // larger: [0, ram_size) is RAM and [ram_size, size) that window.
    u32 ram_size = size;

    bool read8(u32 addr, u32& out) const {
        if (!range_ok(addr, 1)) {
            return false;
        }
        out = __atomic_load_n(base + addr, __ATOMIC_RELAXED);
        return true;
    }

    bool read16(u32 addr, u32& out) const {
        if ((addr & 1) != 0 || !range_ok(addr, 2)) {
            return false;
        }
        out = __builtin_bswap16(__atomic_load_n(
            reinterpret_cast<const HostWord*>(base + addr), __ATOMIC_RELAXED));
        return true;
    }

    bool read32(u32 addr, u32& out) const {
        if ((addr & 1) != 0 || !range_ok(addr, 4)) {
            return false;
        }
        out = __builtin_bswap32(__atomic_load_n(
            reinterpret_cast<const HostLong*>(base + addr), __ATOMIC_RELAXED));
        return true;
    }

    bool write8(u32 addr, u32 v) {
        if (!range_ok(addr, 1)) {
            return false;
        }
        __atomic_store_n(base + addr, static_cast<u8>(v), __ATOMIC_RELAXED);
        return true;
    }

    bool write16(u32 addr, u32 v) {
        if ((addr & 1) != 0 || !range_ok(addr, 2)) {
            return false;
        }
        __atomic_store_n(reinterpret_cast<HostWord*>(base + addr),
                         __builtin_bswap16(static_cast<u16>(v)), __ATOMIC_RELAXED);
        return true;
    }

    bool write32(u32 addr, u32 v) {
        if ((addr & 1) != 0 || !range_ok(addr, 4)) {
            return false;
        }
        __atomic_store_n(reinterpret_cast<HostLong*>(base + addr), __builtin_bswap32(v),
                         __ATOMIC_RELAXED);
        return true;
    }

    bool range_ok(u32 addr, u32 bytes) const {
        return static_cast<u64>(addr) + bytes <= size;
    }
};

// Amiga programs see chip memory from address 0 and fast memory right
// above it, in one guest window. Fast memory is what the PC can spare, up
// to kGuestRamCeiling: every address a program can be given, the video
// window's included, stays below kGuestPointerLimit, as old programs
// compare pointers and sizes as signed numbers and exec marks list links
// and failures with bit 31.
// The chip memory is 64 MiB; the hardware's addresses lie inside it and are
// not memory, so the area it spans ends that much further up.
constexpr u32 kGuestPointerLimit = 0x80000000u;
constexpr u32 kVideoWindowRoom = 64u << 20;
constexpr u32 kGuestRamCeiling = kGuestPointerLimit - kVideoWindowRoom;
constexpr u32 kChipRamBytes = 64u << 20;
constexpr u32 kChipBytes = kChipRamBytes + (kHardwareEnd - kHardwareStart);
constexpr u32 kGuestBytes = kGuestRamCeiling;
constexpr u32 kFastBytes = kGuestBytes - kChipBytes;
static_assert(kGuestBytes % (2u << 20) == 0 && kChipBytes % (2u << 20) == 0);
static_assert(kFastBytes == 1914u << 20);

// Where the vectors and the Jit stubs above them end.
constexpr u32 kJitStubEnd = 0x408;

// Whether an access to address goes over the chip bus, where it waits for the DMA's slots:
// chip RAM, [0x408, kHardwareStart) and [kHardwareEnd, kChipBytes) (above the Jit stubs),
// and the custom chips' registers (0xDFF000-0xDFFFFF). Fast RAM, the CIAs (E clock, not
// the chip bus), the ROM and the rest of the hardware range are not. Memory mapped at
// 0xC00000 as an A500's would be on the chip bus; Hombre maps none there.
constexpr bool on_chip_bus(u32 address) {
    const bool chip_ram = address >= kJitStubEnd && address < kChipBytes &&
                          (address < kHardwareStart || address >= kHardwareEnd);
    const bool custom_registers = address >= kCustomStart && address < kCustomEnd;
    return chip_ram || custom_registers;
}

}
