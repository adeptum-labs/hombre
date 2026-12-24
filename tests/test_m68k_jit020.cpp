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
#include "m68k/frame.hpp"

#include <vector>

using namespace hombre;
using namespace hombre::m68k;

namespace {

void cpu_model_defaults_to_68000_and_switches() {
    guest_rig::CodePages pages(1 << 20);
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

// A 68020 fetches the next opcode after a store, so a store to it runs the
// new word.
void a_store_to_the_next_opcode_runs_the_new_word() {
    Rig020 r;
    CHECK(g_jit020.set_code_watch(&g_marks));
    // move.w d0,(a0) ; moveq #1,d1
    r.program(kCode, {0x3080, 0x7201});
    r.cpu().a[0] = kCode + 2;
    r.cpu().d[0] = 0x7202;  // moveq #2,d1
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 2u);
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

constexpr u32 kTraceCounter = 0x5000;
constexpr u32 kTraceLastPc = 0x5004;
constexpr u32 kTraceFormat = 0x5010;
constexpr u32 kTraceInsn = 0x5014;

struct TraceLog020 {
    Rig020* r = nullptr;
    std::vector<u32> vectors;
    std::vector<u32> pcs;
    std::vector<u16> srs;
    std::vector<u32> insns;

    static bool deliver(void* ctx) {
        TraceLog020& log = *static_cast<TraceLog020*>(ctx);
        CpuState& cpu = log.r->cpu();
        const u32 handler = log.r->get32(cpu.trap_number * 4);
        if (handler == 0) {
            return false;
        }
        log.vectors.push_back(cpu.trap_number);
        log.pcs.push_back(cpu.pc);
        log.srs.push_back(cpu.sr);
        log.insns.push_back(cpu.insn_pc);
        const ExceptionFrame frame = exception_frame(CpuModel::M68020, cpu.sr, cpu.pc,
                                                     cpu.trap_number, cpu.insn_pc);
        const u32 sp = cpu.a[7] - frame.bytes;
        for (u32 i = 0; i < frame.bytes; ++i) {
            log.r->put8(sp + i, frame.data[i]);
        }
        cpu.a[7] = sp;
        cpu.sr = static_cast<u16>((cpu.sr | 0x2000) & ~0xC000u);
        cpu.pc = handler;
        return true;
    }
};

// ADDQ.L #1,(kTraceCounter).L ; MOVE.L 2(A7),(kTraceLastPc).L ;
// MOVE.W 6(A7),(kTraceFormat).L ; MOVE.L 8(A7),(kTraceInsn).L ; RTE
const std::initializer_list<u16> kTraceHandler020 = {
    0x52B9, 0x0000, kTraceCounter,
    0x23EF, 0x0002, 0x0000, kTraceLastPc,
    0x33EF, 0x0006, 0x0000, kTraceFormat,
    0x23EF, 0x0008, 0x0000, kTraceInsn,
    0x4E73};

void trace_with_t1_uses_a_format_2_frame() {
    Rig020 r;
    TraceLog020 log;
    log.r = &r;
    const u32 handler = 0x20000;
    r.code(handler, kTraceHandler020);
    r.put32(9 * 4, handler);
    g_jit020.set_exception_hook(TraceLog020::deliver, &log);
    const u32 at = kCode;
    // ORI.W #$8000,SR ; NOP ; NOP ; MOVEQ #3,D0 ; JMP $400.W
    r.program(at, {0x007C, 0x8000, 0x4E71, 0x4E71, 0x7003});
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 3u);
    CHECK_EQ(r.get32(kTraceCounter), 4u);
    CHECK_EQ(r.get32(kTraceLastPc), kHaltStub);
    CHECK_EQ(r.get16(kTraceFormat), 0x2024u);
    CHECK_EQ(r.get32(kTraceInsn), at + 10);
    const u32 want[] = {at + 6, at + 8, at + 10, kHaltStub};
    const u32 insns[] = {at + 4, at + 6, at + 8, at + 10};
    CHECK_EQ(log.vectors.size(), 4u);
    for (usize i = 0; i < 4; ++i) {
        CHECK_EQ(log.vectors[i], 9u);
        CHECK_EQ(log.pcs[i], want[i]);
        CHECK_EQ(log.insns[i], insns[i]);
        CHECK((log.srs[i] & 0x8000u) != 0u);
    }
    g_jit020.set_exception_hook(nullptr, nullptr);
}

void t0_traces_only_a_change_of_flow() {
    Rig020 r;
    TraceLog020 log;
    log.r = &r;
    const u32 handler = 0x20000;
    r.code(handler, kTraceHandler020);
    r.put32(9 * 4, handler);
    g_jit020.set_exception_hook(TraceLog020::deliver, &log);
    const u32 at = kCode;
    // ORI.W #$4000,SR ; MOVEQ #1,D0 ; BRA.W $400.W (kHaltStub)
    r.program(at, {0x007C, 0x4000, 0x7001, 0x6000, 0xF3F8});
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    CHECK_EQ(log.vectors.size(), 1u);
    CHECK_EQ(log.vectors[0], 9u);
    CHECK_EQ(log.pcs[0], kHaltStub);
    CHECK_EQ(log.insns[0], at + 6);
    CHECK((log.srs[0] & 0x4000u) != 0u);
    CHECK_EQ(log.srs[0] & 0x8000u, 0u);
    CHECK_EQ(r.get32(kTraceCounter), 1u);
    CHECK_EQ(r.get16(kTraceFormat), 0x2024u);
    CHECK_EQ(r.get32(kTraceInsn), at + 6);
    g_jit020.set_exception_hook(nullptr, nullptr);
}

void sr_writes_keep_the_68020_bits() {
    const struct {
        CpuModel model;
        u16 moved;
        u16 ored;
        ExitReason moved_exit;
        ExitReason ored_exit;
    } cases[] = {{CpuModel::M68020, 0xF71F, 0x7000, ExitReason::Trap, ExitReason::Trap},
                 {CpuModel::M68000, 0xA71F, 0x2000, ExitReason::Trap, ExitReason::Halt}};
    for (const auto& c : cases) {
        {
            Rig020 r(c.model);
            r.program(kCode, {0x46FC, 0xF71F});  // move #$f71f,sr
            r.cpu().sr = 0x2000;
            CHECK_EQ(r.go(), c.moved_exit);
            CHECK_EQ(r.cpu().sr, c.moved);
        }
        {
            Rig020 r(c.model);
            r.program(kCode, {0x007C, 0x5000});  // ori #$5000,sr
            r.cpu().sr = 0x2000;
            CHECK_EQ(r.go(), c.ored_exit);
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

struct StopTake {
    Rig020* r = nullptr;
    u32 after = 0;
    u32 handler = 0;
    u32 level = 0;
    u32 entered = 0;
};

void stop_take_handler(void* ctx) {
    StopTake& t = *static_cast<StopTake*>(ctx);
    CpuState& cpu = t.r->cpu();
    if (t.entered != 0 || cpu.stopped == 0 || cpu.pc != t.after ||
        t.level <= ((cpu.sr >> 8) & 7u)) {
        return;
    }
    t.entered = 1;
    cpu.sr = static_cast<u16>(0x2000u | (t.level << 8) | (cpu.sr & 0xFF));
    cpu.pc = t.handler;
}

// STOP waits for an interrupt above the mask it loaded, on a 68020 too.
void stop_waits_for_an_interrupt_above_its_mask() {
    const u32 handler = 0x1800;
    // STOP #$2700 leaves the mask at 7, which holds a level 4 interrupt.
    {
        Rig020 r;
        r.program(kCode, {0x4E72, 0x2700, 0x7209});
        r.program(handler, {0x7405});  // MOVEQ #5,D2 ; JMP $400.w
        r.cpu().sr = 0x2700;
        StopTake take{&r, kCode + 4, handler, 4, 0};
        g_jit020.set_interrupt_hook(stop_take_handler, &take);
        CHECK_EQ(r.go(kCode, 8), ExitReason::Budget);
        CHECK_EQ(r.cpu().stopped, 1u);
        CHECK_EQ(r.cpu().pc, kCode + 4);
        CHECK_EQ(r.cpu().sr, 0x2700u);
        g_jit020.raise_interrupt(0);
        CHECK_EQ(r.go(r.cpu().pc, 8), ExitReason::Budget);
        CHECK_EQ(take.entered, 0u);
        CHECK_EQ(r.cpu().d[1], 0u);
        CHECK_EQ(r.cpu().stopped, 1u);
        g_jit020.set_interrupt_hook(nullptr, nullptr);
    }
    // STOP #$2000 leaves the mask at 0: the level 4 interrupt is taken.
    {
        Rig020 r;
        r.program(kCode, {0x4E72, 0x2000, 0x7209});
        r.program(handler, {0x7405});  // MOVEQ #5,D2 ; JMP $400.w
        r.cpu().sr = 0x2700;
        StopTake take{&r, kCode + 4, handler, 4, 0};
        g_jit020.set_interrupt_hook(stop_take_handler, &take);
        CHECK_EQ(r.go(kCode, 8), ExitReason::Budget);
        CHECK_EQ(r.cpu().stopped, 1u);
        CHECK_EQ(r.cpu().pc, kCode + 4);
        CHECK_EQ(r.cpu().sr, 0x2000u);
        g_jit020.raise_interrupt(0);
        CHECK_EQ(r.go(r.cpu().pc, 1000), ExitReason::Halt);
        CHECK_EQ(take.entered, 1u);
        CHECK_EQ(r.cpu().d[2], 5u);
        CHECK_EQ(r.cpu().d[1], 0u);
        CHECK_EQ(r.cpu().stopped, 0u);
        g_jit020.set_interrupt_hook(nullptr, nullptr);
    }
}

void scaled_brief_index() {
    {
        Rig020 r;
        r.program(kCode, {0x2030, 0x1C08});  // move.l (8,a0,d1.l*4),d0
        r.cpu().a[0] = kData;
        r.cpu().d[1] = 3;
        r.put32(kData + 0x14, 0xCAFEBABE);
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 0xCAFEBABEu);
    }
    {
        Rig020 r(CpuModel::M68000);
        r.program(kCode, {0x2030, 0x1C08});
        r.cpu().a[0] = kData;
        r.cpu().d[1] = 3;
        CHECK_EQ(r.go(), ExitReason::AddressError);
        CHECK_EQ(r.cpu().fault_addr, kData + 0x0B);
    }
}

void word_index_scales_its_sign() {
    Rig020 r;
    r.program(kCode, {0x2030, 0x1200});  // move.l (a0,d1.w*2),d0
    r.cpu().a[0] = kData;
    r.cpu().d[1] = 0x0000FFFE;
    r.put32(kData - 4, 0x01020304);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x01020304u);
}

void full_format_base_displacement() {
    Rig020 r;
    // move.l (0x12345678,a0,d1.l*8),d0
    r.program(kCode, {0x2030, 0x1F30, 0x1234, 0x5678});
    r.cpu().a[0] = 0xEDCBE988;
    r.cpu().d[1] = 2;
    r.put32(kData + 0x10, 0x0A0B0C0D);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x0A0B0C0Du);
}

void memory_indirect_postindexed() {
    Rig020 r;
    // move.l ([0x10,a0],d1.l*4,0x20),d0
    r.program(kCode, {0x2030, 0x1D26, 0x0010, 0x0020});
    r.cpu().a[0] = kData;
    r.cpu().d[1] = 3;
    r.put32(kData + 0x10, 0x5000);
    r.put32(0x502C, 0x11223344);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x11223344u);
}

