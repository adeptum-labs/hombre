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
#include "poll_gate.hpp"

using namespace hombre;

namespace {

constinit PollGate shared_gate{};

void the_first_call_is_due_and_idle_polls_wait_for_the_interval() {
    PollGate gate;
    constexpr u64 start = 100;
    CHECK(gate.due(start));
    CHECK(!gate.due(start));
    CHECK(!gate.due(start + PollGate::kIdleUs - 1));
    CHECK(gate.due(start + PollGate::kIdleUs));
    CHECK(!gate.due(start + PollGate::kIdleUs + 1));
    CHECK(gate.due(start + 2 * PollGate::kIdleUs));
}

void a_clock_that_does_not_run_leaves_every_call_due() {
    PollGate gate;
    CHECK(gate.due(0));
    CHECK(gate.due(0));
}

void a_hundred_hertz_tick_polls_every_time() {
    PollGate gate;
    CHECK(gate.due(0));
    CHECK(gate.due(10000));
    CHECK(gate.due(20000));
    CHECK(gate.due(30000));
}

void activity_polls_on_every_call_for_a_second() {
    PollGate gate;
    CHECK(gate.due(1000));
    gate.note_activity(1000);
    CHECK(gate.due(1001));
    CHECK(gate.due(1002));
    CHECK(gate.due(5000));
    CHECK(gate.due(1'000'999));
    CHECK(!gate.due(1'001'000));
    CHECK(!gate.due(1'000'999 + PollGate::kIdleUs - 1));
    CHECK(gate.due(1'000'999 + PollGate::kIdleUs));
}

void refreshed_activity_extends_the_second() {
    PollGate gate;
    CHECK(gate.due(100));
    gate.note_activity(100);
    CHECK(gate.due(500'000));
    gate.note_activity(500'000);
    CHECK(gate.due(1'499'999));
    CHECK(!gate.due(1'500'000));
}

void a_constant_initialised_gate_starts_due() {
    CHECK(shared_gate.due(5));
    CHECK(!shared_gate.due(6));
}

}

int main() {
    a_clock_that_does_not_run_leaves_every_call_due();
    the_first_call_is_due_and_idle_polls_wait_for_the_interval();
    a_hundred_hertz_tick_polls_every_time();
    activity_polls_on_every_call_for_a_second();
    refreshed_activity_extends_the_second();
    a_constant_initialised_gate_starts_due();
    return check::finish("test_poll_gate");
}
