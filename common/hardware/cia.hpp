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

#include "../types.hpp"

#include "chip_lock.hpp"
#include "relaxed.hpp"

// One 8520 as the board wires it: the 24-bit time of day counter, the two
// timers, the port A data register and the interrupt mask behave, and every
// other register reads back what was written to it. The time of day counter
// counts the pulses on its time of day input, which the board passes as the
// total since boot, and the input mask says which port A bits are inputs at
// the levels given. The timers count E clocks, worked out from the count
// when they are read rather than ticked. The FLAG input takes pulses that
// come at a steady rate, as CIA-B's does from the disk's index, worked out
// the same way.
//
// Reads and writes come from any processor and hold a lock of the chip's
// own while they work the timers out. Each leaves behind the E clock count
// from which the chip requests an interrupt, which an interrupt handler
// reads without the lock.
//
// TODO: timer B's counter and timer A inputs.

namespace hombre {

class Cia {
public:
    static constexpr u32 kRegisterMask = 0xF;

    static constexpr u32 PRA = 0x0;
    static constexpr u32 PRB = 0x1;
    static constexpr u32 DDRB = 0x3;
    static constexpr u32 TALO = 0x4;
    static constexpr u32 TAHI = 0x5;
    static constexpr u32 TBLO = 0x6;
    static constexpr u32 TBHI = 0x7;
    static constexpr u32 TODLO = 0x8;
    static constexpr u32 TODMID = 0x9;
    static constexpr u32 TODHI = 0xA;
    static constexpr u32 SDR = 0xC;
    static constexpr u32 ICR = 0xD;
    static constexpr u32 CRA = 0xE;
    static constexpr u32 CRB = 0xF;

    static constexpr u8 kCrbAlarm = 0x80;
    static constexpr u8 kSetClear = 0x80;
    static constexpr u8 kIcrIr = 0x80;
    static constexpr u8 kIcrMask = 0x1F;
    static constexpr u8 kIcrTimerA = 0x01;
    static constexpr u8 kIcrTimerB = 0x02;
    static constexpr u8 kIcrAlarm = 0x04;
    static constexpr u8 kIcrSerial = 0x08;
    static constexpr u8 kIcrFlag = 0x10;
    static constexpr u8 kCrStart = 0x01;
    static constexpr u8 kCrRunMode = 0x08;
    static constexpr u8 kCrLoad = 0x10;
    static constexpr u8 kCrSpMode = 0x40;
    static constexpr u64 kNever = ~u64{0};

    void reset(u8 input_mask, u8 input_levels);
    // The time of day input's pulses and the E clock count at one moment.
    u8 read(u32 reg, u64 pulses, u64 eclocks = 0);
    void write(u32 reg, u8 value, u64 pulses, u64 eclocks = 0);
    // Whether an enabled source is pending at eclocks, without clearing it
    // and without the lock, as an interrupt asks.
    bool requesting(u64 eclocks) const { return request_due_.load() <= eclocks; }
    // The E clock count from which an enabled source is pending, as the last
    // access left it; kNever when none can be without another access.
    u64 request_due() const { return request_due_.load(); }
    // Drives the port A inputs of bits high or low. True when a level
    // changed.
    bool set_input(u8 bits, bool high);
    // Drives the inputs of mask to levels, one bit at a time so that another
    // source's bits are not lost.
    void set_inputs(u8 levels, u8 mask);
    // A byte the serial port has received. It waits in SDR until the guest
    // changes CRA bit 6 after reading it, which lets the next one in.
    void serial_input(u8 value);
    // The ICR value a read would give at eclocks, without clearing it.
    u8 peek_icr(u64 eclocks);
    // The E clock count at which a running timer next underflows, whatever
    // the interrupt mask; kNever when it does not run.
    u64 underflow_due(u8 flag);
    // Pulses on the FLAG input from now on: the first at E clock count
    // first and one every period after it; first kNever for none. Pulses
    // due before eclocks count under the pulses as they were.
    void set_flag_pulses(u64 eclocks, u64 first, u64 period);
    // The E clock count of the next FLAG pulse, whatever the interrupt
    // mask; kNever when none comes.
    u64 flag_due() { return flag_next_.load(); }
    // The sources whose pending bits set ICR's request bit.
    u8 icr_mask() { return interrupt_mask_.load(); }

private:
    struct Timer {
        Relaxed<u16> latch;
        Relaxed<u16> count;
        Relaxed<u64> since;
        Relaxed<u8> running;
    };

    u8 read_held(u32 reg, u64 pulses, u64 eclocks);
    void write_held(u32 reg, u8 value, u64 pulses, u64 eclocks);
    static u32 rate_count(u64 pulses);
    u32 live_tod(u64 pulses);
    u8 read_pra();
    u8 read_serial();
    u8 read_tod(u32 reg, u64 pulses);
    u8 read_timer(u32 reg);
    u8 read_control(u32 reg);
    u8 read_icr();
    void load_serial();
    void write_tod(u32 reg, u8 value, u64 pulses);
    void write_timer(u32 reg, u8 value, u64 eclocks);
    void write_control(u32 reg, u8 value, u64 eclocks);
    void write_icr(u8 value);
    void advance(Timer& timer, u64 eclocks, bool one_shot, u8 flag);
    void advance_timers(u64 eclocks);
    void advance_flag(u64 eclocks);
    u64 due_of(Timer& timer, u8 flag);
    void publish_request_due();

    static constexpr u32 kSerialCapacity = 64;

    Timer timer_a_;
    Timer timer_b_;
    Relaxed<u8> pending_;
    Relaxed<u64> flag_next_;
    Relaxed<u64> flag_period_;
    Relaxed<u8> input_mask_;
    Relaxed<u8> input_levels_;
    Relaxed<u8> shadow_[16];
    Relaxed<u8> sdr_;
    Relaxed<u8> serial_full_;
    Relaxed<u8> serial_unread_;
    Relaxed<u8> serial_used_;
    u8 serial_[kSerialCapacity];
    u8 serial_head_;
    u8 serial_count_;
    Relaxed<u32> tod_offset_;
    Relaxed<u8> tod_stopped_;
    Relaxed<u32> tod_stopped_value_;
    Relaxed<u8> tod_latched_;
    Relaxed<u32> tod_latched_value_;
    Relaxed<u8> alarm_[3];
    Relaxed<u8> interrupt_mask_;
    mutable Relaxed<u64> request_due_;
    ChipLock busy_;
};

// The processor's accesses to the CIAs, which wait for the E clock: the
// chips take one a cycle of it at most, so a run of them takes as long as
// it does on an Amiga, however fast the processor is. A loop that gives up
// after so many reads of a port then waits as long as it does there.
// Counts in any clock's ticks, cycle of them an E clock cycle.
class CiaAccessPace {
public:
    // When an access asked for at now happens, at least a cycle after the
    // one before it.
    u64 access_at(u64 now, u64 cycle) {
        const u64 previous = last_.load();
        const u64 earliest = previous + cycle;
        const u64 at = previous != 0 && earliest > now ? earliest : now;
        last_.store(at);
        return at;
    }

private:
    Relaxed<u64> last_{};
};

}