void memory_indirect_preindexed() {
    Rig020 r;
    // move.l ([0x10,a0,d1.l*4],0x20),d0
    r.program(kCode, {0x2030, 0x1D22, 0x0010, 0x0020});
    r.cpu().a[0] = kData;
    r.cpu().d[1] = 3;
    r.put32(kData + 0x1C, 0x6000);
    r.put32(0x6020, 0x55667788);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x55667788u);
}

void memory_indirect_without_index() {
    Rig020 r;
    r.program(kCode, {0x2030, 0x0151});  // move.l ([a0]),d0
    r.cpu().a[0] = kData;
    r.put32(kData, 0x7000);
    r.put32(0x7000, 0x99AABBCC);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x99AABBCCu);
}

void long_base_and_outer_displacements() {
    Rig020 r;
    // move.l ([0x12345678,a0],0x7654321),d0
    r.program(kCode, {0x2030, 0x0173, 0x1234, 0x5678, 0x0765, 0x4321});
    r.cpu().a[0] = 0xEDCBE988;
    r.put32(kData, 0xF89B3CDF);
    r.put32(0x8000, 0x01020304);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x01020304u);
}

void negative_outer_displacement() {
    Rig020 r;
    r.program(kCode, {0x2030, 0x1912, 0xFFFC});  // move.l ([a0,d1.l],-4),d0
    r.cpu().a[0] = kData;
    r.cpu().d[1] = 0x10;
    r.put32(kData + 0x10, 0x6004);
    r.put32(0x6000, 0x0BADF00D);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x0BADF00Du);
}

