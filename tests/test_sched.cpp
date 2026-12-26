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
#include "sched.hpp"

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kCores = 32;

// A scheduler with room for the cores the tests name.
struct Cores : Scheduler {
    explicit Cores(u32 count = kCores) { CHECK(reserve_cores(count)); }
};

// The cores, a bit for each, that run a task of lower priority than pri.
u32 cores_below(const Scheduler& s, i8 pri) {
    u32 mask = 0;
    for (u32 core = 0; core < s.core_count(); ++core) {
        mask |= s.runs_below(core, pri) ? 1u << core : 0;
    }
    return mask;
}

void boot_task_and_empty_ready() {
    Cores s;
    s.init(0x1000);
    CHECK_EQ(s.current(), 0);
    CHECK_EQ(s.slot(0).task_addr, 0x1000u);
    CHECK_EQ(s.slot(0).priority, 0);
    CHECK(s.slot(0).state == TaskState::Running);
    CHECK_EQ(s.pick_next(), -1);
    CHECK(!s.should_preempt());
    CHECK(!s.should_switch_now());
    CHECK_EQ(s.active_count(), 1u);
}

void ordering_by_priority_and_fifo() {
    Cores s;
    s.init(0x1000);

    const i32 low = s.add(0x2000, -5);
    const i32 eq1 = s.add(0x3000, 0);
    const i32 eq2 = s.add(0x4000, 0);
    const i32 hi1 = s.add(0x5000, 10);
    const i32 hi2 = s.add(0x6000, 10);
    CHECK(low > 0 && eq1 > 0 && eq2 > 0 && hi1 > 0 && hi2 > 0);

    CHECK(s.should_preempt());
    CHECK(s.should_switch_now());
    CHECK_EQ(s.pick_next(), hi1);

    s.switch_to(hi1);
    CHECK_EQ(s.current(), hi1);
    CHECK(s.slot(0).state == TaskState::Ready);
    CHECK(s.slot(hi1).state == TaskState::Running);

    // hi2 has equal priority to running hi1: preempt at slice end, not immediately.
    CHECK(s.should_preempt());
    CHECK(!s.should_switch_now());
    CHECK_EQ(s.pick_next(), hi2);

    // Round-robin between hi1 and hi2, leaving lower priorities waiting.
    s.switch_to(hi2);
    CHECK_EQ(s.current(), hi2);
    CHECK_EQ(s.pick_next(), hi1);
    s.switch_to(hi1);
    CHECK_EQ(s.current(), hi1);
    CHECK_EQ(s.pick_next(), hi2);

    // Remove hi1 and hi2, leaving eq1, eq2, 0 (which was re-queued after eq2).
    s.remove(hi2);
    s.release(hi2);
    CHECK(!s.should_preempt());  // running hi1 (10) > all ready (0, -5)
    CHECK(!s.should_switch_now());
    s.wait(hi1);
    CHECK_EQ(s.pick_next(), eq1);
    s.switch_to(eq1);
    CHECK_EQ(s.pick_next(), eq2);
    s.switch_to(eq2);
    CHECK_EQ(s.pick_next(), 0);
    s.switch_to(0);
    CHECK_EQ(s.pick_next(), eq1);
}

void wait_and_wake_order() {
    Cores s;
    s.init(0x1000);
    const i32 a = s.add(0x2000, 0);
    const i32 b = s.add(0x3000, 0);
    const i32 c = s.add(0x4000, 5);

    // Switch to c, then wait c.
    s.switch_to(c);
    CHECK_EQ(s.current(), c);
    s.wait(c);
    CHECK(s.slot(c).state == TaskState::Waiting);

    // Next is a (added before b, and 0 was re-queued behind b when switched out).
    CHECK_EQ(s.pick_next(), a);
    s.switch_to(a);
    s.wait(a);

    // Now b and 0 are Ready: b was queued before 0.
    CHECK_EQ(s.pick_next(), b);
    s.switch_to(b);
    CHECK_EQ(s.pick_next(), 0);

    // Wake a (pri 0): goes behind 0 in pri 0 queue; switching to 0 puts b behind a.
    s.wake(a);
    CHECK(s.slot(a).state == TaskState::Ready);
    CHECK_EQ(s.pick_next(), 0);
    s.switch_to(0);
    CHECK_EQ(s.pick_next(), a);
    s.switch_to(a);
    CHECK_EQ(s.pick_next(), b);

    // Wake c (pri 5 > running 0): should_switch_now becomes true.
    s.wake(c);
    CHECK(s.should_switch_now());
    CHECK_EQ(s.pick_next(), c);
}

void remove_ready_waiting_and_running() {
    Cores s;
    s.init(0x1000);
    const i32 rdy = s.add(0x2000, 1);
    const i32 wtg = s.add(0x3000, 2);
    const i32 run = s.add(0x4000, 3);

    s.switch_to(wtg);
    s.wait(wtg);
    s.switch_to(run);
    CHECK_EQ(s.current(), run);

    // Remove Ready task.
    s.remove(rdy);
    CHECK(s.slot(rdy).state == TaskState::Removed);
    CHECK_EQ(s.find(0x2000), -1);

    // Remove Waiting task.
    s.remove(wtg);
    CHECK(s.slot(wtg).state == TaskState::Removed);
    CHECK_EQ(s.find(0x3000), -1);

    // Remove Running task and switch away to boot task 0.
    s.remove(run);
    CHECK(s.slot(run).state == TaskState::Removed);
    CHECK_EQ(s.find(0x4000), -1);
    CHECK_EQ(s.pick_next(), 0);
    s.switch_to(0);
    CHECK_EQ(s.current(), 0);
    CHECK(s.slot(run).state == TaskState::Removed);

    s.release(rdy);
    s.release(wtg);
    s.release(run);
    CHECK(s.slot(rdy).state == TaskState::Free);
    CHECK(s.slot(wtg).state == TaskState::Free);
    CHECK(s.slot(run).state == TaskState::Free);
    CHECK_EQ(s.active_count(), 1u);
}

void the_table_grows_and_the_lowest_free_slot_is_taken() {
    Cores s;
    s.init(0x1000);
    for (u32 i = 1; i < 200; ++i) {
        CHECK_EQ(s.add(0x10000 + i * 0x100, 0), static_cast<i32>(i));
    }
    CHECK_EQ(s.active_count(), 200u);
    CHECK_EQ(s.size(), 200u);

    // Removed slot stays unavailable until released.
    s.remove(5);
    s.remove(70);
    CHECK_EQ(s.next_free(), 200);
    s.release(70);
    s.release(5);
    CHECK_EQ(s.add(0x99999, 0), 5);
    CHECK_EQ(s.add(0x99998, 0), 70);
    CHECK_EQ(s.add(0x99997, 0), 200);
    CHECK_EQ(s.find(0x99999), 5);
    CHECK_EQ(s.find(0x99998), 70);
}

void no_memory_for_a_task_leaves_the_table_as_it_was() {
    Cores s;
    {
        const FailingMemory none(0);
        CHECK(!s.init(0x1000));
    }
    CHECK(s.init(0x1000));
    // The first slots come in one block.
    for (u32 i = 1; i < 64; ++i) {
        CHECK_EQ(s.add(0x10000 + i * 0x100, 0), static_cast<i32>(i));
    }
    {
        const FailingMemory none(0);
        CHECK_EQ(s.add(0x99999, 0), -1);
        CHECK(!s.reserve(64));
        CHECK_EQ(s.size(), 64u);
        CHECK_EQ(s.find(0x99999), -1);
        CHECK_EQ(s.active_count(), 64u);
        // A free slot takes no memory.
        s.remove(7);
        s.release(7);
        CHECK_EQ(s.add(0x99999, 0), 7);
    }
    {
        // Memory for one of the slots and the index, none for the other.
        const FailingMemory one(1);
        CHECK_EQ(s.add(0x99998, 0), -1);
        CHECK_EQ(s.size(), 64u);
        CHECK_EQ(s.find(0x99998), -1);
        CHECK_EQ(s.active_count(), 64u);
    }
    CHECK_EQ(s.add(0x99998, 0), 64);
    CHECK_EQ(s.find(0x99998), 64);
}

