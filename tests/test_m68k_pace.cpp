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

#include <initializer_list>

#include "check.hpp"
#include "m68k_pace.hpp"

using namespace hombre;
using namespace hombre::m68k;

namespace {

constexpr u32 kPal68000 = 7093790;
constexpr u32 kNtsc68000 = 7159090;
constexpr u32 kPal68020 = 14187580;
constexpr u32 kNtsc68020 = 14318180;

void the_lead_is_the_charged_time_over_the_elapsed_time() {
    for (u32 hz : {kPal68000, kNtsc68000, kPal68020, kNtsc68020}) {
        CHECK_EQ(pace_us(hz, hz), u64{1000000});
    }
    PaceClock c{1000000, 7094, kPal68000};
    CHECK_EQ(pace_us(7094, kPal68000), u64{1000});
    CHECK_EQ(pace_lead_us(c, 1000000), i64{1000});
    CHECK_EQ(pace_lead_us(c, 1000400), i64{600});
    CHECK_EQ(pace_lead_us(c, 1001000), i64{0});
    CHECK_EQ(pace_lead_us(c, 1001500), i64{-500});
    CHECK_EQ(pace_lead_us(c, 999000), i64{1000});
}

void a_fresh_clock_starts_at_now() {
    PaceClock c{};
    pace_start(c, kPal68000, 5000000);
    CHECK_EQ(c.epoch_us, u64{5000000});
    CHECK_EQ(c.cycles, u64{0});
    CHECK_EQ(c.hz, kPal68000);

    PaceClock no_epoch{0, 12345, kPal68000};
    pace_start(no_epoch, kNtsc68000, 7000);
    CHECK_EQ(no_epoch.epoch_us, u64{7000});
    CHECK_EQ(no_epoch.cycles, u64{0});
    CHECK_EQ(no_epoch.hz, kNtsc68000);

    PaceClock no_hz{4000, 12345, 0};
    pace_start(no_hz, kPal68020, 8000);
    CHECK_EQ(no_hz.epoch_us, u64{8000});
    CHECK_EQ(no_hz.cycles, u64{0});
    CHECK_EQ(no_hz.hz, kPal68020);
}

void the_same_clock_keeps_its_exact_state() {
    PaceClock c{5000, 7093791, kPal68000};
    pace_start(c, kPal68000, 9000);
    CHECK_EQ(c.epoch_us, u64{5000});
    CHECK_EQ(c.cycles, u64{7093791});
    CHECK_EQ(c.hz, kPal68000);
}

void a_clock_change_keeps_the_lead() {
    PaceClock ntsc{1000000, 7094, kPal68000};
    CHECK_EQ(pace_lead_us(ntsc, 1000000), i64{1000});
    pace_start(ntsc, kNtsc68000, 1000000);
    CHECK_EQ(ntsc.epoch_us, u64{1000000});
    CHECK_EQ(ntsc.cycles, u64{1000} * kNtsc68000 / 1000000);
    CHECK_EQ(ntsc.hz, kNtsc68000);
    CHECK_EQ(pace_lead_us(ntsc, 1000000), i64{999});

    PaceClock faster{2000000, 7094, kPal68000};
    pace_start(faster, kPal68020, 2000000);
    CHECK_EQ(faster.epoch_us, u64{2000000});
    CHECK_EQ(faster.cycles, u64{1000} * kPal68020 / 1000000);
    CHECK_EQ(faster.hz, kPal68020);
    CHECK_EQ(pace_lead_us(faster, 2000000), i64{999});

    PaceClock elapsed{1000000, 7094, kPal68000};
    pace_start(elapsed, kPal68020, 1000300);
    CHECK_EQ(elapsed.epoch_us, u64{1000300});
    CHECK_EQ(elapsed.cycles, u64{700} * kPal68020 / 1000000);
    CHECK_EQ(pace_lead_us(elapsed, 1000300), i64{699});
}

void a_clock_change_while_behind_starts_fresh() {
    PaceClock behind{1000000, 7094, kPal68000};
    pace_start(behind, kNtsc68000, 1001500);
    CHECK_EQ(behind.epoch_us, u64{1001500});
    CHECK_EQ(behind.cycles, u64{0});
    CHECK_EQ(behind.hz, kNtsc68000);

    PaceClock level{1000000, 7094, kPal68000};
    pace_start(level, kNtsc68000, 1001000);
    CHECK_EQ(level.epoch_us, u64{1001000});
    CHECK_EQ(level.cycles, u64{0});
    CHECK_EQ(level.hz, kNtsc68000);
}

void a_clock_more_than_two_ms_behind_is_rebased() {
    PaceClock c{5000, 7094, kPal68000};
    const u64 two_ms_behind = 5000 + 1000 + 2000;
    CHECK_EQ(pace_lead_us(c, two_ms_behind), i64{-2000});
    CHECK_EQ(pace_look(c, two_ms_behind, ~u64{0}), u64{0});
    CHECK_EQ(c.epoch_us, u64{5000});
    CHECK_EQ(c.cycles, u64{7094});

    const u64 behind = two_ms_behind + 1;
    CHECK_EQ(pace_lead_us(c, behind), i64{-2001});
    CHECK_EQ(pace_look(c, behind, kPaceAheadUs), u64{0});
    CHECK_EQ(c.epoch_us, behind);
    CHECK_EQ(c.cycles, u64{0});
    CHECK_EQ(c.hz, kPal68000);
    CHECK_EQ(pace_lead_us(c, behind), i64{0});
}

void a_long_lead_is_capped_at_twenty_ms() {
    for (u32 hz : {kPal68000, kNtsc68000, kPal68020, kNtsc68020}) {
        PaceClock c{1000, hz, hz};
        CHECK_EQ(pace_lead_us(c, 1000), i64{1000000});
        CHECK_EQ(pace_look(c, 1000, ~u64{0}), u64{0});
        CHECK_EQ(pace_lead_us(c, 1000), static_cast<i64>(kPaceDebtUs));
        CHECK_EQ(pace_us(c.cycles, hz), kPaceDebtUs);
        CHECK_EQ(c.epoch_us + pace_us(c.cycles, hz), u64{21000});

        const u64 capped = c.cycles;
        CHECK_EQ(pace_look(c, 1000, ~u64{0}), u64{0});
        CHECK_EQ(c.cycles, capped);
        CHECK_EQ(pace_lead_us(c, 11000), i64{10000});
        CHECK_EQ(pace_look(c, 11000, kPaceAheadUs), u64{21000});
    }

    PaceClock elapsed{1000, kPal68000, kPal68000};
    CHECK_EQ(pace_lead_us(elapsed, 6000), i64{995000});
    CHECK_EQ(pace_look(elapsed, 6000, ~u64{0}), u64{0});
    CHECK_EQ(pace_lead_us(elapsed, 6000), static_cast<i64>(kPaceDebtUs));
    CHECK_EQ(elapsed.epoch_us + pace_us(elapsed.cycles, kPal68000), u64{26000});
}

void folding_a_second_keeps_the_due_time() {
    const u64 hz = kPal68000;
    PaceClock c{1000, hz + 10000, kPal68000};
    const u64 now = 1000 + 1000000 + 1409 - 1000;
    CHECK_EQ(pace_lead_us(c, now), i64{1000});
    CHECK_EQ(pace_look(c, now, u64{1000}), u64{0});
    CHECK_EQ(c.epoch_us, u64{1001000});
    CHECK_EQ(c.cycles, u64{10000});
    CHECK_EQ(c.epoch_us + pace_us(c.cycles, kPal68000), u64{1002409});
    CHECK_EQ(pace_look(c, now, u64{999}), u64{1002409});
}

void a_look_returns_the_due_time_only_past_its_limit() {
    PaceClock c{1000000, 7094, kPal68000};
    const u64 due = 1001000;
    const u64 now = 1000499;
    CHECK_EQ(pace_lead_us(c, now), i64{501});
    CHECK_EQ(pace_look(c, now, kPaceAheadUs), due);
    CHECK_EQ(pace_look(c, now, u64{501}), u64{0});
    CHECK_EQ(pace_look(c, now, kPaceAccessUs), due);
    CHECK_EQ(pace_look(c, now, u64{0}), due);
    CHECK_EQ(pace_look(c, now, ~u64{0}), u64{0});
    CHECK_EQ(pace_lead_us(c, 1000500), i64{500});
    CHECK_EQ(pace_look(c, 1000500, kPaceAheadUs), u64{0});
}

void settling_keeps_a_lead_and_drops_a_debt() {
    PaceClock ahead{1000, 7094, kPal68000};
    pace_settle(ahead, 1500);
    CHECK_EQ(ahead.epoch_us, u64{1000});
    CHECK_EQ(ahead.cycles, u64{7094});
    CHECK_EQ(ahead.hz, kPal68000);

    PaceClock future{5000, 7094, kPal68000};
    pace_settle(future, 4000);
    CHECK_EQ(future.epoch_us, u64{5000});
    CHECK_EQ(future.cycles, u64{7094});

    PaceClock level{1000, 7094, kPal68000};
    pace_settle(level, 2000);
    CHECK_EQ(level.epoch_us, u64{2000});
    CHECK_EQ(level.cycles, u64{0});
    CHECK_EQ(level.hz, kPal68000);

    PaceClock behind{1000, 7094, kPal68000};
    pace_settle(behind, 2500);
    CHECK_EQ(behind.epoch_us, u64{2500});
    CHECK_EQ(behind.cycles, u64{0});
    CHECK_EQ(behind.hz, kPal68000);
}

void an_hour_at(u32 hz) {
    constexpr u64 kStart = 1000000;
    constexpr u64 kTargetLead = 300;
    constexpr u64 kHourUs = 3600ull * 1000000;
    PaceClock c{kStart, 0, hz};
    u64 charged = 0;
    u64 elapsed_exact = 0;
    u64 next_look = kPaceCheckCycles;
    u32 state = 0x12345678;
    while (elapsed_exact < kHourUs) {
        state = state * 1664525u + 1013904223u;
        const u64 cost = 4 + (state >> 17) % 32764;
        charged += cost;
        c.cycles += cost;
        elapsed_exact = charged * 1000000 / hz;
        const u64 offset = elapsed_exact > kTargetLead ? elapsed_exact - kTargetLead : 0;
        const u64 now = kStart + offset;
        if (c.cycles >= next_look) {
            CHECK_EQ(pace_look(c, now, ~u64{0}), u64{0});
            next_look = c.cycles + kPaceCheckCycles;
        }
        const u64 total_due = kStart + elapsed_exact;
        CHECK_EQ(c.epoch_us + pace_us(c.cycles, hz), total_due);
        const u64 reference_now = now > c.epoch_us ? now : c.epoch_us;
        CHECK_EQ(pace_lead_us(c, now),
                 static_cast<i64>(total_due) - static_cast<i64>(reference_now));
    }
    const u64 now = kStart + elapsed_exact - kTargetLead;
    CHECK_EQ(pace_look(c, now, ~u64{0}), u64{0});
    CHECK(c.cycles < hz);
    const u64 total_due = kStart + elapsed_exact;
    CHECK_EQ(c.epoch_us + pace_us(c.cycles, hz), total_due);
    const u64 reference_now = now > c.epoch_us ? now : c.epoch_us;
    CHECK_EQ(pace_lead_us(c, now),
             static_cast<i64>(total_due) - static_cast<i64>(reference_now));
}

void an_hour_of_blocks_folds_to_the_exact_lead() {
    an_hour_at(kPal68000);
    an_hour_at(kPal68020);
}

void a_68000_block_pays_its_bus_slots() {
    CHECK_EQ(lanes(1, 2, 3), u64{0x0003'0000'0200'0001});
    CHECK_EQ(fold_cycles(lanes(0, 2, 2), CpuModel::M68000, kBusFreeOne), u64{10});
    CHECK_EQ(fold_cycles(lanes(0, 0, 2), CpuModel::M68000, kBusFreeOne), u64{8});
    CHECK_EQ(fold_cycles(lanes(0, 2, 2), CpuModel::M68000, 436), u64{24});
    CHECK_EQ(fold_cycles(lanes(0, 0, 2), CpuModel::M68000, 436), u64{19});
}

void the_numerator_of_a_loop_does_not_round_per_turn() {
    const u64 one_turn = fold_numerator(lanes(0, 2, 2), CpuModel::M68000, 436);
    CHECK_EQ(one_turn, u64{10240});
    CHECK_EQ(one_turn * 61441, u64{629155840});
    CHECK_EQ((one_turn * 61441 + 435) / 436, u64{1443018});
}

void mul_div_is_exact_for_a_product_beyond_64_bits() {
    CHECK_EQ(mul_div(10, 7, 3), u64{23});
    CHECK_EQ(mul_div(720, 1000000, 7093790), u64{101});
    CHECK_EQ(mul_div(u64{1} << 40, 1000000, 3), u64{366503875925333333});
    CHECK_EQ(mul_div(u64{1} << 45, 1000000, 3), u64{11728124029610666666ull});
    // A divisor and a factor whose product does not fit in 64 bits.
    CHECK_EQ(mul_div(900000000000ull, 14318180, 900000000000ull), u64{14318180});
    CHECK_EQ(mul_div(450000000000ull, 14318180, 900000000000ull), u64{7159090});
    CHECK_EQ(mul_div(1, 14318180, 900000000000ull), u64{0});
    CHECK_EQ(mul_div(450000000000000000ull, 14318180, 900000000000000000ull), u64{7159090});
}

void a_68020_pays_eight_cycles_per_chip_slot() {
    for (u32 free : {kBusFreeLeast, 436u, kBusFreeOne}) {
        CHECK_EQ(fold_cycles(lanes(6, 0, 0), CpuModel::M68020, free), u64{6});
    }
    CHECK_EQ(fold_cycles(lanes(0, 0, 1), CpuModel::M68020, kBusFreeOne), u64{8});
}

void the_free_share_is_clamped() {
    const u64 raw = lanes(0, 2, 2);
    const u64 mixed = lanes(100, 10, 2);
    CHECK_EQ(fold_numerator(mixed, CpuModel::M68000, 0), u64{100 * 16 + (10 + 8) * 1024});
    CHECK_EQ(fold_numerator(mixed, CpuModel::M68000, 5000), u64{100 * 1024 + (10 + 8) * 1024});
    CHECK_EQ(fold_cycles(mixed, CpuModel::M68000, 0), u64{100 + 18 * 64});
    CHECK_EQ(fold_cycles(raw, CpuModel::M68000, 0), fold_cycles(raw, CpuModel::M68000, 16));
    CHECK_EQ(fold_cycles(raw, CpuModel::M68000, 5000), fold_cycles(raw, CpuModel::M68000, 1024));
    CHECK_EQ(fold_cycles(raw, CpuModel::M68000, 0), u64{640});
    CHECK_EQ(fold_cycles(raw, CpuModel::M68000, 5000), u64{10});
    CHECK_EQ(fold_numerator(raw, CpuModel::M68000, 0), fold_numerator(raw, CpuModel::M68000, 16));
    CHECK_EQ(fold_numerator(raw, CpuModel::M68000, 5000),
             fold_numerator(raw, CpuModel::M68000, 1024));
}

void lanes_saturate_each_field_without_carrying() {
    const u64 saturated_plain = lanes(0x2000000, 0, 0);
    CHECK_EQ(saturated_plain & kLanePlain, u64{0xFFFFFF});
    CHECK_EQ(saturated_plain & kLaneStretch, u64{0});
    CHECK_EQ(saturated_plain & kLaneChip, u64{0});
    CHECK_EQ(lanes(0, 0, 0x20000), u64{0xFFFF'0000'0000'0000});
}

}  // namespace

int main() {
    the_lead_is_the_charged_time_over_the_elapsed_time();
    a_fresh_clock_starts_at_now();
    the_same_clock_keeps_its_exact_state();
    a_clock_change_keeps_the_lead();
    a_clock_change_while_behind_starts_fresh();
    a_clock_more_than_two_ms_behind_is_rebased();
    a_long_lead_is_capped_at_twenty_ms();
    folding_a_second_keeps_the_due_time();
    a_look_returns_the_due_time_only_past_its_limit();
    settling_keeps_a_lead_and_drops_a_debt();
    an_hour_of_blocks_folds_to_the_exact_lead();
    a_68000_block_pays_its_bus_slots();
    the_numerator_of_a_loop_does_not_round_per_turn();
    mul_div_is_exact_for_a_product_beyond_64_bits();
    a_68020_pays_eight_cycles_per_chip_slot();
    the_free_share_is_clamped();
    lanes_saturate_each_field_without_carrying();
    return check::finish("test_m68k_pace");
}
