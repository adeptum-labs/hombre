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

#include "libs/cia_resource/cia_resource.hpp"
#include "libs/exec/exec_lvo.hpp"

#include "exec_rig.hpp"

using namespace exec_rig;

namespace {

constexpr u32 kIcr = 0xD;
constexpr u32 kInterrupt = kData + 0x100;
constexpr u32 kOther = kData + 0x140;
constexpr u32 kCount = kData + 0x200;  // is_Data: the count, then A0 seen
constexpr u32 kHandler = kSub;
constexpr u32 kLoop = kSub + 0x100;
constexpr u32 kAdd = cia_lvo::AddICRVector;
constexpr u32 kRem = cia_lvo::RemICRVector;
constexpr u32 kAble = cia_lvo::AbleICR;
constexpr u32 kSet = cia_lvo::SetICR;

// Two CIAs as far as the resource sees them: what ICR holds, which a read
// clears, the mask writes, and when each line asks.
struct FakeChips {
    u8 icr[CiaResource::kUnits]{};
    u8 last_mask_write[CiaResource::kUnits]{};
    u32 mask_writes = 0;
    u64 due[CiaResource::kUnits] = {~0ull, ~0ull};
};

FakeChips g_chips;

u8 read_chip(void*, u32 unit, u32 reg) {
    if (reg != kIcr) {
        return 0;
    }
    const u8 value = g_chips.icr[unit];
    g_chips.icr[unit] = 0;
    g_chips.due[unit] = ~0ull;
    return value;
}

void write_chip(void*, u32 unit, u32 reg, u8 value) {
    if (reg == kIcr) {
        g_chips.last_mask_write[unit] = value;
        ++g_chips.mask_writes;
    }
}

u64 chip_due(void*, u32 unit) {
    return g_chips.due[unit];
}

CiaResource g_cia;

// The rig with both resources made, and a handler that counts its calls in
// the long at is_Data and keeps A0 in the long after it.
struct CiaRig {
    Rig r;

    CiaRig() {
        g_chips = FakeChips{};
        CHECK(g_cia.init(r.m, g_exec,
                         CiaResource::Host{&read_chip, &write_chip, &chip_due, nullptr}));
        // ADDQ.L #1,(A1) ; MOVE.L A0,4(A1) ; RTS
        r.code(kHandler, {0x5291, 0x2348, 0x0004, 0x4E75});
        // BRA.S *
        r.code(kLoop, {0x60FE});
        make_interrupt(kInterrupt, kHandler);
        make_interrupt(kOther, kHandler);
        r.put32(kCount, 0);
        r.put32(kCount + 4, 0);
    }

    void make_interrupt(u32 at, u32 code) {
        r.put8(at + LN_TYPE, NT_INTERRUPT);
        r.put32(at + 14, kCount);
        r.put32(at + 18, code);
    }

    // Calls a function of unit's resource with D0 and A1; gives D0.
    u32 call(u32 unit, u32 lvo, u32 d0, u32 a1 = 0) {
        r.cpu().d[0] = d0;
        r.cpu().a[1] = a1;
        CHECK_EQ(r.call(g_cia.base(unit), lvo), ExitReason::Halt);
        return r.cpu().d[0];
    }

