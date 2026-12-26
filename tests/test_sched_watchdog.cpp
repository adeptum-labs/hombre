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
#include "sched_watchdog.hpp"

using namespace hombre;

namespace {

constexpr u64 kStep = 100000;  // a look every 100 ms
constexpr u64 kStart = 5000000;

// Looks every step from `from` for `looks` times; how many tasks were told of,
// with the last in out.
u32 look_for(SchedWatchdog& dog, const Scheduler& s, u64 from, u32 looks,
             SchedWatchdog::Stranded& out, bool held = false) {
    u32 told = 0;
    for (u32 i = 0; i < looks; ++i) {
        told += dog.look(s, held, from + i * kStep, out) ? 1 : 0;
    }
    return told;
}

// A task its creator's processor has to run first, which that processor
// leaves waiting.
Scheduler with_a_bound_task(i32& task) {
    Scheduler s;
    CHECK(s.reserve_cores(2));
    s.init(0x1000);
    s.bind(1);
    task = s.add(0x2000, 0);
    s.bind(0);
    return s;
}

void a_stranded_task_is_told_of_once() {
    i32 task = -1;
    const Scheduler s = with_a_bound_task(task);
    SchedWatchdog dog;
    SchedWatchdog::Stranded out;
    // Ten looks cover 900 ms.
    CHECK_EQ(look_for(dog, s, kStart, 10, out), 0u);
    CHECK_EQ(look_for(dog, s, kStart + 10 * kStep, 30, out), 1u);
    CHECK_EQ(out.slot, static_cast<u32>(task));
    CHECK_EQ(out.task_addr, 0x2000u);
    CHECK_EQ(out.core, 1u);
    CHECK(out.waited_us >= SchedWatchdog::kStrandedUs);
}

void a_task_that_ran_meanwhile_starts_anew() {
    i32 task = -1;
    Scheduler s = with_a_bound_task(task);
    SchedWatchdog dog;
    SchedWatchdog::Stranded out;
    u64 now = kStart;
    for (u32 round = 0; round < 5; ++round) {
        CHECK_EQ(look_for(dog, s, now, 8, out), 0u);
        now += 8 * kStep;
        // Its processor runs it and parks on its stack again.
        s.bind(1);
        CHECK(s.switch_to(task));
        s.park();
        s.bind(0);
    }
}

void what_priority_or_a_state_holds_back_is_not_stranded() {
    SchedWatchdog::Stranded out;
    {
        // A higher task runs.
        i32 task = -1;
        Scheduler s = with_a_bound_task(task);
        const i32 high = s.add(0x3000, 5);
        CHECK(s.switch_to(high));
        SchedWatchdog dog;
        CHECK_EQ(look_for(dog, s, kStart, 40, out), 0u);
    }
    {
        i32 task = -1;
        Scheduler s = with_a_bound_task(task);
        s.suspend(task);
        SchedWatchdog dog;
        CHECK_EQ(look_for(dog, s, kStart, 40, out), 0u);
    }
    {
        // A task any processor may run is nobody's to leave.
        Scheduler s;
        s.init(0x1000);
        const i32 open = s.add(0x2000, 0);
        CHECK(s.switch_to(open));
        CHECK(s.switch_to(0));
        SchedWatchdog dog;
        CHECK_EQ(look_for(dog, s, kStart, 40, out), 0u);
    }
}

void a_gap_or_an_owner_forgets_what_was_seen() {
    i32 task = -1;
    const Scheduler s = with_a_bound_task(task);
    SchedWatchdog::Stranded out;
    {
        SchedWatchdog dog;
        u64 now = kStart;
        for (u32 round = 0; round < 5; ++round) {
            CHECK_EQ(look_for(dog, s, now, 8, out), 0u);
            now += 8 * kStep + SchedWatchdog::kGapUs;
        }
    }
    {
        SchedWatchdog dog;
        u64 now = kStart;
        for (u32 round = 0; round < 5; ++round) {
            CHECK_EQ(look_for(dog, s, now, 8, out), 0u);
            now += 8 * kStep;
            CHECK_EQ(look_for(dog, s, now, 1, out, true), 0u);
            now += kStep;
        }
    }
}

// The boot task, which joined no queue, is not taken for seen before.
void the_first_look_tells_of_nothing() {
    Scheduler s;
    s.init(0x1000);
    s.park();
    SchedWatchdog dog;
    SchedWatchdog::Stranded out;
    CHECK(!dog.look(s, false, kStart, out));
}

}  // namespace

int main() {
    a_stranded_task_is_told_of_once();
    a_task_that_ran_meanwhile_starts_anew();
    what_priority_or_a_state_holds_back_is_not_stranded();
    a_gap_or_an_owner_forgets_what_was_seen();
    the_first_look_tells_of_nothing();
    return check::finish("test_sched_watchdog");
}
