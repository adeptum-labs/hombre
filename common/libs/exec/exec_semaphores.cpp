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

namespace hombre {

using namespace exec_detail;

// --- semaphores ----------------------------------------------------------

void ExecOps::init_semaphore(Exec& e, Bus& b, u32 sem_raw) {
    const u32 sem = native::guest_address(*e.m_, sem_raw);
    if (sem == 0) {
        fault_null(b);
        return;
    }
    b.w8(sem + LN_TYPE, NT_SIGNALSEM);
    b.w16(sem + SS_NESTCOUNT, 0);
    new_min_list(b, sem + SS_WAITQUEUE);
    new_min_list(b, sem + SS_MULTIPLELINK);
    b.w32(sem + SS_OWNER, 0);
    b.w16(sem + SS_QUEUECOUNT, 0xFFFF);
    if (!b.ok()) {
        return;
    }
    if (Exec::SemWaitQueue* q = e.sem_queue(sem, false)) {
        e.sem_queues_.remove(q);
    }
    std::erase_if(e.holds_, [sem](const Exec::Hold& h) { return h.sem == sem; });
}

// The wait for the semaphore failed: what a release handed the task
// meanwhile goes back.
void ExecOps::give_back(Exec& e, i32 cur, u32 sem) {
    if (e.tasks_[cur].granted != sem) {
        return;
    }
    e.tasks_[cur].granted = 0;
    Bus b(*e.m_);
    release_semaphore(e, b, sem);
}

// Whether a task that holds the semaphore cannot go on, or none can be
// told to hold it.
bool ExecOps::holder_stuck(Exec& e, u32 sem) {
    if (e.semaphore_watched(sem)) {
        bool held = false;
        for (const Exec::Hold& h : e.holds_) {
            if (h.sem != sem) {
                continue;
            }
            held = true;
            if (stuck(e, e.slot_of(h.task))) {
                return true;
            }
        }
        return !held;
    }
    u32 owner = 0;
    return !e.m_->mem.read32(sem + SS_OWNER, owner) ||
           stuck(e, e.slot_of(native::guest_address(*e.m_, owner)));
}

// One hold the task in slot id has on the semaphore goes, if it has one.
void ExecOps::give_up_hold(Exec& e, Bus& b, u32 id, u32 sem_raw) {
    const u32 sem = native::guest_address(*e.m_, sem_raw);
    const u32 task = native::guest_address(*e.m_, e.tasks_[id].task_addr);
    u32 nest = 0;
    u32 owner = 0;
    if (!e.m_->mem.read16(sem + SS_NESTCOUNT, nest) || static_cast<i16>(nest) <= 0 ||
        !e.m_->mem.read32(sem + SS_OWNER, owner)) {
        return;
    }
    const bool mine = e.semaphore_watched(sem)
                          ? std::any_of(e.holds_.begin(), e.holds_.end(),
                                        [&](const Exec::Hold& h) {
                                            return h.sem == sem && h.task == task;
                                        })
                          : owner == 0 || native::guest_address(*e.m_, owner) == task;
    if (mine) {
        e.drop_hold(sem, task);
        pass_semaphore_on(e, b, sem);
    }
}

// Run whenever a task begins to wait or is suspended: a task that cannot
// go on may need what a waiting one keeps before it releases what that
// one waits for, so that one's holds are given back for it.
void ExecOps::give_up_kept_holds(Exec& e, Bus& b) {
    for (u32 id = 0; id < e.sched_.size(); ++id) {
        Exec::TaskContext& tc = e.tasks_[id];
        if (tc.kept.empty() || !holder_stuck(e, tc.awaited)) {
            continue;
        }
        const std::vector<u32> kept = std::move(tc.kept);
        tc.kept.clear();
        for (auto sem = kept.rbegin(); sem != kept.rend(); ++sem) {
            give_up_hold(e, b, id, *sem);
        }
    }
}

// True once the running task has the semaphore. A breakable wait is a
// program's ObtainSemaphore, which the boot task's Ctrl+C ends once it is
// over. While it waits the task goes on holding those in kept, which it
// has; what exec gives back for it leaves kept.
bool ExecOps::obtain_semaphore(Exec& e, Bus& b, u32 sem_raw, bool shared, bool breakable,
                               std::vector<u32>* kept) {
    const u32 sem = native::guest_address(*e.m_, sem_raw);
    if (sem == 0) {
        fault_null(b);
        return false;
    }
    if (e.abandon_if_removed(b)) {
        return false;
    }
    const i16 nest = static_cast<i16>(b.r16(sem + SS_NESTCOUNT));
    const u32 owner = native::guest_address(*e.m_, b.r32(sem + SS_OWNER));
    const i16 qcount = static_cast<i16>(b.r16(sem + SS_QUEUECOUNT));
    if (!b.ok()) {
        return false;
    }
    const i32 cur = e.sched_.current();
    const u32 cur_addr = native::guest_address(*e.m_, e.task_);

    if (nest == 0) {
        b.w32(sem + SS_OWNER, shared ? 0 : e.task_);
        b.w16(sem + SS_NESTCOUNT, 1);
        b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
        return b.ok() && taken(e, sem);
    }
    if ((owner != 0 && owner == cur_addr) || (shared && owner == 0)) {
        b.w16(sem + SS_NESTCOUNT, static_cast<u16>(nest + 1));
        b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
        return b.ok() && taken(e, sem);
    }

    Exec::SemWaitQueue* q = cur >= 0 ? e.sem_queue(sem, true) : nullptr;
    // Room for the waiter first, so that nothing has to be taken back.
    if (q == nullptr || !q->waiters.reserve(q->waiters.size() + 1)) {
        if (q != nullptr && q->waiters.empty()) {
            e.sem_queues_.remove(q);
        }
        LogLine().text("exec: no memory to wait for a semaphore").send();
        end_run(b.machine(), ExitReason::Unimplemented);
        b.stop();
        return false;
    }
    if (cur_addr != 0) {
        b.w32(cur_addr + TC_SIGWAIT, 0);
        b.w8(cur_addr + TC_STATE, TS_WAIT);
        enqueue(b, e.base_ + TaskWait, cur_addr);
        if (!b.ok()) {
            return false;
        }
    }
    (void)q->waiters.push_back({static_cast<u32>(cur), shared});
    b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
    if (!b.ok()) {
        e.remove_sem_waiter(static_cast<u32>(cur));
        return false;
    }
    e.tasks_[cur].granted = 0;
    e.tasks_[cur].abandoned = 0;
    if (kept != nullptr) {
        e.tasks_[cur].kept = *kept;
        e.tasks_[cur].awaited = sem;
    }
    e.sched_.wait(cur);
    give_up_kept_holds(e, b);
    e.kick_cores();
    switch_away_after_block(e, b, cur, cur_addr, false);

    Machine& m = b.machine();
    if (kept != nullptr) {
        *kept = std::move(e.tasks_[cur].kept);
        e.tasks_[cur].kept.clear();
    }
    if (e.sched_.current() != cur && m.cpu.exit == ExitReason::None) {
        return false;
    }
    if (e.tasks_[cur].abandoned == sem) {
        e.tasks_[cur].abandoned = 0;
        return false;
    }
    if (e.abort_to_boot_task_ && cur == 0) {
        e.remove_sem_waiter(static_cast<u32>(cur));
        give_back(e, cur, sem);
        end_run(m, ExitReason::Unimplemented);
        b.stop();
        return false;
    }
    if (m.cpu.exit != ExitReason::None) {
        e.remove_sem_waiter(static_cast<u32>(cur));
        give_back(e, cur, sem);
        b.stop();
        return false;
    }
    if (breakable && cur == 0) {
        const u32 after = signals(e, b);
        if (b.ok() && (after & SIGBREAKF_CTRL_C) != 0) {
            store_signals(e, b, after & ~SIGBREAKF_CTRL_C);
            e.remove_sem_waiter(0);
            give_back(e, cur, sem);
            LogLine().text("exec: ObtainSemaphore interrupted by Ctrl+C").send();
            end_run(m, ExitReason::Break);
            b.stop();
            return false;
        }
    }
    if (e.has_sem_waiter(sem, static_cast<u32>(cur))) {
        e.remove_sem_waiter(static_cast<u32>(cur));
        restore_task_from_wait(e, b, cur, cur_addr);
        end_run(m, ExitReason::Unimplemented);
        b.stop();
        return false;
    }
    e.tasks_[cur].granted = 0;
    return true;
}

// Wakes those that wait for a semaphore that goes, without it.
void ExecOps::abandon_waiters(Exec& e, u32 sem) {
    for (u32 id = 0; id < e.sched_.size(); ++id) {
        Exec::TaskContext& tc = e.tasks_[id];
        if (tc.granted == sem) {
            tc.granted = 0;
            tc.abandoned = sem;
        }
    }
    Exec::SemWaitQueue* q = e.sem_queue(sem, false);
    if (q == nullptr) {
        return;
    }
    Bus b(*e.m_);
    std::vector<u32> bids;
    while (!q->waiters.empty()) {
        const Exec::SemWaitQueue::Waiter w = q->waiters[0];
        q->waiters.erase(0);
        if (w.bid != 0) {
            bids.push_back(w.bid);
        } else if (e.sched_.valid(static_cast<i32>(w.id))) {
            e.tasks_[w.id].abandoned = sem;
            wake_sem_waiter(e, b, w.id);
        }
    }
    e.sem_queues_.remove(q);
    // A bid is answered without the semaphore, which it still names as 0.
    for (const u32 bid : bids) {
        (void)reply_msg(e, b, bid);
    }
    if (e.sched_.should_switch_now()) {
        e.pending_switch() = true;
    }
}

u32 ExecOps::attempt_semaphore(Exec& e, Bus& b, u32 sem_raw, bool shared) {
    const u32 sem = native::guest_address(*e.m_, sem_raw);
    if (sem == 0) {
        fault_null(b);
        return 0;
    }
    const i16 nest = static_cast<i16>(b.r16(sem + SS_NESTCOUNT));
    const u32 owner = native::guest_address(*e.m_, b.r32(sem + SS_OWNER));
    const i16 qcount = static_cast<i16>(b.r16(sem + SS_QUEUECOUNT));
    if (!b.ok()) {
        return 0;
    }
    const u32 cur_addr = native::guest_address(*e.m_, e.task_);

    if (nest == 0) {
        b.w32(sem + SS_OWNER, shared ? 0 : e.task_);
        b.w16(sem + SS_NESTCOUNT, 1);
        b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
        return b.ok() && taken(e, sem) ? 1 : 0;
    }
    if ((owner != 0 && owner == cur_addr) || (shared && owner == 0)) {
        b.w16(sem + SS_NESTCOUNT, static_cast<u16>(nest + 1));
        b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
        return b.ok() && taken(e, sem) ? 1 : 0;
    }
    return 0;
}

// Bids for the semaphore without waiting: the message comes back to its
// reply port once the semaphore is the caller's.
void ExecOps::procure(Exec& e, Bus& b, u32 sem_raw, u32 message_raw) {
    const u32 sem = native::guest_address(*e.m_, sem_raw);
    const u32 message = native::guest_address(*e.m_, message_raw);
    if (sem == 0 || message == 0) {
        fault_null(b);
        return;
    }
    const bool shared = b.r32(message + LN_NAME) == SM_SHARED;
    b.w32(message + ssm_Semaphore, 0);
    if (!b.ok()) {
        return;
    }
    if (attempt_semaphore(e, b, sem, shared) != 0) {
        b.w32(message + ssm_Semaphore, sem);
        (void)reply_msg(e, b, message);
        return;
    }
    if (!b.ok()) {
        return;
    }
    const i32 cur = e.sched_.current();
    Exec::SemWaitQueue* q = cur >= 0 ? e.sem_queue(sem, true) : nullptr;
    if (q == nullptr || !q->waiters.reserve(q->waiters.size() + 1)) {
        if (q != nullptr && q->waiters.empty()) {
            e.sem_queues_.remove(q);
        }
        LogLine().text("exec: no memory to wait for a semaphore").send();
        (void)reply_msg(e, b, message);
        return;
    }
    const u16 qcount = static_cast<u16>(b.r16(sem + SS_QUEUECOUNT));
    b.w8(message + LN_TYPE, NT_MESSAGE);
    b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount + 1));
    if (b.ok()) {
        (void)q->waiters.push_back({static_cast<u32>(cur), shared, message});
    } else if (q->waiters.empty()) {
        e.sem_queues_.remove(q);
    }
}