    u32 count() const { return r.get32(kCount); }
};

// Both resources are on exec's list under their AmigaOS names, where a
// program that takes the keyboard and a timer for itself finds them.
void both_resources_are_on_the_list() {
    CiaRig c;
    c.r.str(kData, "ciaa.resource");
    c.r.cpu().a[1] = kData;
    CHECK_EQ(c.r.exec(exec_lvo::OpenResource), ExitReason::Halt);
    CHECK_EQ(c.r.cpu().d[0], g_cia.base(0));
    c.r.str(kData, "ciab.resource");
    c.r.cpu().a[1] = kData;
    CHECK_EQ(c.r.exec(exec_lvo::OpenResource), ExitReason::Halt);
    CHECK_EQ(c.r.cpu().d[0], g_cia.base(1));
    CHECK(g_cia.base(0) != 0);
    CHECK(g_cia.base(1) != g_cia.base(0));
}

// AddICRVector takes a free bit and enables it in the chip's mask; a bit
// that is taken gives its owner back, which a program may then remove, as
// games do with the keyboard's handler before they add their own.
void a_bit_has_one_owner() {
    CiaRig c;
    CHECK(!g_cia.keyboard_taken());
    CHECK_EQ(c.call(0, kAdd, 3, kInterrupt), 0u);
    CHECK_EQ(g_chips.last_mask_write[0], 0x88u);
    CHECK(g_cia.keyboard_taken());
    CHECK_EQ(c.call(0, kAdd, 3, kOther), kInterrupt);
    // Only the owner gives it up.
    c.call(0, kRem, 3, kOther);
    CHECK(g_cia.keyboard_taken());
    c.call(0, kRem, 3, kInterrupt);
    CHECK(!g_cia.keyboard_taken());
    CHECK_EQ(g_chips.last_mask_write[0], 0x08u);
    CHECK_EQ(c.call(0, kAdd, 3, kOther), 0u);
    // CIA-B's bits are its own.
    CHECK_EQ(c.call(1, kAdd, 3, kInterrupt), 0u);
    // There is no bit 5.
    CHECK_EQ(c.call(0, kAdd, 5, kInterrupt), kInterrupt);
}

// A request the chip shows on a line the system serves runs the owner's
// handler once, with A1 its is_Data and A0 the chip, and is then taken.
void a_request_runs_its_handler() {
    CiaRig c;
    CHECK_EQ(c.call(0, kAdd, 0, kInterrupt), 0u);
    CHECK_EQ(g_cia.due_us(), ~0ull);
    g_chips.icr[0] = 0x81;
    g_chips.due[0] = 0;
    CHECK_EQ(g_cia.due_us(), 0ull);
    g_cia.serve();
    CHECK_EQ(c.count(), 1u);
    CHECK_EQ(c.r.get32(kCount + 4), CiaResource::kCiaA);
    CHECK_EQ(g_cia.due_us(), ~0ull);
    g_cia.serve();
    CHECK_EQ(c.count(), 1u);
    // CIA-B's handler gets CIA-B's base.
    CHECK_EQ(c.call(1, kAdd, 1, kOther), 0u);
    g_chips.icr[1] = 0x82;
    g_chips.due[1] = 0;
    g_cia.serve();
    CHECK_EQ(c.count(), 2u);
    CHECK_EQ(c.r.get32(kCount + 4), CiaResource::kCiaB);
}

// A disabled bit's request waits, shown by SetICR(0), until AbleICR
// enables it again; SetICR with bit 7 causes one, and without clears it.
void able_and_set_follow_the_autodocs() {
    CiaRig c;
    CHECK_EQ(c.call(0, kAdd, 1, kInterrupt), 0u);
    CHECK_EQ(c.call(0, kAble, 0x02), 0x02u);
    CHECK_EQ(g_chips.last_mask_write[0], 0x02u);
    CHECK_EQ(c.call(0, kAble, 0), 0u);
    g_chips.icr[0] = 0x02;
    g_chips.due[0] = 0;
    g_cia.serve();
    CHECK_EQ(c.count(), 0u);
    CHECK_EQ(c.call(0, kSet, 0), 0x02u);
    CHECK_EQ(c.call(0, kAble, 0x82), 0u);
    CHECK_EQ(g_cia.due_us(), 0ull);
    g_cia.serve();
    CHECK_EQ(c.count(), 1u);
    // Caused by software.
    CHECK_EQ(c.call(0, kSet, 0x82), 0u);
    g_cia.serve();
    CHECK_EQ(c.count(), 2u);
    // Caused and cleared before it ran.
    c.call(0, kSet, 0x82);
    CHECK_EQ(c.call(0, kSet, 0x02), 0x02u);
    g_cia.serve();
    CHECK_EQ(c.count(), 2u);
}

// While a program's own autovector takes the level, the host says the line
// is not the system's: the resource leaves ICR to that program.
void a_programs_own_autovector_keeps_the_requests() {
    CiaRig c;
    CHECK_EQ(c.call(0, kAdd, 0, kInterrupt), 0u);
    g_chips.icr[0] = 0x81;
    g_chips.due[0] = ~0ull;
    g_cia.serve();
    CHECK_EQ(c.count(), 0u);
    CHECK_EQ(g_chips.icr[0], 0x81u);
}

// A handler that never returns is taken off its bit, which is then free
// and disabled, and the log says so: the next request runs nothing.
void a_handler_that_never_returns_is_taken_off() {
    CiaRig c;
    c.make_interrupt(kOther, kLoop);
    CHECK_EQ(c.call(0, kAdd, 2, kOther), 0u);
    g_chips.icr[0] = 0x84;
    g_chips.due[0] = 0;
    g_cia.serve();
    CHECK(logged_containing("cia: took the handler of ciaa.resource bit 2 off"));
    CHECK_EQ(g_chips.last_mask_write[0], 0x04u);
    CHECK_EQ(c.call(0, kAdd, 2, kInterrupt), 0u);
}


// A program that ends with the keyboard's bit still its own gives it up,
// so that the shell's keys are the shell's again.
void an_ended_programs_bits_are_given_back() {
    CiaRig c;
    constexpr u32 kProgram = kData + 0x300;
    g_exec.set_this_task(kProgram);
    CHECK_EQ(c.call(0, kAdd, 3, kInterrupt), 0u);
    g_exec.set_this_task(0);
    CHECK(g_cia.keyboard_taken());
    g_cia.give_back_of(kProgram + 4);
    CHECK(g_cia.keyboard_taken());
    g_cia.give_back_of(kProgram);
    CHECK(!g_cia.keyboard_taken());
    CHECK_EQ(g_chips.last_mask_write[0], 0x08u);
    CHECK(logged("cia: ciaa.resource bit 3 given back for an ended program"));
}

// ciaa.resource names keyboard.device as the owner of the serial bit while
// no program does, and hands it to a program that asks, which then says by
// its handler's byte that it types the keys for the system as well.
void the_system_owns_the_keyboards_bit_until_it_is_removed() {
    constexpr u32 kSystem = kData + 0x400, kFlag = kData + 0x440;
    constexpr u32 kProgram = kData + 0x300;
    {
        CiaRig c;
        c.make_interrupt(kSystem, kHandler);
        g_cia.set_system_keys(kSystem, kFlag);
        const u32 writes = g_chips.mask_writes;
        CHECK(!g_cia.keyboard_taken());
        CHECK_EQ(c.call(0, kAdd, 3, kInterrupt), kSystem);
        CHECK(!g_cia.keyboard_taken());
        CHECK_EQ(g_chips.mask_writes, writes);
        c.call(0, kRem, 3, kSystem);
        CHECK_EQ(c.call(0, kAdd, 3, kInterrupt), 0u);
        CHECK(g_cia.keyboard_taken());
        CHECK(!g_cia.keyboard_passed_on());
        c.r.put8(kFlag, 0xFF);
        CHECK(g_cia.keyboard_passed_on());
        c.call(0, kRem, 3, kInterrupt);
        CHECK_EQ(c.call(0, kAdd, 3, kSystem), 0u);
        CHECK(!g_cia.keyboard_taken());
        CHECK(!g_cia.keyboard_passed_on());
        CHECK_EQ(c.call(0, kAdd, 3, kOther), kSystem);
    }
    {
        // A program that ended gives the bit back to the system.
        CiaRig c;
        c.make_interrupt(kSystem, kHandler);
        g_cia.set_system_keys(kSystem, kFlag);
        c.call(0, kRem, 3, kSystem);
        g_exec.set_this_task(kProgram);
        CHECK_EQ(c.call(0, kAdd, 3, kInterrupt), 0u);
        g_exec.set_this_task(0);
        g_cia.give_back_of(kProgram);
        CHECK(!g_cia.keyboard_taken());
        CHECK_EQ(c.call(0, kAdd, 3, kOther), kSystem);
    }
    {
        // One that only removed the system's leaves it to come back too.
        CiaRig c;
        c.make_interrupt(kSystem, kHandler);
        g_cia.set_system_keys(kSystem, kFlag);
        g_exec.set_this_task(kProgram);
        c.call(0, kRem, 3, kSystem);
        g_exec.set_this_task(0);
        g_cia.give_back_of(kProgram);
        CHECK(!g_cia.keyboard_taken());
        CHECK_EQ(c.call(0, kAdd, 3, kOther), kSystem);
    }
    {
        // Taking the bit clears the byte a program's handler sets.
        CiaRig c;
        c.make_interrupt(kSystem, kHandler);
        g_cia.set_system_keys(kSystem, kFlag);
        c.call(0, kRem, 3, kSystem);
        c.r.put8(kFlag, 0xFF);
        CHECK_EQ(c.call(0, kAdd, 3, kInterrupt), 0u);
        CHECK(!g_cia.keyboard_passed_on());
    }
    {
        // CIA-B's serial bit is free as before.
        CiaRig c;
        c.make_interrupt(kSystem, kHandler);
        g_cia.set_system_keys(kSystem, kFlag);
        CHECK_EQ(c.call(1, kAdd, 3, kInterrupt), 0u);
        CHECK(!g_cia.keyboard_taken());
        CHECK_EQ(c.call(0, kAdd, 3, kOther), kSystem);
    }
}

}

int main() {
    both_resources_are_on_the_list();
    a_bit_has_one_owner();
    a_request_runs_its_handler();
    able_and_set_follow_the_autodocs();
    a_programs_own_autovector_keeps_the_requests();
    a_handler_that_never_returns_is_taken_off();
    an_ended_programs_bits_are_given_back();
    the_system_owns_the_keyboards_bit_until_it_is_removed();
    return check::finish("test_cia_resource");
}
