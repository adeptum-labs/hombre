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

#include "per_core.hpp"
#include "slot_table.hpp"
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
//
// A task has counts of its own once reserve() made room for its slot, which
// the interrupts only look up.
class CpuMeter {
public:
    static constexpr u32 kWindowSamples = 1000;

    // Makes room for the processors below count; without it processor 0 alone
    // is measured. False when there is no memory. Call it before reserve(),
    // while no other processor samples.
    bool reserve_cores(u32 count) { return cores_.reserve(count); }

    // Makes room for the counts of the tasks in the slots up to this one.
    // False when there is no memory. One caller at a time, and no interrupt.
    bool reserve(u32 slot) {
        if (!tasks_.reserve(slot)) {
            return false;
        }
        for (; counted_slots_ <= slot; ++counted_slots_) {
            if (!tasks_[counted_slots_].ran.reserve(cores_.size())) {
                return false;
            }
        }
        return true;
    }

    // idle is true when processor core was halted or only waited for others to
    // let it go on; otherwise the task in slot ran on it. A slot there is no
    // room for is busy with no task.
    void sample(u32 core, i32 slot, u32 task_addr, bool idle) {
        Core* const own = cores_.get(core);
        if (own == nullptr) {
            return;
        }
        Task* const task =
            !idle && slot >= 0 ? tasks_.get(static_cast<u32>(slot)) : nullptr;
        u64* const ran = task != nullptr ? task->ran.get(core) : nullptr;
        if (ran != nullptr) {
            if (core >= __atomic_load_n(&cores_seen_, __ATOMIC_RELAXED)) {
                note_core(core);
            }
            count_task(*ran, task_addr);
            __atomic_store_n(&task->task_addr, task_addr, __ATOMIC_RELAXED);
        }
        const u64 ticks = __atomic_add_fetch(&own->ticks, idle ? kTick : kTick | kBusyTick,
                                             __ATOMIC_RELAXED);
        if (core == 0 && low(ticks) >= kWindowSamples) {
            publish();
        }
    }

    // Told by processor core as it slows its ticks, and as they come at their
    // normal rate again.
    void slowed(u32 core, bool slow) {
        Core* const own = cores_.get(core);
        if (own == nullptr) {
            return;
        }
        if (slow) {
            __atomic_fetch_or(&own->slow, kSlowNow | kSlowInWindow, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_and(&own->slow, ~kSlowNow, __ATOMIC_RELAXED);
        }
    }

    u32 busy_permille(u32 core) const {
        const Core* const own = cores_.get(core);
        if (own == nullptr) {
            return 0;
        }
        if (has_published_) {
            return own->busy;
        }
        return permille(high(load(own->ticks)), running_ticks(core));
    }

    // The task's share of one processor, on whichever it ran.
    u32 task_permille(u32 slot, u32 task_addr) const {
        const Task* const task = tasks_.get(slot);
        if (task == nullptr ||
            __atomic_load_n(&task->task_addr, __ATOMIC_RELAXED) != task_addr) {
            return 0;
        }
        if (has_published_) {
            return task->published.task_addr == task_addr ? task->published.permille : 0;
        }
        u32 share = 0;
        for (u32 core = 0; core < task->ran.size(); ++core) {
            const u64 ran = load(task->ran[core]);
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

    // One slot's counts: per processor the ticks of the window under way that
    // found its task running, that task as it was seen last, and the figure of
    // the window closed last.
    struct Task {
        PerCore<u64> ran;
        u32 task_addr = 0;
        Share published{};
    };

    // One processor's counts.
    struct Core {
        // Its ticks in the window under way.
        u64 ticks = 0;
        // The kSlow bits.
        u32 slow = 0;
        // The figure of the window closed last, and what that window's counts
        // are shares of.
        u32 busy = 0;
        u32 window = 0;
    };

    // Raises cores_seen_ to take in core.
    void note_core(u32 core) {
        u32 seen = __atomic_load_n(&cores_seen_, __ATOMIC_RELAXED);
        while (seen <= core &&
               !__atomic_compare_exchange_n(&cores_seen_, &seen, core + 1, true,
                                            __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        }
    }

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

    // The bits of a processor's slow word: its ticks are slow, and were at
    // some time in the window under way.
    static constexpr u32 kSlowNow = 1;
    static constexpr u32 kSlowInWindow = 2;

    // What a processor's counts are shares of, with own of its ticks and
    // window of processor 0's.
    static u32 measured_by(u32 own, u32 window, bool slowed) {
        return slowed && window > own ? window : own;
    }

    u32 running_ticks(u32 core) const {
        return measured_by(low(load(cores_[core].ticks)), low(load(cores_[0].ticks)),
                           __atomic_load_n(&cores_[core].slow, __ATOMIC_RELAXED) != 0);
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
        for (u32 core = 0; core < cores_.size(); ++core) {
            Core& c = cores_[core];
            const u64 counted = __atomic_exchange_n(&c.ticks, 0, __ATOMIC_RELAXED);
            // Ticks slow now are slow in the window that starts, too.
            const u32 slow = __atomic_fetch_and(&c.slow, kSlowNow, __ATOMIC_RELAXED);
            if ((slow & kSlowNow) != 0) {
                __atomic_fetch_or(&c.slow, kSlowInWindow, __ATOMIC_RELAXED);
            }
            c.window = measured_by(low(counted), core == 0 ? 0 : cores_[0].window, slow != 0);
            c.busy = permille(high(counted), c.window);
        }
        const u32 cores = __atomic_load_n(&cores_seen_, __ATOMIC_RELAXED);
        const u32 slots = tasks_.size();
        for (u32 slot = 0; slot < slots; ++slot) {
            Task& task = *tasks_.get(slot);
            const u32 task_addr = __atomic_load_n(&task.task_addr, __ATOMIC_RELAXED);
            u32 share = 0;
            for (u32 core = 0; core < cores && core < task.ran.size(); ++core) {
                // A look first: most tasks ran on few of many processors, and
                // this is an interrupt.
                if (load(task.ran[core]) == 0) {
                    continue;
                }
                const u64 ran = __atomic_exchange_n(&task.ran[core], 0, __ATOMIC_RELAXED);
                if (high(ran) == task_addr) {
                    share += permille(low(ran), cores_[core].window);
                }
            }
            task.published = Share{task_addr, at_most_whole(share)};
        }
        has_published_ = true;
    }

    PerCore<Core> cores_;
    SlotTable<Task> tasks_;
    // The slots below this one have their counts.
    u32 counted_slots_ = 0;
    // One more than the highest processor that found a task running.
    u32 cores_seen_ = 0;
    bool has_published_ = false;
};

}
