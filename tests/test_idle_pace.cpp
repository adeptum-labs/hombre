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
#include "idle_pace.hpp"

using namespace hombre;

namespace {

IdleQuiet quiet() {
    return IdleQuiet{true, false, false, false, false, false, 10000000, 0, ~u64{0}, 0};
}

void a_quiet_machine_may_slow_its_boot_tick() {
    CHECK(boot_tick_may_slow(quiet()));
}

void each_condition_alone_stops_the_slowing() {
    IdleQuiet busy = quiet();
    busy.all_cores_idle = false;
    CHECK(!boot_tick_may_slow(busy));

    IdleQuiet display = quiet();
    display.display_taken = true;
    CHECK(!boot_tick_may_slow(display));

    IdleQuiet sound = quiet();
    sound.sound = true;
    CHECK(!boot_tick_may_slow(sound));

    IdleQuiet interrupts = quiet();
    interrupts.interrupts_owned = true;
    CHECK(!boot_tick_may_slow(interrupts));

    IdleQuiet monitor = quiet();
    monitor.monitor_open = true;
    CHECK(!boot_tick_may_slow(monitor));

    IdleQuiet key = quiet();
    key.keys_held = true;
    CHECK(!boot_tick_may_slow(key));
}

void input_keeps_the_tick_normal_for_half_a_second() {
    IdleQuiet q = quiet();
    q.now_us = 10000000;
    q.last_input_us = q.now_us - 499999;
    CHECK(!boot_tick_may_slow(q));
    q.last_input_us = q.now_us - 500000;
    CHECK(boot_tick_may_slow(q));
}

void network_traffic_keeps_the_tick_normal_for_half_a_second() {
    IdleQuiet q = quiet();
    q.last_network_us = q.now_us - 499999;
    CHECK(!boot_tick_may_slow(q));
    q.last_network_us = q.now_us - 500000;
    CHECK(boot_tick_may_slow(q));
}

void a_deadline_within_the_slow_tick_keeps_the_tick_normal() {
    IdleQuiet q = quiet();
    q.now_us = 10000000;
    q.next_deadline_us = q.now_us + 11000;
    CHECK(!boot_tick_may_slow(q));
    q.next_deadline_us = q.now_us + 11001;
    CHECK(boot_tick_may_slow(q));
}

constexpr u64 kNoEnd = ~u64{0};
constexpr u64 kNow = 10000000;
constexpr u64 kMargin = 250;
constexpr u64 kToTick = 800;

IdleHaltPlan halt_plan(bool boot_display, u64 until_us, u64 to_tick_us, bool tick_known) {
    return boot_halt_plan(boot_display, kNow, until_us, to_tick_us, tick_known, kMargin);
}

void a_wait_without_an_end_halts_to_the_next_interrupt() {
    CHECK_EQ(halt_plan(true, kNoEnd, kToTick, true), IdleHaltPlan::HaltToInterrupt);
    CHECK_EQ(halt_plan(false, kNoEnd, kToTick, true), IdleHaltPlan::HaltToInterrupt);
}

void an_unknown_tick_spins_a_wait_without_an_end() {
    CHECK_EQ(halt_plan(true, kNoEnd, 0, false), IdleHaltPlan::Spin);
    CHECK_EQ(halt_plan(false, kNoEnd, 0, false), IdleHaltPlan::Spin);
}

void the_boot_display_halts_to_the_tick_only_for_ends_beyond_it() {
    CHECK_EQ(halt_plan(true, kNow + kToTick + kMargin + 1, kToTick, true),
             IdleHaltPlan::HaltToInterrupt);
    CHECK_EQ(halt_plan(true, kNow + kToTick + kMargin, kToTick, true), IdleHaltPlan::Spin);
    CHECK_EQ(halt_plan(true, kNow + kToTick + kMargin + 1, kToTick, false), IdleHaltPlan::Spin);
    CHECK_EQ(halt_plan(true, kNow + kToTick, kToTick, true), IdleHaltPlan::Spin);
    CHECK_EQ(halt_plan(true, kNow + kMargin + 1, kToTick, true), IdleHaltPlan::Spin);
}

void away_from_the_boot_display_a_wait_with_an_end_uses_a_one_shot() {
    CHECK_EQ(halt_plan(false, kNow + kToTick + kMargin + 1, kToTick, true),
             IdleHaltPlan::HaltOneShot);
    CHECK_EQ(halt_plan(false, kNow + kMargin + 1, kToTick, true), IdleHaltPlan::HaltOneShot);
    CHECK_EQ(halt_plan(false, kNow + kMargin + 1, 0, false), IdleHaltPlan::HaltOneShot);
    CHECK_EQ(halt_plan(false, kNow + kMargin, kToTick, true), IdleHaltPlan::Spin);
    CHECK_EQ(halt_plan(false, kNow + kMargin - 1, kToTick, true), IdleHaltPlan::Spin);
}

PaceHaltPlan pace_plan(bool boot_display, u64 until_us, u64 to_tick_us, bool tick_known) {
    return pace_halt_plan(boot_display, kNow, until_us, to_tick_us, tick_known);
}

void a_pace_halt_too_short_to_time_is_refused() {
    CHECK_EQ(pace_plan(false, kNow + kPaceShortestHaltUs, kToTick, true), PaceHaltPlan::Refuse);
    CHECK_EQ(pace_plan(true, kNow + kPaceShortestHaltUs, kToTick, true), PaceHaltPlan::Refuse);
    CHECK_EQ(pace_plan(false, kNow, kToTick, true), PaceHaltPlan::Refuse);
    CHECK_EQ(pace_plan(false, kNow + kPaceShortestHaltUs + 1, kToTick, true),
             PaceHaltPlan::HaltOneShot);
}

void the_boot_display_pace_halts_only_to_its_tick() {
    CHECK_EQ(pace_plan(true, kNow + kToTick, kToTick, true), PaceHaltPlan::HaltToInterrupt);
    CHECK_EQ(pace_plan(true, kNow + kToTick - 1, kToTick, true), PaceHaltPlan::Refuse);
    CHECK_EQ(pace_plan(true, kNow + kToTick + kMargin, kToTick, false), PaceHaltPlan::Refuse);
    CHECK_EQ(pace_plan(true, kNow + kPaceShortestHaltUs + 1, 1, true),
             PaceHaltPlan::HaltToInterrupt);
}

void away_from_the_boot_display_a_pace_halt_uses_a_one_shot() {
    CHECK_EQ(pace_plan(false, kNow + kToTick, kToTick, true), PaceHaltPlan::HaltOneShot);
    CHECK_EQ(pace_plan(false, kNow + kToTick, kToTick, false), PaceHaltPlan::HaltOneShot);
    CHECK_EQ(pace_plan(false, kNow + kToTick + kMargin, 0, false), PaceHaltPlan::HaltOneShot);
}

}  // namespace

int main() {
    a_quiet_machine_may_slow_its_boot_tick();
    each_condition_alone_stops_the_slowing();
    input_keeps_the_tick_normal_for_half_a_second();
    network_traffic_keeps_the_tick_normal_for_half_a_second();
    a_deadline_within_the_slow_tick_keeps_the_tick_normal();
    a_wait_without_an_end_halts_to_the_next_interrupt();
    an_unknown_tick_spins_a_wait_without_an_end();
    the_boot_display_halts_to_the_tick_only_for_ends_beyond_it();
    away_from_the_boot_display_a_wait_with_an_end_uses_a_one_shot();
    a_pace_halt_too_short_to_time_is_refused();
    the_boot_display_pace_halts_only_to_its_tick();
    away_from_the_boot_display_a_pace_halt_uses_a_one_shot();
    return check::finish("test_idle_pace");
}
