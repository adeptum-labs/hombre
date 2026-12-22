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

#include "check.hpp"
#include "speed_meter.hpp"

using namespace hombre;

namespace {

void speed_sample_never_divides_by_zero() {
    CHECK_EQ(speed_sample(0, 0, 0, 0), 0u);
    CHECK_EQ(speed_sample(1000, 1000, 0, 1000), 0u);
    CHECK_EQ(speed_sample(0, 0, 1000000, 1000), 0u);
    CHECK_EQ(speed_sample(7093790, 0, 1000000, 0), 0u);
}

void the_busy_threshold_gates_unpaced_samples() {
    CHECK_EQ(speed_sample(7093790, 0, 1000000, 49), 0u);
    CHECK_EQ(speed_sample(7093790, 0, 1000000, 50), 1419u);
}

void an_unpaced_sample_scales_with_cycles_and_busy() {
    CHECK_EQ(speed_sample(7093790, 0, 1000000, 1000), 71u);
    CHECK_EQ(speed_sample(7093790, 0, 1000000, 500), 142u);
    CHECK_EQ(speed_sample(709379000, 0, 1000000, 1000), 7094u);
}

void a_paced_sample_ignores_the_busy_share() {
    CHECK_EQ(speed_sample(7093790, 7093790, 1000000, 20), 71u);
    CHECK_EQ(speed_sample(7093790, 7093790, 1000000, 0), 71u);
    CHECK_EQ(speed_sample(2000000, 2000000, 1000000, 20), 20u);
    CHECK_EQ(speed_sample(2000000, 1000000, 1000000, 500), 20u);
    CHECK_EQ(speed_sample(400000, 400000, 1000000, 1000), 0u);
    CHECK_EQ(speed_sample(500000, 500000, 1000000, 1000), 5u);
}

void cycles_just_under_half_paced_count_as_unpaced() {
    CHECK_EQ(speed_sample(2000000, 999999, 1000000, 500), 40u);
    CHECK_EQ(speed_sample(2000000, 999999, 1000000, 20), 0u);
}

void busy_above_whole_counts_as_whole() {
    CHECK_EQ(speed_sample(7093790, 0, 1000000, 2000), 71u);
    CHECK_EQ(speed_sample(4000000, 0, 1000000, 1000), 40u);
    CHECK_EQ(speed_sample(4000000, 0, 1000000, 1500), 40u);
    CHECK_EQ(speed_sample(4000000, 0, 1000000, 0xFFFFFFFFu), 40u);
}

void huge_samples_saturate() {
    constexpr u64 kBoundCycles = u64{1} << 43;
    CHECK_EQ(speed_sample(kBoundCycles, kBoundCycles, 1, 1000), 0xFFFFFFFFu);
    CHECK_EQ(speed_sample(kBoundCycles, 0, 1, 1000), 0xFFFFFFFFu);
}

void the_first_call_notes_the_counters_and_the_window_waits_a_second() {
    SpeedMeter meter;
    CHECK_EQ(meter.tenths(), 0u);
    CHECK_EQ(meter.update(100000000, 0, 0, 1000), 0u);
    CHECK_EQ(meter.update(150000000, 0, 500000, 1000), 0u);
    CHECK_EQ(meter.update(250000000, 0, 1000000, 1000), 1500u);
    CHECK_EQ(meter.tenths(), 1500u);
}

void smoothing_moves_in_steps_towards_the_sample_and_reaches_it() {
    SpeedMeter meter;
    CHECK_EQ(meter.update(0, 0, 0, 1000), 0u);
    CHECK_EQ(meter.update(100000000, 0, 1000000, 1000), 1000u);
    u64 cycles = 300000000;
    u64 now = 2000000;
    CHECK_EQ(meter.update(cycles, 0, now, 1000), 1250u);
    for (u32 turns = 0; meter.tenths() < 2000u && turns < 1000u; ++turns) {
        cycles += 200000000;
        now += 1000000;
        const u32 before = meter.tenths();
        CHECK(meter.update(cycles, 0, now, 1000) > before);
    }
    CHECK_EQ(meter.tenths(), 2000u);
    cycles += 200000000;
    now += 1000000;
    CHECK_EQ(meter.update(cycles, 0, now, 1000), 2000u);
}

void an_idle_window_clears_the_figure_and_the_next_starts_from_the_sample() {
    SpeedMeter meter;
    CHECK_EQ(meter.update(0, 0, 0, 1000), 0u);
    CHECK_EQ(meter.update(100000000, 0, 1000000, 1000), 1000u);
    CHECK_EQ(meter.update(300000000, 0, 2000000, 0), 0u);
    CHECK_EQ(meter.tenths(), 0u);
    CHECK_EQ(meter.update(500000000, 0, 3000000, 1000), 2000u);
}

void a_restart_forgets_the_figure_and_starts_a_window() {
    SpeedMeter meter;
    CHECK_EQ(meter.update(0, 0, 0, 1000), 0u);
    CHECK_EQ(meter.update(100000000, 0, 1000000, 1000), 1000u);
    meter.restart();
    CHECK_EQ(meter.tenths(), 0u);
    CHECK_EQ(meter.update(150000000, 0, 1500000, 1000), 0u);
    CHECK_EQ(meter.update(200000000, 0, 2000000, 1000), 0u);
    CHECK_EQ(meter.update(300000000, 0, 3000000, 1000), 1000u);
}

void a_restart_after_a_paced_run_shows_the_unpaced_figure_after_one_window() {
    SpeedMeter meter;
    CHECK_EQ(meter.update(0, 0, 0, 1000), 0u);
    CHECK_EQ(meter.update(100000000, 100000000, 1000000, 1000), 1000u);
    meter.restart();
    CHECK_EQ(meter.tenths(), 0u);
    CHECK_EQ(meter.update(200000000, 200000000, 2000000, 1000), 0u);
    CHECK_EQ(meter.update(400000000, 200000000, 3000000, 1000), 2000u);
}

void a_stale_gap_starts_over() {
    SpeedMeter meter;
    CHECK_EQ(meter.update(100000000, 0, 0, 1000), 0u);
    CHECK_EQ(meter.update(200000000, 0, 1000000, 1000), 1000u);
    CHECK_EQ(meter.update(400000000, 0, 6000001, 1000), 0u);
    CHECK_EQ(meter.tenths(), 0u);
    CHECK_EQ(meter.update(600000000, 0, 7000001, 1000), 2000u);
}

void a_counter_that_went_back_starts_over() {
    SpeedMeter meter;
    CHECK_EQ(meter.update(100000000, 0, 0, 1000), 0u);
    CHECK_EQ(meter.update(200000000, 0, 1000000, 1000), 1000u);
    CHECK_EQ(meter.update(50000000, 0, 2000000, 1000), 0u);
    CHECK_EQ(meter.tenths(), 0u);
    CHECK_EQ(meter.update(250000000, 0, 3000000, 1000), 2000u);

    SpeedMeter paced;
    CHECK_EQ(paced.update(100000000, 100000000, 0, 1000), 0u);
    CHECK_EQ(paced.update(200000000, 200000000, 1000000, 1000), 1000u);
    CHECK_EQ(paced.update(300000000, 199999999, 2000000, 1000), 0u);
    CHECK_EQ(paced.tenths(), 0u);
    CHECK_EQ(paced.update(400000000, 300000000, 3000000, 1000), 1000u);
}

void a_window_of_4999999_us_is_used_and_one_of_5000001_is_not() {
    SpeedMeter used;
    CHECK_EQ(used.update(0, 0, 0, 1000), 0u);
    CHECK_EQ(used.update(499999900, 0, 4999999, 1000), 1000u);

    SpeedMeter edge;
    CHECK_EQ(edge.update(0, 0, 0, 1000), 0u);
    CHECK_EQ(edge.update(500000000, 0, 5000000, 1000), 1000u);

    SpeedMeter stale;
    CHECK_EQ(stale.update(0, 0, 0, 1000), 0u);
    CHECK_EQ(stale.update(500000100, 0, 5000001, 1000), 0u);
    CHECK_EQ(stale.tenths(), 0u);
}

}

int main() {
    speed_sample_never_divides_by_zero();
    the_busy_threshold_gates_unpaced_samples();
    an_unpaced_sample_scales_with_cycles_and_busy();
    a_paced_sample_ignores_the_busy_share();
    cycles_just_under_half_paced_count_as_unpaced();
    busy_above_whole_counts_as_whole();
    huge_samples_saturate();
    the_first_call_notes_the_counters_and_the_window_waits_a_second();
    smoothing_moves_in_steps_towards_the_sample_and_reaches_it();
    an_idle_window_clears_the_figure_and_the_next_starts_from_the_sample();
    a_restart_forgets_the_figure_and_starts_a_window();
    a_restart_after_a_paced_run_shows_the_unpaced_figure_after_one_window();
    a_stale_gap_starts_over();
    a_counter_that_went_back_starts_over();
    a_window_of_4999999_us_is_used_and_one_of_5000001_is_not();
    return check::finish("test_speed_meter");
}