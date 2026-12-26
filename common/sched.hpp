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

#include "addr_index.hpp"
#include "per_core.hpp"
#include "slot_table.hpp"
#include "types.hpp"

namespace hombre {

// Where host contexts are numbered, the tasks' have their slots' numbers and
// the stack of processor n's own, no task's, is kCoreContext + n. Half of the
// numbers are the processors'.
inline constexpr u32 kCoreContext = 0x80000000u;

enum class TaskState : u8 {
    Free,
    Ready,
    Running,
    Waiting,
    Removed,
};

// Priority scheduler with FIFO ordering per priority and a current task for
// each processor core. Only tasks of one priority, the highest, are picked to
// run side by side. The caller serialises all calls: one core at a time is
// the looking one, see bind(). Only current_of() and slot() may be called
// without that, from an interrupt or another core.
//
// What a call costs grows with the cores and the Ready tasks, not with the
// tasks there are: the running ones are the cores' current ones, the Ready
// ones are listed in the order they are to run, and an index finds a task by
// its address.
// Holds no pointers to guest memory so it can be unit tested on the host.
class Scheduler {
public:
    // What top_priority() answers when no core runs a task: below them all.
    static constexpr i32 kNoPriority = -129;

    // What SchedWatchdog notes of a task. The scheduler never reads it.
    struct Watched {
        u64 seq = 0;
        u64 since_us = 0;
        u64 epoch = 0;  // 0 for no note
        bool told = false;
    };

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
        i32 core = -1;
        // The core it last ran on.
        i32 last_core = -1;
        // The core that stands idle on its host stack. No other may pick it.
        i32 stack_core = -1;
        // The core that has to run it first.
        i32 start_core = -1;
        // Kept off core 0 as the task keep_off_first() names is
        // (keep_off_first_too).
        bool off_first = false;
        // The neighbours in the list its state puts it on, -1 at an end: that
        // of the Ready tasks, or that of the Removed ones.
        i32 next = -1;
        i32 prev = -1;
        mutable Watched watched{};
    };

    // Makes room for the cores below count; without it there is core 0 alone.
    // All of them count until limit_cores() says otherwise. False when there
    // is no memory. While no other core looks at the table.
    bool reserve_cores(u32 count) {
        if (!cores_.reserve(count)) {
            return false;
        }
        core_limit_ = cores_.size();
        return true;
    }

    // How many cores there is room for.
    u32 core_count() const { return cores_.size(); }

    // Empties the table and places the boot task in slot 0 as Running with
    // priority 0 on core 0, which becomes the looking core. False when there
    // is no memory for it.
    bool init(u32 boot_task_addr = 0) {
        slots_.clear();
        by_addr_.clear();
        cores_.clear();
        ready_ = List{};
        removed_ = List{};
        active_count_ = 0;
        free_from_ = 0;
        used_cores_ = 0;
        core_ = 0;
        core_limit_ = cores_.size();
        off_first_ = -1;
        handed_ = -1;
        next_seq_ = 1;
        if (!reserve(0)) {
            return false;
        }
        slots_[0] = Slot{boot_task_addr, 0, TaskState::Running, 0};
        slots_[0].core = 0;
        slots_[0].last_core = 0;
        (void)by_addr_.add(boot_task_addr, 0);
        make_current(0, 0);
        active_count_ = 1;
        free_from_ = 1;
        return true;
    }

    // Has slot id there, so that add() can take it without memory. False
    // when there is none, with size() as it was: the index grows first.
    bool reserve(u32 id) {
        if (id >= SlotTable<Slot>::kMaxIds) {
            return false;
        }
        const u32 slots = id < slots_.size() ? slots_.size() : id + 1;
        return by_addr_.reserve(slots) && slots_.reserve(id);
    }

