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

#include "types.hpp"

namespace hombre {

enum class TaskState : u8 {
    Free,
    Ready,
    Running,
    Waiting,
    Removed,
};

// Fixed-capacity priority scheduler with FIFO ordering per priority and a
// current task for each processor core. Only tasks of one priority, the
// highest, are picked to run side by side. The caller serialises all calls:
// one core at a time is the looking one, see bind().
// Holds no pointers to guest memory so it can be unit tested on the host.
class Scheduler {
public:
    static constexpr u32 kMaxTasks = 32;
    static constexpr u32 kMaxCores = 32;
    // What top_priority() answers when no core runs a task: below them all.
    static constexpr i32 kNoPriority = -129;

    struct Slot {
        u32 task_addr = 0;
        i8 priority = 0;
        TaskState state = TaskState::Free;
        u64 seq = 0;
        // Held back from running, whatever its state, until resumed.
        bool suspended = false;
        // In the four fields that follow, -1 is no core.
        // The core that runs it. Only that core's switch_to() or park()
        // takes it off, whatever becomes of the state meanwhile.
        i8 core = -1;
        // The core it last ran on.
        i8 last_core = -1;
        // The core that stands idle on its host stack. No other may pick it.
        i8 stack_core = -1;
        // The core that has to run it first.
        i8 start_core = -1;
    };

    // Resets the table and places the boot task in slot 0 as Running with
    // priority 0 on core 0, which becomes the looking core.
    void init(u32 boot_task_addr = 0) {
        for (Slot& s : slots_) {
            s = Slot{};
        }
        for (Core& c : cores_) {
            c = Core{};
        }
        slots_[0] = Slot{boot_task_addr, 0, TaskState::Running, 0};
        slots_[0].core = 0;
        slots_[0].last_core = 0;
        cores_[0].current = 0;
        core_ = 0;
        core_limit_ = kMaxCores;
        next_seq_ = 1;
    }

    // Makes `core` the looking one, whose current task current() gives and
    // for which tasks are picked, switched to and parked. Without a call it
    // is core 0.
    void bind(u32 core) { core_ = core < kMaxCores ? static_cast<i32>(core) : -1; }

    // No core looks: no task is current and none can be picked.
    void unbind() { core_ = -1; }

    // From now on only the cores below count, 1 at least, are given tasks. One
    // past it has to leave the task it runs or stands on, and a task that
    // waits for it to start it is core 0's instead.
    void limit_cores(u32 count) {
        core_limit_ = count == 0 ? 1 : count < kMaxCores ? count : kMaxCores;
        for (Slot& s : slots_) {
            if (s.start_core >= 0 && !allows(static_cast<u32>(s.start_core))) {
                s.start_core = 0;
            }
        }
    }

    u32 core_limit() const { return core_limit_; }

    // Whether the core is one that tasks are given to.
    bool allows(u32 core) const { return core < core_limit_; }

    // Adds a task in the Ready state, or returns -1 when all slots are taken.
    // The looking core, its creator's, has to run it first; core 0 where that
    // one is past the limit.
    i32 add(u32 task_addr, i8 pri) {
        for (u32 i = 0; i < kMaxTasks; ++i) {
            if (slots_[i].state == TaskState::Free) {
                slots_[i] = Slot{task_addr, pri, TaskState::Ready, next_seq_++};
                const bool past = core_ >= 0 && !allows(static_cast<u32>(core_));
                slots_[i].start_core = static_cast<i8>(past ? 0 : core_);
                return static_cast<i32>(i);
            }
        }
        return -1;
    }

    // Marks an active slot Removed. The slot stays occupied until release() is
    // called after switching away from its stack. A core that is on the task
    // keeps it as its current one and has to leave it itself. A caller that
    // removes a task another core runs pauses that core first.
    void remove(i32 id) {
        if (!valid_id(id)) {
            return;
        }
        Slot& s = slots_[id];
        if (s.state == TaskState::Free || s.state == TaskState::Removed) {
            return;
        }
        s.state = TaskState::Removed;
    }

    // Returns a Removed slot to Free so a later add() can reuse it, unless a
    // core still runs the task or stands on its stack.
    void release(i32 id) {
        if (!valid_id(id)) {
            return;
        }
        if (slots_[id].state == TaskState::Removed && !in_use(id)) {
            slots_[id] = Slot{};
        }
    }

    // Transitions a Running task to Waiting.
    void wait(i32 id) {
        if (!valid_id(id)) {
            return;
        }
        if (slots_[id].state == TaskState::Running) {
            slots_[id].state = TaskState::Waiting;
        }
    }

    // Transitions a Waiting task to Ready at the back of its priority's queue.
    void wake(i32 id) {
        if (!valid_id(id)) {
            return;
        }
        if (slots_[id].state == TaskState::Waiting) {
            slots_[id].state = TaskState::Ready;
            slots_[id].seq = next_seq_++;
        }
    }