// An interrupt reads the slots and each core's task, with no lock, while the
// table grows.
void slots_are_read_while_the_table_grows() {
    constexpr u32 kTasks = 20000;
    Cores s;
    s.init(0x1000);
    const i32 first = s.add(0x2000, 0);
    const Scheduler::Slot& held = s.slot(static_cast<u32>(first));
    std::atomic<bool> done{false};
    std::atomic<u32> wrong{0};
    std::atomic<u32> looks{0};
    std::thread reader([&] {
        while (!done.load() || looks.load() == 0) {
            const u32 size = s.size();
            for (u32 i = size > 200 ? size - 200 : 0; i < size + 2; ++i) {
                const u32 address = s.slot(i).task_addr;
                if (address != 0 && address != 0x1000 * (i + 1)) {
                    wrong.fetch_add(1);
                }
            }
            if (s.current_of(0) != 0) {
                wrong.fetch_add(1);
            }
            looks.fetch_add(1);
        }
    });
    for (u32 i = 2; i < kTasks; ++i) {
        CHECK_EQ(s.add(0x1000 * (i + 1), static_cast<i8>(-1)), static_cast<i32>(i));
    }
    done.store(true);
    reader.join();
    CHECK_EQ(wrong.load(), 0u);
    CHECK(&held == &s.slot(static_cast<u32>(first)));
    CHECK_EQ(held.task_addr, 0x2000u);
    CHECK_EQ(s.slot(kTasks - 1).task_addr, 0x1000 * kTasks);
    CHECK_EQ(s.slot(kTasks + 5000).task_addr, 0u);
    CHECK_EQ(s.pick_next(), first);
}

void set_priority_requeues() {
    Cores s;
    s.init(0x1000);
    const i32 a = s.add(0x2000, 4);
    const i32 b = s.add(0x3000, 4);

    // Both at priority 4: a is ahead of b.
    CHECK_EQ(s.pick_next(), a);

    // Re-queueing a at the same priority moves it behind b.
    CHECK_EQ(s.set_priority(a, 4), 4);
    CHECK_EQ(s.pick_next(), b);

    // Lowering b below a puts a first again.
    CHECK_EQ(s.set_priority(b, 2), 4);
    CHECK_EQ(s.pick_next(), a);

    // b (pri 2) is still above running 0 (pri 0).
    s.set_priority(a, -1);
    CHECK(s.should_switch_now());
    s.switch_to(b);  // b (2) is running, 0 (0) and a (-1) are ready
    CHECK(!s.should_switch_now());
    CHECK_EQ(s.set_priority(a, 5), -1);
    CHECK(s.should_switch_now());
    CHECK_EQ(s.pick_next(), a);
}

void find_across_states() {
    Cores s;
    s.init(0x1000);
    const i32 t1 = s.add(0x2000, 0);
    const i32 t2 = s.add(0x3000, 0);

    CHECK_EQ(s.find(0x1000), 0);
    CHECK_EQ(s.find(0x2000), t1);
    CHECK_EQ(s.find(0x3000), t2);
    CHECK_EQ(s.find(0x4000), -1);

    s.switch_to(t2);
    s.wait(t2);
    CHECK_EQ(s.find(0x3000), t2);

    s.remove(t1);
    CHECK_EQ(s.find(0x2000), -1);

    s.set_task_addr(0, 0x1111);
    CHECK_EQ(s.find(0x1000), -1);
    CHECK_EQ(s.find(0x1111), 0);
}

void switch_to_returns_bool_and_rejects_invalid_targets() {
    Cores s;
    s.init(0x1000);
    const i32 rdy = s.add(0x2000, 0);
    const i32 wtg = s.add(0x3000, 0);
    const i32 rem = s.add(0x4000, 0);

    CHECK(s.switch_to(wtg));
    s.wait(wtg);
    s.remove(rem);

    // Out-of-range, Free, Waiting, Removed and already-Running targets fail.
    CHECK(!s.switch_to(-1));
    CHECK(!s.switch_to(1000));
    CHECK(!s.switch_to(10));
    CHECK(!s.switch_to(wtg));
    CHECK(!s.switch_to(rem));
    CHECK_EQ(s.current(), wtg);

    // Ready target succeeds.
    CHECK(s.switch_to(rdy));
    CHECK_EQ(s.current(), rdy);
    CHECK(!s.switch_to(rdy));
    CHECK_EQ(s.current(), rdy);
}

void a_suspended_task_is_not_run_until_resumed() {
    Cores s;
    s.init(0x1000);
    const i32 high = s.add(0x2000, 5);
    const i32 equal = s.add(0x3000, 0);
    s.suspend(high);
    CHECK_EQ(s.pick_next(), equal);
    CHECK(!s.should_switch_now());
    CHECK(s.should_preempt());
    CHECK(!s.switch_to(high));
    // A waiting one stays held back when it is woken.
    CHECK(s.switch_to(equal));
    s.wait(equal);
    s.suspend(equal);
    s.wake(equal);
    CHECK(s.slot(equal).state == TaskState::Ready);
    CHECK_EQ(s.pick_next(), 0);
    // The running task, suspended, is due to be left even for a lower one.
    CHECK(s.switch_to(0));
    s.resume(equal);
    CHECK(s.switch_to(equal));
    s.suspend(equal);
    CHECK(s.should_switch_now());
    CHECK(s.switch_to(0));
    CHECK(s.slot(equal).state == TaskState::Ready);
    CHECK(s.slot(equal).suspended);
    s.resume(high);
    CHECK_EQ(s.pick_next(), high);
    // Releasing a slot forgets that it was suspended.
    s.remove(equal);
    s.release(equal);
    CHECK(!s.slot(equal).suspended);
}

// Adds a task that no core has to run first.
i32 add_open(Scheduler& s, u32 task_addr, i8 pri) {
    s.unbind();
    const i32 id = s.add(task_addr, pri);
    CHECK(id >= 0);
    return id;
}

// Adds a task and has `core` run it, which stays the looking core.
i32 run_on(Scheduler& s, u32 core, u32 task_addr, i8 pri) {
    const i32 id = add_open(s, task_addr, pri);
    s.bind(core);
    CHECK(s.switch_to(id));
    return id;
}

bool nowhere(const Scheduler::Slot& slot) {
    return slot.core == -1 && slot.stack_core == -1;
}

void the_boot_task_runs_on_core_0() {
    Cores s;
    s.init(0x1000);
    CHECK_EQ(s.slot(0).core, 0);
    CHECK_EQ(s.slot(0).last_core, 0);
    CHECK_EQ(s.slot(0).stack_core, -1);
    CHECK_EQ(s.slot(0).start_core, -1);
    CHECK_EQ(s.top_priority(), 0);
    CHECK(!s.running_elsewhere());

    // Another core has no task and nothing to take.
    s.bind(1);
    CHECK_EQ(s.current(), -1);
    CHECK(s.running_elsewhere());
    CHECK_EQ(s.pick_next(), -1);
    CHECK(!s.should_preempt());
    CHECK(!s.should_switch_now());

    // With no core looking there is no current task and nothing is taken.
    const i32 a = add_open(s, 0x2000, 0);
    CHECK_EQ(s.slot(a).start_core, -1);
    CHECK_EQ(s.current(), -1);
    CHECK_EQ(s.pick_next(), -1);
    CHECK(!s.any_ready());
    CHECK(!s.switch_to(a));
    CHECK(!s.should_preempt());
    CHECK(!s.should_switch_now());
    CHECK(s.slot(a).state == TaskState::Ready);

    s.bind(kCores);
    CHECK_EQ(s.current(), -1);
    CHECK(!s.switch_to(a));

    s.bind(0);
    CHECK_EQ(s.current(), 0);
    CHECK(!s.running_elsewhere());

    // A core that has no task yet takes one.
    s.bind(2);
    CHECK(s.should_switch_now());
    CHECK(s.should_preempt());
    CHECK_EQ(s.pick_next(), a);
    CHECK(s.switch_to(a));
    CHECK_EQ(s.current(), a);
    CHECK_EQ(s.slot(a).core, 2);
    s.bind(0);
    CHECK_EQ(s.current(), 0);
}