// Takes a bid back: one still waiting is answered without the semaphore,
// and one that got it gives it up.
void ExecOps::vacate(Exec& e, Bus& b, u32 sem_raw, u32 message_raw) {
    const u32 sem = native::guest_address(*e.m_, sem_raw);
    const u32 message = native::guest_address(*e.m_, message_raw);
    if (sem == 0 || message == 0) {
        fault_null(b);
        return;
    }
    Exec::SemWaitQueue* q = e.sem_queue(sem, false);
    for (u32 i = 0; q != nullptr && i < q->waiters.size(); ++i) {
        if (q->waiters[i].bid != message) {
            continue;
        }
        q->waiters.erase(i);
        if (q->waiters.empty()) {
            e.sem_queues_.remove(q);
        }
        b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(b.r16(sem + SS_QUEUECOUNT) - 1));
        b.w32(message + ssm_Semaphore, 0);
        (void)reply_msg(e, b, message);
        return;
    }
    if (b.r32(message + ssm_Semaphore) == sem && b.ok()) {
        b.w32(message + ssm_Semaphore, 0);
        release_semaphore(e, b, sem);
    }
}

void ExecOps::procure_lvo(void* ctx, Machine& m) {
    Bus b(m);
    procure(of(ctx), b, m.cpu.a[0], m.cpu.a[1]);
}

