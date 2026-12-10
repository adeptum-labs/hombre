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

// The translator as a 68020, and what stays as it was on a 68000.

#include "jit020_rig.hpp"

#include <vector>

using namespace hombre;
using namespace hombre::m68k;

namespace {

void cpu_model_defaults_to_68000_and_switches() {
    CodePages020 pages(1 << 20);
    std::vector<u8> memory(kTestGuestBytes);
    Machine m{};
    m.mem = GuestMemory{memory.data(), kTestGuestBytes};
    CHECK(g_jit020.init(pages.region(), m));
    CHECK(g_jit020.cpu_model() == CpuModel::M68000);
    g_jit020.set_cpu_model(CpuModel::M68020);
    CHECK(g_jit020.cpu_model() == CpuModel::M68020);
    CHECK(g_jit020.init(pages.region(), m));
    CHECK(g_jit020.cpu_model() == CpuModel::M68000);
}

void odd_word_and_long_accesses_work_on_a_68020() {
    {
        Rig020 r;
        r.program(kCode, {0x2010});  // move.l (a0),d0
        r.cpu().a[0] = kData + 1;
        r.put8(kData + 1, 0x11);
        r.put8(kData + 2, 0x22);
        r.put8(kData + 3, 0x33);
        r.put8(kData + 4, 0x44);
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 0x11223344u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x3081});  // move.w d1,(a0)
        r.cpu().d[1] = 0xABCD;
        r.cpu().a[0] = kData + 3;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get8(kData + 3), 0xABu);
        CHECK_EQ(r.get8(kData + 4), 0xCDu);
    }
    {
        Rig020 r;
        r.program(kCode, {0x2101});  // move.l d1,-(a0)
        r.cpu().d[1] = 0x55667788;
        r.cpu().a[0] = kData + 9;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().a[0], kData + 5);
        CHECK_EQ(r.get32(kData + 5), 0x55667788u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x48D0, 0x0003});  // movem.l d0-d1,(a0)
        r.cpu().d[0] = 0x01020304;
        r.cpu().d[1] = 0x05060708;
        r.cpu().a[0] = kData + 1;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get32(kData + 1), 0x01020304u);
        CHECK_EQ(r.get32(kData + 5), 0x05060708u);
    }
}

void odd_accesses_still_fault_on_a_68000() {
    Rig020 r(CpuModel::M68000);
    r.program(kCode, {0x2010});  // move.l (a0),d0
    r.cpu().a[0] = kData + 1;
    CHECK_EQ(r.go(), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, kData + 1);
    CHECK_EQ(r.cpu().pc, kCode);
}

void odd_pc_still_faults_on_a_68020() {
    Rig020 r;
    r.program(kCode, {0x4ED0});  // jmp (a0)
    r.cpu().a[0] = 0x5001;
    CHECK_EQ(r.go(), ExitReason::AddressError);
    CHECK_EQ(r.cpu().fault_addr, 0x5001u);
}

void a_long_past_the_end_of_memory_is_a_bus_error() {
    Rig020 r;
    r.program(kCode, {0x2010});  // move.l (a0),d0
    r.cpu().a[0] = kTestGuestBytes - 3;
    CHECK_EQ(r.go(), ExitReason::BusError);
}

struct Access {
    u32 address;
    u32 bytes;
    u32 value;
};

// Hardware whose every byte reads as the low byte of its address.
struct RecordingHardware {
    std::vector<Access> reads;
    std::vector<Access> writes;

    static u32 read(void* ctx, u32 address, u32 bytes) {
        u32 value = 0;
        for (u32 i = 0; i < bytes; ++i) {
            value = (value << 8) | ((address + i) & 0xFF);
        }
        static_cast<RecordingHardware*>(ctx)->reads.push_back({address, bytes, value});
        return value;
    }

    static void write(void* ctx, u32 address, u32 bytes, u32 value) {
        static_cast<RecordingHardware*>(ctx)->writes.push_back({address, bytes, value});
    }

    HardwareHooks hooks() { return {&read, &write, this, 0xA00000, 0xA01000}; }
};

void check_accesses(const std::vector<Access>& got, std::initializer_list<Access> want) {
    CHECK_EQ(got.size(), want.size());
    usize i = 0;
    for (const Access& a : want) {
        if (i < got.size()) {
            CHECK_EQ(got[i].address, a.address);
            CHECK_EQ(got[i].bytes, a.bytes);
            CHECK_EQ(got[i].value, a.value);
        }
        ++i;
    }
}