void a_new_task_first_runs_on_its_creators_core() {
    Cores s;
    s.init(0x1000);
    const i32 a = s.add(0x2000, 0);
    CHECK_EQ(s.slot(a).start_core, 0);
    CHECK_EQ(s.slot(a).last_core, -1);
    CHECK_EQ(s.slot(a).core, -1);

    s.bind(1);
    CHECK_EQ(s.pick_next(), -1);
    CHECK_EQ(s.eligible_ready_count(1), 0u);
    CHECK_EQ(s.eligible_ready_count(0), 1u);
    CHECK(!s.should_switch_now());
    CHECK(!s.should_preempt());
    CHECK(!s.switch_to(a));

    s.bind(0);
    CHECK_EQ(s.pick_next(), a);
    CHECK(s.switch_to(a));
    CHECK_EQ(s.slot(a).core, 0);
    CHECK_EQ(s.slot(a).last_core, 0);
    CHECK_EQ(s.slot(a).start_core, -1);
    CHECK(nowhere(s.slot(0)));
    CHECK_EQ(s.slot(0).last_core, 0);

    // Having run once, a task goes to any core.
    s.bind(1);
    CHECK_EQ(s.pick_next(), 0);
    CHECK(s.switch_to(0));
    CHECK_EQ(s.slot(0).core, 1);
    CHECK_EQ(s.slot(0).last_core, 1);

    s.bind(2);
    const i32 b = s.add(0x3000, 0);
    CHECK_EQ(s.slot(b).start_core, 2);
    CHECK_EQ(s.eligible_ready_count(0), 0u);
    CHECK_EQ(s.eligible_ready_count(2), 1u);
}

void only_the_highest_priority_runs_beside_other_cores() {
    Cores s;
    s.init(0x1000);
    const i32 low = add_open(s, 0x2000, -5);
    const i32 equal = add_open(s, 0x3000, 0);
    const i32 high = add_open(s, 0x4000, 5);

    // Core 1 takes nothing below what core 0 runs.
    s.bind(1);
    CHECK_EQ(s.eligible_ready_count(1), 2u);
    CHECK_EQ(s.pick_next(), high);
    CHECK(s.switch_to(high));
    CHECK_EQ(s.top_priority(), 5);

    // Core 0 runs below core 1: it has to give way, with nothing to take.
    s.bind(0);
    CHECK(s.should_switch_now());
    CHECK(!s.should_preempt());
    CHECK_EQ(s.pick_next(), -1);
    CHECK_EQ(s.eligible_ready_count(0), 0u);

    s.bind(2);
    CHECK_EQ(s.pick_next(), -1);
    CHECK(!s.should_switch_now());
    CHECK_EQ(s.eligible_ready_count(2), 0u);
    const i32 other_high = add_open(s, 0x5000, 5);
    s.bind(2);
    CHECK_EQ(s.pick_next(), other_high);
    CHECK_EQ(s.eligible_ready_count(2), 1u);
    CHECK(s.switch_to(other_high));

    // The looking core's own task sets no floor: it may go lower.
    s.bind(1);
    CHECK_EQ(s.pick_next(), -1);
    s.bind(2);
    s.wait(other_high);
    CHECK_EQ(s.pick_next(), -1);
    s.bind(0);
    s.park();
    CHECK_EQ(s.pick_next(), -1);
    s.bind(1);
    CHECK_EQ(s.pick_next(), equal);
    CHECK_EQ(s.eligible_ready_count(1), 2u);
    CHECK(!s.should_preempt());
    CHECK(!s.should_switch_now());
    s.wait(high);
    CHECK_EQ(s.pick_next(), equal);
    CHECK(s.switch_to(equal));
    s.bind(2);
    CHECK_EQ(s.pick_next(), -1);
    s.bind(0);
    // Equal to what core 1 runs, so its own parked task will do.
    CHECK_EQ(s.pick_next(), 0);
    CHECK(s.slot(low).state == TaskState::Ready);
}

void slice_end_takes_turns_with_tasks_a_core_may_take() {
    Cores s;
    s.init(0x1000);
    run_on(s, 1, 0x2000, 0);
    CHECK(!s.should_preempt());

    // A new task that another core has to start is no reason to leave.
    s.bind(2);
    const i32 pinned = s.add(0x3000, 0);
    s.bind(1);
    CHECK(!s.should_preempt());
    CHECK(!s.should_switch_now());

    // Nor is a higher one, until it runs.
    s.bind(2);
    const i32 higher = s.add(0x4000, 3);
    s.bind(1);
    CHECK(!s.should_preempt());
    CHECK(!s.should_switch_now());

    const i32 open = add_open(s, 0x5000, 0);
    s.bind(1);
    CHECK(s.should_preempt());
    CHECK(!s.should_switch_now());
    CHECK_EQ(s.pick_next(), open);

    s.bind(2);
    CHECK_EQ(s.pick_next(), higher);
    CHECK(s.switch_to(higher));
    s.bind(1);
    CHECK(s.should_switch_now());
    CHECK(!s.should_preempt());
    CHECK_EQ(s.pick_next(), -1);
    CHECK(s.slot(pinned).state == TaskState::Ready);
}

void the_highest_running_priority_and_the_cores_below_one() {
    Cores s;
    s.init(0x1000);
    CHECK_EQ(cores_below(s, 0), 0u);
    CHECK_EQ(cores_below(s, 1), 1u);

    const i32 low = run_on(s, 2, 0x2000, -3);
    const i32 high = run_on(s, 1, 0x3000, 5);
    CHECK_EQ(s.top_priority(), 5);
    CHECK_EQ(cores_below(s, 5), 0b0101u);
    CHECK_EQ(cores_below(s, 6), 0b0111u);
    CHECK_EQ(cores_below(s, -3), 0u);
    CHECK_EQ(cores_below(s, 0), 0b0100u);

    // The answers do not depend on which core looks.
    s.unbind();
    CHECK_EQ(s.top_priority(), 5);
    CHECK_EQ(cores_below(s, 6), 0b0111u);
    CHECK(s.running_elsewhere());

    s.suspend(high);
    CHECK_EQ(s.top_priority(), 0);
    CHECK_EQ(cores_below(s, 6), 0b0101u);
    s.resume(high);
    s.remove(high);
    CHECK_EQ(s.top_priority(), 0);
    CHECK_EQ(cores_below(s, 6), 0b0101u);

    s.bind(2);
    s.park();
    CHECK_EQ(cores_below(s, 6), 0b0001u);
    s.bind(0);
    s.wait(0);
    CHECK_EQ(s.top_priority(), Scheduler::kNoPriority);
    CHECK_EQ(cores_below(s, 127), 0u);
    CHECK(Scheduler::kNoPriority < -128);

    const i32 last = run_on(s, kCores - 1, 0x4000, -128);
    CHECK_EQ(s.slot(last).core, 31);
    CHECK_EQ(s.top_priority(), -128);
    CHECK_EQ(cores_below(s, 127), 0x80000000u);
    CHECK(s.slot(low).state == TaskState::Ready);
}

void a_parked_task_runs_again_only_on_its_core() {
    Cores s;
    s.init(0x1000);
    const i32 a = run_on(s, 1, 0x2000, 0);

    s.wait(a);
    s.park();
    CHECK_EQ(s.current(), a);
    CHECK(s.slot(a).state == TaskState::Waiting);
    CHECK_EQ(s.slot(a).core, -1);
    CHECK_EQ(s.slot(a).stack_core, 1);
    CHECK_EQ(s.slot(a).last_core, 1);
    CHECK(!s.should_switch_now());

    s.bind(0);
    CHECK(!s.running_elsewhere());
    s.wake(a);
    CHECK_EQ(s.pick_next(), -1);
    CHECK(!s.should_preempt());
    CHECK(!s.switch_to(a));
    CHECK_EQ(s.eligible_ready_count(0), 0u);
    CHECK_EQ(s.eligible_ready_count(1), 1u);
    CHECK_EQ(s.slot(a).stack_core, 1);

    s.bind(1);
    CHECK(s.should_switch_now());
    CHECK(s.should_preempt());
    CHECK_EQ(s.pick_next(), a);
    CHECK(s.switch_to(a));
    CHECK_EQ(s.current(), a);
    CHECK(s.slot(a).state == TaskState::Running);
    CHECK_EQ(s.slot(a).core, 1);
    CHECK_EQ(s.slot(a).stack_core, -1);

    // A running task that is parked goes to the back of its queue, once.
    const i32 b = add_open(s, 0x3000, 0);
    s.bind(1);
    s.park();
    CHECK(s.slot(a).state == TaskState::Ready);
    CHECK(s.slot(a).seq > s.slot(b).seq);
    CHECK_EQ(s.slot(a).stack_core, 1);
    const u64 queued = s.slot(a).seq;
    s.park();
    CHECK_EQ(s.slot(a).seq, queued);
    CHECK_EQ(s.pick_next(), b);

    // A core with no task has nothing to stand on.
    s.bind(3);
    s.park();
    CHECK_EQ(s.current(), -1);
    s.unbind();
    s.park();
    CHECK_EQ(s.slot(a).stack_core, 1);
}