    // A task that a core runs stays Running there until that core leaves it,
    // but no longer holds lower tasks back on other cores. A caller that
    // suspends a task another core runs pauses that core first.
    void suspend(i32 id) {
        if (occupied(id)) {
            slots_[id].suspended = true;
        }
    }

    // A resumed task that is Ready joins the back of its priority's queue.
    void resume(i32 id) {
        if (!occupied(id) || !slots_[id].suspended) {
            return;
        }
        slots_[id].suspended = false;
        slots_[id].seq = next_seq_++;
    }

    // Updates priority, re-queueing at the back of the new priority if Ready,
    // and returns the previous priority.
    i8 set_priority(i32 id, i8 pri) {
        if (!valid_id(id)) {
            return 0;
        }
        Slot& s = slots_[id];
        if (s.state == TaskState::Free || s.state == TaskState::Removed) {
            return 0;
        }
        const i8 old = s.priority;
        s.priority = pri;
        if (s.state == TaskState::Ready) {
            s.seq = next_seq_++;
        }
        return old;
    }

    void set_task_addr(i32 id, u32 task_addr) {
        if (valid_id(id) && slots_[id].state != TaskState::Free &&
            slots_[id].state != TaskState::Removed) {
            slots_[id].task_addr = task_addr;
        }
    }

    // Returns the highest-priority Ready task (FIFO within a priority) that
    // the looking core may take, or -1 when there is none. It may not take a
    // task that another core runs, stands on or has to run first, nor one
    // below the priority that any other core runs, and none at all past the
    // limit.
    i32 pick_next() const {
        if (!looking_core_allowed()) {
            return -1;
        }
        const i32 floor = top_priority_besides(core_);
        i32 best = -1;
        for (u32 i = 0; i < kMaxTasks; ++i) {
            const Slot& s = slots_[i];
            if (!may_take(s, core_, floor)) {
                continue;
            }
            if (best < 0 || s.priority > slots_[best].priority ||
                (s.priority == slots_[best].priority && s.seq < slots_[best].seq)) {
                best = static_cast<i32>(i);
            }
        }
        return best;
    }

    // Has the looking core run next_id, leaving its current task and that
    // task's stack. If the previous current task is still Running, it becomes
    // Ready at the back of its priority's queue; Waiting and Removed tasks
    // keep their state. False if no core looks, or next_id is not valid and
    // Ready, or it is another core's. The priority other cores run is not
    // checked: should_switch_now() tells a core that runs below it.
    bool switch_to(i32 next_id) {
        if (core_ < 0 || !valid_id(next_id) || !runnable(slots_[next_id]) ||
            !open_to(slots_[next_id], core_)) {
            return false;
        }
        const i32 previous = current();
        if (valid_id(previous)) {
            Slot& left = slots_[previous];
            requeue_if_running(left);
            left.core = -1;
            left.stack_core = -1;
        }
        Slot& s = slots_[next_id];
        s.state = TaskState::Running;
        s.core = static_cast<i8>(core_);
        s.last_core = s.core;
        s.stack_core = -1;
        s.start_core = -1;
        cores_[core_].current = next_id;
        return true;
    }

    // The looking core stops running its current task but stays on its host
    // stack, as an idle loop does. A Running task becomes Ready at the back of
    // its priority's queue. It stays the core's current task, and no other
    // core may pick it, until the core switches to another one.
    void park() {
        const i32 id = current();
        if (!valid_id(id) || slots_[id].state == TaskState::Free) {
            return;
        }
        Slot& s = slots_[id];
        requeue_if_running(s);
        s.core = -1;
        s.stack_core = static_cast<i8>(core_);
    }

    // The looking core leaves its current task and that task's stack for one
    // of no task's, and has no current task. A Running task becomes Ready.
    void leave() {
        const i32 id = current();
        if (!valid_id(id)) {
            return;
        }
        Slot& s = slots_[id];
        requeue_if_running(s);
        s.core = -1;
        s.stack_core = -1;
        cores_[core_].current = -1;
    }

    // The looking core's task, -1 when it has none or no core looks.
    i32 current() const { return core_ < 0 ? -1 : cores_[core_].current; }

    // The task of a core, looking or not, -1 for none. One aligned read, which
    // an interrupt may make while the table changes under it.
    i32 current_of(u32 core) const {
        return core < kMaxCores ? __atomic_load_n(&cores_[core].current, __ATOMIC_RELAXED) : -1;
    }

    // Whether pick_next() would choose the task if no other came before it.
    bool may_take_now(i32 id) const {
        return looking_core_allowed() && valid_id(id) &&
               may_take(slots_[id], core_, top_priority_besides(core_));
    }

    // True while a core runs the task or stands on its stack.
    bool in_use(i32 id) const {
        return valid_id(id) && (slots_[id].core >= 0 || slots_[id].stack_core >= 0);
    }