    // The slot add() takes next, -1 when all are taken.
    i32 next_free() const {
        u32 id = free_from_;
        while (id < slots_.size() && slots_[id].state != TaskState::Free) {
            ++id;
        }
        return id < SlotTable<Slot>::kMaxIds ? static_cast<i32>(id) : -1;
    }

    // Makes `core` the looking one, whose current task current() gives and
    // for which tasks are picked, switched to and parked. Without a call it
    // is core 0.
    void bind(u32 core) { core_ = core < cores_.size() ? static_cast<i32>(core) : -1; }

    // No core looks: no task is current and none can be picked.
    void unbind() { core_ = -1; }

    // From now on only the cores below count, 1 at least, are given tasks. One
    // past it has to leave the task it runs or stands on, and a task that
    // waits for it to start it is core 0's instead.
    void limit_cores(u32 count) {
        const u32 all = cores_.size();
        core_limit_ = count == 0 ? 1 : count < all ? count : all;
        for (u32 id = 0; id < slots_.size(); ++id) {
            Slot& s = slots_[id];
            if (s.start_core >= 0 && !allows(static_cast<u32>(s.start_core))) {
                s.start_core = 0;
            }
        }
    }

    u32 core_limit() const { return core_limit_; }

    // Whether the core is one that tasks are given to.
    bool allows(u32 core) const { return core < core_limit_; }

    // Keeps the task in slot id, -1 for none, off core 0 while the cores
    // past it take tasks too: core 0 takes it only where it has to, to
    // start it or to go on with it on its stack, and then has to leave it as
    // a core past the limit leaves its task. For a task that the work of
    // core 0's own interrupts would hold up.
    void keep_off_first(i32 id) { off_first_ = id; }

    // The task kept off core 0, -1 for none.
    i32 kept_off_first() const { return off_first_; }

    // Keeps the task in slot id off core 0 as well, as keep_off_first()
    // does, while keep is true, or until its slot is released.
    void keep_off_first_too(i32 id, bool keep) {
        if (valid_id(id)) {
            at(id).off_first = keep;
        }
    }

    // Has core alone pick the task in slot id next, whatever else is ready,
    // and no core pick anything before: for a task that leaves the core that
    // runs it and goes on on another with nothing let in between.
    void hand_to(i32 id, u32 core) {
        if (occupied(id)) {
            at(id).start_core = static_cast<i32>(core);
            handed_ = id;
        }
    }

    // The task is any other again, should its core not have picked it.
    void end_hand_over() {
        if (valid_id(handed_)) {
            at(handed_).start_core = -1;
        }
        handed_ = -1;
    }

    // Whether the core may run the task in slot id, as far as the limit,
    // keep_off_first() and keep_off_first_too() go.
    bool allows_task(i32 id, u32 core) const {
        return allows(core) &&
               !(core == 0 && valid_id(id) && (id == off_first_ || at(id).off_first) && allows(1));
    }

    // Adds a task in the Ready state in the lowest free slot, or returns -1
    // when none can be had. The looking core, its creator's, has to run it
    // first; core 0 where that one is past the limit.
    i32 add(u32 task_addr, i8 pri) {
        const i32 id = next_free();
        if (id < 0 || !reserve(static_cast<u32>(id))) {
            return -1;
        }
        Slot& s = slots_[static_cast<u32>(id)];
        s = Slot{task_addr, pri, TaskState::Ready, next_seq_++};
        const bool past = core_ >= 0 && !allows(static_cast<u32>(core_));
        s.start_core = past ? 0 : core_;
        (void)by_addr_.add(task_addr, static_cast<u32>(id));
        queue(id);
        ++active_count_;
        free_from_ = static_cast<u32>(id) + 1;
        return id;
    }