void leaving_a_parked_task_opens_it_to_every_core() {
    Cores s;
    s.init(0x1000);
    const i32 a = run_on(s, 1, 0x2000, 0);
    s.park();
    const i32 b = add_open(s, 0x3000, 0);
    s.bind(0);
    CHECK_EQ(s.pick_next(), b);

    s.bind(1);
    CHECK(s.switch_to(b));
    CHECK(nowhere(s.slot(a)));
    s.bind(0);
    CHECK_EQ(s.pick_next(), a);
    CHECK(s.switch_to(a));
    CHECK_EQ(s.slot(a).core, 0);
    CHECK_EQ(s.slot(a).last_core, 0);
}

void a_core_leaves_its_task_for_none() {
    Cores s;
    s.init(0x1000);
    const i32 a = run_on(s, 1, 0x2000, 0);
    s.remove(a);
    s.leave();
    CHECK_EQ(s.current(), -1);
    CHECK(nowhere(s.slot(a)));
    CHECK(!s.in_use(a));
    CHECK_EQ(s.slot(a).last_core, 1);
    s.release(a);
    CHECK(s.slot(a).state == TaskState::Free);

    // A parked task left so is open to every core, and a running one ready.
    const i32 b = run_on(s, 1, 0x3000, 0);
    s.park();
    s.leave();
    CHECK(nowhere(s.slot(b)));
    s.bind(0);
    CHECK_EQ(s.pick_next(), b);
    s.bind(1);
    CHECK(s.switch_to(b));
    s.leave();
    CHECK(s.slot(b).state == TaskState::Ready);
    CHECK(nowhere(s.slot(b)));

    // Without a task, or with no core looking, nothing changes.
    s.leave();
    CHECK_EQ(s.current(), -1);
    s.unbind();
    s.leave();
    s.bind(0);
    CHECK_EQ(s.current(), 0);
    CHECK_EQ(s.slot(0).core, 0);
}

void switch_to_refuses_another_cores_task() {
    Cores s;
    s.init(0x1000);
    const i32 running = run_on(s, 1, 0x2000, 0);
    const i32 parked = run_on(s, 2, 0x3000, 0);
    s.park();
    s.bind(3);
    const i32 pinned = s.add(0x4000, 0);

    s.bind(0);
    CHECK(!s.switch_to(running));
    CHECK(!s.switch_to(parked));
    CHECK(!s.switch_to(pinned));
    CHECK_EQ(s.current(), 0);
    CHECK(s.slot(0).state == TaskState::Running);
    CHECK_EQ(s.slot(running).core, 1);
    CHECK_EQ(s.slot(parked).stack_core, 2);
    CHECK_EQ(s.slot(pinned).start_core, 3);

    // Woken before its core has left it, a task is still that core's.
    s.bind(1);
    s.wait(running);
    s.bind(0);
    s.wake(running);
    CHECK(s.slot(running).state == TaskState::Ready);
    CHECK_EQ(s.pick_next(), -1);
    CHECK(!s.switch_to(running));
    CHECK_EQ(s.eligible_ready_count(0), 0u);
    s.bind(1);
    CHECK_EQ(s.pick_next(), running);
    CHECK(s.switch_to(running));
    CHECK_EQ(s.slot(running).core, 1);
}

void tasks_count_as_running_elsewhere() {
    Cores s;
    s.init(0x1000);
    CHECK(!s.running_elsewhere());
    const i32 a = run_on(s, 1, 0x2000, 0);
    CHECK(s.running_elsewhere());
    s.bind(0);
    CHECK(s.running_elsewhere());
    // A suspended one counts until its core has left it.
    s.suspend(a);
    CHECK(s.running_elsewhere());
    s.bind(1);
    s.park();
    s.bind(0);
    CHECK(!s.running_elsewhere());
    s.resume(a);
    s.bind(1);
    CHECK(s.switch_to(a));
    s.wait(a);
    s.bind(0);
    CHECK(!s.running_elsewhere());
    s.wake(a);
    s.bind(1);
    CHECK(s.switch_to(a));
    s.bind(0);
    s.remove(a);
    CHECK(!s.running_elsewhere());
}

void removing_a_task_running_elsewhere() {
    Cores s;
    s.init(0x1000);
    const i32 a = run_on(s, 1, 0x2000, 5);

    s.bind(0);
    s.remove(a);
    CHECK(s.slot(a).state == TaskState::Removed);
    CHECK_EQ(s.slot(a).core, 1);
    CHECK_EQ(s.slot(a).last_core, 1);
    CHECK(s.in_use(a));
    CHECK_EQ(s.find(0x2000), -1);
    CHECK_EQ(s.active_count(), 1u);
    CHECK_EQ(s.top_priority(), 0);
    CHECK(!s.should_switch_now());
    s.release(a);
    CHECK(s.slot(a).state == TaskState::Removed);
    CHECK(!s.switch_to(a));

    s.bind(1);
    CHECK_EQ(s.current(), a);
    CHECK(!s.should_switch_now());
    s.release(a);
    CHECK(s.slot(a).state == TaskState::Removed);
    const i32 b = add_open(s, 0x3000, 0);
    s.bind(1);
    CHECK(s.should_switch_now());
    CHECK(s.should_preempt());
    CHECK_EQ(s.pick_next(), b);
    CHECK(s.switch_to(b));
    CHECK(s.slot(a).state == TaskState::Removed);
    CHECK(nowhere(s.slot(a)));
    CHECK(!s.in_use(a));
    s.release(a);
    CHECK(s.slot(a).state == TaskState::Free);
}

void a_removed_slot_is_not_reused_while_a_core_stands_on_it() {
    Cores s;
    s.init(0x1000);
    const i32 waiting = run_on(s, 1, 0x2000, 0);
    s.wait(waiting);
    s.park();
    add_open(s, 0x10000, 0);

    s.bind(0);
    s.remove(waiting);
    CHECK(s.slot(waiting).state == TaskState::Removed);
    CHECK_EQ(s.slot(waiting).stack_core, 1);
    CHECK(s.in_use(waiting));
    s.release(waiting);
    CHECK(s.slot(waiting).state == TaskState::Removed);
    CHECK_EQ(s.next_free(), 3);
    s.wake(waiting);
    CHECK(s.slot(waiting).state == TaskState::Removed);

    // Its core parks on it again, then leaves.
    s.bind(1);
    CHECK_EQ(s.current(), waiting);
    s.park();
    CHECK_EQ(s.slot(waiting).stack_core, 1);
    const i32 next = s.pick_next();
    CHECK(next >= 0);
    CHECK(s.switch_to(next));
    CHECK(!s.in_use(waiting));
    s.release(waiting);
    CHECK_EQ(s.add(0x99000, 0), waiting);
    CHECK(nowhere(s.slot(waiting)));
    CHECK_EQ(s.slot(waiting).start_core, 1);
    CHECK_EQ(s.slot(waiting).last_core, -1);
    CHECK(!s.in_use(-1));
    CHECK(!s.in_use(1000));
}

