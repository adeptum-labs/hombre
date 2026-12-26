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

#include "exec_internal.hpp"

#include "../../forbid_gate.hpp"

namespace hombre {

using namespace exec_detail;

// --- several processors -------------------------------------------------

void Exec::enter_core() {
    if (!multi_) {
        return;
    }
    (void)acquire_core();  // no task yet
    idle_loop();
}

void Exec::idle_loop() {
    while (sched_.current() < 0) {
        const SchedBusy busy(*this);
        // A task that forbids left this processor for another: nothing runs
        // here, not even a poll, until it permits.
        if (task_host_.lock->owned_elsewhere(this_core())) {
            free_cores_.put(this_core(), true);
            release_core();
            (void)acquire_core();
            free_cores_.put(this_core(), false);
            continue;
        }
        // A removed task the processor just left for this stack goes now.
        reap_removed();
        // What a poll's code left behind ends with it.
        m_->cpu.exit = ExitReason::None;
        m_->mem.write8(base_ + TDNestCnt, 0xFF);
        m_->mem.write8(base_ + IDNestCnt, 0xFF);
        expire_timers();
        const i32 next = sched_.pick_next();
        if (next >= 0 && switch_to_task(next)) {
            continue;
        }
        const bool input = ExecOps::poll_idle(*this);
        expire_timers();
        const bool timer_pending = task_host_.now_us != nullptr && has_pending_timers();
        // A processor that is to run no task cannot tell: its pick is none
        // whatever is ready.
        if (!input && !timer_pending && sched_.allows(this_core()) && sched_.pick_next() < 0 &&
            !others_may_run()) {
            ExecOps::note_every_task_waits(*this);
            Bus b(*m_);
            ExecOps::wake_boot_task(*this, b);
            if (boot_elsewhere()) {
                evict(static_cast<u32>(core_elsewhere(0)));
            }
        }
    }
}

void Exec::leave_removed(i32 slot) {
    sched_.leave();
    load_context(-1);
    update_owner();
    kick_cores();
    task_host_.switch_to(task_host_.ctx, static_cast<u32>(slot),
                         TaskHost::kCoreContext + this_core());
}

bool Exec::idle_unlocked() {
    if (!multi_) {
        return false;
    }
    const SchedBusy busy(*this);
    const i32 cur = sched_.current();
    if (cur < 0) {
        return false;
    }
    Bus b(*m_);
    if (abandon_if_removed(b)) {
        return true;
    }
    if (!must_leave()) {
        queue_current(b);
        (void)idle_core(false);
        run_rescue();  // a request the halt ended for
        // The halted processors leave the timers to those that go on.
        expire_timers();
        if (abandon_if_removed(b)) {
            return true;
        }
        if (sched_.slot(static_cast<u32>(cur)).suspended) {
            hold_while_suspended(false);
        }
        if (!must_leave()) {
            resume_current(b);
            return true;
        }
    }
    // Back once the first processor picks the task.
    (void)switch_to_task(kOwnStack);
    return true;
}

// Adds to a counter that only the lock's holder writes and others read.
static void count_up(u64& counter, u64 by) {
    __atomic_store_n(&counter, counter + by, __ATOMIC_RELAXED);
}

void Exec::lock_core() {
    const u32 core = this_core();
    if (!task_host_.lock->try_lock(core)) {
        const u64 from = now_us();
        wait_for_lock(core, from);
        const u64 waited = now_us() - from;
        count_up(lock_stats_.waits, 1);
        count_up(lock_stats_.waited_us, waited);
        if (waited > lock_stats_.longest_us) {
            __atomic_store_n(&lock_stats_.longest_us, waited, __ATOMIC_RELAXED);
        }
    }
    count_up(lock_stats_.takes, 1);
}

// A holder is soon done as a rule, and an owner is not: a processor looks for
// the lock a short while unless another owns it, and then halts, so that it
// takes no time of the host's. Woken by a release that named it, it looks as
// long again, as the lock may soon be let go once more. One that has waited
// long has a turn.
void Exec::wait_for_lock(u32 core, u64 from) {
    LibraryLock<>& lock = *task_host_.lock;
    waiting_.add(core);
    u64 looking_from = from;
    do {
        const u64 now = now_us();
        if (now - from >= kTurnAfterUs) {
            lock.give_turn(core);
        }
        if (task_host_.park == nullptr ||
            (now - looking_from < kLookUs && !lock.owned_elsewhere(core))) {
            task_host_.relax(task_host_.ctx);
        } else if (lock.note_waiter(core)) {
            task_host_.park(task_host_.ctx, core);
            if (!lock.noted(core)) {
                looking_from = now_us();
            }
        }
    } while (!lock.try_lock(core));
    (void)waiting_.remove(core);
}

void Exec::unlock_core() {
    const u32 next = task_host_.lock->unlock();
    if (next != LibraryLock<>::kNobody) {
        task_host_.kick(task_host_.ctx, next);
    }
}

bool Exec::waits_for_lock(u32 core) const {
    return waiting_.has(core);
}

Exec::LockStats Exec::lock_stats() const {
    return {__atomic_load_n(&lock_stats_.takes, __ATOMIC_RELAXED),
            __atomic_load_n(&lock_stats_.waits, __ATOMIC_RELAXED),
            __atomic_load_n(&lock_stats_.waited_us, __ATOMIC_RELAXED),
            __atomic_load_n(&lock_stats_.longest_us, __ATOMIC_RELAXED)};
}

void Exec::let_others_in() {
    if (!multi_ || !waiting_.any()) {
        return;
    }
    // One that halts for the lock takes a while to wake: it has a turn, so
    // that the lock stays its to take.
    task_host_.lock->give_waiter_turn();
    release_core();
    // The lock has no queue: taken back at once, it would be gone again before
    // a processor that looks for it saw it free.
    for (u32 turn = 0; turn < kLetInTurns && !task_host_.lock->held() && waiting_.any(); ++turn) {
        task_host_.relax(task_host_.ctx);
    }
    (void)acquire_core();
}

void Exec::release_core() {
    end_lost_move();
    // A Task that cannot be written leaves the saved context whole.
    (void)store_context(sched_.current());
    sched_.unbind();
    unlock_core();
}

bool Exec::acquire_core() {
    lock_core();
    sched_.bind(this_core());
    const i32 cur = sched_.current();
    load_context(cur);
    if (cur < 0 || sched_.slot(static_cast<u32>(cur)).state == TaskState::Removed) {
        return false;
    }
    update_owner();
    return true;
}

bool Exec::may_release() const {
    return switch_hold_ == 0 && sched_busy_ == 0 &&
           ((!forbidden() && forbid_scopes_ == 0) || task_host_.lock->owned_by(this_core()));
}

void Exec::nest_changed() {
    if (nest_count(TDNestCnt) < 0) {
        restart_forbid_clock(sched_.current());
    }
    (void)pass_forbid_gates(GateAt::InlineStore);
    update_owner();
    if (!forbidden() && sched_.should_switch_now()) {
        pending_switch() = true;
        m_->jit->request_resched(this_core());
    }
    kick_cores();
}

// A running task keeps the others out under Forbid, Disable and a library
// call made as under Forbid. A suspended one does so only while held where it
// was preempted in a patch run, which no other task may come into. The code of
// a poll or a timer expiry does while it holds a nest count above what the
// poll found, whether a task runs, waits or there is none.
bool Exec::keeps_others_out() const {
    if (poll_nest_.active && (nest_count(TDNestCnt) > poll_nest_.td ||
                              nest_count(IDNestCnt) > poll_nest_.id)) {
        return true;
    }
    const i32 cur = sched_.current();
    if (cur < 0) {
        return false;
    }
    const Scheduler::Slot& s = sched_.slot(static_cast<u32>(cur));
    if (s.suspended) {
        return tasks_[cur].held_in_patch && s.state != TaskState::Waiting &&
               s.state != TaskState::Removed;
    }
    if (s.state != TaskState::Running) {
        return false;
    }
    // A Forbid that waits for a gated list's writer is not in force yet.
    return forbid_scopes_ != 0 ||
           (forbidden() && (!tasks_[cur].forbid_gated || nest_count(IDNestCnt) >= 0));
}

void Exec::update_owner() {
    if (!multi_) {
        return;
    }
    const u32 core = this_core();
    if (receiving_move()) {
        // The owner already, for a task it has yet to go on with.
        const i32 cur = sched_.current();
        if (cur < 0 || sched_.slot(static_cast<u32>(cur)).state != TaskState::Running) {
            return;
        }
        const bool arrived = cur == moving_;
        moving_ = -1;
        sched_.end_hand_over();
        if (arrived && keeps_others_out()) {
            m_->jit->pause_world();
            list_tasks_elsewhere(true);
            return;
        }
    }
    const bool want = keeps_others_out();
    if (want == task_host_.lock->owned_by(core)) {
        return;
    }
    if (want) {
        (void)task_host_.lock->claim(core);
        m_->jit->pause_world();
        list_tasks_elsewhere(true);
    } else {
        list_tasks_elsewhere(false);
        (void)task_host_.lock->disclaim(core);
    }
}

bool Exec::move_forbidding(i32 cur) {
    const u32 me = this_core();
    if (moving_ >= 0 || task_host_.switch_to == nullptr || !task_host_.lock->owned_by(me)) {
        return false;
    }
    u32 to = me;
    for (u32 core = 0; core < cores() && to == me; ++core) {
        if (core != me && free_cores_.has(core) && sched_.allows_task(cur, core)) {
            to = core;
        }
    }
    if (to == me) {
        return false;
    }
    list_tasks_elsewhere(false);
    (void)task_host_.lock->pass_on(me, to);
    moving_ = cur;
    moving_to_ = to;
    sched_.hand_to(cur, to);
    pending_switch() = false;
    kick_core(to);
    (void)switch_to_task(kOwnStack);
    return true;
}

void Exec::end_lost_move() {
    if (!receiving_move()) {
        return;
    }
    moving_ = -1;
    sched_.end_hand_over();
    (void)task_host_.lock->disclaim(this_core());
    kick_cores();
}

bool Exec::add_forbid_gate(const ForbidGate& gate) {
    if (gate.semaphores == nullptr) {
        return false;
    }
    for (u32 i = 0; i < forbid_gate_count_; ++i) {
        if (forbid_gates_[i].semaphores == gate.semaphores && forbid_gates_[i].ctx == gate.ctx) {
            forbid_gates_[i] = gate;
            return true;
        }
    }
    if (forbid_gate_count_ == kForbidGates) {
        return false;
    }
    forbid_gates_[forbid_gate_count_++] = gate;
    return true;
}

void Exec::remove_forbid_gate(void* ctx) {
    u32 kept = 0;
    for (u32 i = 0; i < forbid_gate_count_; ++i) {
        if (forbid_gates_[i].ctx != ctx) {
            forbid_gates_[kept++] = forbid_gates_[i];
        }
    }
    for (u32 i = kept; i < forbid_gate_count_; ++i) {
        forbid_gates_[i] = ForbidGate{};
    }
    forbid_gate_count_ = kept;
}

bool Exec::semaphore_state(u32 sem, i16& nest, u32& owner) const {
    const u32 at = native::guest_address(*m_, sem);
    u32 count = 0;
    u32 raw = 0;
    if (at == 0 || !m_->mem.read16(at + SS_NESTCOUNT, count) ||
        !m_->mem.read32(at + SS_OWNER, raw)) {
        return false;
    }
    nest = static_cast<i16>(count);
    owner = native::guest_address(*m_, raw);
    return true;
}

u32 Exec::gated_writer(const char** list) const {
    const u32 self = native::guest_address(*m_, task_);
    for (u32 g = 0; g < forbid_gate_count_; ++g) {
        const ForbidGate& gate = forbid_gates_[g];
        u32 semaphores[kGateSemaphores];
        const u32 count = std::min(gate.semaphores(gate.ctx, semaphores, kGateSemaphores),
                                   kGateSemaphores);
        for (u32 i = 0; i < count; ++i) {
            i16 nest = 0;
            u32 owner = 0;
            if (!semaphore_state(semaphores[i], nest, owner) ||
                !forbid_gate::held_for_writing_by_other(nest, owner, self)) {
                continue;
            }
            const i32 id = slot_of(owner);
            if (id < 0) {
                continue;
            }
            const Scheduler::Slot& s = sched_.slot(static_cast<u32>(id));
            if (forbid_gate::keeps_forbid_back(
                    s.state == TaskState::Running || s.state == TaskState::Ready, s.suspended,
                    owner == gate_given_up_)) {
                if (list != nullptr) {
                    *list = gate.list != nullptr ? gate.list : "a list";
                }
                return owner;
            }
        }
    }
    return 0;
}

bool Exec::tasks_on_one_core() const {
    return multi_ && (one_core() || cores() <= 1);
}

bool Exec::holds_gated_list(u32 task) const {
    for (u32 g = 0; g < forbid_gate_count_; ++g) {
        const ForbidGate& gate = forbid_gates_[g];
        u32 semaphores[kGateSemaphores];
        const u32 count = std::min(gate.semaphores(gate.ctx, semaphores, kGateSemaphores),
                                   kGateSemaphores);
        for (u32 i = 0; i < count; ++i) {
            i16 nest = 0;
            u32 owner = 0;
            if (semaphore_state(semaphores[i], nest, owner) && nest > 0 && owner == task) {
                return true;
            }
        }
    }
    return false;
}

bool Exec::in_open_run(bool inline_store) const {
    if (!inline_store) {
        return at_open_native();
    }
    const m68k::Jit::RunState state = m_->jit->save_run_state();
    return state.run_depth > 0 && state.open;
}

// The look and the claim of update_owner that follows are under one hold of
// the lock: a writer takes a list's semaphore only in a call, which needs it.
// With tasks on one processor alone a writer that is Ready can go on only on
// this one: it is handed the processor, which it keeps from every task until
// it lets go (see gate_hold). That switch waits for the preempt hook of the
// task's open run, before its next instruction, where it may be switched
// from. Only the task's own code in an open run waits: what a native runs in
// a closed one, as a hook, a BOOPSI dispatcher or a BeginIO, keeps the lock
// that native holds. The clock bounds the wait; one that reads 0 has no
// rate, as the kernel's when it could not measure the processor's counter,
// or a host without one, and would let the wait go on for good: then no
// Forbid waits.
bool Exec::pass_forbid_gates(GateAt at) {
    const i32 cur = sched_.current();
    if (cur < 0 || m_ == nullptr) {
        return true;
    }
    // At the preempt hook, maybe_preempt's own hold of the scheduler counts.
    const u32 busy = at == GateAt::PreemptHook ? 1 : 0;
    const Scheduler::Slot& s = sched_.slot(static_cast<u32>(cur));
    if (!multi_ || forbid_gate_count_ == 0 || task_ == 0 || nest_count(TDNestCnt) < 0 ||
        nest_count(IDNestCnt) >= 0 || forbid_scopes_ != 0 || poll_nest_.active ||
        switch_hold_ != 0 || sched_busy_ != busy || no_wait_ != 0 ||
        task_host_.lock->owned_by(this_core()) || now_us() == 0 ||
        (at != GateAt::PreemptHook && !in_open_run(at == GateAt::InlineStore)) ||
        s.state != TaskState::Running || s.suspended) {
        tasks_[cur].forbid_gated = false;
        return true;
    }
    forget_given_up();
    const char* list = nullptr;
    u32 writer = gated_writer(&list);
    // Only the time with the lock free counts: while another task's Forbid
    // keeps it, the writer cannot go on either. The time a writer has the
    // processor this one handed it counts from the first time it had it.
    u64 waited = 0;
    u32 handed = 0;
    const u32 me = this_core();
    tasks_[cur].forbid_gated = writer != 0;
    for (;;) {
        const u64 held = writer != 0 && writer == gate_handoff_ ? now_us() - gate_handoff_us_ : 0;
        const forbid_gate::Step step =
            forbid_gate::next_step(writer != 0, waited + held, kForbidGateUs);
        if (step == forbid_gate::Step::Pass) {
            break;
        }
        if (step == forbid_gate::Step::GiveUp) {
            give_up_on(writer, list);
            break;
        }
        const i32 id = slot_of(writer);
        if (tasks_on_one_core() && id >= 0 &&
            sched_.slot(static_cast<u32>(id)).state == TaskState::Ready &&
            sched_.may_take_now(id)) {
            if (at != GateAt::PreemptHook) {
                return true;
            }
            if (gate_handoff_ != writer) {
                gate_handoff_ = writer;
                gate_handoff_us_ = now_us();
                gate_handoff_list_ = list;
            }
            handed = writer;
            if (switch_to_task(id)) {
                if (ExecOps::removed_elsewhere(*this, cur)) {
                    tasks_[cur].forbid_gated = false;
                    end_run(*m_, ExitReason::Stopped);
                    return false;
                }
                writer = gated_writer(&list);
                continue;
            }
        }
        // As in let_others_in: one that halts for the lock, as the writer
        // on its way to let go, has a turn, and the lock stays free until a
        // waiting processor took it.
        if (waiting_.any()) {
            task_host_.lock->give_waiter_turn();
        }
        // Read under the lock: the release of the list that kicks this
        // processor comes after it.
        const u32 seen = kicks_[me];
        gate_waiters_.put(me, true);
        const u64 freed = now_us();
        release_core();
        (void)task_host_.halt(task_host_.ctx, &kicks_[me], seen);
        const u64 now = now_us();
        waited += now > freed ? now - freed : 0;
        if (!acquire_core()) {
            gate_waiters_.put(me, false);
            tasks_[cur].forbid_gated = false;
            if (at == GateAt::Call) {
                Bus b(*m_);
                (void)abandon_if_removed(b);
            } else {
                end_run(*m_, ExitReason::Stopped);
            }
            return false;
        }
        gate_waiters_.put(me, false);
        writer = gated_writer(&list);
    }
    tasks_[cur].forbid_gated = false;
    if (handed != 0 && handed == gate_handoff_) {
        gate_handoff_ = 0;
    }
    return true;
}

// The writer keeps its processor from every task only while a Forbid that
// handed it over waits, and for kForbidGateUs at most, after which the
// Forbid gives up on it.
Exec::GateHold Exec::gate_hold() {
    if (!tasks_on_one_core() || forbid_gate_count_ == 0 || m_ == nullptr || task_ == 0) {
        return GateHold::None;
    }
    const u32 self = native::guest_address(*m_, task_);
    if (!holds_gated_list(self)) {
        if (gate_handoff_ == self) {
            gate_handoff_ = 0;
        }
        return GateHold::None;
    }
    if (gate_handoff_ == self && now_us() - gate_handoff_us_ >= kForbidGateUs) {
        gate_handoff_ = 0;
        give_up_on(self, gate_handoff_list_);
    }
    if (gate_given_up_ == self) {
        return GateHold::None;
    }
    return gate_handoff_ == self ? GateHold::All : GateHold::OwnPriority;
}

void Exec::give_up_on(u32 writer, const char* list) {
    gate_given_up_ = writer;
    if (writer == gate_logged_) {
        return;
    }
    gate_logged_ = writer;
    TaskInfo info;
    const i32 id = slot_of(writer);
    const bool named = id >= 0 && task_info(static_cast<u32>(id), info);
    LogLine().text("exec: Forbid went ahead while ")
        .text(named ? info.name : "a task").text(" still wrote ")
        .text(list != nullptr ? list : "a list").send();
}

// A writer given up on once is waited for again only after it let go of
// every gated list, not while it merely waits or another writer comes first.
void Exec::forget_given_up() {
    if (gate_given_up_ != 0 && !holds_gated_list(gate_given_up_)) {
        gate_given_up_ = 0;
    }
}

void Exec::kick_core(u32 core) {
    __atomic_add_fetch(&kicks_[core], 1, __ATOMIC_RELEASE);
    idle_cores_.put(core, false);
    task_host_.kick(task_host_.ctx, core);
}

void Exec::evict(u32 core) {
    m_->jit->request_resched(core);
    kick_core(core);
}

void Exec::kick_cores() {
    if (!multi_) {
        return;
    }
    const u32 me = this_core();
    const u32 count = cores();
    // A Ready task only one processor may take wakes that one; for each of
    // the others an idle processor wakes, one that would take it.
    const i32 top = sched_.top_priority();
    u32 open = 0;
    sched_.for_each_ready([&](u32, const Scheduler::Slot& s) {
        if (s.suspended || s.priority < top) {
            return;
        }
        const i32 claim = s.stack_core >= 0 ? s.stack_core : s.start_core;
        if (claim < 0) {
            ++open;
        } else if (static_cast<u32>(claim) != me && idle_cores_.has(static_cast<u32>(claim))) {
            kick_core(static_cast<u32>(claim));
        }
    });
    for (u32 core = 0; core < count && open != 0; ++core) {
        if (core != me && idle_cores_.has(core) && !keeping_cores_.has(core) &&
            sched_.allows(core)) {
            kick_core(core);
            --open;
        }
    }
    // A processor whose task has to give way does so at once.
    if (!sched_.may_have_to_switch()) {
        return;
    }
    for (u32 core = 0; core < count; ++core) {
        sched_.bind(core);
        const i32 cur = sched_.current();
        if (cur >= 0 && sched_.slot(static_cast<u32>(cur)).core == static_cast<i32>(core) &&
            sched_.should_switch_now()) {
            pending_switch_[core] = true;
            if (core != me) {
                evict(core);
            }
        }
    }
    sched_.bind(me);
}

u32 Exec::cores() const {
    return multi_ ? std::min(task_host_.core_count(task_host_.ctx), sched_.core_count()) : 1;
}

void Exec::use_one_core(bool one) {
    if (!multi_ || one == one_core()) {
        return;
    }
    sched_.limit_cores(one ? 1 : sched_.core_count());
    LogLine().text(one ? "exec: tasks run on core 0 only" : "exec: tasks run on all cores").send();
    // Each of the others looks again, at its next block or out of its halt.
    for (u32 core = 1; one && core < cores(); ++core) {
        evict(core);
    }
    kick_cores();
}

void Exec::follow_off_first() {
    const u32 wanted = __atomic_load_n(&off_first_wanted_, __ATOMIC_ACQUIRE);
    const u32 servers = __atomic_load_n(&servers_off_first_wanted_, __ATOMIC_ACQUIRE);
    // Either server task may start after the servers were kept off.
    const u32 server_tasks[] = {__atomic_load_n(&interrupt_task_, __ATOMIC_ACQUIRE),
                                __atomic_load_n(&vertb_task_, __ATOMIC_ACQUIRE)};
    if (wanted == off_first_told_ && servers == servers_off_first_told_ &&
        server_tasks[0] == server_tasks_told_[0] && server_tasks[1] == server_tasks_told_[1]) {
        return;
    }
    off_first_told_ = wanted;
    servers_off_first_told_ = servers;
    server_tasks_told_[0] = server_tasks[0];
    server_tasks_told_[1] = server_tasks[1];
    const bool several = multi_ && cores() > 1;
    sched_.keep_off_first(wanted != 0 && several ? sched_.find(wanted) : -1);
    for (const u32 task : server_tasks) {
        if (task != 0) {
            sched_.keep_off_first_too(sched_.find(task), servers != 0 && several);
        }
    }
    // The first processor, should it run the task, leaves it at its next
    // look, and an idle one wakes for it.
    kick_cores();
}

i32 Exec::core_elsewhere(i32 slot) const {
    if (!multi_) {
        return -1;
    }
    const Scheduler::Slot& s = sched_.slot(static_cast<u32>(slot));
    const i32 core = s.core >= 0 ? s.core : s.stack_core;
    return core == static_cast<i32>(this_core()) ? -1 : core;
}

bool Exec::idle_core(bool may_switch) {
    const u32 me = this_core();
    sched_.park();
    update_owner();  // blocking gives it up
    kick_cores();
    // Read under the lock: a later kick finds this processor halting.
    const u32 seen = kicks_[me];
    idle_cores_.put(me, true);
    keeping_cores_.put(me, !may_switch);
    free_cores_.put(me, may_switch);
    // The first processor polls the devices and looks after the timers, and
    // whatever wakes a task for another kicks it. An owner keeps the others
    // out, so only it can carry out what is asked of it meanwhile. One that
    // keeps its task may resume it itself, which kicks nobody.
    const bool stays = may_switch && me != 0 && !task_host_.lock->owned_by(me);
    // The first processor's tick keeps the devices and the display going;
    // it comes slow only while every processor waits and none of that is
    // needed before the slow tick.
    const bool slowed = task_host_.slow_tick != nullptr &&
        (stays || (me == 0 && task_host_.may_slow_first != nullptr &&
                   task_host_.may_slow_first(task_host_.ctx,
                                              idle_cores_.has_all_below(cores()))));
    release_core();
    if (slowed) {
        task_host_.slow_tick(task_host_.ctx, true);
    }
    bool input = false;
    do {
        input = task_host_.halt(task_host_.ctx, &kicks_[me], seen);
        // With no input to come, every processor looks whether every task
        // waits.
    } while (stays && input && __atomic_load_n(&kicks_[me], __ATOMIC_ACQUIRE) == seen);
    if (slowed) {
        task_host_.slow_tick(task_host_.ctx, false);
    }
    (void)acquire_core();
    idle_cores_.put(me, false);
    free_cores_.put(me, false);
    return input;
}

bool Exec::others_may_run() const {
    if (!multi_) {
        return false;
    }
    if (sched_.running_elsewhere()) {
        return true;
    }
    const i32 me = static_cast<i32>(this_core());
    return sched_.find_ready([&](u32, const Scheduler::Slot& s) {
        const i32 claim = s.stack_core >= 0 ? s.stack_core : s.start_core;
        return !s.suspended && claim >= 0 && claim != me;
    }) >= 0;
}

bool Exec::boot_elsewhere() const {
    if (!multi_) {
        return false;
    }
    const Scheduler::Slot& s = sched_.slot(0);
    const i32 me = static_cast<i32>(this_core());
    return (s.core >= 0 && s.core != me) || (s.stack_core >= 0 && s.stack_core != me) ||
           (s.start_core >= 0 && s.start_core != me);
}

bool Exec::leave_if_removed() {
    const i32 cur = sched_.current();
    if (cur < 0 || sched_busy_ != 0 || !tasks_[cur].removed_by_other) {
        return false;
    }
    Bus b(*m_);
    return abandon_if_removed(b);
}

bool Exec::abandon_if_removed(Bus& b) {
    const i32 cur = sched_.current();
    if (!ExecOps::removed_elsewhere(*this, cur)) {
        return false;
    }
    ExecOps::switch_away_after_block(*this, b, cur, tasks_[cur].task_addr, true);
    // Back only from a host whose switch returns.
    end_run(*m_, ExitReason::Stopped);
    b.stop();
    return true;
}

void Exec::queue_current(Bus& b) {
    const i32 cur = sched_.current();
    if (cur < 0 || sched_.slot(static_cast<u32>(cur)).state != TaskState::Running) {
        return;
    }
    const u32 addr = tasks_[cur].task_addr;
    if (addr != 0) {
        b.w8(addr + TC_STATE, TS_READY);
        enqueue(b, base_ + TaskReady, addr);
    }
}

void Exec::resume_current(Bus& b) {
    const i32 cur = sched_.current();
    if (cur < 0 || sched_.slot(static_cast<u32>(cur)).state != TaskState::Ready) {
        return;
    }
    const u32 addr = tasks_[cur].task_addr;
    if (addr != 0) {
        unlink_task(addr);
        b.w8(addr + TC_STATE, TS_RUN);
    }
    // A task still suspended goes on only until it looks again.
    const bool suspended = sched_.slot(static_cast<u32>(cur)).suspended;
    sched_.resume(cur);
    (void)sched_.switch_to(cur);
    if (suspended) {
        sched_.suspend(cur);
    }
    kick_cores();
    update_owner();
}

void Exec::give_way() {
    const i32 cur = sched_.current();
    if (cur < 0 || sched_.slot(static_cast<u32>(cur)).state != TaskState::Running) {
        return;
    }
    Bus b(*m_);
    queue_current(b);
    sched_.park();
    for (;;) {
        const i32 next = next_task();
        if (next == cur || m_->cpu.exit != ExitReason::None) {
            break;
        }
        if (next != kNoTask) {
            // Back here once a processor picks the task again.
            if (switch_to_task(next)) {
                return;
            }
            break;
        }
        const bool input = ExecOps::poll_idle(*this);
        if (abandon_if_removed(b)) {
            return;
        }
        if (!input && !others_may_run() && sched_.slot(static_cast<u32>(cur)).suspended) {
            break;
        }
        expire_timers();
    }
    resume_current(b);
}

bool Exec::yield_in_native() {
    const SchedBusy busy(*this);
    if (m_ == nullptr || sched_.current() < 0 || forbidden() ||
        (multi_ && forbid_scopes_ != 0)) {
        return false;
    }
    Bus gone(*m_);
    if (abandon_if_removed(gone)) {
        return false;
    }
    // Code that cannot be switched away from here keeps the lock: a poll, or
    // a patch run from outside any 68000 run.
    if (switch_hold_ == 0 && !poll_nest_.active) {
        let_others_in();
        if (abandon_if_removed(gone)) {
            return false;
        }
        // No 68000 block ends in this code, and every other task may wait: here
        // the devices are looked after, as at a preemption.
        if (poll_at_slice_end()) {
            if (abandon_if_removed(gone)) {
                return false;
            }
            if (sched_.slot(static_cast<u32>(sched_.current())).suspended) {
                hold_while_suspended(false);
            }
            // An End of this task ends its run here: the caller's work may be
            // long in reaching a 68000 block.
            if (m_->jit->stop_requested()) {
                end_run(*m_, ExitReason::Stopped);
            }
        }
    }
    expire_timers();
    if (task_host_.switch_to == nullptr) {
        return false;
    }
    const i32 next = next_task();
    if (next == kNoTask) {
        return false;
    }
    return switch_to_task(next);
}

void Exec::yield_if_ready() {
    (void)yield_in_native();
}

void Exec::end_child_tasks() {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    pending_switch() = false;
    end_sleep(0);
    tasks_[0].sleep_deadline_us = 0;
    if (multi_ && sched_.current() != 0) {
        // The boot task may be another processor's to run: it is woken to
        // take over there, not here.
        Bus b(*m_);
        const u32 boot = tasks_[0].task_addr;
        if (sched_.slot(0).state == TaskState::Waiting) {
            if (boot != 0) {
                unlink_task(boot);
                b.w8(boot + TC_STATE, TS_READY);
                b.w32(boot + TC_SIGWAIT, 0);
            }
            sched_.wake(0);
            if (boot != 0) {
                enqueue(b, base_ + TaskReady, boot);
            }
        }
        kick_cores();
        const i32 core = core_elsewhere(0);
        if (core >= 0) {
            evict(static_cast<u32>(core));
        }
    } else if (sched_.current() != 0) {
        if (sched_.slot(0).state == TaskState::Waiting) {
            if (tasks_[0].task_addr != 0) {
                Bus b(*m_);
                unlink_task(tasks_[0].task_addr);
            }
            sched_.wake(0);
        }
        if (sched_.slot(0).state == TaskState::Ready) {
            if (tasks_[0].task_addr != 0) {
                Bus b(*m_);
                unlink_task(tasks_[0].task_addr);
            }
            sched_.switch_to(0);
        }
        if (tasks_[0].task_addr != 0) {
            Bus b(*m_);
            b.w8(tasks_[0].task_addr + TC_STATE, TS_RUN);
            b.w32(tasks_[0].task_addr + TC_SIGWAIT, 0);
        }
        task_ = tasks_[0].task_addr;
        m_->mem.write32(base_ + ThisTask, task_);
    }
    end_tasks_of(tasks_[0].task_addr != 0 ? tasks_[0].task_addr : task_);
}

}