void ExecOps::vacate_lvo(void* ctx, Machine& m) {
    Bus b(m);
    vacate(of(ctx), b, m.cpu.a[0], m.cpu.a[1]);
}

void ExecOps::wake_sem_waiter(Exec& e, Bus& b, u32 wid) {
    if (e.sched_.slot(wid).state != TaskState::Waiting) {
        return;
    }
    const u32 waddr = e.tasks_[wid].task_addr;
    if (waddr != 0) {
        remove(b, waddr);
        b.w8(waddr + TC_STATE, TS_READY);
    }
    e.sched_.wake(static_cast<i32>(wid));
    if (waddr != 0) {
        enqueue(b, e.base_ + TaskReady, waddr);
    }
    e.kick_cores();
}

// One hold of the running task's goes.
void ExecOps::release_semaphore(Exec& e, Bus& b, u32 sem_raw) {
    const u32 sem = native::guest_address(*e.m_, sem_raw);
    if (sem == 0) {
        fault_null(b);
        return;
    }
    e.drop_hold(sem, native::guest_address(*e.m_, e.task_));
    pass_semaphore_on(e, b, sem);
    // A Forbid waits for this list's writer to let go.
    e.gate_waiters_.for_each([&](u32 core) { e.kick_core(core); });
}

// Gives the waiter the semaphore, whose owner and count say so already:
// a sleeper is woken, and a bid is sent back.
void ExecOps::hand_over(Exec& e, Bus& b, const Exec::SemWaitQueue::Waiter& w, u32 sem) {
    if (w.bid == 0) {
        grant(e, w.id, sem);
        wake_sem_waiter(e, b, w.id);
        return;
    }
    e.note_hold(sem, native::guest_address(*e.m_, e.tasks_[w.id].task_addr),
                e.tasks_[w.id].program);
    b.w32(w.bid + ssm_Semaphore, sem);
    (void)reply_msg(e, b, w.bid);
}

