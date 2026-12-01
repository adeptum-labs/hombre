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

// Counts what each processor was doing at its timer ticks. Every processor
// samples itself from its own timer interrupt, so each count is one word
// changed atomically and nothing locks. The ticks of processor 0 close the
// window, and the figures are read from its interrupt.
//
// A processor is measured by its own ticks. One that slowed them while it
// halted is measured against the window, of which processor 0 counts the
// ticks: the time it has few or no samples of counts as idle.
class CpuMeter {
public:
    static constexpr u32 kWindowSamples = 1000;
    static constexpr u32 kMaxCores = Scheduler::kMaxCores;

    // idle is true when processor core was halted or only waited for others to
    // let it go on; otherwise the task in slot ran on it. A slot outside the
    // scheduler's range is busy with no task.
    void sample(u32 core, i32 slot, u32 task_addr, bool idle) {
        if (core >= kMaxCores) {
            return;
        }
        if (!idle && slot >= 0 && static_cast<u32>(slot) < Scheduler::kMaxTasks) {
            count_task(ran_[core][slot], task_addr);
            __atomic_store_n(&tasks_[slot], task_addr, __ATOMIC_RELAXED);
        }
        const u64 ticks = __atomic_add_fetch(&ticks_[core], idle ? kTick : kTick | kBusyTick,
                                             __ATOMIC_RELAXED);
        if (core == 0 && low(ticks) >= kWindowSamples) {
            publish();
        }
    }

    // Told by processor core as it slows its ticks, and as they come at their
    // normal rate again.
    void slowed(u32 core, bool slow) {
        if (core >= kMaxCores) {
            return;
        }
        if (slow) {
            __atomic_fetch_or(&slow_[core], kSlowNow | kSlowInWindow, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_and(&slow_[core], ~kSlowNow, __ATOMIC_RELAXED);
        }
    }

    u32 busy_permille(u32 core) const {
        if (core >= kMaxCores) {
            return 0;
        }
        if (has_published_) {
            return busy_[core];
        }
        const u64 ticks = load(ticks_[core]);
        return permille(high(ticks), running_ticks(core));
    }

    // The task's share of one processor, on whichever it ran.
    u32 task_permille(u32 slot, u32 task_addr) const {
        if (slot >= Scheduler::kMaxTasks ||
            __atomic_load_n(&tasks_[slot], __ATOMIC_RELAXED) != task_addr) {
            return 0;
        }
        if (has_published_) {
            return published_[slot].task_addr == task_addr ? published_[slot].permille : 0;
        }
        u32 share = 0;
        for (u32 core = 0; core < kMaxCores; ++core) {
            const u64 ran = load(ran_[core][slot]);
            if (high(ran) == task_addr) {
                share += permille(low(ran), running_ticks(core));
            }
        }
        return at_most_whole(share);
    }

private:
    struct Share {
        u32 task_addr = 0;
        u32 permille = 0;
    };

    // A processor's word of ticks holds how many there were, and above that how
    // many of them found it busy.
    static constexpr u64 kTick = 1;
    static constexpr u64 kBusyTick = u64{1} << 32;

    static u32 low(u64 word) { return static_cast<u32>(word); }
    static u32 high(u64 word) { return static_cast<u32>(word >> 32); }
    static u64 load(const u64& word) { return __atomic_load_n(&word, __ATOMIC_RELAXED); }

    static u32 permille(u32 part, u32 total) {
        return total == 0 ? 0 : part * 1000 / total;
    }

    // Ticks at a window's edge may count for one side only.
    static u32 at_most_whole(u32 share) { return share > 1000 ? 1000 : share; }

    // The bits of a processor's word in slow_: its ticks are slow, and were at
    // some time in the window under way.
    static constexpr u32 kSlowNow = 1;
    static constexpr u32 kSlowInWindow = 2;

    // What a processor's counts are shares of, with own of its ticks and
    // window of processor 0's.
    static u32 measured_by(u32 own, u32 window, bool slowed) {
        return slowed && window > own ? window : own;
    }

    u32 running_ticks(u32 core) const {
        return measured_by(low(load(ticks_[core])), low(load(ticks_[0])),
                           __atomic_load_n(&slow_[core], __ATOMIC_RELAXED) != 0);
    }

    // A task's word holds its address above the ticks that found it running;
    // one of another task in the slot starts over.
    static void count_task(u64& ran, u32 task_addr) {
        u64 old = load(ran);
        u64 next = 0;
        do {
            next = high(old) == task_addr ? old + 1 : static_cast<u64>(task_addr) << 32 | 1;
        } while (!__atomic_compare_exchange_n(&ran, &old, next, true, __ATOMIC_RELAXED,
                                              __ATOMIC_RELAXED));
    }

    void publish() {
        // Processor 0 comes first: its ticks are the window.
        u32 ticks[kMaxCores];
        for (u32 core = 0; core < kMaxCores; ++core) {
            const u64 counted = __atomic_exchange_n(&ticks_[core], 0, __ATOMIC_RELAXED);
            // Ticks slow now are slow in the window that starts, too.
            const u32 slow = __atomic_fetch_and(&slow_[core], kSlowNow, __ATOMIC_RELAXED);
            if ((slow & kSlowNow) != 0) {
                __atomic_fetch_or(&slow_[core], kSlowInWindow, __ATOMIC_RELAXED);
            }
            ticks[core] = measured_by(low(counted), core == 0 ? 0 : ticks[0], slow != 0);
            busy_[core] = permille(high(counted), ticks[core]);
        }
        for (u32 slot = 0; slot < Scheduler::kMaxTasks; ++slot) {
            const u32 task_addr = __atomic_load_n(&tasks_[slot], __ATOMIC_RELAXED);
            u32 share = 0;
            for (u32 core = 0; core < kMaxCores; ++core) {
                const u64 ran = __atomic_exchange_n(&ran_[core][slot], 0, __ATOMIC_RELAXED);
                if (high(ran) == task_addr) {
                    share += permille(low(ran), ticks[core]);
                }
            }
            published_[slot] = Share{task_addr, at_most_whole(share)};
        }
        has_published_ = true;
    }

    // Counted in the window under way: per processor its ticks, and per
    // processor and slot those that found a task running.
    u64 ticks_[kMaxCores]{};
    u64 ran_[kMaxCores][Scheduler::kMaxTasks]{};
    // The task each slot was last seen to hold.
    u32 tasks_[Scheduler::kMaxTasks]{};
    // Per processor the kSlow bits.
    u32 slow_[kMaxCores]{};
    // The figures of the window closed last.
    u32 busy_[kMaxCores]{};
    Share published_[Scheduler::kMaxTasks]{};
    bool has_published_ = false;
};

}
