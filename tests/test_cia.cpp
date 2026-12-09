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

#include "hardware/cia.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

// The time of day input's pulses: one is a line on CIA-B, a frame on CIA-A.
constexpr u64 kLine = 1;
constexpr u64 kFrame = 1;
constexpr u8 kCiaAInputMask = 0xFC;
constexpr u8 kCiaAInputLevels = 0xFC;
constexpr u8 kCiaBInputMask = 0x3F;
constexpr u8 kCiaBInputLevels = 0x3F;

u32 byte(u8 value) {
    return static_cast<u32>(value);
}

void reset_a(Cia& cia) {
    cia.reset(kCiaAInputMask, kCiaAInputLevels);
}

void reset_b(Cia& cia) {
    cia.reset(kCiaBInputMask, kCiaBInputLevels);
}

void tod_counts_frames_on_a_and_lines_on_b() {
    Cia a;
    reset_a(a);
    CHECK_EQ(byte(a.read(Cia::TODLO, kFrame)), 1u);
    CHECK_EQ(byte(a.read(Cia::TODMID, kFrame)), 0u);

    Cia b;
    reset_b(b);
    CHECK_EQ(byte(b.read(Cia::TODLO, 10 * kLine)), 10u);
    CHECK_EQ(byte(b.read(Cia::TODMID, 10 * kLine)), 0u);
}

void reading_the_high_byte_latches_the_value() {
    Cia b;
    reset_b(b);
    const u64 t0 = u64{0x123456} * kLine;
    const u64 t1 = t0 + u64{0x10} * kLine;

    CHECK_EQ(byte(b.read(Cia::TODHI, t0)), 0x12u);
    CHECK_EQ(byte(b.read(Cia::TODMID, t1)), 0x34u);
    CHECK_EQ(byte(b.read(Cia::TODLO, t1)), 0x56u);

    // The read of the low byte released the latch, so the next reads are live.
    const u32 live = static_cast<u32>((t1 / kLine) & 0xFFFFFF);
    CHECK_EQ(byte(b.read(Cia::TODLO, t1)), static_cast<u32>(live & 0xFF));
    CHECK_EQ(byte(b.read(Cia::TODMID, t1)), static_cast<u32>((live >> 8) & 0xFF));
}

void tod_wraps_at_24_bits() {
    Cia top;
    reset_b(top);
    const u64 t = u64{0xFFFFFF} * kLine;
    CHECK_EQ(byte(top.read(Cia::TODHI, t)), 0xFFu);
    CHECK_EQ(byte(top.read(Cia::TODMID, t)), 0xFFu);
    CHECK_EQ(byte(top.read(Cia::TODLO, t)), 0xFFu);

    Cia wrapped;
    reset_b(wrapped);
    const u64 past = u64{0x1000000} * kLine;
    CHECK_EQ(byte(wrapped.read(Cia::TODHI, past)), 0u);
    CHECK_EQ(byte(wrapped.read(Cia::TODMID, past)), 0u);
    CHECK_EQ(byte(wrapped.read(Cia::TODLO, past)), 0u);
}

void writes_stop_and_restart_the_counter() {
    Cia b;
    reset_b(b);
    // At line 100 the value is 0x000064; writing the high byte stops it there.
    b.write(Cia::TODHI, 0x12, u64{100} * kLine);
    CHECK_EQ(byte(b.read(Cia::TODHI, u64{900} * kLine)), 0x12u);
    CHECK_EQ(byte(b.read(Cia::TODMID, u64{900} * kLine)), 0x00u);
    CHECK_EQ(byte(b.read(Cia::TODLO, u64{900} * kLine)), 0x64u);

    // A stopped counter takes a middle byte without starting again.
    b.write(Cia::TODMID, 0x34, u64{200} * kLine);
    CHECK_EQ(byte(b.read(Cia::TODMID, u64{900} * kLine)), 0x34u);
    CHECK_EQ(byte(b.read(Cia::TODLO, u64{900} * kLine)), 0x64u);

    // The low byte write restarts it from the resulting value.
    const u64 restart = u64{400} * kLine;
    b.write(Cia::TODLO, 0x78, restart);
    CHECK_EQ(byte(b.read(Cia::TODHI, restart)), 0x12u);
    CHECK_EQ(byte(b.read(Cia::TODMID, restart)), 0x34u);
    CHECK_EQ(byte(b.read(Cia::TODLO, restart)), 0x78u);

    const u64 later = restart + u64{7} * kLine;
    CHECK_EQ(byte(b.read(Cia::TODHI, later)), 0x12u);
    CHECK_EQ(byte(b.read(Cia::TODMID, later)), 0x34u);
    CHECK_EQ(byte(b.read(Cia::TODLO, later)), 0x7Fu);
}

