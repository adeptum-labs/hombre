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

}  // namespace

int main() {
    a_quiet_machine_may_slow_its_boot_tick();
    each_condition_alone_stops_the_slowing();
    input_keeps_the_tick_normal_for_half_a_second();
    network_traffic_keeps_the_tick_normal_for_half_a_second();
    a_deadline_within_the_slow_tick_keeps_the_tick_normal();
    return check::finish("test_idle_pace");
}