void suspending_a_task_running_elsewhere() {
    Cores s;
    s.init(0x1000);
    const i32 a = run_on(s, 1, 0x2000, 5);
    s.bind(0);
    s.park();

    // Resumed before its core has looked, it carries on.
    s.suspend(a);
    s.resume(a);
    s.bind(1);
    CHECK(!s.should_switch_now());
    CHECK_EQ(s.slot(a).core, 1);
    CHECK(s.slot(a).state == TaskState::Running);

    s.bind(0);
    s.suspend(a);
    CHECK(s.slot(a).state == TaskState::Running);
    CHECK(s.slot(a).suspended);
    CHECK_EQ(s.slot(a).core, 1);
    CHECK(s.in_use(a));
    // It no longer holds lower tasks back.
    CHECK_EQ(s.pick_next(), 0);
    CHECK(s.switch_to(0));

    // Its own core has to leave it, for an equal task or by standing idle.
    s.bind(1);
    CHECK(!s.should_switch_now());
    CHECK_EQ(s.pick_next(), -1);
    s.park();
    CHECK(s.slot(a).state == TaskState::Ready);
    CHECK(s.slot(a).suspended);
    CHECK_EQ(s.slot(a).stack_core, 1);
    CHECK(!s.switch_to(a));

    s.bind(0);
    s.resume(a);
    CHECK_EQ(s.pick_next(), -1);
    CHECK_EQ(s.slot(a).stack_core, 1);
    s.bind(1);
    CHECK(s.should_switch_now());
    CHECK(s.switch_to(a));
}

void priority_changes_on_a_task_running_elsewhere() {
    Cores s;
    s.init(0x1000);
    const i32 a = run_on(s, 1, 0x2000, 0);
    const u64 seq = s.slot(a).seq;
    s.bind(0);
    CHECK_EQ(s.set_priority(a, 3), 0);
    CHECK_EQ(s.slot(a).seq, seq);
    CHECK_EQ(s.slot(a).core, 1);
    CHECK(s.should_switch_now());
    CHECK_EQ(cores_below(s, 3), 0b01u);
    s.set_priority(a, -1);
    CHECK(!s.should_switch_now());
    s.bind(1);
    CHECK(s.should_switch_now());
}

void init_forgets_the_other_cores() {
    Cores s;
    s.init(0x1000);
    const i32 a = run_on(s, 3, 0x2000, 0);
    s.init(0x5000);
    CHECK_EQ(s.current(), 0);
    CHECK(!s.running_elsewhere());
    CHECK(!s.in_use(a));
    s.bind(3);
    CHECK_EQ(s.current(), -1);
}

// Cores past the limit pick nothing, and what one of them runs has to give
// way, also with nothing to take its place. Cores below it answer as before.
void cores_past_the_limit_take_nothing() {
    Cores s;
    s.init(0x1000);
    const i32 a = run_on(s, 1, 0x2000, 0);
    const i32 b = add_open(s, 0x3000, 0);
    s.bind(2);
    CHECK_EQ(s.core_limit(), kCores);
    CHECK_EQ(s.pick_next(), b);
    s.limit_cores(1);
    CHECK_EQ(s.core_limit(), 1u);
    CHECK(s.allows(0));
    CHECK(!s.allows(1));
    CHECK(!s.allows(kCores));
    CHECK_EQ(s.pick_next(), -1);
    CHECK(!s.may_take_now(b));
    CHECK_EQ(s.eligible_ready_count(2), 0u);
    CHECK(!s.should_switch_now());
    CHECK(!s.should_preempt());
    s.bind(1);
    CHECK(s.should_switch_now());
    // It keeps its task, which counts as running, until it leaves it.
    CHECK_EQ(s.current(), a);
    CHECK_EQ(s.slot(a).core, 1);
    CHECK_EQ(s.top_priority(), 0);
    s.leave();
    CHECK(!s.should_switch_now());
    s.bind(0);
    CHECK(!s.should_switch_now());
    CHECK_EQ(s.pick_next(), b);  // queued before a was left
    CHECK_EQ(s.eligible_ready_count(0), 2u);
    CHECK(s.switch_to(a));
    // Lifted, the others take tasks again.
    s.limit_cores(kCores);
    s.bind(2);
    CHECK_EQ(s.pick_next(), b);
}

// A task waiting for a core past the limit to start it is core 0's instead,
// whether it was added before or after.
void a_core_past_the_limit_starts_no_task() {
    Cores s;
    s.init(0x1000);
    run_on(s, 2, 0x2000, 0);
    const i32 before = s.add(0x3000, 0);
    CHECK_EQ(s.slot(before).start_core, 2);
    s.limit_cores(1);
    CHECK_EQ(s.slot(before).start_core, 0);
    const i32 after = s.add(0x4000, 0);
    CHECK_EQ(s.slot(after).start_core, 0);
    s.bind(0);
    CHECK_EQ(s.pick_next(), before);
    // One that never looked keeps no claim.
    s.unbind();
    CHECK_EQ(s.slot(s.add(0x5000, 0)).start_core, -1);
}

// A stack stays the core's that stands on it, limit or not, until that core
// leaves it.
void a_stack_stays_held_until_its_core_leaves_it() {
    Cores s;
    s.init(0x1000);
    const i32 a = run_on(s, 1, 0x2000, 0);
    s.park();
    s.limit_cores(1);
    s.bind(0);
    s.wait(0);
    CHECK_EQ(s.pick_next(), -1);
    s.bind(1);
    CHECK_EQ(s.pick_next(), -1);
    s.leave();
    s.bind(0);
    CHECK_EQ(s.pick_next(), a);
}

// A task kept off core 0 goes on on another core: core 0 leaves it as a
// core past the limit leaves its task, and still runs the others.
void a_task_kept_off_core_0_runs_on_another() {
    Cores s;
    s.init(0x1000);
    s.keep_off_first(0);
    CHECK_EQ(s.kept_off_first(), 0);
    CHECK(!s.allows_task(0, 0));
    CHECK(s.allows_task(0, 1));
    CHECK(s.allows_task(-1, 0));
    s.bind(0);
    CHECK(s.should_switch_now());
    s.leave();
    CHECK_EQ(s.pick_next(), -1);
    CHECK(!s.may_take_now(0));
    CHECK_EQ(s.eligible_ready_count(0), 0u);
    CHECK(!s.should_switch_now());
    s.bind(1);
    CHECK_EQ(s.pick_next(), 0);
    CHECK(s.switch_to(0));
    CHECK(!s.should_switch_now());
    const i32 b = add_open(s, 0x2000, 0);
    s.bind(0);
    CHECK_EQ(s.pick_next(), b);
    CHECK(s.switch_to(b));
    CHECK(!s.should_switch_now());
    // With tasks on core 0 alone, or the task let go, core 0 runs it.
    s.limit_cores(1);
    CHECK(s.allows_task(0, 0));
    s.limit_cores(kCores);
    CHECK(!s.allows_task(0, 0));
    s.keep_off_first(-1);
    CHECK(s.allows_task(0, 0));
}

// A task handed to a core is picked there before any other, and until then
// no core picks anything.
void a_task_handed_to_a_core_is_picked_there_first() {
    Cores s;
    s.init(0x1000);
    const i32 high = add_open(s, 0x2000, 5);
    s.bind(0);
    s.hand_to(0, 1);
    s.leave();
    CHECK_EQ(s.pick_next(), -1);
    s.bind(1);
    CHECK_EQ(s.pick_next(), 0);
    CHECK(s.switch_to(0));
    CHECK_EQ(s.slot(0).start_core, -1);
    s.bind(0);
    CHECK_EQ(s.pick_next(), high);
    // One that was not picked is any other again.
    s.bind(1);
    s.hand_to(0, 0);
    s.leave();
    CHECK_EQ(s.pick_next(), -1);
    s.end_hand_over();
    CHECK_EQ(s.pick_next(), high);
    CHECK_EQ(s.slot(0).start_core, -1);
}