void writes_while_running_replace_a_byte() {
    Cia b;
    reset_b(b);
    const u64 t0 = u64{0x100} * kLine;
    b.write(Cia::TODLO, 0xAB, t0);
    CHECK_EQ(byte(b.read(Cia::TODHI, t0)), 0x00u);
    CHECK_EQ(byte(b.read(Cia::TODMID, t0)), 0x01u);
    CHECK_EQ(byte(b.read(Cia::TODLO, t0)), 0xABu);
    CHECK_EQ(byte(b.read(Cia::TODLO, t0 + kLine)), 0xACu);
}

void the_alarm_bit_keeps_writes_off_the_counter() {
    Cia b;
    reset_b(b);
    const u64 t = u64{0x1000} * kLine;

    b.write(Cia::CRB, Cia::kCrbAlarm, t);
    b.write(Cia::TODHI, 0xAA, t);
    b.write(Cia::TODMID, 0xBB, t);
    b.write(Cia::TODLO, 0xCC, t);

    CHECK_EQ(byte(b.read(Cia::TODHI, t)), 0x00u);
    CHECK_EQ(byte(b.read(Cia::TODMID, t)), 0x10u);
    CHECK_EQ(byte(b.read(Cia::TODLO, t)), 0x00u);

    const u32 live = static_cast<u32>((t / kLine) & 0xFFFFFF);
    CHECK_EQ(byte(b.read(Cia::TODLO, t + kLine)), static_cast<u32>((live + 1) & 0xFF));

    // With the alarm bit clear a write reaches the counter again.
    b.write(Cia::CRB, 0x00, t);
    b.write(Cia::TODHI, 0xAA, t);
    CHECK_EQ(byte(b.read(Cia::TODHI, t + u64{1000} * kLine)), 0xAAu);
}

void pra_a_keeps_only_two_bits() {
    Cia a;
    reset_a(a);
    CHECK_EQ(byte(a.read(Cia::PRA, 0)), 0xFCu);
    a.write(Cia::PRA, 0x02, 0);
    CHECK_EQ(byte(a.read(Cia::PRA, 0)), 0xFEu);
    a.write(Cia::PRA, 0xFF, 0);
    CHECK_EQ(byte(a.read(Cia::PRA, 0)), 0xFFu);
    a.write(Cia::PRA, 0x04, 0);
    CHECK_EQ(byte(a.read(Cia::PRA, 0)), 0xFCu);
}

void cia_b_pra_has_pulled_up_inputs() {
    Cia b;
    reset_b(b);
    CHECK_EQ(byte(b.read(Cia::PRA, 0)), 0x3Fu);
    b.write(Cia::PRA, 0xC0, 0);
    CHECK_EQ(byte(b.read(Cia::PRA, 0)), 0xFFu);
    b.write(Cia::PRA, 0x00, 0);
    CHECK_EQ(byte(b.read(Cia::PRA, 0)), 0x3Fu);
    b.write(Cia::PRA, 0x80, 0);
    CHECK_EQ(byte(b.read(Cia::PRA, 0)), 0xBFu);
}

void icr_keeps_a_mask_and_reads_pending() {
    Cia b;
    reset_b(b);
    b.write(Cia::ICR, static_cast<u8>(Cia::kSetClear | Cia::kIcrMask), 0);
    CHECK_EQ(byte(b.read(Cia::ICR, 0)), 0u);
    b.write(Cia::ICR, Cia::kIcrMask, 0);
    CHECK_EQ(byte(b.read(Cia::ICR, 0)), 0u);
}

void other_registers_read_back_what_was_written() {
    Cia b;
    reset_b(b);
    for (u32 reg = 1; reg < 16; ++reg) {
        if ((reg >= Cia::TALO && reg <= Cia::TBHI) || (reg >= Cia::TODLO && reg <= Cia::TODHI) ||
            reg == Cia::ICR) {
            continue;
        }
        b.write(reg, static_cast<u8>(0x40 + reg), 0);
        CHECK_EQ(byte(b.read(reg, 0)), 0x40u + reg);
    }
}

// A one-shot timer A with its source enabled, as a music player starts it:
// the chip says from which E clock count it requests, without the lock and
// without another access, and a read of ICR takes the request away.
void a_one_shot_timer_publishes_when_it_requests() {
    Cia b;
    reset_b(b);
    CHECK_EQ(b.request_due(), Cia::kNever);
    b.write(Cia::ICR, static_cast<u8>(Cia::kSetClear | Cia::kIcrTimerA), 0, 100);
    b.write(Cia::CRA, Cia::kCrRunMode, 0, 100);
    b.write(Cia::TALO, 0x80, 0, 100);
    CHECK_EQ(b.request_due(), Cia::kNever);
    b.write(Cia::TAHI, 0x01, 0, 1000);
    CHECK_EQ(b.request_due(), 1000u + 0x180u + 1u);
    CHECK(!b.requesting(1000 + 0x180));
    CHECK(b.requesting(1000 + 0x181));
    CHECK_EQ(byte(b.read(Cia::ICR, 0, 2000)), 0x81u);
    CHECK_EQ(b.request_due(), Cia::kNever);
    CHECK(!b.requesting(5000));

    // CRA START | LOAD | one-shot starts it again from the latch.
    b.write(Cia::CRA, static_cast<u8>(Cia::kCrStart | Cia::kCrLoad | Cia::kCrRunMode), 0,
            3000);
    CHECK_EQ(b.request_due(), 3000u + 0x181u);
}