void suppressed_base_register() {
    Rig020 r;
    r.program(kCode, {0x2030, 0x1D90});  // move.l (d1.l*4),d0
    r.cpu().d[1] = 0x1000;
    r.put32(kData, 0x31415926);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x31415926u);
}

void zpc_memory_indirect() {
    Rig020 r;
    // move.l ([0x100.w,zpc,d2.w*2],8),d0
    r.program(kCode, {0x203B, 0x23A2, 0x0100, 0x0008});
    r.cpu().d[2] = 0x40;
    r.put32(0x180, 0x5000);
    r.put32(0x5008, 0x13579BDF);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x13579BDFu);
}

void pc_relative_memory_indirect() {
    Rig020 r;
    r.program(kCode, {0x303B, 0x0161, 0x0010});  // move.w ([0x10,pc]),d0
    r.put32(kCode + 0x12, 0x5000);
    r.put16(0x5000, 0xBEEF);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0] & 0xFFFF, 0xBEEFu);
}

void full_format_destination() {
    Rig020 r;
    r.program(kCode, {0x2380, 0x2312, 0x0002});  // move.l d0,([a1,d2.w*2],2)
    r.cpu().a[1] = kData;
    r.cpu().d[2] = 4;
    r.cpu().d[0] = 0xFEEDFACEu;
    r.put32(kData + 8, 0x6000);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.get32(0x6002), 0xFEEDFACEu);
}

void lea_pea_jmp_take_full_formats() {
    {
        Rig020 r;
        // lea ([0x10,a0],d1.l*4,0x20),a2
        r.program(kCode, {0x45F0, 0x1D26, 0x0010, 0x0020});
        r.cpu().a[0] = kData;
        r.cpu().d[1] = 3;
        r.put32(kData + 0x10, 0x5000);
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().a[2], 0x502Cu);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4870, 0x1610});  // pea (0x10,a0,d1.w*8)
        r.cpu().a[0] = kData;
        r.cpu().d[1] = 2;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get32(kStack - 4), 0x4020u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4EF0, 0x0151});  // jmp ([a0])
        r.cpu().a[0] = kData;
        r.put32(kData, 0x20000);
        r.code(0x20000, {0x4EF8, 0x0400});  // jmp $400.w
        CHECK_EQ(r.go(), ExitReason::Halt);
    }
}

void longest_instruction_translates() {
    Rig020 r;
    // move.l ([0x12345678,a0],0x7654321),([0x12345678,a1],0x7654321)
    r.program(kCode, {0x23B0, 0x0173, 0x1234, 0x5678, 0x0765, 0x4321,
                      0x0173, 0x1234, 0x5678, 0x0765, 0x4321});
    r.cpu().a[0] = 0xEDCBE988;
    r.cpu().a[1] = 0xEDCBEA88;
    r.put32(kData, 0xF89B3CDF);
    r.put32(kData + 0x100, 0xF89B4CDF);
    r.put32(0x8000, 0x44556677);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.get32(0x9000), 0x44556677u);
}

void a_bad_pointer_read_is_a_bus_error() {
    Rig020 r;
    r.program(kCode, {0x2030, 0x0151});  // move.l ([a0]),d0
    r.cpu().a[0] = 0xFFFFFFF0;
    CHECK_EQ(r.go(), ExitReason::BusError);
    CHECK_EQ(r.cpu().pc, kCode);
    CHECK_EQ(r.cpu().fault_addr, 0xFFFFFFF0u);
}

void long_branches() {
    {
        Rig020 r;
        r.program(kCode, {0x60FF, 0x0000, 0x00FE});  // bra.l
        r.program(kCode + 0x100, {0x7001});          // moveq #1,d0
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 1u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x61FF, 0x0000, 0x00FE});  // bsr.l
        r.code(kCode + 0x100, {0x7002, 0x4E75});     // moveq #2,d0; rts
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 2u);
        CHECK_EQ(r.cpu().a[7], kStack);
    }
    {
        Rig020 r;
        // beq.l, then moveq #3,d0
        r.program(kCode, {0x67FF, 0x0000, 0x00FE, 0x7003});
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 3u);
    }
}