    // Marks an active slot Removed. The slot stays occupied until release() is
    // called after switching away from its stack. A core that is on the task
    // keeps it as its current one and has to leave it itself. A caller that
    // removes a task another core runs pauses that core first.
    void remove(i32 id) {
        if (!occupied(id)) {
            return;
        }
        Slot& s = at(id);
        if (s.state == TaskState::Ready) {
            unlink(ready_, id);
        }
        by_addr_.erase(s.task_addr, static_cast<u32>(id));
        s.state = TaskState::Removed;
        link(removed_, id, removed_.tail);
        --active_count_;
    }

    // Returns a Removed slot to Free so a later add() can reuse it, unless a
    // core still runs the task or stands on its stack.
    void release(i32 id) {
        if (!valid_id(id)) {
            return;
        }
        if (at(id).state == TaskState::Removed && !in_use(id)) {
            unlink(removed_, id);
            at(id) = Slot{};
            if (id == off_first_) {
                off_first_ = -1;
            }
            if (id == handed_) {
                handed_ = -1;
            }
            if (static_cast<u32>(id) < free_from_) {
                free_from_ = static_cast<u32>(id);
            }
        }
    }

    // Transitions a Running task to Waiting.
    void wait(i32 id) {
        if (!valid_id(id)) {
            return;
        }
        if (at(id).state == TaskState::Running) {
            at(id).state = TaskState::Waiting;
        }
    }

    // Transitions a Waiting task to Ready at the back of its priority's queue.
    void wake(i32 id) {
        if (!valid_id(id)) {
            return;
        }
        if (at(id).state == TaskState::Waiting) {
            at(id).state = TaskState::Ready;
            at(id).seq = next_seq_++;
            queue(id);
        }
    }

    // A task that a core runs stays Running there until that core leaves it,
    // but no longer holds lower tasks back on other cores. A caller that
    // suspends a task another core runs pauses that core first.
    void suspend(i32 id) {
        if (occupied(id)) {
            at(id).suspended = true;
        }
    }

    // A resumed task that is Ready joins the back of its priority's queue.
    void resume(i32 id) {
        if (!occupied(id) || !at(id).suspended) {
            return;
        }
        at(id).suspended = false;
        requeue(id);
    }

    // Updates priority, re-queueing at the back of the new priority if Ready,
    // and returns the previous priority.
    i8 set_priority(i32 id, i8 pri) {
        if (!occupied(id)) {
            return 0;
        }
        Slot& s = at(id);
        const i8 old = s.priority;
        s.priority = pri;
        if (s.state == TaskState::Ready) {
            requeue(id);
        }
        return old;
    }