// Core 0 still starts a task kept off it that it created, and goes on with
// one on its stack, and then has to leave it: no task waits for good.
void core_0_keeps_its_claims_on_a_task_kept_off_it() {
    Cores s;
    s.init(0x1000);
    s.bind(0);
    const i32 a = s.add(0x2000, 1);
    CHECK_EQ(s.slot(a).start_core, 0);
    s.keep_off_first(a);
    CHECK_EQ(s.pick_next(), a);
    CHECK(s.switch_to(a));
    CHECK(s.should_switch_now());
    s.park();
    CHECK_EQ(s.slot(a).stack_core, 0);
    s.bind(1);
    CHECK(!s.may_take_now(a));
    s.bind(0);
    CHECK_EQ(s.pick_next(), a);
    s.leave();
    s.bind(1);
    CHECK_EQ(s.pick_next(), a);
}

// Tasks kept off core 0 besides the one keep_off_first names, as exec's
// interrupt tasks are while a program's handlers poll the beam, go on on
// another core too, until they are let go or their slots released.
void tasks_kept_off_core_0_besides_it_run_on_another() {
    Cores s;
    s.init(0x1000);
    const i32 a = add_open(s, 0x2000, 0);
    const i32 b = add_open(s, 0x3000, 0);
    s.keep_off_first(0);
    s.keep_off_first_too(a, true);
    s.keep_off_first_too(b, true);
    CHECK(!s.allows_task(0, 0));
    CHECK(!s.allows_task(a, 0));
    CHECK(!s.allows_task(b, 0));
    CHECK(s.allows_task(a, 1));
    s.bind(0);
    s.leave();
    CHECK_EQ(s.pick_next(), -1);
    s.bind(1);
    CHECK(s.may_take_now(a));
    s.unbind();
    s.keep_off_first_too(b, false);
    CHECK(s.allows_task(b, 0));
    CHECK(!s.allows_task(a, 0));
    // With tasks on core 0 alone it runs them.
    s.limit_cores(1);
    CHECK(s.allows_task(a, 0));
    s.limit_cores(kCores);
    s.remove(a);
    s.release(a);
    CHECK_EQ(add_open(s, 0x4000, 0), a);
    CHECK(s.allows_task(a, 0));
    // An unknown slot is no task to keep off.
    s.keep_off_first_too(-1, true);
    s.keep_off_first_too(1000, true);
    CHECK(s.allows_task(-1, 0));
}

// The slot of a task kept off core 0 is free of the rule once released.
void a_released_task_is_kept_off_no_more() {
    Cores s;
    s.init(0x1000);
    const i32 a = add_open(s, 0x2000, 0);
    s.keep_off_first(a);
    s.remove(a);
    s.release(a);
    CHECK_EQ(s.kept_off_first(), -1);
    CHECK_EQ(add_open(s, 0x3000, 0), a);
    CHECK(s.allows_task(a, 0));
}

// Core numbers go as far as there was room for, past what a byte or a word of
// bits holds.
void tasks_run_on_cores_of_any_number() {
    constexpr u32 kMany = 300;
    Cores s(kMany);
    s.init(0x1000);
    CHECK_EQ(s.core_count(), kMany);
    CHECK_EQ(s.core_limit(), kMany);
    i32 ids[kMany]{};
    for (u32 core = 1; core < kMany; ++core) {
        ids[core] = run_on(s, core, 0x2000 + core * 0x100, 0);
    }
    for (const u32 core : {31u, 32u, 63u, 64u, 127u, 128u, 255u, 256u, kMany - 1}) {
        CHECK_EQ(s.current_of(core), ids[core]);
        CHECK_EQ(s.running_on(core), ids[core]);
        CHECK_EQ(s.slot(static_cast<u32>(ids[core])).core, static_cast<i32>(core));
        CHECK(s.runs_below(core, 1));
        // It alone goes on with the task on its stack, and starts the one it
        // made.
        s.bind(core);
        s.park();
        const i32 made = s.add(0x100000 + core * 0x100, 1);
        s.bind(core - 1);
        CHECK(!s.may_take_now(ids[core]));
        CHECK(!s.may_take_now(made));
        s.bind(core);
        CHECK(s.switch_to(made));
        CHECK_EQ(s.slot(static_cast<u32>(made)).last_core, static_cast<i32>(core));
        s.remove(made);
        CHECK(s.switch_to(ids[core]));
        s.release(made);
    }
    s.bind(kMany);
    CHECK_EQ(s.current(), -1);
    CHECK_EQ(s.pick_next(), -1);
    CHECK_EQ(s.current_of(kMany), -1);
    s.limit_cores(100);
    CHECK(s.allows(99));
    CHECK(!s.allows(100));
    s.bind(200);
    CHECK(s.should_switch_now());
    s.limit_cores(~0u);
    CHECK_EQ(s.core_limit(), kMany);
    CHECK(!s.should_switch_now());
}

// Without room for more there is core 0, and no memory for them changes
// nothing.
void cores_without_memory_leave_the_first() {
    Scheduler s;
    CHECK(s.init(0x1000));
    CHECK_EQ(s.core_count(), 1u);
    {
        const FailingMemory none(0);
        CHECK(!s.reserve_cores(100));
    }
    CHECK_EQ(s.core_limit(), 1u);
    s.bind(1);
    CHECK_EQ(s.current(), -1);
    s.bind(0);
    CHECK_EQ(s.current(), 0);
}

void init_lifts_the_limit() {
    Cores s;
    s.init(0x1000);
    s.limit_cores(1);
    s.init(0x1000);
    CHECK_EQ(s.core_limit(), kCores);
}

// A repeatable source of numbers.
struct Random {
    u64 state;
    u32 below(u32 n) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<u32>((state >> 16) % n);
    }
};

bool at_most_on(i32 bound, u32 core) { return bound < 0 || bound == static_cast<i32>(core); }

// Whether the task is kept off the core, past the claims core 0 keeps.
bool kept_off(const Scheduler& s, u32 id, u32 core) {
    return core == 0 && s.kept_off_first() == static_cast<i32>(id) && s.allows(1);
}

// What the rules say, worked out from the slots alone.
bool may_take(const Scheduler& s, u32 id, u32 core) {
    const Scheduler::Slot& slot = s.slot(id);
    if (slot.state != TaskState::Ready || slot.suspended || !at_most_on(slot.core, core) ||
        !at_most_on(slot.stack_core, core) || !at_most_on(slot.start_core, core)) {
        return false;
    }
    if (kept_off(s, id, core) && slot.stack_core != static_cast<i32>(core) &&
        slot.start_core != static_cast<i32>(core)) {
        return false;
    }
    for (u32 i = 0; i < s.size(); ++i) {
        const Scheduler::Slot& other = s.slot(i);
        if (other.state == TaskState::Running && !other.suspended &&
            other.core != static_cast<i32>(core) && other.priority > slot.priority) {
            return false;
        }
    }
    return true;
}

void check_answers(Scheduler& s, u32 cores, i8 probe) {
    i32 top = Scheduler::kNoPriority;
    std::vector<bool> below(cores);
    for (u32 i = 0; i < s.size(); ++i) {
        const Scheduler::Slot& slot = s.slot(i);
        CHECK(slot.core < 0 || slot.stack_core < 0);
        if (slot.state == TaskState::Running) {
            CHECK(slot.core >= 0);
            CHECK_EQ(slot.stack_core, -1);
            CHECK_EQ(slot.start_core, -1);
            if (!slot.suspended) {
                top = slot.priority > top ? slot.priority : top;
                if (slot.priority < probe) {
                    below[static_cast<u32>(slot.core)] = true;
                }
            }
        }
        if (slot.state == TaskState::Free) {
            CHECK(nowhere(slot));
            CHECK_EQ(slot.start_core, -1);
        }
        // A slot a core is on is that core's current task, so no task is
        // ever on two cores.
        const i32 on = slot.core >= 0 ? slot.core : slot.stack_core;
        if (on >= 0) {
            s.bind(static_cast<u32>(on));
            CHECK_EQ(s.current(), static_cast<i32>(i));
        }
        CHECK(s.in_use(static_cast<i32>(i)) == (on >= 0));
    }
    CHECK_EQ(s.top_priority(), top);

    for (u32 c = 0; c < cores; ++c) {
        CHECK(s.runs_below(c, probe) == below[c]);
        s.bind(c);
        const i32 cur = s.current();
        if (cur >= 0) {
            const Scheduler::Slot& slot = s.slot(static_cast<u32>(cur));
            CHECK(slot.core == static_cast<i32>(c) || slot.stack_core == static_cast<i32>(c));
        }
        bool elsewhere = false;
        u32 count = 0;
        i32 best = -1;
        for (u32 i = 0; i < s.size(); ++i) {
            const Scheduler::Slot& slot = s.slot(i);
            elsewhere = elsewhere || (slot.state == TaskState::Running &&
                                      slot.core != static_cast<i32>(c));
            if (!may_take(s, i, c)) {
                continue;
            }
            ++count;
            if (best < 0 || slot.priority > s.slot(static_cast<u32>(best)).priority ||
                (slot.priority == s.slot(static_cast<u32>(best)).priority &&
                 slot.seq < s.slot(static_cast<u32>(best)).seq)) {
                best = static_cast<i32>(i);
            }
        }
        // Where one has to switch, the look at them all at once says so.
        CHECK(s.may_have_to_switch() || cur < 0 ||
              s.slot(static_cast<u32>(cur)).core != static_cast<i32>(c) ||
              !s.should_switch_now());
        CHECK(s.running_elsewhere() == elsewhere);
        CHECK_EQ(s.eligible_ready_count(c), count);
        CHECK_EQ(s.pick_next(), best);
    }
}