void extb_extends_a_byte() {
    Rig020 r;
    r.program(kCode, {0x49C0});  // extb.l d0
    r.cpu().d[0] = 0x123456F0;
    r.cpu().sr = 0x2013;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0xFFFFFFF0u);
    CHECK_EQ(r.cpu().sr, 0x2018u);
}

void move_from_ccr() {
    {
        Rig020 r;
        r.program(kCode, {0x42C0});  // move ccr,d0
        r.cpu().d[0] = 0xAAAA0000;
        r.cpu().sr = 0x201F;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 0xAAAA001Fu);
        CHECK_EQ(r.cpu().sr, 0x201Fu);
    }
    {
        Rig020 r;
        r.program(kCode, {0x42D8});  // move ccr,(a0)+
        r.cpu().a[0] = kData;
        r.cpu().sr = 0x201F;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get16(kData), 0x001Fu);
        CHECK_EQ(r.cpu().a[0], kData + 2);
    }
}

void tst_and_cmpi_reach_new_modes() {
    {
        Rig020 r;
        r.program(kCode, {0x4A49});  // tst.w a1
        r.cpu().a[1] = 0x00018000;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr, 0x2008u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4A88});  // tst.l a0
        r.cpu().a[0] = 0;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr, 0x2004u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4A7A, 0x0006});  // tst.w (6,pc)
        r.put16(kCode + 8, 0x8000);
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr, 0x2008u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4ABC, 0x0000, 0x0000});  // tst.l #0
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr, 0x2004u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x0C7A, 0x0005, 0x0006});  // cmpi.w #5,(6,pc)
        r.put16(kCode + 10, 5);
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr, 0x2004u);
    }
}

void link_long() {
    Rig020 r;
    r.program(kCode, {0x480D, 0xFFFF, 0xFFF8});  // link.l a5,#-8
    r.cpu().a[5] = 0x11223344;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.get32(kStack - 4), 0x11223344u);
    CHECK_EQ(r.cpu().a[5], kStack - 4);
    CHECK_EQ(r.cpu().a[7], kStack - 12);
}

void rtd_pops_its_arguments() {
    Rig020 r;
    r.program(kCode, {0x518F, 0x4EB9, 0x0000, 0x2000});  // subq.l #8,a7; jsr $2000
    r.code(0x2000, {0x4E74, 0x0008});                    // rtd #8
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void rte_takes_format_0_and_2_frames() {
    {
        Rig020 r;
        r.program(kCode, {0x4E73});  // rte
        r.put16(kStack - 8, 0x0004);
        r.put32(kStack - 6, 0x20000);
        r.put16(kStack - 2, 0x0080);  // format 0, vector 32
        r.cpu().a[7] = kStack - 8;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(kCode, 1), ExitReason::Budget);
        CHECK_EQ(r.cpu().pc, 0x20000u);
        CHECK_EQ(r.cpu().a[7], kStack);
        CHECK_EQ(r.cpu().sr, 0x0004u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4E73});
        r.put16(kStack - 12, 0x0004);
        r.put32(kStack - 10, 0x20000);
        r.put16(kStack - 6, 0x2018);  // format 2, vector 6
        r.put32(kStack - 4, 0x1234);  // the instruction
        r.cpu().a[7] = kStack - 12;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(kCode, 1), ExitReason::Budget);
        CHECK_EQ(r.cpu().pc, 0x20000u);
        CHECK_EQ(r.cpu().a[7], kStack);
        CHECK_EQ(r.cpu().sr, 0x0004u);
    }
}

void rte_with_another_format_is_a_format_error() {
    // MOVE.L #$20000,-(A7) ; MOVE.W #$2000,-(A7) ; RTE
    const std::initializer_list<u16> code = {0x2F3C, 0x0002, 0x0000, 0x3F3C, 0x2000, 0x4E73};
    {
        Rig020 r;
        r.program(kCode, code);
        r.code(0x20000, {0x4EF8, 0x0400});  // JMP $400.w
        r.put16(kStack, 0x1234);
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Illegal);
        CHECK_EQ(r.cpu().trap_number, 14u);
        CHECK_EQ(r.cpu().pc, kCode + 10);
        CHECK_EQ(r.cpu().a[7], kStack - 6);
    }
    {
        Rig020 r(CpuModel::M68000);
        r.program(kCode, code);
        r.code(0x20000, {0x4EF8, 0x0400});
        r.put16(kStack, 0x1234);
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().a[7], kStack);
    }
}

void chk_long() {
    {
        Rig020 r;
        r.program(kCode, {0x4501});  // chk.l d1,d2
        r.cpu().d[1] = 100;
        r.cpu().d[2] = 50;
        r.cpu().sr = 0x2010;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr, 0x2010u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4501});
        r.cpu().d[1] = 100;
        r.cpu().d[2] = 101;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Chk);
        CHECK_EQ(r.cpu().trap_number, 6u);
        CHECK_EQ(r.cpu().pc, kCode + 2);
        CHECK_EQ(r.cpu().insn_pc, kCode);
        CHECK_EQ(r.cpu().sr, 0x2000u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4501});
        r.cpu().d[1] = 100;
        r.cpu().d[2] = 0x80000000;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Chk);
        CHECK_EQ(r.cpu().sr, 0x2008u);
    }
}