    void set_task_addr(i32 id, u32 task_addr) {
        if (occupied(id)) {
            // The one entry makes room for the other.
            by_addr_.erase(at(id).task_addr, static_cast<u32>(id));
            at(id).task_addr = task_addr;
            (void)by_addr_.add(task_addr, static_cast<u32>(id));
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
        if (handed_ >= 0) {
            const Slot& s = at(handed_);
            return runnable(s) && s.start_core == core_ && open_to(s, core_) ? handed_ : -1;
        }
        const i32 floor = top_priority_besides(core_);
        for (i32 id = ready_.head; id >= 0 && at(id).priority >= floor; id = at(id).next) {
            if (may_take(id, core_, floor)) {
                return id;
            }
        }
        return -1;
    }

    // Has the looking core run next_id, leaving its current task and that
    // task's stack. If the previous current task is still Running, it becomes
    // Ready at the back of its priority's queue; Waiting and Removed tasks
    // keep their state. False if no core looks, or next_id is not valid and
    // Ready, or it is another core's. The priority other cores run is not
    // checked: should_switch_now() tells a core that runs below it.
    bool switch_to(i32 next_id) {
        if (core_ < 0 || !valid_id(next_id) || !runnable(at(next_id)) ||
            !open_to(at(next_id), core_)) {
            return false;
        }
        const i32 previous = current();
        if (valid_id(previous)) {
            requeue_if_running(previous);
            at(previous).core = -1;
            at(previous).stack_core = -1;
        }
        unlink(ready_, next_id);
        Slot& s = at(next_id);
        s.state = TaskState::Running;
        s.core = core_;
        s.last_core = s.core;
        s.stack_core = -1;
        s.start_core = -1;
        if (next_id == handed_) {
            handed_ = -1;
        }
        make_current(static_cast<u32>(core_), next_id);
        return true;
    }

    // The looking core stops running its current task but stays on its host
    // stack, as an idle loop does. A Running task becomes Ready at the back of
    // its priority's queue. It stays the core's current task, and no other
    // core may pick it, until the core switches to another one.
    void park() {
        const i32 id = current();
        if (!valid_id(id) || at(id).state == TaskState::Free) {
            return;
        }
        requeue_if_running(id);
        at(id).core = -1;
        at(id).stack_core = core_;
    }

    // The looking core leaves its current task and that task's stack for one
    // of no task's, and has no current task. A Running task becomes Ready.
    void leave() {
        const i32 id = current();
        if (!valid_id(id)) {
            return;
        }
        requeue_if_running(id);
        at(id).core = -1;
        at(id).stack_core = -1;
        make_current(static_cast<u32>(core_), -1);
    }

    // The looking core's task, -1 when it has none or no core looks.
    i32 current() const { return core_ < 0 ? -1 : cores_[static_cast<u32>(core_)].current; }

    // The task of a core, looking or not, -1 for none. One aligned read, which
    // an interrupt may make while the table changes under it.
    i32 current_of(u32 core) const {
        const Core* const c = cores_.get(core);
        return c != nullptr ? __atomic_load_n(&c->current, __ATOMIC_RELAXED) : -1;
    }

    // Whether pick_next() would choose the task if no other came before it.
    bool may_take_now(i32 id) const {
        return looking_core_allowed() && valid_id(id) &&
               may_take(id, core_, top_priority_besides(core_));
    }

    // True while a core runs the task or stands on its stack.
    bool in_use(i32 id) const {
        return valid_id(id) && (at(id).core >= 0 || at(id).stack_core >= 0);
    }

    // The lowest slot of a task at the address, removed ones aside, -1 for
    // none.
    i32 find(u32 task_addr) const { return by_addr_.find(task_addr); }

    // True at time-slice end when the looking core may take a Ready task with
    // priority >= the one it runs, or runs none and may take any.
    bool should_preempt() const {
        const i32 next = pick_next();
        const Slot* own = running_current();
        if (own == nullptr) {
            return next >= 0;
        }
        return next >= 0 && at(next).priority >= own->priority;
    }

    // True when the looking core has to leave its task at once: it may take a
    // Ready task with strictly higher priority, or another core runs a higher
    // one, or it is past the limit or the task is kept off it, and then there
    // may be nothing to take. For a core that runs no task, true when it may
    // take one.
    bool should_switch_now() const {
        const i32 next = pick_next();
        const Slot* own = running_current();
        if (own == nullptr) {
            return next >= 0;
        }
        const i32 pri = own->priority;
        return !looking_core_allowed() || !allows_task(current(), static_cast<u32>(core_)) ||
               pri < top_priority() || (next >= 0 && at(next).priority > pri);
    }

    // Whether some core that is on a task, also one another core took from it,
    // has should_switch_now(), or may have: false is certain, and found with
    // one look at each core, where asking each of them has every one look at
    // all the others.
    bool may_have_to_switch() const {
        const i32 top = top_priority();
        const i32 next = find_ready([](u32, const Slot& s) { return !s.suspended; });
        for (u32 core = 0; core < used_cores_; ++core) {
            const i32 id = current_of(core);
            if (id < 0 || at(id).core != static_cast<i32>(core)) {
                continue;
            }
            const Slot& s = at(id);
            if (!counts_as_running(s) || s.priority < top ||
                (next >= 0 && at(next).priority > s.priority) ||
                !allows(core) || !allows_task(id, core)) {
                return true;
            }
        }
        return false;
    }

    // The highest priority any core runs, suspended tasks aside, or
    // kNoPriority.
    i32 top_priority() const { return top_priority_besides(-1); }

    // True while a core other than the looking one runs a task. A suspended
    // one counts until its core has left it.
    bool running_elsewhere() const {
        for (u32 core = 0; core < used_cores_; ++core) {
            if (static_cast<i32>(core) != core_ && running_on(core) >= 0) {
                return true;
            }
        }
        return false;
    }

    // The task the core runs, in state Running, -1 for none.
    i32 running_on(u32 core) const {
        const i32 id = current_of(core);
        return id >= 0 && at(id).state == TaskState::Running &&
                       at(id).core == static_cast<i32>(core)
                   ? id
                   : -1;
    }

    // Whether the core runs a task of lower priority than pri. A suspended
    // task does not count.
    bool runs_below(u32 core, i8 pri) const {
        const i32 id = running_on(core);
        return id >= 0 && !at(id).suspended && at(id).priority < pri;
    }

    // The number of Ready tasks pick_next() chooses among for `core`.
    u32 eligible_ready_count(u32 core) const {
        if (!allows(core)) {
            return 0;
        }
        const i32 c = static_cast<i32>(core);
        const i32 floor = top_priority_besides(c);
        u32 n = 0;
        for_each_ready([&](u32 id, const Slot&) {
            if (may_take(static_cast<i32>(id), c, floor)) {
                ++n;
            }
        });
        return n;
    }

    bool any_ready() const { return pick_next() >= 0; }

    // The Ready, Running and Waiting tasks.
    u32 active_count() const { return active_count_; }

    // Calls fn with the slot number and the slot of every Ready task,
    // suspended ones too, in the order they are to run. fn changes nothing
    // here.
    template <typename Fn>
    void for_each_ready(Fn&& fn) const {
        for (i32 id = ready_.head; id >= 0; id = at(id).next) {
            fn(static_cast<u32>(id), at(id));
        }
    }

    // The first of them that pred accepts, -1 for none.
    template <typename Pred>
    i32 find_ready(Pred&& pred) const {
        for (i32 id = ready_.head; id >= 0; id = at(id).next) {
            if (pred(static_cast<u32>(id), at(id))) {
                return id;
            }
        }
        return -1;
    }

    // The first Removed task that no core runs or stands on, which release()
    // would free, -1 for none.
    i32 next_to_release() const {
        i32 id = removed_.head;
        while (id >= 0 && in_use(id)) {
            id = at(id).next;
        }
        return id;
    }

    // One more than the highest slot there has been.
    u32 size() const { return slots_.size(); }

    // True for a number that names a slot there is.
    bool valid(i32 id) const { return valid_id(id); }

    // The slot numbered id; an empty one past size().
    const Slot& slot(u32 id) const {
        static const Slot none{};
        const Slot* s = slots_.get(id);
        return s != nullptr ? *s : none;
    }

private:
    static_assert(SlotTable<Slot>::kMaxIds <= kCoreContext, "a task's number is no processor's");

    // A list through the slots' next and prev, -1 when empty.
    struct List {
        i32 head = -1;
        i32 tail = -1;
    };

    bool valid_id(i32 id) const { return id >= 0 && static_cast<u32>(id) < slots_.size(); }

    Slot& at(i32 id) { return slots_[static_cast<u32>(id)]; }
    const Slot& at(i32 id) const { return slots_[static_cast<u32>(id)]; }

    // Puts the task behind the one at after, first with -1.
    void link(List& list, i32 id, i32 after) {
        Slot& s = at(id);
        s.prev = after;
        s.next = after >= 0 ? at(after).next : list.head;
        (after >= 0 ? at(after).next : list.head) = id;
        (s.next >= 0 ? at(s.next).prev : list.tail) = id;
    }

    void unlink(List& list, i32 id) {
        Slot& s = at(id);
        (s.prev >= 0 ? at(s.prev).next : list.head) = s.next;
        (s.next >= 0 ? at(s.next).prev : list.tail) = s.prev;
        s.next = -1;
        s.prev = -1;
    }

    // Lists a task that became Ready, or joins its priority's queue anew,
    // behind the last of its priority or a higher one.
    void queue(i32 id) {
        i32 after = ready_.tail;
        while (after >= 0 && at(after).priority < at(id).priority) {
            after = at(after).prev;
        }
        link(ready_, id, after);
    }

    // Gives a task a new place in time, which moves a Ready one to the back
    // of its priority's queue.
    void requeue(i32 id) {
        at(id).seq = next_seq_++;
        if (at(id).state == TaskState::Ready) {
            unlink(ready_, id);
            queue(id);
        }
    }

    void make_current(u32 core, i32 id) {
        __atomic_store_n(&cores_[core].current, id, __ATOMIC_RELAXED);
        if (core >= used_cores_) {
            used_cores_ = core + 1;
        }
    }

    bool looking_core_allowed() const {
        return core_ >= 0 && allows(static_cast<u32>(core_));
    }

    static bool runnable(const Slot& s) { return s.state == TaskState::Ready && !s.suspended; }

    static bool counts_as_running(const Slot& s) {
        return s.state == TaskState::Running && !s.suspended;
    }

    // True when no core but `core` has a claim on the task.
    static bool open_to(const Slot& s, i32 core) {
        auto none_or_own = [core](i32 claim) { return claim < 0 || claim == core; };
        return none_or_own(s.core) && none_or_own(s.stack_core) && none_or_own(s.start_core);
    }

    // A task kept off core 0 that core 0 has a claim on is still its own.
    bool may_take(i32 id, i32 core, i32 floor) const {
        const Slot& s = at(id);
        const bool claimed = s.stack_core == core || s.start_core == core;
        return runnable(s) && open_to(s, core) && s.priority >= floor &&
               (claimed || allows_task(id, static_cast<u32>(core)));
    }

    // The highest priority run by a core other than `core`; -1 leaves none out.
    i32 top_priority_besides(i32 core) const {
        i32 top = kNoPriority;
        for (u32 other = 0; other < used_cores_; ++other) {
            const i32 id = running_on(other);
            if (id >= 0 && static_cast<i32>(other) != core && !at(id).suspended &&
                at(id).priority > top) {
                top = at(id).priority;
            }
        }
        return top;
    }

    void requeue_if_running(i32 id) {
        if (at(id).state == TaskState::Running) {
            at(id).state = TaskState::Ready;
            at(id).seq = next_seq_++;
            queue(id);
        }
    }

    bool occupied(i32 id) const {
        return valid_id(id) && at(id).state != TaskState::Free &&
               at(id).state != TaskState::Removed;
    }

    // The looking core's task where it may run on, else nullptr.
    const Slot* running_current() const {
        const i32 id = current();
        return valid_id(id) && counts_as_running(at(id)) ? &at(id) : nullptr;
    }

    struct Core {
        i32 current = -1;
    };

    SlotTable<Slot> slots_;
    // The slots of the tasks that are not Removed, by task address.
    AddrIndex by_addr_;
    PerCore<Core> cores_;
    // The Ready tasks, highest priority first, then by seq; the Removed ones
    // in the order they were removed.
    List ready_;
    List removed_;
    u32 active_count_ = 0;
    // No slot below is Free.
    u32 free_from_ = 0;
    // One more than the highest core that has had a task.
    u32 used_cores_ = 0;
    // The looking core, -1 for none.
    i32 core_ = 0;
    u32 core_limit_ = 1;
    // The task kept off core 0, -1 for none.
    i32 off_first_ = -1;
    // The task hand_to() has one core pick, -1 for none.
    i32 handed_ = -1;
    u64 next_seq_ = 1;
};

}
