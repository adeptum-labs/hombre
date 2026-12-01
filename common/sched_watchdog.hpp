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

#pragma once

#include "sched.hpp"
#include "types.hpp"

namespace hombre {

// Looks, with several processors, for a Ready task that only one of them may
// run and that no priority holds back, yet has not run for long: a sign that a
// wake-up was lost. It only reads the table, where it keeps its notes. The
// caller looks now and then, while no processor changes it.
class SchedWatchdog {
public:
    // How long such a task waits before it is told of.
    static constexpr u64 kStrandedUs = 1000000;
    // Looks further apart than this say nothing of what happened between them,
    // such as a long stretch in which no processor could take the lock.
    static constexpr u64 kGapUs = 250000;

    struct Stranded {
        u32 slot = 0;
        u32 task_addr = 0;
        u32 core = 0;
        u64 waited_us = 0;
    };

    // held is true while a processor keeps the others out, as under Forbid,
    // when none of their tasks can run. True once for each task found waiting
    // that long, with it in out.
    bool look(const Scheduler& sched, bool held, u64 now_us, Stranded& out) {
        // A gap or an owner makes every note an old one.
        if (epoch_ == 0 || held || now_us - last_us_ > kGapUs) {
            epoch_ = ++epochs_;
        }
        last_us_ = now_us;
        if (held) {
            return false;
        }
        const i32 top = sched.top_priority();
        const i32 found = sched.find_ready([&](u32, const Scheduler::Slot& s) {
            const i32 claim = s.stack_core >= 0 ? s.stack_core : s.start_core;
            Scheduler::Watched& note = s.watched;
            if (s.suspended || claim < 0 || s.priority < top) {
                note = {};
                return false;
            }
            // A task that ran meanwhile has joined a queue anew.
            if (note.epoch != epoch_ || note.seq != s.seq) {
                note = {s.seq, now_us, epoch_, false};
                return false;
            }
            if (note.told || now_us - note.since_us < kStrandedUs) {
                return false;
            }
            note.told = true;
            return true;
        });
        if (found < 0) {
            return false;
        }
        const Scheduler::Slot& s = sched.slot(static_cast<u32>(found));
        const i32 claim = s.stack_core >= 0 ? s.stack_core : s.start_core;
        out = {static_cast<u32>(found), s.task_addr, static_cast<u32>(claim),
               now_us - s.watched.since_us};
        return true;
    }

private:
    // No two watchdogs, and no two stretches of one, share a number, so a
    // note says whose it is.
    static inline u64 epochs_ = 0;
    u64 epoch_ = 0;
    u64 last_us_ = 0;
};

}