void multiply_and_divide_long() {
    {
        Rig020 r;
        r.program(kCode, {0x4C3C, 0x1402, 0x0000, 0x0003});  // mulu.l #3,d2:d1
        r.cpu().d[1] = 0x80000000;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[1], 0x80000000u);
        CHECK_EQ(r.cpu().d[2], 1u);
        CHECK_EQ(r.cpu().sr, 0x2000u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4C01, 0x2800});  // muls.l d1,d2
        r.cpu().d[1] = 0xFFFFFFFE;
        r.cpu().d[2] = 3;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[2], 0xFFFFFFFAu);
        CHECK_EQ(r.cpu().sr, 0x2008u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4C7C, 0x1801, 0xFFFF, 0xFFFF});  // divs.l #-1,d1
        r.cpu().d[1] = 0x80000000;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[1], 0x80000000u);
        CHECK_EQ(r.cpu().sr, 0x2002u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4C7C, 0x1001, 0x0000, 0x0000});  // divu.l #0,d1
        CHECK_EQ(r.go(), ExitReason::DivideByZero);
        CHECK_EQ(r.cpu().trap_number, 5u);
        CHECK_EQ(r.cpu().pc, kCode + 8);
        CHECK_EQ(r.cpu().insn_pc, kCode);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4C41, 0x2003});  // divul.l d1,d3:d2
        r.cpu().d[2] = 100;
        r.cpu().d[1] = 7;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[2], 14u);
        CHECK_EQ(r.cpu().d[3], 2u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4C41, 0x2C03});  // divs.l d1,d3:d2
        r.cpu().d[3] = 0xFFFFFFFF;
        r.cpu().d[2] = 0xFFFFFFF0;
        r.cpu().d[1] = 4;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[2], 0xFFFFFFFCu);
        CHECK_EQ(r.cpu().d[3], 0u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4C41, 0x2002});  // divu.l d1,d2
        r.cpu().d[2] = 100;
        r.cpu().d[1] = 7;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[2], 14u);
    }
}

void trapcc() {
    {
        Rig020 r;
        r.program(kCode, {0x57FC});  // trapeq
        r.cpu().sr = 0x2000 | kZ;
        CHECK_EQ(r.go(), ExitReason::Trap);
        CHECK_EQ(r.cpu().trap_number, 7u);
        CHECK_EQ(r.cpu().pc, kCode + 2);
        CHECK_EQ(r.cpu().insn_pc, kCode);
    }
    {
        Rig020 r;
        r.program(kCode, {0x57FC});
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
    }
    {
        Rig020 r;
        r.program(kCode, {0x56FA, 0x1234});  // trapne.w
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Trap);
        CHECK_EQ(r.cpu().pc, kCode + 4);
    }
    {
        Rig020 r;
        r.program(kCode, {0x52FB, 0x1234, 0x5678});  // traphi.l
        r.cpu().sr = 0x2000 | kC;
        CHECK_EQ(r.go(), ExitReason::Halt);
    }
}

void bounds_and_bcd() {
    {
        Rig020 r;
        r.program(kCode, {0x04D0, 0x3800});  // chk2.l (a0),d3
        r.put32(kData, 0x10);
        r.put32(kData + 4, 0x20);
        r.cpu().a[0] = kData;
        r.cpu().d[3] = 0x15;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr & kC, 0);
    }
    {
        Rig020 r;
        r.program(kCode, {0x04D0, 0x3800});
        r.put32(kData, 0x10);
        r.put32(kData + 4, 0x20);
        r.cpu().a[0] = kData;
        r.cpu().d[3] = 0x21;
        CHECK_EQ(r.go(), ExitReason::Chk);
        CHECK_EQ(r.cpu().trap_number, 6u);
        CHECK_EQ(r.cpu().pc, kCode + 4);
        CHECK_EQ(r.cpu().insn_pc, kCode);
    }
    {
        Rig020 r;
        r.program(kCode, {0x00D1, 0xA000});  // cmp2.b (a1),a2
        r.put8(kData, 0xF0);
        r.put8(kData + 1, 0x10);
        r.cpu().a[1] = kData;
        r.cpu().a[2] = 0xFFFFFFF0;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr & kZ, kZ);
        CHECK_EQ(r.cpu().sr & kC, 0);
    }
    {
        Rig020 r;
        r.program(kCode, {0x8340, 0x0000});  // pack d0,d1,#0
        r.cpu().d[0] = 0x3132;
        r.cpu().d[1] = 0xAABBCCDD;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[1], 0xAABBCC12u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x8348, 0x3030});  // pack -(a0),-(a1),#$3030
        r.put8(kData, 0x33);
        r.put8(kData + 1, 0x34);
        r.cpu().a[0] = kData + 2;
        r.cpu().a[1] = 0x5001;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get8(0x5000), 0x34u);
        CHECK_EQ(r.cpu().a[0], kData);
        CHECK_EQ(r.cpu().a[1], 0x5000u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x8782, 0x3030});  // unpk d2,d3,#$3030
        r.cpu().d[2] = 0x12;
        r.cpu().d[3] = 0xFFFF0000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[3], 0xFFFF3132u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x878A, 0x0000});  // unpk -(a2),-(a3),#0
        r.put8(kData, 0x9A);
        r.cpu().a[2] = kData + 1;
        r.cpu().a[3] = 0x5002;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get8(0x5000), 0x09u);
        CHECK_EQ(r.get8(0x5001), 0x0Au);
        CHECK_EQ(r.cpu().a[2], kData);
        CHECK_EQ(r.cpu().a[3], 0x5000u);
    }
}