void odd_hardware_accesses_split_into_bytes_and_words() {
    Rig020 r;
    RecordingHardware hw;
    CHECK(g_jit020.set_hardware(hw.hooks()));

    r.program(kCode, {0x3080});  // move.w d0,(a0)
    r.cpu().a[0] = 0xA00001;
    r.cpu().d[0] = 0xBEEF;
    CHECK_EQ(r.go(), ExitReason::Halt);
    check_accesses(hw.writes, {{0xA00001, 1, 0xBE}, {0xA00002, 1, 0xEF}});

    hw.writes.clear();
    r.program(kCode + 0x100, {0x2080});  // move.l d0,(a0)
    r.cpu().d[0] = 0x11223344;
    CHECK_EQ(r.go(kCode + 0x100), ExitReason::Halt);
    check_accesses(hw.writes,
                   {{0xA00001, 1, 0x11}, {0xA00002, 2, 0x2233}, {0xA00004, 1, 0x44}});

    r.program(kCode + 0x200, {0x2210});  // move.l (a0),d1
    r.cpu().a[0] = 0xA00003;
    CHECK_EQ(r.go(kCode + 0x200), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x03040506u);
    check_accesses(hw.reads,
                   {{0xA00003, 1, 0x03}, {0xA00004, 2, 0x0405}, {0xA00006, 1, 0x06}});

    hw.reads.clear();
    r.program(kCode + 0x300, {0x3410});  // move.w (a0),d2
    CHECK_EQ(r.go(kCode + 0x300), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[2], 0x0304u);
    check_accesses(hw.reads, {{0xA00003, 1, 0x03}, {0xA00004, 1, 0x04}});

    hw.reads.clear();
    r.cpu().a[0] = 0xA00002;
    CHECK_EQ(r.go(kCode + 0x200), ExitReason::Halt);
    check_accesses(hw.reads, {{0xA00002, 4, 0x02030405}});
}

Jit::CodeMarks g_marks;

void an_odd_store_over_translated_code_drops_its_block() {
    Rig020 r;
    CHECK(g_jit020.set_code_watch(&g_marks));
    // move.l d1,(a0); nop; moveq #1,d0
    r.program(kCode, {0x2081, 0x4E71, 0x7001});
    r.cpu().a[0] = kCode + 3;
    // The low byte of the nop, moveq #2,d0 and the first byte of the jump.
    r.cpu().d[1] = 0x7170024E;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
}

void exits_report_the_instruction_address() {
    for (CpuModel model : {CpuModel::M68000, CpuModel::M68020}) {
        {
            Rig020 r(model);
            r.program(kCode, {0x41BC, 0x0005});  // chk.w #5,d0
            r.cpu().d[0] = 0xFFFF;
            CHECK_EQ(r.go(), ExitReason::Chk);
            CHECK_EQ(r.cpu().trap_number, 6u);
            CHECK_EQ(r.cpu().pc, kCode + 4);
            CHECK_EQ(r.cpu().insn_pc, kCode);
        }
        {
            Rig020 r(model);
            r.program(kCode, {0x44FC, 0x0002, 0x4E76});  // move #2,ccr; trapv
            CHECK_EQ(r.go(), ExitReason::Trap);
            CHECK_EQ(r.cpu().trap_number, 7u);
            CHECK_EQ(r.cpu().pc, kCode + 6);
            CHECK_EQ(r.cpu().insn_pc, kCode + 4);
        }
        {
            Rig020 r(model);
            r.program(kCode, {0x82FC, 0x0000});  // divu.w #0,d1
            CHECK_EQ(r.go(), ExitReason::DivideByZero);
            CHECK_EQ(r.cpu().trap_number, 5u);
            CHECK_EQ(r.cpu().pc, kCode + 4);
            CHECK_EQ(r.cpu().insn_pc, kCode);
        }
    }
}

void sr_writes_keep_the_68020_bits() {
    const struct {
        CpuModel model;
        u16 moved;
        u16 ored;
    } cases[] = {{CpuModel::M68020, 0xF71F, 0x7000}, {CpuModel::M68000, 0xA71F, 0x2000}};
    for (const auto& c : cases) {
        {
            Rig020 r(c.model);
            r.program(kCode, {0x46FC, 0xF71F});  // move #$f71f,sr
            r.cpu().sr = 0x2000;
            CHECK_EQ(r.go(), ExitReason::Halt);
            CHECK_EQ(r.cpu().sr, c.moved);
        }
        {
            Rig020 r(c.model);
            r.program(kCode, {0x007C, 0x5000});  // ori #$5000,sr
            r.cpu().sr = 0x2000;
            CHECK_EQ(r.go(), ExitReason::Halt);
            CHECK_EQ(r.cpu().sr, c.ored);
        }
    }
}

void move_from_sr_stays_unprivileged() {
    Rig020 r;
    r.program(kCode, {0x40C0});  // move sr,d0
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0] & 0xFFFF, 0x0004u);
}

void full_format_operands_wait_for_their_translation() {
    Rig020 r;
    r.program(kCode, {0x2030, 0x0151});  // move.l with a full extension word
    CHECK_EQ(r.go(), ExitReason::Illegal);
    CHECK_EQ(r.cpu().trap_number, 4u);
    CHECK_EQ(r.cpu().pc, kCode);
}

}

int main() {
    cpu_model_defaults_to_68000_and_switches();
    odd_word_and_long_accesses_work_on_a_68020();
    odd_accesses_still_fault_on_a_68000();
    odd_pc_still_faults_on_a_68020();
    a_long_past_the_end_of_memory_is_a_bus_error();
    odd_hardware_accesses_split_into_bytes_and_words();
    an_odd_store_over_translated_code_drops_its_block();
    exits_report_the_instruction_address();
    sr_writes_keep_the_68020_bits();
    move_from_sr_stays_unprivileged();
    full_format_operands_wait_for_their_translation();
    return check::finish("test_m68k_jit020");
}