// A source that is not enabled requests nothing; a pending one requests at
// once when it is enabled, and a continuous timer requests again at its
// next underflow once ICR is read.
void only_enabled_sources_request() {
    Cia a;
    reset_a(a);
    a.write(Cia::TALO, 9, 0, 0);
    a.write(Cia::TAHI, 0, 0, 0);
    a.write(Cia::CRA, Cia::kCrStart, 0, 0);
    CHECK_EQ(a.request_due(), Cia::kNever);
    CHECK_EQ(byte(a.read(Cia::TALO, 0, 15)), 4u);
    a.write(Cia::ICR, static_cast<u8>(Cia::kSetClear | Cia::kIcrTimerA), 0, 15);
    CHECK_EQ(a.request_due(), 0u);
    CHECK_EQ(byte(a.read(Cia::ICR, 0, 15)), 0x81u);
    CHECK_EQ(a.request_due(), 15u + 4u + 1u);
    a.write(Cia::ICR, Cia::kIcrTimerA, 0, 16);
    CHECK_EQ(a.request_due(), Cia::kNever);
}

// A received byte waits in SDR and shows in ICR until it is read; a change
// of CRA bit 6 lets the next one in.
void serial_bytes_wait_in_sdr() {
    Cia a;
    reset_a(a);
    a.write(Cia::ICR, static_cast<u8>(Cia::kSetClear | Cia::kIcrSerial), 0);
    a.serial_input(0x35);
    CHECK_EQ(a.request_due(), 0u);
    CHECK_EQ(byte(a.read(Cia::ICR, 0)), 0x88u);
    CHECK_EQ(byte(a.read(Cia::ICR, 0)), 0x88u);
    CHECK_EQ(byte(a.read(Cia::SDR, 0)), 0x35u);
    CHECK_EQ(byte(a.read(Cia::ICR, 0)), 0u);

    a.write(Cia::CRA, Cia::kCrSpMode, 0);
    a.write(Cia::CRA, 0, 0);
    a.serial_input(0x36);
    a.serial_input(0x37);
    CHECK_EQ(byte(a.read(Cia::ICR, 0)), 0x88u);
    CHECK_EQ(byte(a.read(Cia::SDR, 0)), 0x36u);
    a.write(Cia::CRA, Cia::kCrSpMode, 0);
    CHECK_EQ(byte(a.read(Cia::ICR, 0)), 0x88u);
    a.write(Cia::CRA, 0, 0);
    CHECK_EQ(byte(a.read(Cia::ICR, 0)), 0x88u);
    CHECK_EQ(byte(a.read(Cia::SDR, 0)), 0x37u);
}

}  // namespace

// Accesses come an E clock cycle apart at least; one asked for later
// happens at once.
void cia_accesses_wait_for_the_e_clock() {
    CiaAccessPace pace;
    CHECK_EQ(pace.access_at(1000, 10), 1000ull);
    CHECK_EQ(pace.access_at(1003, 10), 1010ull);
    CHECK_EQ(pace.access_at(1004, 10), 1020ull);
    CHECK_EQ(pace.access_at(1020, 10), 1030ull);
    CHECK_EQ(pace.access_at(1100, 10), 1100ull);
    // A run of a thousand at once takes a thousand cycles.
    u64 at = 0;
    for (u32 i = 0; i < 1000; ++i) {
        at = pace.access_at(2000, 10);
    }
    CHECK_EQ(at, 2000ull + 999 * 10);
}

int main() {
    cia_accesses_wait_for_the_e_clock();
    tod_counts_frames_on_a_and_lines_on_b();
    reading_the_high_byte_latches_the_value();
    tod_wraps_at_24_bits();
    writes_stop_and_restart_the_counter();
    writes_while_running_replace_a_byte();
    the_alarm_bit_keeps_writes_off_the_counter();
    pra_a_keeps_only_two_bits();
    cia_b_pra_has_pulled_up_inputs();
    icr_keeps_a_mask_and_reads_pending();
    other_registers_read_back_what_was_written();
    a_one_shot_timer_publishes_when_it_requests();
    only_enabled_sources_request();
    serial_bytes_wait_in_sdr();
    return check::finish("test_cia");
}