void register_bit_fields() {
    {
        Rig020 r;
        r.program(kCode, {0xE9C0, 0x17C0});  // bfextu d0{31:0},d1
        r.cpu().d[0] = 1;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[1], 0x80000000u);
        CHECK_EQ(r.cpu().sr & kN, kN);
    }
    {
        Rig020 r;
        r.program(kCode, {0xE8C0, 0x0108});  // bftst d0{4:8}
        r.cpu().d[0] = 0x12345678;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr & (kN | kZ), 0);
    }
    {
        Rig020 r;
        r.program(kCode, {0xE8C0, 0x0108});  // bftst d0{4:8}
        r.cpu().d[0] = 0x10045678;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr & kZ, kZ);
        CHECK_EQ(r.cpu().sr & kN, 0);
    }
    {
        Rig020 r;
        r.program(kCode, {0xE8C0, 0x8108});  // bftst d0{4:8}, bit 15 set
        r.cpu().d[0] = 0x10045678;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().sr & kZ, kZ);
        CHECK_EQ(r.cpu().sr & kN, 0);
    }
    {
        Rig020 r;
        r.program(kCode, {0xECC1, 0x0885});  // bfclr d1{d2:5}
        r.cpu().d[1] = 0xFFFFFFFF;
        r.cpu().d[2] = 0;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[1], 0x07FFFFFFu);
        CHECK_EQ(r.cpu().sr & kN, kN);
    }
    {
        Rig020 r;
        r.program(kCode, {0xEDC5, 0x6000});  // bfffo d5{0:32},d6
        r.cpu().d[5] = 0x00010000;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[6], 15u);
    }
    {
        Rig020 r;
        r.program(kCode, {0xEFC0, 0x7704});  // bfins d7,d0{28:4}
        r.cpu().d[0] = 0x12345670;
        r.cpu().d[7] = 0x0000000A;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 0x1234567Au);
        CHECK_EQ(r.cpu().sr & kN, kN);
    }
}

void movec_vbr_round_trip() {
    Rig020 r;
    r.program(kCode, {0x4E7B, 0x9801, 0x4E7A, 0x0801});  // movec a1,vbr; movec vbr,d0
    r.cpu().a[1] = 0x9000;
    r.cpu().sr = 0x2000;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(g_jit020.control().vbr, 0x9000u);
    CHECK_EQ(r.cpu().d[0], 0x9000u);
}

void movec_masks_sfc_and_cacr() {
    {
        Rig020 r;
        r.program(kCode, {0x4E7B, 0x1000, 0x4E7A, 0x2000});  // movec d1,sfc; movec sfc,d2
        r.cpu().d[1] = 0xFF;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[2], 7u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x4E7B, 0x1002, 0x4E7A, 0x7002});  // movec d1,cacr; movec cacr,d7
        r.cpu().d[1] = 0x0F;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(g_jit020.control().cacr, 3u);
        CHECK_EQ(r.cpu().d[7], 3u);
    }
}

void movec_usp() {
    Rig020 r;
    r.program(kCode, {0x4E7B, 0x8800});  // movec a0,usp
    r.cpu().a[0] = 0x12345678;
    r.cpu().sr = 0x2000;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().usp, 0x12345678u);
}

// With banked stacks ISP is the supervisor stack pointer: A7, as S is set
// where MOVEC runs. MSP stays a register of its own, and without banked
// stacks so does ISP.
void movec_isp_is_a7_with_banked_stacks() {
    for (u32 banked : {1u, 0u}) {
        Rig020 r;
        // movec isp,d0 ; movec a1,isp ; movec msp,d2
        r.program(kCode, {0x4E7A, 0x0804, 0x4E7B, 0x9804, 0x4E7A, 0x2803});
        r.cpu().banked = banked;
        r.cpu().sr = 0x2000;
        r.cpu().a[7] = 0x7000;
        r.cpu().a[1] = 0x6000;
        g_jit020.control().isp = 0x1234;
        g_jit020.control().msp = 0x5678;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], banked != 0 ? 0x7000u : 0x1234u);
        CHECK_EQ(r.cpu().a[7], banked != 0 ? 0x6000u : 0x7000u);
        CHECK_EQ(g_jit020.control().isp, banked != 0 ? 0x1234u : 0x6000u);
        CHECK_EQ(r.cpu().d[2], 0x5678u);
    }
}

void a_cacr_clear_runs_rewritten_code() {
    Rig020 r;
    r.program(0x20000, {0x7001});  // moveq #1,d0
    CHECK_EQ(r.go(0x20000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);

    r.put16(0x20000, 0x7002);  // moveq #2,d0

    // The old translation still runs.
    r.code(kCode, {0x7208, 0x4EF9, 0x0002, 0x0000});  // moveq #8,d1; jmp $20000
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);

    // CACR's clear drops it, so the new translation runs.
    r.code(kCode + 0x100, {0x7208, 0x4E7B, 0x1002, 0x4EF9, 0x0002, 0x0000});
    r.cpu().sr = 0x2000;
    CHECK_EQ(r.go(kCode + 0x100), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
}

void movec_and_moves_need_supervisor() {
    {
        Rig020 r;
        r.program(kCode, {0x4E7A, 0x0801});  // movec vbr,d0
        CHECK_EQ(r.go(), ExitReason::Privilege);
        CHECK_EQ(r.cpu().trap_number, 8u);
        CHECK_EQ(r.cpu().pc, kCode);
    }
    {
        Rig020 r;
        r.program(kCode, {0x0E90, 0x1000});  // moves.l (a0),d1
        CHECK_EQ(r.go(), ExitReason::Privilege);
        CHECK_EQ(r.cpu().trap_number, 8u);
        CHECK_EQ(r.cpu().pc, kCode);
    }
}

void moves_moves_without_flags() {
    {
        Rig020 r;
        r.program(kCode, {0x0E90, 0x1000});  // moves.l (a0),d1
        r.put32(kData, 0x11223344);
        r.cpu().a[0] = kData;
        r.cpu().sr = 0x2004;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[1], 0x11223344u);
        CHECK_EQ(r.cpu().sr, 0x2004u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x0E59, 0x2800});  // moves.w d2,(a1)+
        r.cpu().d[2] = 0xBEEF;
        r.cpu().a[1] = 0x4100;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get16(0x4100), 0xBEEFu);
        CHECK_EQ(r.cpu().a[1], 0x4102u);
    }
    {
        Rig020 r;
        r.program(kCode, {0x0E10, 0xA000});  // moves.b (a0),a2
        r.put8(kData, 0x80);
        r.cpu().a[0] = kData;
        r.cpu().sr = 0x2000;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().a[2], 0xFFFFFF80u);
    }
}

}