// One thing a core does before it lets go of the scheduler: take what it
// should, or stand idle on a task it may not run. False when it is done.
bool step_core(Scheduler& s, u32 core) {
    s.bind(core);
    if (s.should_switch_now()) {
        const i32 next = s.pick_next();
        if (next >= 0) {
            CHECK(s.switch_to(next));
        } else {
            s.park();
        }
        return true;
    }
    const i32 cur = s.current();
    if (cur < 0) {
        return false;
    }
    const Scheduler::Slot& slot = s.slot(static_cast<u32>(cur));
    const bool runs = slot.state == TaskState::Running && !slot.suspended;
    if (!runs && slot.stack_core != static_cast<i32>(core)) {
        s.park();
        return true;
    }
    return false;
}

void settle(Scheduler& s, u32 cores) {
    u32 rounds = 0;
    for (bool changed = true; changed;) {
        changed = false;
        for (u32 c = 0; c < cores; ++c) {
            changed = step_core(s, c) || changed;
        }
        CHECK(++rounds < 100);
    }
}

// Once every core has done what it should, the running tasks share the
// highest priority and no core is idle while one of that priority is open.
void check_settled(Scheduler& s, u32 cores) {
    const i32 top = s.top_priority();
    u32 running = 0;
    bool open_at_top = false;
    for (u32 i = 0; i < s.size(); ++i) {
        const Scheduler::Slot& slot = s.slot(i);
        if (slot.state == TaskState::Running) {
            ++running;
            CHECK(!slot.suspended);
            CHECK_EQ(slot.priority, top);
        }
        if (slot.state == TaskState::Ready && !slot.suspended) {
            CHECK(slot.priority <= top);
            open_at_top = open_at_top || (slot.priority == top && nowhere(slot) &&
                                          slot.start_core < 0);
        }
    }
    CHECK(running <= cores);
    CHECK(!open_at_top || running == cores);
    for (u32 c = 0; c < cores; ++c) {
        s.bind(c);
        CHECK(!s.should_switch_now());
    }
}

void random_schedules_keep_the_rules() {
    u32 side_by_side = 0;
    u32 taken_from_running = 0;
    u32 held_after_removal = 0;
    for (u32 round = 0; round < 100; ++round) {
        Random random{0x9E3779B97F4A7C15ull * (round + 1)};
        // Few cores as a rule, and more than a word of bits in some of the rounds.
        const u32 cores = 2 + round % 3 + (round % 25 == 24 ? 66 : 0);
        Cores s(cores);
        s.init(0x1000);
        for (u32 step = 0; step < 300; ++step) {
            const u32 core = random.below(cores);
            const u32 id = random.below(10);
            const i8 pri = static_cast<i8>(static_cast<i32>(random.below(3)) - 1);
            const TaskState state = s.slot(id).state;
            const bool running = state == TaskState::Running;
            s.bind(core);
            switch (random.below(10)) {
            case 0:
                // Only the first ten slots are in play.
                for (u32 i = 0; i < 10; ++i) {
                    if (s.slot(i).state == TaskState::Free) {
                        CHECK_EQ(s.add(0x2000 + step * 0x100, pri), static_cast<i32>(i));
                        break;
                    }
                }
                break;
            case 1:
            case 2:
                s.wake(static_cast<i32>(id));
                break;
            case 3:
                // Only a core itself makes its task wait.
                if (s.current() >= 0) {
                    s.wait(s.current());
                }
                break;
            case 4:
                taken_from_running += running ? 1 : 0;
                s.suspend(static_cast<i32>(id));
                break;
            case 5:
                s.resume(static_cast<i32>(id));
                break;
            case 6:
                taken_from_running += running ? 1 : 0;
                s.remove(static_cast<i32>(id));
                break;
            case 7:
                s.set_priority(static_cast<i32>(id), pri);
                break;
            case 8:
                for (u32 i = 0; i < s.size(); ++i) {
                    const bool held = s.in_use(static_cast<i32>(i));
                    const bool removed = s.slot(i).state == TaskState::Removed;
                    s.release(static_cast<i32>(i));
                    if (removed) {
                        held_after_removal += held ? 1 : 0;
                        CHECK(s.slot(i).state ==
                              (held ? TaskState::Removed : TaskState::Free));
                    }
                }
                break;
            default:
                if (s.should_preempt() && s.pick_next() >= 0) {
                    CHECK(s.switch_to(s.pick_next()));
                }
                break;
            }
            check_answers(s, cores, pri);
            settle(s, cores);
            check_answers(s, cores, pri);
            check_settled(s, cores);
            s.bind(0);
            side_by_side += s.running_elsewhere() ? 1 : 0;
        }
    }
    CHECK(side_by_side > 1000);
    CHECK(taken_from_running > 500);
    CHECK(held_after_removal > 100);
}

// The answers a scan of every slot gives, which the lists, the counts and
// the index have to agree with.
namespace scan {

bool listed(const Scheduler::Slot& slot) { return slot.state == TaskState::Ready; }

bool active(const Scheduler::Slot& slot) {
    return slot.state == TaskState::Ready || slot.state == TaskState::Running ||
           slot.state == TaskState::Waiting;
}

i32 top_besides(const Scheduler& s, i32 core) {
    i32 top = Scheduler::kNoPriority;
    for (u32 i = 0; i < s.size(); ++i) {
        const Scheduler::Slot& slot = s.slot(i);
        if (slot.state == TaskState::Running && !slot.suspended &&
            slot.core != static_cast<i32>(core) && slot.priority > top) {
            top = slot.priority;
        }
    }
    return top;
}

bool before(const Scheduler::Slot& a, const Scheduler::Slot& b) {
    return a.priority != b.priority ? a.priority > b.priority : a.seq < b.seq;
}

i32 pick(const Scheduler& s, u32 core) {
    if (!s.allows(core)) {
        return -1;
    }
    i32 best = -1;
    for (u32 i = 0; i < s.size(); ++i) {
        if (may_take(s, i, core) &&
            (best < 0 || before(s.slot(i), s.slot(static_cast<u32>(best))))) {
            best = static_cast<i32>(i);
        }
    }
    return best;
}

void check(Scheduler& s, u32 cores, const std::vector<u32>& addresses) {
    std::vector<u32> ready;
    u32 active_tasks = 0;
    u32 first_removed = 0xFFFFFFFFu;
    for (u32 i = 0; i < s.size(); ++i) {
        const Scheduler::Slot& slot = s.slot(i);
        active_tasks += active(slot) ? 1 : 0;
        if (listed(slot)) {
            ready.push_back(i);
        }
        if (slot.state == TaskState::Removed && !s.in_use(static_cast<i32>(i))) {
            first_removed = i < first_removed ? i : first_removed;
        }
        // Every Running task is the current one of the core it names.
        if (slot.state == TaskState::Running) {
            CHECK_EQ(s.current_of(static_cast<u32>(slot.core)), static_cast<i32>(i));
            CHECK_EQ(s.running_on(static_cast<u32>(slot.core)), static_cast<i32>(i));
        }
    }
    std::sort(ready.begin(), ready.end(),
              [&](u32 a, u32 b) { return before(s.slot(a), s.slot(b)); });
    std::vector<u32> listed_ready;
    s.for_each_ready([&](u32 id, const Scheduler::Slot& slot) {
        CHECK(&slot == &s.slot(id));
        listed_ready.push_back(id);
    });
    CHECK(listed_ready == ready);
    CHECK_EQ(s.active_count(), active_tasks);
    const i32 release = s.next_to_release();
    CHECK((release >= 0) == (first_removed != 0xFFFFFFFFu));
    if (release >= 0) {
        CHECK(s.slot(static_cast<u32>(release)).state == TaskState::Removed);
        CHECK(!s.in_use(release));
    }
    for (u32 address : addresses) {
        i32 found = -1;
        for (u32 i = 0; i < s.size() && found < 0; ++i) {
            if (active(s.slot(i)) && s.slot(i).task_addr == address) {
                found = static_cast<i32>(i);
            }
        }
        CHECK_EQ(s.find(address), found);
    }
    CHECK_EQ(s.top_priority(), top_besides(s, -1));
    for (u32 c = 0; c < cores; ++c) {
        s.bind(c);
        const i32 next = pick(s, c);
        CHECK_EQ(s.pick_next(), next);
        const i32 cur = s.current();
        const bool may_run = cur >= 0 &&
                             s.slot(static_cast<u32>(cur)).state == TaskState::Running &&
                             !s.slot(static_cast<u32>(cur)).suspended;
        bool preempt = next >= 0;
        bool now = next >= 0;
        if (may_run) {
            const i32 own = s.slot(static_cast<u32>(cur)).priority;
            const i32 other =
                next >= 0 ? s.slot(static_cast<u32>(next)).priority : Scheduler::kNoPriority;
            preempt = next >= 0 && other >= own;
            now = !s.allows(c) || kept_off(s, static_cast<u32>(cur), c) ||
                  own < top_besides(s, -1) || (next >= 0 && other > own);
        }
        CHECK_EQ(s.should_preempt(), preempt);
        CHECK_EQ(s.should_switch_now(), now);
    }
}

}  // namespace scan

