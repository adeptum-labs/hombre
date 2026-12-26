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
#include "failing_memory.hpp"
#include "cpu_meter.hpp"
#include "sched.hpp"

using namespace hombre;

namespace {

constexpr u32 kCores = 8;

// A meter with room for the processors and the slots the tests sample.
struct Meter : CpuMeter {
    explicit Meter(u32 cores = kCores) { CHECK(reserve_cores(cores) && reserve(63)); }
};

// Samples of processor 0, whose ticks close the window.
void take_samples(CpuMeter& meter, u32 count, i32 slot, u32 task_addr, bool idle) {
    for (u32 i = 0; i < count; ++i) {
        meter.sample(0, slot, task_addr, idle);
    }
}

void empty_meter() {
    Meter meter;
    CHECK_EQ(meter.busy_permille(0), 0u);
    CHECK_EQ(meter.task_permille(0, 0x1000), 0u);
    CHECK_EQ(meter.task_permille(64, 0x1000), 0u);
}

void partial_window() {
    Meter meter;
    take_samples(meter, 250, 0, 0x1000, false);
    take_samples(meter, 250, 1, 0x2000, true);
    CHECK_EQ(meter.busy_permille(0), 500u);
    CHECK_EQ(meter.task_permille(0, 0x1000), 500u);
    CHECK_EQ(meter.task_permille(1, 0x2000), 0u);
}

void full_window_with_idle_and_two_tasks() {
    Meter meter;
    take_samples(meter, 400, 0, 0x1000, false);
    take_samples(meter, 350, 1, 0x2000, false);
    take_samples(meter, 250, 0, 0x1000, true);
    CHECK_EQ(meter.busy_permille(0), 750u);
    CHECK_EQ(meter.task_permille(0, 0x1000), 400u);
    CHECK_EQ(meter.task_permille(1, 0x2000), 350u);
    CHECK_EQ(meter.task_permille(0, 0x2000), 0u);
}

void published_window_stays_while_next_fills() {
    Meter meter;
    take_samples(meter, 700, 0, 0x1000, false);
    take_samples(meter, 300, 0, 0x1000, true);
    CHECK_EQ(meter.busy_permille(0), 700u);
    CHECK_EQ(meter.task_permille(0, 0x1000), 700u);

    take_samples(meter, 100, 0, 0x1000, true);
    CHECK_EQ(meter.busy_permille(0), 700u);
    CHECK_EQ(meter.task_permille(0, 0x1000), 700u);

    take_samples(meter, 900, 0, 0x1000, false);
    CHECK_EQ(meter.busy_permille(0), 900u);
    CHECK_EQ(meter.task_permille(0, 0x1000), 900u);
}

void slot_reuse_by_another_task() {
    Meter meter;
    take_samples(meter, 500, 0, 0x1000, false);
    take_samples(meter, 500, 1, 0x2000, false);
    CHECK_EQ(meter.task_permille(0, 0x1000), 500u);

    // The slot now runs a new task: the old identity and both counts restart,
    // so there is no full-window figure for the new task until the next one.
    take_samples(meter, 1, 0, 0x3000, false);
    CHECK_EQ(meter.task_permille(0, 0x1000), 0u);
    CHECK_EQ(meter.task_permille(0, 0x3000), 0u);

    // The next window counts only the samples since the new task appeared.
    take_samples(meter, 999, 1, 0x2000, false);
    CHECK_EQ(meter.task_permille(0, 0x1000), 0u);
    CHECK_EQ(meter.task_permille(0, 0x3000), 1u);
    CHECK_EQ(meter.task_permille(1, 0x2000), 999u);
}

void out_of_range_slot() {
    Meter meter;
    meter.sample(0, 64, 0x1000, false);
    meter.sample(0, -1, 0x1000, false);
    CHECK_EQ(meter.busy_permille(0), 1000u);
    CHECK_EQ(meter.task_permille(0, 0x1000), 0u);
    CHECK_EQ(meter.task_permille(64, 0x1000), 0u);

    take_samples(meter, 2, 0, 0x1000, true);
    CHECK_EQ(meter.busy_permille(0), 500u);
}

// One tick of each of the first Cores processors, count times, processor 0's
// last: processor n runs the task at 0x1000 * (slot + 1) in slots[n], or halts
// for a slot of -1.
template <u32 Cores>
void tick_cores(CpuMeter& meter, u32 count, const i32 (&slots)[Cores]) {
    for (u32 i = 0; i < count; ++i) {
        for (u32 core = Cores; core-- > 0;) {
            const i32 slot = slots[core];
            meter.sample(core, slot, slot < 0 ? 0 : 0x1000u * static_cast<u32>(slot + 1),
                         slot < 0);
        }
    }
}

void each_processor_has_its_own_load() {
    Meter meter;
    tick_cores<4>(meter, 500, {-1, 1, -1, 3});
    tick_cores<4>(meter, 500, {-1, 1, 2, -1});
    CHECK_EQ(meter.busy_permille(0), 0u);
    CHECK_EQ(meter.busy_permille(1), 1000u);
    CHECK_EQ(meter.busy_permille(2), 500u);
    CHECK_EQ(meter.busy_permille(3), 500u);
    CHECK_EQ(meter.busy_permille(4), 0u);
    CHECK_EQ(meter.busy_permille(kCores), 0u);
}

// A task's figure is its share of one processor, so tasks side by side each
// come to the whole.
void tasks_side_by_side_each_have_a_processor() {
    Meter meter;
    tick_cores<4>(meter, 250, {0, 1, 2, 3});
    for (u32 slot = 0; slot < 4; ++slot) {
        CHECK_EQ(meter.task_permille(slot, 0x1000 * (slot + 1)), 1000u);  // running figures
    }
    tick_cores<4>(meter, 750, {0, 1, 2, 3});
    for (u32 slot = 0; slot < 4; ++slot) {
        CHECK_EQ(meter.task_permille(slot, 0x1000 * (slot + 1)), 1000u);
    }
}

// A task that moved between processors in a window has what it ran on both.
void a_task_that_moves_keeps_its_share() {
    Meter meter;
    tick_cores<3>(meter, 300, {-1, 5, -1});
    tick_cores<3>(meter, 200, {-1, -1, 5});
    tick_cores<3>(meter, 500, {-1, -1, -1});
    CHECK_EQ(meter.task_permille(5, 0x6000), 500u);
    CHECK_EQ(meter.busy_permille(1), 300u);
    CHECK_EQ(meter.busy_permille(2), 200u);
}

// A processor whose ticks come slower, as one the host holds back, is measured
// by its own.
void each_processor_is_measured_by_its_own_ticks() {
    Meter meter;
    for (u32 i = 0; i < CpuMeter::kWindowSamples; ++i) {
        if (i % 2 == 0) {
            meter.sample(1, 4, 0x5000, false);
        }
        meter.sample(0, 0, 0x1000, true);
    }
    CHECK_EQ(meter.busy_permille(1), 1000u);
    CHECK_EQ(meter.task_permille(4, 0x5000), 1000u);
}

// Samples that fall at a window's edge cannot make a task more than one
// processor.
void no_task_has_more_than_one_processor() {
    Meter meter;
    meter.sample(1, 4, 0x5000, false);
    meter.sample(2, 4, 0x5000, false);
    tick_cores<1>(meter, CpuMeter::kWindowSamples, {-1});
    CHECK_EQ(meter.task_permille(4, 0x5000), 1000u);
}

// What another processor counted for the task a slot had before is not the new
// one's.
void a_reused_slot_keeps_nothing_from_another_processor() {
    Meter meter;
    for (u32 i = 0; i < 100; ++i) {
        meter.sample(1, 4, 0x5000, false);
        meter.sample(2, 4, 0x6000, false);
    }
    CHECK_EQ(meter.task_permille(4, 0x5000), 0u);
    CHECK_EQ(meter.task_permille(4, 0x6000), 1000u);
    tick_cores<1>(meter, CpuMeter::kWindowSamples, {-1});
    CHECK_EQ(meter.task_permille(4, 0x5000), 0u);
    CHECK_EQ(meter.task_permille(4, 0x6000), 1000u);
}

// A processor whose ticks are slowed while it halts has few samples of that
// time: it is measured against the window, in which it was busy for those of its
// samples that say so.
void a_slowed_processor_is_measured_against_the_window() {
    Meter meter;
    for (u32 i = 0; i < CpuMeter::kWindowSamples; ++i) {
        if (i < 100) {
            meter.sample(1, 4, 0x5000, false);
        } else if (i == 100) {
            meter.slowed(1, true);
        } else if (i % 100 == 0) {
            meter.sample(1, -1, 0, true);
        }
        if (i == 500) {
            CHECK_EQ(meter.busy_permille(1), 200u);  // running figures
            CHECK_EQ(meter.task_permille(4, 0x5000), 200u);
        }
        meter.sample(0, 0, 0x1000, true);
    }
    CHECK_EQ(meter.busy_permille(1), 100u);
    CHECK_EQ(meter.task_permille(4, 0x5000), 100u);
}

// Short halts bring no slow tick at all.
void a_processor_slowed_between_its_busy_samples_is_not_all_busy() {
    Meter meter;
    for (u32 i = 0; i < CpuMeter::kWindowSamples; ++i) {
        if (i % 4 == 0) {
            meter.sample(1, 4, 0x5000, false);
            meter.slowed(1, true);
            meter.slowed(1, false);
        }
        meter.sample(0, 0, 0x1000, true);
    }
    CHECK_EQ(meter.busy_permille(1), 250u);
    CHECK_EQ(meter.task_permille(4, 0x5000), 250u);
}

void a_processor_stays_slowed_from_window_to_window() {
    Meter meter;
    meter.slowed(1, true);
    tick_cores<1>(meter, CpuMeter::kWindowSamples, {-1});
    CHECK_EQ(meter.busy_permille(1), 0u);
    // It goes on halfway through the next one, with no slow tick before.
    for (u32 i = 0; i < CpuMeter::kWindowSamples; ++i) {
        if (i == 500) {
            meter.slowed(1, false);
        }
        if (i >= 500) {
            meter.sample(1, 4, 0x5000, false);
        }
        meter.sample(0, 0, 0x1000, true);
    }
    CHECK_EQ(meter.busy_permille(1), 500u);
    // A window it was not slowed in is measured by its own ticks again.
    for (u32 i = 0; i < CpuMeter::kWindowSamples; ++i) {
        if (i % 2 == 0) {
            meter.sample(1, 4, 0x5000, false);
        }
        meter.sample(0, 0, 0x1000, true);
    }
    CHECK_EQ(meter.busy_permille(1), 1000u);
}

void a_processor_out_of_range_counts_nowhere() {
    Meter meter;
    meter.sample(kCores, 0, 0x1000, false);
    meter.slowed(kCores, true);
    CHECK_EQ(meter.busy_permille(0), 0u);
    CHECK_EQ(meter.task_permille(0, 0x1000), 0u);
}

// A task far past one block of slots is counted once there is room for it,
// and not before.
void slots_are_counted_once_there_is_room() {
    CpuMeter meter;
    take_samples(meter, 500, 200, 0x1000, false);
    CHECK_EQ(meter.task_permille(200, 0x1000), 0u);
    {
        const FailingMemory none(0);
        CHECK(!meter.reserve(200));
    }
    CHECK(meter.reserve(200));
    take_samples(meter, 250, 200, 0x1000, false);
    CHECK_EQ(meter.task_permille(200, 0x1000), 333u);
    take_samples(meter, 250, 200, 0x1000, false);
    CHECK_EQ(meter.task_permille(200, 0x1000), 500u);
}

// Processors in several words of a set and past them, each with its own load,
// and a task that ran on the first and the last of them.
void processors_are_as_many_as_there_was_room_for() {
    constexpr u32 kMany = 200;
    Meter meter(kMany);
    for (u32 i = 0; i < CpuMeter::kWindowSamples; ++i) {
        for (const u32 core : {31u, 32u, 63u, 64u, 128u, kMany - 1}) {
            meter.sample(core, static_cast<i32>(core % 60) + 1, 0x1000 * core,
                         i % 100 >= core / 2);
        }
        meter.sample(kMany - 1, 0, 0x9000000, i >= 250);
        meter.sample(0, 0, 0x9000000, i < 750);
    }
    CHECK_EQ(meter.busy_permille(0), 250u);
    CHECK_EQ(meter.busy_permille(31), 150u);
    CHECK_EQ(meter.busy_permille(32), 160u);
    CHECK_EQ(meter.busy_permille(63), 310u);
    CHECK_EQ(meter.busy_permille(64), 320u);
    CHECK_EQ(meter.busy_permille(128), 640u);
    CHECK_EQ(meter.busy_permille(65), 0u);
    CHECK_EQ(meter.busy_permille(kMany - 1), 620u);
    CHECK_EQ(meter.busy_permille(kMany), 0u);
    CHECK_EQ(meter.task_permille(64 % 60 + 1, 0x1000 * 64), 320u);
    CHECK_EQ(meter.task_permille(0, 0x9000000), 375u);
}

// Without memory for the processors there is the first alone, and a task
// whose counts there is no memory for is left out.
void processors_without_memory_are_not_measured() {
    CpuMeter meter;
    {
        const FailingMemory none(0);
        CHECK(!meter.reserve_cores(100));
    }
    CHECK(meter.reserve(0));
    meter.sample(1, 0, 0x1000, false);
    CHECK_EQ(meter.busy_permille(1), 0u);
    CpuMeter second;
    CHECK(second.reserve_cores(100));
    {
        const FailingMemory slots_only(1);
        CHECK(!second.reserve(0));
    }
    second.sample(70, 0, 0x1000, false);
    CHECK_EQ(second.busy_permille(70), 1000u);
    CHECK_EQ(second.task_permille(0, 0x1000), 0u);
    CHECK(second.reserve(0));
    second.sample(70, 0, 0x1000, false);
    CHECK_EQ(second.task_permille(0, 0x1000), 500u);
}

}  // namespace

int main() {
    slots_are_counted_once_there_is_room();
    empty_meter();
    partial_window();
    full_window_with_idle_and_two_tasks();
    published_window_stays_while_next_fills();
    slot_reuse_by_another_task();
    out_of_range_slot();
    each_processor_has_its_own_load();
    tasks_side_by_side_each_have_a_processor();
    a_task_that_moves_keeps_its_share();
    each_processor_is_measured_by_its_own_ticks();
    no_task_has_more_than_one_processor();
    a_reused_slot_keeps_nothing_from_another_processor();
    a_slowed_processor_is_measured_against_the_window();
    a_processor_slowed_between_its_busy_samples_is_not_all_busy();
    a_processor_stays_slowed_from_window_to_window();
    a_processor_out_of_range_counts_nowhere();
    processors_are_as_many_as_there_was_room_for();
    processors_without_memory_are_not_measured();
    return check::finish("test_cpu_meter");
}
