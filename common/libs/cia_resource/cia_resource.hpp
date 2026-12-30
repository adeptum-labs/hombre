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

#include "../../m68k/cpu.hpp"
#include "../../types.hpp"
#include "../exec/exec.hpp"
#include "cia_resource_lvo.hpp"

// ciaa.resource and ciab.resource written in C++: who owns each interrupt
// bit of the two 8520 CIAs, and the handlers that run when one asks. A
// program takes a timer, the keyboard's serial port or the FLAG input with
// AddICRVector, as games that take the machine over do with the keyboard
// and a timer for their music, and from then on its code runs whenever the
// chip's bit is set and enabled, while INTENA lets PORTS (CIA-A) or EXTER
// (CIA-B) through and the level's autovector is still the system's.
//
// As on AmigaOS the resource reads ICR, which clears it, and keeps what it
// read until the handler of each bit has run; SetICR shows and changes what
// is kept. The handlers run on exec's interrupt task, or in a task that
// holds Forbid, as under Disable, with A1 is_Data, A5 is_Code, A6 ExecBase
// and A0 the chip's base address.

namespace hombre {

class CiaResource {
public:
    static constexpr u32 kUnits = 2;
    static constexpr u32 kBits = 5;
    static constexpr u32 kCiaA = 0xBFE001;
    static constexpr u32 kCiaB = 0xBFD000;

    // How the resource reaches the chips. read and write take a register,
    // 0 to 15, of a unit's chip. due_us says, as AmigaHardware's
    // cia_line_due_us, when the unit's line next asks for an interrupt that
    // the system is to serve: ~0 while a program's own autovector takes it.
    struct Host {
        u8 (*read)(void* ctx, u32 unit, u32 reg) = nullptr;
        void (*write)(void* ctx, u32 unit, u32 reg, u8 value) = nullptr;
        u64 (*due_us)(void* ctx, u32 unit) = nullptr;
        void* ctx = nullptr;
    };

    // Makes the two resources, adds them to exec's resource list and makes
    // them exec's interrupt source. False if exec runs out of memory or
    // native ids.
    // helper: makes the resources themselves, no resource function
    bool init(m68k::Machine& m, Exec& exec, const Host& host);

    // helper: gives a unit's base, 0 for CIA-A and 1 for CIA-B
    u32 base(u32 unit) const { return unit < kUnits ? units_[unit].base : 0; }

    // Whether a program has a handler on CIA-A's serial port, which the
    // keyboard drives: its keys then go to the chip.
    // helper: tells the kernel where the keys go
    bool keyboard_taken() const { return units_[0].vectors[kSerialBit] != 0; }

    // The Interrupt that owns CIA-A's serial port while no program does, and
    // the byte its code sets each time a program's handler calls it.
    // helper: keyboard.device owns the bit until a program takes it
    void set_system_keys(u32 interrupt, u32 flag);

    // Whether the program that has the serial port hands the keys on.
    // helper: tells the kernel the keys are typed as well
    bool keyboard_passed_on() const;

    // A program that ended, or was ended, with a bit still its own gives it
    // up, disabled, so that no request reaches code freed with it.
    // helper: the kernel's cleanup after a program
    void give_back_of(u32 task);

    // Whether a program has a handler on any bit: a write to the chips may
    // then bring one due.
    // helper: tells the kernel when to wake exec's interrupt task
    bool has_handlers() const { return has_vectors(units_[0]) || has_vectors(units_[1]); }

    // The interrupt source exec waits for and serves.
    // helper: when a handler has work next, 0 for now
    u64 due_us();
    // helper: calls the handlers of the bits pending and enabled
    void serve();

private:
    friend struct CiaNatives;
    static constexpr u32 kVectors = cia_lvo::Last / 6;
    static constexpr u32 kSerialBit = 3;
    static constexpr u32 kIcr = 0xD;
    static constexpr u8 kSetClear = 0x80;
    static constexpr u8 kBitsMask = 0x1F;

    struct Unit {
        CiaResource* owner = nullptr;
        u32 index = 0;
        u32 base = 0;
        // The struct Interrupt of each ICR bit's owner, 0 for none.
        u32 vectors[kBits]{};
        // The task that added each vector.
        u32 owners[kBits]{};
        // The bits AbleICR enabled, as written to the chip's mask.
        u8 enabled = 0;
        // What ICR showed and no handler has taken yet.
        u8 pending = 0;
        NativeVector fns[kVectors]{};
    };

    bool has_vectors(const Unit& unit) const;
    // Takes what the chip's ICR holds into pending.
    void sample(Unit& unit);
    void write_mask(Unit& unit, u8 value);
    void drop(Unit& unit, u32 bit);
    void serve_unit(Unit& unit);
    bool is_keys_bit(const Unit& unit, u32 bit) const {
        return unit.index == 0 && bit == kSerialBit;
    }
    void put_system_keys_back();

    m68k::Machine* m_ = nullptr;
    Exec* exec_ = nullptr;
    Host host_{};
    Unit units_[kUnits]{};
    // The system's own owner of the serial port, which no program has taken.
    u32 system_keys_ = 0;
    u32 passed_flag_ = 0;
    bool system_keys_in_place_ = false;
    // The task that took the system's owner away, if it did.
    u32 system_keys_remover_ = 0;
};

}
