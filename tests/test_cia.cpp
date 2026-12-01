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
#include "hardware/chipset.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

constexpr u64 kLineUs = ChipsetIdentity::kLineUs;

u32 byte(u8 value) {
    return static_cast<u32>(value);
}

void tod_counts_frames_on_a_and_lines_on_b() {
    Cia a;
    a.reset(CiaId::A);
    CHECK_EQ(byte(a.read(8, ChipsetIdentity::kFrameUs)), 1u);
    CHECK_EQ(byte(a.read(9, ChipsetIdentity::kFrameUs)), 0u);

    Cia b;
    b.reset(CiaId::B);
    CHECK_EQ(byte(b.read(8, 10 * kLineUs)), 10u);
    CHECK_EQ(byte(b.read(9, 10 * kLineUs)), 0u);
}

void reading_the_high_byte_latches_the_value() {
    Cia b;
    b.reset(CiaId::B);
    const u64 t0 = u64{0x123456} * kLineUs;
    const u64 t1 = t0 + u64{0x10} * kLineUs;

    CHECK_EQ(byte(b.read(10, t0)), 0x12u);
    CHECK_EQ(byte(b.read(9, t1)), 0x34u);
    CHECK_EQ(byte(b.read(8, t1)), 0x56u);

    // The read of register 8 released the latch, so the next reads are live.
    const u32 live = static_cast<u32>((t1 / kLineUs) & 0xFFFFFF);
    CHECK_EQ(byte(b.read(8, t1)), static_cast<u32>(live & 0xFF));
    CHECK_EQ(byte(b.read(9, t1)), static_cast<u32>((live >> 8) & 0xFF));
}

void tod_wraps_at_24_bits() {
    Cia top;
    top.reset(CiaId::B);
    const u64 t = u64{0xFFFFFF} * kLineUs;
    CHECK_EQ(byte(top.read(10, t)), 0xFFu);
    CHECK_EQ(byte(top.read(9, t)), 0xFFu);
    CHECK_EQ(byte(top.read(8, t)), 0xFFu);

    Cia wrapped;
    wrapped.reset(CiaId::B);
    const u64 past = u64{0x1000000} * kLineUs;
    CHECK_EQ(byte(wrapped.read(10, past)), 0u);
    CHECK_EQ(byte(wrapped.read(9, past)), 0u);
    CHECK_EQ(byte(wrapped.read(8, past)), 0u);
}

void writes_stop_and_restart_the_counter() {
    Cia b;
    b.reset(CiaId::B);
    // At line 100 the value is 0x000064; writing the high byte stops it there.
    b.write(10, 0x12, u64{100} * kLineUs);
    CHECK_EQ(byte(b.read(10, u64{900} * kLineUs)), 0x12u);
    CHECK_EQ(byte(b.read(9, u64{900} * kLineUs)), 0x00u);
    CHECK_EQ(byte(b.read(8, u64{900} * kLineUs)), 0x64u);

    // A stopped counter takes a middle byte without starting again.
    b.write(9, 0x34, u64{200} * kLineUs);
    CHECK_EQ(byte(b.read(9, u64{900} * kLineUs)), 0x34u);
    CHECK_EQ(byte(b.read(8, u64{900} * kLineUs)), 0x64u);

    // The low byte write restarts it from the resulting value.
    const u64 restart = u64{400} * kLineUs;
    b.write(8, 0x78, restart);
    CHECK_EQ(byte(b.read(10, restart)), 0x12u);
    CHECK_EQ(byte(b.read(9, restart)), 0x34u);
    CHECK_EQ(byte(b.read(8, restart)), 0x78u);

    const u64 later = restart + u64{7} * kLineUs;
    CHECK_EQ(byte(b.read(10, later)), 0x12u);
    CHECK_EQ(byte(b.read(9, later)), 0x34u);
    CHECK_EQ(byte(b.read(8, later)), 0x7Fu);
}

void writes_while_running_replace_a_byte() {
    Cia b;
    b.reset(CiaId::B);
    const u64 t0 = u64{0x100} * kLineUs;
    b.write(8, 0xAB, t0);
    CHECK_EQ(byte(b.read(10, t0)), 0x00u);
    CHECK_EQ(byte(b.read(9, t0)), 0x01u);
    CHECK_EQ(byte(b.read(8, t0)), 0xABu);
    CHECK_EQ(byte(b.read(8, t0 + kLineUs)), 0xACu);
}

void the_alarm_bit_keeps_writes_off_the_counter() {
    Cia b;
    b.reset(CiaId::B);
    const u64 t = u64{0x1000} * kLineUs;

    b.write(15, 0x80, t);
    b.write(10, 0xAA, t);
    b.write(9, 0xBB, t);
    b.write(8, 0xCC, t);

    CHECK_EQ(byte(b.read(10, t)), 0x00u);
    CHECK_EQ(byte(b.read(9, t)), 0x10u);
    CHECK_EQ(byte(b.read(8, t)), 0x00u);

    const u32 live = static_cast<u32>((t / kLineUs) & 0xFFFFFF);
    CHECK_EQ(byte(b.read(8, t + kLineUs)), static_cast<u32>((live + 1) & 0xFF));

    // With the alarm bit clear a write reaches the counter again.
    b.write(15, 0x00, t);
    b.write(10, 0xAA, t);
    CHECK_EQ(byte(b.read(10, t + u64{1000} * kLineUs)), 0xAAu);
}

void pra_a_keeps_only_two_bits() {
    Cia a;
    a.reset(CiaId::A);
    CHECK_EQ(byte(a.read(0, 0)), 0xFCu);
    a.write(0, 0x02, 0);
    CHECK_EQ(byte(a.read(0, 0)), 0xFEu);
    a.write(0, 0xFF, 0);
    CHECK_EQ(byte(a.read(0, 0)), 0xFFu);
    a.write(0, 0x04, 0);
    CHECK_EQ(byte(a.read(0, 0)), 0xFCu);
}

void cia_b_pra_is_a_plain_shadow() {
    Cia b;
    b.reset(CiaId::B);
    CHECK_EQ(byte(b.read(0, 0)), 0u);
    b.write(0, 0x42, 0);
    CHECK_EQ(byte(b.read(0, 0)), 0x42u);
}

void other_registers_read_back_what_was_written() {
    Cia a;
    a.reset(CiaId::A);
    for (u32 reg = 1; reg < 16; ++reg) {
        if (reg >= 8 && reg <= 10) {
            continue;
        }
        a.write(reg, static_cast<u8>(0x40 + reg), 0);
        CHECK_EQ(byte(a.read(reg, 0)), 0x40u + reg);
    }
}

}  // namespace

int main() {
    tod_counts_frames_on_a_and_lines_on_b();
    reading_the_high_byte_latches_the_value();
    tod_wraps_at_24_bits();
    writes_stop_and_restart_the_counter();
    writes_while_running_replace_a_byte();
    the_alarm_bit_keeps_writes_off_the_counter();
    pra_a_keeps_only_two_bits();
    cia_b_pra_is_a_plain_shadow();
    other_registers_read_back_what_was_written();
    return check::finish("test_cia");
}