// One hold fewer; the last one hands the semaphore to those waiting.
void ExecOps::pass_semaphore_on(Exec& e, Bus& b, u32 sem) {
    i16 nest = static_cast<i16>(b.r16(sem + SS_NESTCOUNT));
    const i16 qcount = static_cast<i16>(b.r16(sem + SS_QUEUECOUNT));
    if (!b.ok() || nest <= 0) {
        return;
    }
    --nest;
    b.w16(sem + SS_NESTCOUNT, static_cast<u16>(nest));
    b.w16(sem + SS_QUEUECOUNT, static_cast<u16>(qcount - 1));
    if (nest > 0 || !b.ok()) {
        return;
    }

    Exec::SemWaitQueue* q = e.sem_queue(sem, false);
    while (q != nullptr && !q->waiters.empty()) {
        if (!still_wants(e, q->waiters[0])) {
            q->waiters.erase(0);
            const u16 qc = static_cast<u16>(b.r16(sem + SS_QUEUECOUNT) - 1);
            b.w16(sem + SS_QUEUECOUNT, qc);
            continue;
        }
        if (!q->waiters[0].shared) {
            const Exec::SemWaitQueue::Waiter w = q->waiters[0];
            q->waiters.erase(0);
            if (q->waiters.empty()) {
                e.sem_queues_.remove(q);
            }
            b.w32(sem + SS_OWNER, e.tasks_[w.id].task_addr);
            b.w16(sem + SS_NESTCOUNT, 1);
            hand_over(e, b, w, sem);
            if (e.sched_.should_switch_now()) {
                e.pending_switch() = true;
            }
            return;
        }
        // Every shared waiter up to the next exclusive one gets it. The
        // count is whole before any is told, as a reply can run code.
        std::vector<Exec::SemWaitQueue::Waiter> takers;
        while (!q->waiters.empty() && q->waiters[0].shared) {
            const Exec::SemWaitQueue::Waiter w = q->waiters[0];
            q->waiters.erase(0);
            if (!still_wants(e, w)) {
                const u16 qc = static_cast<u16>(b.r16(sem + SS_QUEUECOUNT) - 1);
                b.w16(sem + SS_QUEUECOUNT, qc);
                continue;
            }
            takers.push_back(w);
        }
        if (!takers.empty()) {
            if (q->waiters.empty()) {
                e.sem_queues_.remove(q);
            }
            b.w32(sem + SS_OWNER, 0);
            b.w16(sem + SS_NESTCOUNT, static_cast<u16>(takers.size()));
            for (const Exec::SemWaitQueue::Waiter& w : takers) {
                hand_over(e, b, w, sem);
            }
            if (e.sched_.should_switch_now()) {
                e.pending_switch() = true;
            }
            return;
        }
    }
    b.w32(sem + SS_OWNER, 0);
    if (q != nullptr) {
        e.sem_queues_.remove(q);
    }
    came_free(e, b, sem);
}

