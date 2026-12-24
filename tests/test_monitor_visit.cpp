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

#include "monitor/monitor_visit.hpp"
#include "check.hpp"

#include <initializer_list>

using namespace hombre;

namespace {

// A machine on whose first processor the monitor runs, with what it asks of
// it counted.
struct Machine {
    static inline LibraryLock<>* lock = nullptr;
    static inline u32 snapshots = 0;
    static inline u32 task_looks = 0;
    static inline u32 stranded_looks = 0;
    static inline u32 leaves = 0;

    LockEntry (*enter)() = [] { return lock->enter_from_interrupt(0); };
    void (*leave)() = [] {
        ++leaves;
        (void)lock->unlock();
    };
    void (*snapshot)(u32& out) = [](u32& out) {
        CHECK(lock->held_by(0));
        ++snapshots;
        out = 1;
    };
    void (*tasks)(u32& out) = [](u32& out) {
        ++task_looks;
        out = 2;
    };
    bool (*stranded)(u64 now_us, u32& out) = [](u64, u32&) {
        CHECK(lock->held_by(0));
        ++stranded_looks;
        return true;
    };
};

struct Rig {
    Rig() {
        Machine::lock = &lock;
        Machine::snapshots = Machine::task_looks = 0;
        Machine::stranded_looks = Machine::leaves = 0;
    }

    // One read, the system's lock having been busy for busy_us; extra is set
    // if more was read while still let in.
    MonitorRead look(u64 busy_us = 0) {
        extra = false;
        return monitor_read(machine, shown, busy_us, [this] {
            CHECK(lock.held_by(0));
            extra = true;
        });
    }

    bool watch(u64 now) {
        u32 found = 0;
        return monitor_watch(machine, now, next_us, 100, found);
    }

    LibraryLock<> lock;
    Machine machine;
    u32 shown = 0;
    u64 next_us = 0;
    bool extra = false;
};

// A free lock is taken for the look and given back.
void a_free_lock_is_taken_for_the_look() {
    Rig r;
    CHECK_EQ(r.look(), MonitorRead::Whole);
    CHECK_EQ(r.shown, 1u);
    CHECK(r.extra);
    CHECK_EQ(Machine::leaves, 1u);
    CHECK(!r.lock.held());
}

// What the first processor holds already is read as with one processor, at
// once, and stays held.
void the_own_processors_hold_is_read_through() {
    Rig r;
    r.lock.lock(0);
    CHECK_EQ(r.look(), MonitorRead::Whole);
    CHECK_EQ(r.shown, 1u);
    CHECK(r.extra);
    CHECK_EQ(Machine::leaves, 0u);
    CHECK(r.lock.held_by(0));
}

// While another processor holds the lock the look waits, and after the busy
// limit it takes the tasks alone, which need no lock.
void another_processors_hold_leaves_the_tasks_after_a_while() {
    Rig r;
    r.lock.lock(1);
    CHECK_EQ(r.look(kMonitorBusyUs - 1), MonitorRead::Nothing);
    CHECK_EQ(r.shown, 0u);
    CHECK_EQ(Machine::task_looks, 0u);
    CHECK_EQ(r.look(kMonitorBusyUs), MonitorRead::Tasks);
    CHECK_EQ(r.shown, 2u);
    CHECK(!r.extra);
    CHECK_EQ(Machine::snapshots, 0u);
    CHECK_EQ(Machine::leaves, 0u);
    CHECK(r.lock.held_by(1));
}

// A task left waiting is looked for only with the lock taken: while any
// processor holds it, the first one too, tasks wait for it that are not
// stranded. Such a look is tried again at once.
void a_stranded_task_is_looked_for_only_with_the_lock_taken() {
    Rig r;
    for (const u32 holder : {0u, 1u}) {
        r.lock.lock(holder);
        CHECK(!r.watch(1000));
        CHECK_EQ(Machine::stranded_looks, 0u);
        CHECK_EQ(r.next_us, 0u);
        CHECK(r.lock.held_by(holder));
        (void)r.lock.unlock();
    }
    CHECK_EQ(Machine::leaves, 0u);
    CHECK(r.watch(1000));
    CHECK_EQ(Machine::stranded_looks, 1u);
    CHECK_EQ(r.next_us, 1100u);
    CHECK(!r.lock.held());
    CHECK(!r.watch(1099));  // not yet again
    CHECK_EQ(Machine::stranded_looks, 1u);
    CHECK(r.watch(1100));
}

}

int main() {
    a_free_lock_is_taken_for_the_look();
    the_own_processors_hold_is_read_through();
    another_processors_hold_leaves_the_tasks_after_a_while();
    a_stranded_task_is_looked_for_only_with_the_lock_taken();
    return check::finish("test_monitor_visit");
}