// Random calls on up to eight cores, with tasks that share addresses and move
// to others, and cores taken out of use and put back.
void lists_and_queries_agree_with_a_full_scan() {
    const std::vector<u32> addresses = {0, 0x2000, 0x2100, 0x2200, 0x2300, 0x2400, 0x2500};
    u32 shared = 0;
    u32 limited = 0;
    u32 kept = 0;
    for (u32 round = 0; round < 200; ++round) {
        Random random{0xD1B54A32D192ED03ull * (round + 1)};
        const u32 cores = 1 + round % 8;
        const u32 slots = round % 2 == 0 ? 8 : 80;
        auto address = [&] {
            return addresses[random.below(static_cast<u32>(addresses.size()))];
        };
        Cores s;
        CHECK(s.init(0x1000));
        // The larger tables start past one block of slots.
        for (u32 i = 1; slots > 8 && i < 70; ++i) {
            s.add(address(), static_cast<i8>(static_cast<i32>(random.below(5)) - 2));
        }
        for (u32 step = 0; step < 400; ++step) {
            const u32 core = random.below(cores);
            const i32 id = static_cast<i32>(random.below(slots + 1));
            const i8 pri = static_cast<i8>(static_cast<i32>(random.below(5)) - 2);
            s.bind(core);
            switch (random.below(15)) {
            case 0:
            case 1:
                if (s.next_free() >= 0 && static_cast<u32>(s.next_free()) < slots) {
                    const u32 at = address();
                    shared += s.find(at) >= 0 ? 1 : 0;
                    const i32 expected = s.next_free();
                    CHECK_EQ(s.add(at, pri), expected);
                }
                break;
            case 2:
                s.wake(id);
                break;
            case 3:
                s.wait(s.current());
                break;
            case 4:
                s.suspend(id);
                break;
            case 5:
                s.resume(id);
                break;
            case 6:
                s.remove(id);
                break;
            case 7:
                s.set_priority(id, pri);
                break;
            case 8:
                s.release(id);
                break;
            case 9:
                s.set_task_addr(id, address());
                break;
            case 10:
                s.park();
                break;
            case 11:
                if (random.below(8) == 0) {
                    const u32 limit = 1 + random.below(cores);
                    s.limit_cores(limit);
                    limited += limit < cores ? 1 : 0;
                } else {
                    s.leave();
                }
                break;
            case 12:
                if (random.below(4) == 0) {
                    s.keep_off_first(random.below(3) == 0 ? -1 : id);
                    kept += s.kept_off_first() >= 0 ? 1 : 0;
                }
                break;
            default: {
                const i32 next = s.pick_next();
                if (next >= 0 && s.should_preempt()) {
                    CHECK(s.switch_to(next));
                }
                break;
            }
            }
            scan::check(s, cores, addresses);
        }
    }
    CHECK(shared > 500);
    CHECK(limited > 100);
    CHECK(kept > 500);
}

void each_cores_task_is_read_without_binding_it() {
    Cores s;
    s.init(0x1000);
    const i32 a = s.add(0x2000, 0);
    s.bind(2);
    CHECK_EQ(s.current_of(2), -1);
    const i32 b = s.add(0x3000, 0);
    CHECK(s.switch_to(b));
    s.unbind();
    CHECK_EQ(s.current(), -1);
    CHECK_EQ(s.current_of(0), 0);
    CHECK_EQ(s.current_of(1), -1);
    CHECK_EQ(s.current_of(2), b);
    CHECK_EQ(s.current_of(kCores), -1);
    // What no core may take, and what the looking one may.
    CHECK(!s.may_take_now(a));
    s.bind(0);
    CHECK(s.may_take_now(a));
    CHECK(!s.may_take_now(b));
    CHECK(!s.may_take_now(-1));
    s.bind(1);
    CHECK(!s.may_take_now(a));  // its creator's core has to run it first
    s.bind(0);
    s.suspend(a);
    CHECK(!s.may_take_now(a));
}

}  // namespace

int main() {
    boot_task_and_empty_ready();
    each_cores_task_is_read_without_binding_it();
    ordering_by_priority_and_fifo();
    wait_and_wake_order();
    remove_ready_waiting_and_running();
    the_table_grows_and_the_lowest_free_slot_is_taken();
    no_memory_for_a_task_leaves_the_table_as_it_was();
    slots_are_read_while_the_table_grows();
    set_priority_requeues();
    find_across_states();
    switch_to_returns_bool_and_rejects_invalid_targets();
    a_suspended_task_is_not_run_until_resumed();
    the_boot_task_runs_on_core_0();
    a_new_task_first_runs_on_its_creators_core();
    only_the_highest_priority_runs_beside_other_cores();
    slice_end_takes_turns_with_tasks_a_core_may_take();
    the_highest_running_priority_and_the_cores_below_one();
    a_parked_task_runs_again_only_on_its_core();
    leaving_a_parked_task_opens_it_to_every_core();
    a_core_leaves_its_task_for_none();
    switch_to_refuses_another_cores_task();
    tasks_count_as_running_elsewhere();
    removing_a_task_running_elsewhere();
    a_removed_slot_is_not_reused_while_a_core_stands_on_it();
    suspending_a_task_running_elsewhere();
    priority_changes_on_a_task_running_elsewhere();
    init_forgets_the_other_cores();
    cores_past_the_limit_take_nothing();
    a_core_past_the_limit_starts_no_task();
    a_stack_stays_held_until_its_core_leaves_it();
    a_task_kept_off_core_0_runs_on_another();
    a_task_handed_to_a_core_is_picked_there_first();
    core_0_keeps_its_claims_on_a_task_kept_off_it();
    a_released_task_is_kept_off_no_more();
    tasks_kept_off_core_0_besides_it_run_on_another();
    init_lifts_the_limit();
    tasks_run_on_cores_of_any_number();
    cores_without_memory_leave_the_first();
    random_schedules_keep_the_rules();
    lists_and_queries_agree_with_a_full_scan();
    return check::finish("test_sched");
}