void ExecOps::init_semaphore_lvo(void* ctx, Machine& m) {
    Bus b(m);
    init_semaphore(of(ctx), b, m.cpu.a[0]);
}

void ExecOps::obtain_semaphore_lvo(void* ctx, Machine& m) {
    Bus b(m);
    obtain_semaphore(of(ctx), b, m.cpu.a[0], false, true);
}

void ExecOps::release_semaphore_lvo(void* ctx, Machine& m) {
    Bus b(m);
    release_semaphore(of(ctx), b, m.cpu.a[0]);
}

void ExecOps::attempt_semaphore_lvo(void* ctx, Machine& m) {
    Bus b(m);
    const u32 got = attempt_semaphore(of(ctx), b, m.cpu.a[0], false);
    if (b.ok()) {
        native::set_result(m, got);
    }
}

void ExecOps::obtain_semaphore_shared_lvo(void* ctx, Machine& m) {
    Bus b(m);
    obtain_semaphore(of(ctx), b, m.cpu.a[0], true, true);
}

void ExecOps::attempt_semaphore_shared_lvo(void* ctx, Machine& m) {
    Bus b(m);
    const u32 got = attempt_semaphore(of(ctx), b, m.cpu.a[0], true);
    if (b.ok()) {
        native::set_result(m, got);
    }
}

void ExecOps::obtain_semaphore_list_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 list = native::guest_address(m, m.cpu.a[0]);
    if (list == 0) {
        fault_null(b);
        return;
    }
    for (u32 attempt = 0; attempt < kMaxListNodes; ++attempt) {
        u32 acquired[64]{};
        u32 acq_count = 0;
        u32 failed_sem = 0;
        u32 n = b.r32(list + LH_HEAD);
        for (u32 count = 0;; ++count) {
            if (count == kMaxListNodes) {
                log_endless_list(list);
                break;
            }
            const u32 succ = b.r32(n + LN_SUCC);
            if (!b.ok() || succ == 0) {
                break;
            }
            if (attempt_semaphore(e, b, n, false) != 0) {
                if (acq_count < 64) {
                    acquired[acq_count++] = n;
                }
            } else {
                failed_sem = n;
                break;
            }
            n = succ;
        }
        if (!b.ok()) {
            return;
        }
        if (failed_sem == 0) {
            return;
        }
        for (u32 i = acq_count; i > 0; --i) {
            release_semaphore(e, b, acquired[i - 1]);
        }
        obtain_semaphore(e, b, failed_sem, false, true);
        if (!b.ok()) {
            return;
        }
        release_semaphore(e, b, failed_sem);
        if (!b.ok()) {
            return;
        }
    }
}

void ExecOps::release_semaphore_list_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 list = native::guest_address(m, m.cpu.a[0]);
    if (list == 0) {
        fault_null(b);
        return;
    }
    u32 n = b.r32(list + LH_HEAD);
    for (u32 count = 0;; ++count) {
        if (count == kMaxListNodes) {
            log_endless_list(list);
            return;
        }
        const u32 succ = b.r32(n + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return;
        }
        release_semaphore(e, b, n);
        n = succ;
    }
}