void memory_bit_fields() {
    {
        Rig020 r;
        r.program(kCode, {0xE9D0, 0x3862});  // bfextu (a0){d1:d2},d3
        r.put32(kData, 0x12345678);
        r.put8(kData + 4, 0x9A);
        r.cpu().a[0] = kData;
        r.cpu().d[1] = 4;
        r.cpu().d[2] = 8;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[3], 0x23u);
    }
    {
        Rig020 r;
        r.program(kCode, {0xE9D0, 0xB862});  // bfextu (a0){d1:d2},d3, bit 15 set
        r.put32(kData, 0x12345678);
        r.put8(kData + 4, 0x9A);
        r.cpu().a[0] = kData;
        r.cpu().d[1] = 4;
        r.cpu().d[2] = 8;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[3], 0x23u);
    }
    {
        Rig020 r;
        r.program(kCode, {0xE9D0, 0x3862});  // the same, four bits before the address
        r.put8(kData - 1, 0x0F);
        r.put8(kData, 0xF0);
        r.cpu().a[0] = kData;
        r.cpu().d[1] = static_cast<u32>(-4);
        r.cpu().d[2] = 8;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[3], 0xFFu);
    }
    {
        Rig020 r;
        r.program(kCode, {0xEAD0, 0x01C2});  // bfchg (a0){7:2}
        r.cpu().a[0] = kData;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get8(kData), 0x01u);
        CHECK_EQ(r.get8(kData + 1), 0x80u);
    }
    {
        Rig020 r;
        r.program(kCode, {0xEEF8, 0x0001, 0x4000});  // bfset $4000.w{0:1}
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get8(kData), 0x80u);
        CHECK_EQ(r.get8(kData + 1), 0u);
    }
    {
        Rig020 r;
        r.program(kCode, {0xEFD0, 0x18A3});  // bfins d1,(a0){d2:d3}
        r.put8(kData + 4, 0xC3);
        r.put8(kData + 5, 0x77);
        r.cpu().a[0] = kData;
        r.cpu().d[1] = 5;
        r.cpu().d[2] = 36;
        r.cpu().d[3] = 4;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get8(kData + 4), 0xC5u);
        CHECK_EQ(r.get8(kData + 5), 0x77u);
    }
    for (u16 ext : {0x5922u, 0xD922u}) {
        Rig020 r;
        r.program(kCode, {0xEFE9, ext, 0x0000});  // bfins d5,(a1){d4:d2}
        r.put8(kData, 0x30);
        r.cpu().a[1] = kData;
        r.cpu().d[5] = 0xA;
        r.cpu().d[4] = 0;
        r.cpu().d[2] = 4;
        r.cpu().sr = 0x2000 | kX;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get8(kData), 0xA0u);
        CHECK_EQ(r.cpu().sr & 0x1F, kX | kN);
    }
    {
        Rig020 r;
        r.program(kCode, {0xEDD0, 0x00C9});  // bfffo (a0){3:9},d0
        r.put8(kData + 1, 0x10);
        r.cpu().a[0] = kData;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 11u);
    }
    {
        Rig020 r;
        r.program(kCode, {0xE9D0, 0x0008});  // bfextu (a0){0:8},d0
        r.put8(kTestGuestBytes - 1, 0x5A);
        r.cpu().a[0] = kTestGuestBytes - 1;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 0x5Au);
    }
    {
        Rig020 r;
        r.program(kCode, {0xE9D0, 0x0010});  // bfextu (a0){0:16},d0
        r.cpu().a[0] = kTestGuestBytes - 1;
        CHECK_EQ(r.go(), ExitReason::BusError);
        CHECK_EQ(r.cpu().pc, kCode);
    }
}

void cas_swaps_on_a_match_and_loads_on_a_miss() {
    for (const u32 at : {kData, kData + 1}) {  // the odd one takes the paused path
        {
            Rig020 r;
            r.program(kCode, {0x0ED0, 0x0081});  // cas.l d1,d2,(a0)
            r.put32(at, 7);
            r.cpu().a[0] = at;
            r.cpu().d[1] = 7;
            r.cpu().d[2] = 9;
            r.cpu().sr = 0x2000 | kX;
            CHECK_EQ(r.go(), ExitReason::Halt);
            CHECK_EQ(r.get32(at), 9u);
            CHECK_EQ(r.cpu().d[1], 7u);
            CHECK_EQ(r.cpu().sr & 0x1F, kX | kZ);
        }
        {
            Rig020 r;
            r.program(kCode, {0x0ED0, 0x0081});
            r.put32(at, 6);
            r.cpu().a[0] = at;
            r.cpu().d[1] = 7;
            r.cpu().d[2] = 9;
            r.cpu().sr = 0x2000;
            CHECK_EQ(r.go(), ExitReason::Halt);
            CHECK_EQ(r.get32(at), 6u);
            CHECK_EQ(r.cpu().d[1], 6u);
            CHECK_EQ(r.cpu().sr & 0x1F, kN | kC);
        }
        {
            Rig020 r;
            r.program(kCode, {0x0CD8, 0x0081});  // cas.w d1,d2,(a0)+
            r.put16(at, 0x1234);
            r.cpu().a[0] = at;
            r.cpu().d[1] = 0xAAAA1234;
            r.cpu().d[2] = 0xBBBB5678;
            CHECK_EQ(r.go(), ExitReason::Halt);
            CHECK_EQ(r.get16(at), 0x5678u);
            CHECK_EQ(r.cpu().d[1], 0xAAAA1234u);
            CHECK_EQ(r.cpu().a[0], at + 2);
        }
    }
    {
        Rig020 r;
        r.program(kCode, {0x0AD0, 0x0081});  // cas.b d1,d2,(a0)
        r.put8(kData, 0x55);
        r.put8(kData + 1, 0x66);
        r.cpu().a[0] = kData;
        r.cpu().d[1] = 0xAAAAAA11;
        r.cpu().d[2] = 0x22;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get8(kData), 0x55u);
        CHECK_EQ(r.get8(kData + 1), 0x66u);
        CHECK_EQ(r.cpu().d[1], 0xAAAAAA55u);
    }
    for (const u32 at : {kTestGuestBytes - 2, kTestGuestBytes - 3}) {
        Rig020 r;
        r.program(kCode, {0x0ED0, 0x0081});
        r.cpu().a[0] = at;
        CHECK_EQ(r.go(), ExitReason::BusError);
        CHECK_EQ(r.cpu().fault_addr, at);
        CHECK_EQ(r.cpu().pc, kCode);
    }
}