    i32 find(u32 task_addr) const {
        for (u32 i = 0; i < kMaxTasks; ++i) {
            const TaskState st = slots_[i].state;
            if ((st == TaskState::Ready || st == TaskState::Running || st == TaskState::Waiting) &&
                slots_[i].task_addr == task_addr) {
                return static_cast<i32>(i);
            }
        }
        return -1;
    }

    // True at time-slice end when the looking core may take a Ready task with
    // priority >= the one it runs, or runs none and may take any.
    bool should_preempt() const {
        const i32 next = pick_next();
        if (!current_may_run()) {
            return next >= 0;
        }
        return next >= 0 && slots_[next].priority >= slots_[current()].priority;
    }

    // True when the looking core has to leave its task at once: it may take a
    // Ready task with strictly higher priority, or another core runs a higher
    // one, or it is past the limit, and then there may be nothing to take. For
    // a core that runs no task, true when it may take one.
    bool should_switch_now() const {
        const i32 next = pick_next();
        if (!current_may_run()) {
            return next >= 0;
        }
        const i32 pri = slots_[current()].priority;
        return !looking_core_allowed() || pri < top_priority() ||
               (next >= 0 && slots_[next].priority > pri);
    }

    // The highest priority any core runs, suspended tasks aside, or
    // kNoPriority.
    i32 top_priority() const { return top_priority_besides(-1); }

    // True while a core other than the looking one runs a task. A suspended
    // one counts until its core has left it.
    bool running_elsewhere() const {
        for (const Slot& s : slots_) {
            if (s.state == TaskState::Running && s.core != core_) {
                return true;
            }
        }
        return false;
    }

    // The cores, a bit for each, that run a task of lower priority than pri.
    // Suspended tasks do not count.
    u32 cores_below(i8 pri) const {
        u32 mask = 0;
        for (const Slot& s : slots_) {
            if (counts_as_running(s) && s.priority < pri) {
                mask |= 1u << s.core;
            }
        }
        return mask;
    }

    // The number of Ready tasks pick_next() chooses among for `core`.
    u32 eligible_ready_count(u32 core) const {
        if (!allows(core)) {
            return 0;
        }
        const i32 c = static_cast<i32>(core);
        const i32 floor = top_priority_besides(c);
        u32 n = 0;
        for (const Slot& s : slots_) {
            if (may_take(s, c, floor)) {
                ++n;
            }
        }
        return n;
    }

    bool any_ready() const { return pick_next() >= 0; }

    u32 active_count() const {
        u32 n = 0;
        for (const Slot& s : slots_) {
            if (s.state == TaskState::Ready || s.state == TaskState::Running ||
                s.state == TaskState::Waiting) {
                ++n;
            }
        }
        return n;
    }

    const Slot& slot(u32 id) const { return slots_[id]; }

private:
    static bool valid_id(i32 id) { return id >= 0 && static_cast<u32>(id) < kMaxTasks; }

    bool looking_core_allowed() const {
        return core_ >= 0 && allows(static_cast<u32>(core_));
    }

    static bool runnable(const Slot& s) { return s.state == TaskState::Ready && !s.suspended; }

    static bool counts_as_running(const Slot& s) {
        return s.state == TaskState::Running && !s.suspended;
    }

    // True when no core but `core` has a claim on the task.
    static bool open_to(const Slot& s, i32 core) {
        auto none_or_own = [core](i8 claim) { return claim < 0 || claim == core; };
        return none_or_own(s.core) && none_or_own(s.stack_core) && none_or_own(s.start_core);
    }

    static bool may_take(const Slot& s, i32 core, i32 floor) {
        return runnable(s) && open_to(s, core) && s.priority >= floor;
    }

    // The highest priority run by a core other than `core`; -1 leaves none out.
    i32 top_priority_besides(i32 core) const {
        i32 top = kNoPriority;
        for (const Slot& s : slots_) {
            if (counts_as_running(s) && s.core != core && s.priority > top) {
                top = s.priority;
            }
        }
        return top;
    }

    void requeue_if_running(Slot& s) {
        if (s.state == TaskState::Running) {
            s.state = TaskState::Ready;
            s.seq = next_seq_++;
        }
    }

    bool occupied(i32 id) const {
        return valid_id(id) && slots_[id].state != TaskState::Free &&
               slots_[id].state != TaskState::Removed;
    }

    bool current_may_run() const {
        const i32 id = current();
        return valid_id(id) && counts_as_running(slots_[id]);
    }

    struct Core {
        i32 current = -1;
    };

    Slot slots_[kMaxTasks]{};
    Core cores_[kMaxCores]{};
    // The looking core, -1 for none.
    i32 core_ = 0;
    u32 core_limit_ = kMaxCores;
    u64 next_seq_ = 1;
};

}