void ExecOps::find_semaphore_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 name = m.cpu.a[1];
    if (native::guest_address(m, name) == 0) {
        fault_null(b);
        return;
    }
    b.r8(name);
    if (!b.ok()) {
        return;
    }
    const u32 found =
        find_node(b, e.base_ + SemaphoreList, [&](u32 n) { return b.equals(n, name); });
    if (b.ok()) {
        native::set_result(m, found);
    }
}

void ExecOps::add_semaphore_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 sem = m.cpu.a[1];
    if (native::guest_address(m, sem) == 0) {
        fault_null(b);
        return;
    }
    init_semaphore(e, b, sem);
    if (b.ok()) {
        enqueue(b, e.base_ + SemaphoreList, sem);
    }
}

void ExecOps::rem_semaphore_lvo(void*, Machine& m) {
    Bus b(m);
    const u32 sem = m.cpu.a[1];
    if (native::guest_address(m, sem) == 0) {
        fault_null(b);
        return;
    }
    remove(b, sem);
}

void Exec::remove_sem_waiter(u32 task_id, bool bids) {
    if (!bids && sched_.valid(static_cast<i32>(task_id))) {
        tasks_[task_id].kept.clear();
    }
    for (usize i = 0; i < sem_queues_.size();) {
        SemWaitQueue& q = sem_queues_[i];
        for (u32 j = 0; j < q.waiters.size();) {
            if (q.waiters[j].id == task_id && (q.waiters[j].bid != 0) == bids) {
                q.waiters.erase(j);
                if (m_ != nullptr) {
                    u32 qc = 0;
                    if (m_->mem.read16(q.addr + SS_QUEUECOUNT, qc)) {
                        m_->mem.write16(q.addr + SS_QUEUECOUNT, static_cast<u16>(qc - 1));
                    }
                }
            } else {
                ++j;
            }
        }
        if (q.waiters.empty()) {
            sem_queues_.remove(&q);
        } else {
            ++i;
        }
    }
}

bool Exec::has_sem_waiter(u32 sem_addr, u32 task_id) const {
    for (const SemWaitQueue& q : sem_queues_) {
        if (q.addr != sem_addr) {
            continue;
        }
        for (const SemWaitQueue::Waiter& waiter : q.waiters) {
            if (waiter.id == task_id && waiter.bid == 0) {
                return true;
            }
        }
    }
    return false;
}

Exec::SemWaitQueue* Exec::sem_queue(u32 sem_addr, bool create) {
    SemWaitQueue* q = sem_queues_.find_if(
        [sem_addr](const SemWaitQueue& queue) { return queue.addr == sem_addr; });
    if (q != nullptr || !create) {
        return q;
    }
    q = sem_queues_.add();
    if (q == nullptr) {
        return nullptr;
    }
    q->addr = sem_addr;
    return q;
}

// --- the locks of the system's libraries ---------------------------------

void Exec::watch_semaphore(u32 sem) {
    if (m_ == nullptr) {
        return;
    }
    const u32 at = native::guest_address(*m_, sem);
    if (at == 0) {
        return;
    }
    const auto place = std::lower_bound(watched_.begin(), watched_.end(), at);
    if (place == watched_.end() || *place != at) {
        watched_.insert(place, at);
    }
    Bus b(*m_);
    ExecOps::init_semaphore(*this, b, at);
}

void Exec::unwatch_semaphore(u32 sem) {
    if (m_ == nullptr) {
        return;
    }
    const u32 at = native::guest_address(*m_, sem);
    const auto place = std::lower_bound(watched_.begin(), watched_.end(), at);
    if (place == watched_.end() || *place != at) {
        return;
    }
    watched_.erase(place);
    std::erase_if(holds_, [at](const Hold& h) { return h.sem == at; });
    // What is left of it in memory is no semaphore to lock, and nobody
    // holds it, so that a late release writes nothing.
    m_->mem.write8(at + LN_TYPE, 0);
    m_->mem.write16(at + SS_NESTCOUNT, 0);
    m_->mem.write32(at + SS_OWNER, 0);
    ExecOps::abandon_waiters(*this, at);
}

bool Exec::semaphore_watched(u32 sem) const {
    return m_ != nullptr && std::binary_search(watched_.begin(), watched_.end(),
                                               native::guest_address(*m_, sem));
}