// Wherever the long lies in a cache line, the ones that cross to the next
// included.
void cas_long_at_every_place_in_a_line() {
    for (u32 offset = 0; offset < 64; offset += 2) {
        Rig020 r;
        r.program(kCode, {0x0ED0, 0x0081});  // cas.l d1,d2,(a0)
        r.put32(kData + offset, 7);
        r.cpu().a[0] = kData + offset;
        r.cpu().d[1] = 7;
        r.cpu().d[2] = 0x01020304;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get32(kData + offset), 0x01020304u);
        CHECK_EQ(r.cpu().sr & kZ, kZ);
    }
}

void cas2_swaps_both_or_loads_both() {
    constexpr u32 kOther = kData + 0x100;
    struct Case {
        u32 first;
        u32 second;
        bool swaps;
    };
    for (const Case c : {Case{1, 2, true}, Case{5, 2, false}, Case{1, 5, false}}) {
        Rig020 r;
        // cas2.w d1:d2,d3:d4,(a0):(a1)
        r.program(kCode, {0x0CFC, 0x80C1, 0x9102});
        r.put16(kData, c.first);
        r.put16(kOther, c.second);
        r.cpu().a[0] = kData;
        r.cpu().a[1] = kOther;
        r.cpu().d[1] = 1;
        r.cpu().d[2] = 2;
        r.cpu().d[3] = 3;
        r.cpu().d[4] = 4;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.get16(kData), c.swaps ? 3u : c.first);
        CHECK_EQ(r.get16(kOther), c.swaps ? 4u : c.second);
        CHECK_EQ(r.cpu().d[1], c.swaps ? 1u : c.first);
        CHECK_EQ(r.cpu().d[2], c.swaps ? 2u : c.second);
        CHECK_EQ((r.cpu().sr & kZ) != 0, c.swaps);
    }
    {
        Rig020 r;
        // cas2.l d1:d1,d3:d4,(a0):(a1): the first operand wins the register
        r.program(kCode, {0x0EFC, 0x80C1, 0x9101});
        r.put32(kData, 8);
        r.put32(kOther, 9);
        r.cpu().a[0] = kData;
        r.cpu().a[1] = kOther;
        r.cpu().d[1] = 1;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[1], 8u);
    }
}

int main() {
    cas_swaps_on_a_match_and_loads_on_a_miss();
    cas_long_at_every_place_in_a_line();
    cas2_swaps_both_or_loads_both();
    memory_bit_fields();
    trapcc();
    bounds_and_bcd();
    cpu_model_defaults_to_68000_and_switches();
    odd_word_and_long_accesses_work_on_a_68020();
    odd_accesses_still_fault_on_a_68000();
    odd_pc_still_faults_on_a_68020();
    a_long_past_the_end_of_memory_is_a_bus_error();
    odd_hardware_accesses_split_into_bytes_and_words();
    an_odd_store_over_translated_code_drops_its_block();
    a_store_to_the_next_opcode_runs_the_new_word();
    exits_report_the_instruction_address();
    trace_with_t1_uses_a_format_2_frame();
    t0_traces_only_a_change_of_flow();
    sr_writes_keep_the_68020_bits();
    move_from_sr_stays_unprivileged();
    stop_waits_for_an_interrupt_above_its_mask();
    scaled_brief_index();
    word_index_scales_its_sign();
    full_format_base_displacement();
    memory_indirect_postindexed();
    memory_indirect_preindexed();
    memory_indirect_without_index();
    long_base_and_outer_displacements();
    negative_outer_displacement();
    suppressed_base_register();
    zpc_memory_indirect();
    pc_relative_memory_indirect();
    full_format_destination();
    lea_pea_jmp_take_full_formats();
    longest_instruction_translates();
    a_bad_pointer_read_is_a_bus_error();
    long_branches();
    extb_extends_a_byte();
    move_from_ccr();
    tst_and_cmpi_reach_new_modes();
    link_long();
    rtd_pops_its_arguments();
    rte_takes_format_0_and_2_frames();
    rte_with_another_format_is_a_format_error();
    chk_long();
    multiply_and_divide_long();
    register_bit_fields();
    movec_vbr_round_trip();
    movec_masks_sfc_and_cacr();
    movec_usp();
    movec_isp_is_a7_with_banked_stacks();
    a_cacr_clear_runs_rewritten_code();
    movec_and_moves_need_supervisor();
    moves_moves_without_flags();
    return check::finish("test_m68k_jit020");
}