bool Exec::lockable(u32 sem) const {
    if (m_ == nullptr) {
        return false;
    }
    const u32 at = native::guest_address(*m_, sem);
    u32 type = 0;
    return at != 0 && (semaphore_watched(at) ||
                       (m_->mem.read8(at + LN_TYPE, type) && type == NT_SIGNALSEM));
}

bool Exec::holds_semaphore(u32 sem) const {
    if (m_ == nullptr) {
        return false;
    }
    const u32 at = native::guest_address(*m_, sem);
    const u32 task = native::guest_address(*m_, task_);
    if (std::any_of(holds_.begin(), holds_.end(),
                    [&](const Hold& h) { return h.sem == at && h.task == task; })) {
        return true;
    }
    // One exec does not watch names its exclusive owner.
    u32 nest = 0;
    u32 owner = 0;
    return task_runs() && !semaphore_watched(at) &&
           m_->mem.read16(at + SS_NESTCOUNT, nest) && static_cast<i16>(nest) > 0 &&
           m_->mem.read32(at + SS_OWNER, owner) &&
           native::guest_address(*m_, owner) == task;
}

bool Exec::semaphore_free(u32 sem) const {
    u32 nest = 0;
    return m_ != nullptr &&
           m_->mem.read16(native::guest_address(*m_, sem) + SS_NESTCOUNT, nest) &&
           static_cast<i16>(nest) <= 0;
}

bool Exec::may_wait() const {
    if (m_ == nullptr || task_ == 0 || task_host_.switch_to == nullptr || sched_busy_ != 0 ||
        switch_hold_ != 0 || no_wait_ != 0 || poll_nest_.active || native::run_ended(*m_)) {
        return false;
    }
    const i32 cur = sched_.current();
    if (cur < 0) {
        return false;
    }
    const Scheduler::Slot& s = sched_.slot(static_cast<u32>(cur));
    return s.state == TaskState::Running && !s.suspended;
}

bool Exec::obtain_semaphore(u32 sem, bool shared, std::vector<u32>* kept) {
    if (m_ == nullptr || leave_if_removed()) {
        return false;
    }
    if (!task_runs()) {
        return try_semaphore(sem, shared) != SemaphoreTake::Busy;
    }
    Bus b(*m_);
    return ExecOps::obtain_semaphore(*this, b, sem, shared, false, kept);
}

bool Exec::attempt_semaphore(u32 sem, bool shared) {
    if (m_ == nullptr || leave_if_removed()) {
        return false;
    }
    if (!task_runs()) {
        return try_semaphore(sem, shared) != SemaphoreTake::Busy;
    }
    Bus b(*m_);
    return ExecOps::attempt_semaphore(*this, b, sem, shared) != 0;
}

SemaphoreTake Exec::try_semaphore(u32 sem, bool shared) {
    if (m_ == nullptr) {
        return SemaphoreTake::Busy;
    }
    const i32 cur = sched_.current();
    if (task_runs()) {
        return attempt_semaphore(sem, shared) ? SemaphoreTake::Held : SemaphoreTake::Busy;
    }
    // On a processor's own stack no task holds anything; before the first
    // task, whatever holds one without an owner is this code.
    const u32 at = native::guest_address(*m_, sem);
    u32 nest = 0;
    u32 owner = 0;
    const bool open = m_->mem.read16(at + SS_NESTCOUNT, nest) &&
                      m_->mem.read32(at + SS_OWNER, owner) &&
                      (static_cast<i16>(nest) <= 0 || (cur >= 0 && owner == 0));
    return open ? SemaphoreTake::Open : SemaphoreTake::Busy;
}

SemaphoreTake Exec::lock_semaphore(u32 sem, bool shared, std::vector<u32>* kept) {
    const SemaphoreTake tried = try_semaphore(sem, shared);
    if (tried != SemaphoreTake::Busy || !may_wait() || leave_if_removed()) {
        return tried;
    }
    // Outside any run, an exit left for the caller to report stays, and a wait
    // that ends a run has none to end.
    CpuState& cpu = m_->cpu;
    const bool outside = m_->jit->run_depth() == 0;
    const CpuState before = cpu;
    if (outside) {
        cpu.exit = ExitReason::None;
    }
    Bus b(*m_);
    const bool got = ExecOps::obtain_semaphore(*this, b, sem, shared, false, kept);
    if (outside) {
        cpu.exit = before.exit;
        cpu.pc = before.pc;
        cpu.trap_number = before.trap_number;
        cpu.fault_addr = before.fault_addr;
    }
    return got ? SemaphoreTake::Held : SemaphoreTake::Busy;
}

void Exec::release_semaphore(u32 sem) {
    if (m_ == nullptr || leave_if_removed() || !holds_semaphore(sem)) {
        return;
    }
    Bus b(*m_);
    ExecOps::release_semaphore(*this, b, sem);
}

void Exec::release_program_locks(u32 task) {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    const i32 id = slot_of(native::guest_address(*m_, task));
    if (id >= 0 && tasks_[id].program_root) {
        remove_sem_waiter(static_cast<u32>(id), true);
        release_holds(native::guest_address(*m_, tasks_[id].task_addr), tasks_[id].program);
    }
}

u32 Exec::program_of(u32 task) const {
    const i32 id = m_ != nullptr ? slot_of(native::guest_address(*m_, task)) : -1;
    return id >= 0 ? tasks_[id].program : 0;
}

bool Exec::program_exists(u32 program) const {
    return program != 0 && program_index_.find(program) >= 0;
}

bool Exec::task_exists(u32 task) const {
    return m_ != nullptr && slot_of(native::guest_address(*m_, task)) >= 0;
}

u32 Exec::program_on(u32 core) const {
    const i32 id = sched_.current_of(core);
    const TaskContext* const task = id >= 0 ? tasks_.get(static_cast<u32>(id)) : nullptr;
    return task != nullptr ? __atomic_load_n(&task->program, __ATOMIC_RELAXED) : 0;
}

bool Exec::task_ends_program(u32 task) const {
    const i32 id = m_ != nullptr ? slot_of(native::guest_address(*m_, task)) : -1;
    if (id < 0 || !tasks_[id].program_root) {
        return false;
    }
    const i32 entry = program_index_.find(tasks_[id].program);
    return entry < 0 || !programs_[static_cast<u32>(entry)].detached;
}

void Exec::note_hold(u32 sem, u32 task, u32 program) {
    if (!semaphore_watched(sem)) {
        return;
    }
    for (Hold& h : holds_) {
        if (h.sem == sem && h.task == task && h.program == program) {
            ++h.count;
            return;
        }
    }
    holds_.push_back(Hold{sem, task, program, 1});
}

// The latest taken goes first, as nested holds do. A task that gives back a
// shared hold another took ends one of those instead, so that no more holds
// are counted than the semaphore has.
void Exec::drop_hold(u32 sem, u32 task) {
    auto h = std::find_if(holds_.rbegin(), holds_.rend(), [&](const Hold& hold) {
        return hold.sem == sem && hold.task == task;
    });
    if (h == holds_.rend()) {
        h = std::find_if(holds_.rbegin(), holds_.rend(),
                         [sem](const Hold& hold) { return hold.sem == sem; });
    }
    if (h != holds_.rend() && --h->count == 0) {
        holds_.erase(std::next(h).base());
    }
}

void Exec::wake_on_release(u32 task, u32 mask) {
    release_wake_task_ = m_ != nullptr ? native::guest_address(*m_, task) : 0;
    release_wake_mask_ = mask;
}

void Exec::release_holds(u32 task, u32 program) {
    if (m_ == nullptr || task == 0) {
        return;
    }
    bool released = false;
    for (;;) {
        const auto held = std::find_if(holds_.begin(), holds_.end(), [&](const Hold& h) {
            return h.task == task && (program == 0 || h.program == program);
        });
        if (held == holds_.end()) {
            break;
        }
        const Hold h = *held;
        holds_.erase(held);
        Bus b(*m_);
        for (u32 i = 0; i < h.count; ++i) {
            const u32 owner = native::guest_address(*m_, b.r32(h.sem + SS_OWNER));
            if (static_cast<i16>(b.r16(h.sem + SS_NESTCOUNT)) <= 0 ||
                (owner != task && owner != 0) || !b.ok()) {
                break;
            }
            ExecOps::pass_semaphore_on(*this, b, h.sem);
            released = true;
        }
    }
    if (released) {
        LogLine().text("exec: released locks the task at ").hex(task).text(" left held").send();
    }
}

void Exec::forget_semaphores(u32 lo, u32 hi) {
    for (;;) {
        const auto at = std::lower_bound(watched_.begin(), watched_.end(), lo);
        if (at == watched_.end() || *at >= hi) {
            return;
        }
        unwatch_semaphore(*at);
    }
}

}
