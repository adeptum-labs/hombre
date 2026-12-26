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

void Exec::begin_sleep(u32 slot, u64 deadline_us) {
    end_sleep(slot);
    TaskContext& tc = tasks_[slot];
    tc.sleeping = true;
    tc.sleep_deadline_us = deadline_us;
    // Behind those due at the same time.
    i32* link = &sleep_head_;
    while (*link >= 0 && tasks_[*link].sleep_deadline_us <= deadline_us) {
        link = &tasks_[*link].sleep_next;
    }
    tc.sleep_next = *link;
    *link = static_cast<i32>(slot);
}

void Exec::end_sleep(u32 slot) {
    TaskContext& tc = tasks_[slot];
    if (!tc.sleeping) {
        return;
    }
    i32* link = &sleep_head_;
    while (*link >= 0 && *link != static_cast<i32>(slot)) {
        link = &tasks_[*link].sleep_next;
    }
    if (*link >= 0) {
        *link = tc.sleep_next;
    }
    tc.sleeping = false;
    tc.sleep_next = -1;
}

bool Exec::has_pending_timers() const {
    if (sleep_head_ >= 0) {
        return true;
    }
    for (const TimerHook& h : timer_hooks_) {
        if (h.has_pending != nullptr && h.has_pending(h.ctx)) {
            return true;
        }
    }
    return false;
}

u64 Exec::next_deadline_us() const {
    u64 next = sleep_head_ >= 0 ? tasks_[sleep_head_].sleep_deadline_us : ~u64{0};
    for (const TimerHook& h : timer_hooks_) {
        if (h.next_due_us == nullptr) {
            continue;
        }
        const u64 due = h.next_due_us(h.ctx);
        next = due < next ? due : next;
    }
    return next;
}

void Exec::expire_timers() {
    const SchedBusy busy(*this);
    if (m_ == nullptr || base_ == 0 || task_host_.now_us == nullptr || receiving_move()) {
        return;
    }
    const PollScope poll(*this);
    const u64 now = task_host_.now_us(task_host_.ctx);
    // Timers belong to every task, not to the one that happens to be running:
    // a fault while completing one is dropped instead of ending that run.
    const ExitReason saved_exit = m_->cpu.exit;
    const u32 saved_fault = m_->cpu.fault_addr;
    const u32 saved_trap = m_->cpu.trap_number;
    m_->cpu.exit = ExitReason::None;
    Bus b(*m_);
    while (sleep_head_ >= 0 && now >= tasks_[sleep_head_].sleep_deadline_us) {
        const u32 i = static_cast<u32>(sleep_head_);
        end_sleep(i);
        if (sched_.slot(i).state == TaskState::Waiting) {
            const u32 addr = tasks_[i].task_addr;
            if (addr != 0) {
                unlink_task(addr);
                b.w8(addr + TC_STATE, TS_READY);
            }
            sched_.wake(static_cast<i32>(i));
            if (addr != 0) {
                enqueue(b, base_ + TaskReady, addr);
            }
            if (sched_.should_switch_now()) {
                pending_switch() = true;
            }
            kick_cores();
        }
    }
    bool faulted = !b.ok();
    for (const TimerHook& h : timer_hooks_) {
        if (h.expire != nullptr) {
            h.expire(h.ctx, now);
            faulted = faulted || m_->cpu.exit != ExitReason::None;
        }
    }
    if (faulted) {
        LogLine().text("exec: timer reply faulted at ").hex(m_->cpu.fault_addr).send();
    }
    m_->cpu.exit = saved_exit;
    m_->cpu.fault_addr = saved_fault;
    m_->cpu.trap_number = saved_trap;
}

void Exec::sleep_us(u64 us) {
    sleep_task(us, false);
}

void Exec::sleep_task(u64 us, bool quiet) {
    if (m_ == nullptr || us == 0 || task_host_.now_us == nullptr) {
        return;
    }
    const i32 cur = sched_.current();
    if (!sched_.valid(cur)) {
        return;
    }
    Bus gone(*m_);
    if (abandon_if_removed(gone)) {
        return;
    }
    // With an exit set nothing is waited for, and a task left Waiting here
    // would be queued once more by its next sleep.
    if (m_->cpu.exit != ExitReason::None) {
        return;
    }
    const u64 now = task_host_.now_us(task_host_.ctx);
    const u64 deadline = (~u64(0) - now < us) ? ~u64(0) : now + us;
    begin_sleep(static_cast<u32>(cur), deadline);
    tasks_[cur].sleep_quiet = quiet;

    const u32 cur_addr = tasks_[cur].task_addr;
    Bus b(*m_);
    if (cur != 0 && cur_addr != 0 && !quiet) {
        const u32 recvd = b.r32(cur_addr + TC_SIGRECVD);
        if (b.ok() && (recvd & SIGBREAKF_CTRL_C) != 0) {
            b.w32(cur_addr + TC_SIGRECVD, recvd & ~SIGBREAKF_CTRL_C);
            end_sleep(static_cast<u32>(cur));
            end_run(*m_, ExitReason::Break);
            return;
        }
    }
    if (cur_addr != 0) {
        b.w32(cur_addr + TC_SIGWAIT, 0);
        b.w8(cur_addr + TC_STATE, TS_WAIT);
        enqueue(b, base_ + TaskWait, cur_addr);
        if (!b.ok()) {
            end_sleep(static_cast<u32>(cur));
            return;
        }
    }
    sched_.wait(cur);
    ExecOps::give_up_kept_holds(*this, b);
    kick_cores();

    // Ctrl+C wakes a non-boot task out of its sleep so that Break ends its
    // command; the boot task keeps its old end-of-delay check below.
    auto ctrl_c_break = [&]() -> bool {
        if (cur == 0 || cur_addr == 0 || quiet) {
            return false;
        }
        const u32 recvd = b.r32(cur_addr + TC_SIGRECVD);
        if (!b.ok() || (recvd & SIGBREAKF_CTRL_C) == 0) {
            return false;
        }
        b.w32(cur_addr + TC_SIGRECVD, recvd & ~SIGBREAKF_CTRL_C);
        end_sleep(static_cast<u32>(cur));
        end_run(*m_, ExitReason::Break);
        return true;
    };

    // A signal wait_for waits on ends the sleep before its time, as does
    // wake_native for a wait_native.
    auto signalled = [&]() -> bool {
        if (tasks_[cur].native_sleep && tasks_[cur].native_wake) {
            return true;
        }
        const u32 wanted = tasks_[cur].sleep_signals;
        return wanted != 0 && (ExecOps::signals(*this, b) & wanted) != 0 && b.ok();
    };

    while (tasks_[cur].sleeping && m_->cpu.exit == ExitReason::None) {
        expire_timers();
        if (tasks_[cur].sleeping && signalled()) {
            end_sleep(static_cast<u32>(cur));
        }
        if (!tasks_[cur].sleeping) {
            if (sched_.slot(static_cast<u32>(cur)).state != TaskState::Running) {
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
            }
            break;
        }
        i32 next = next_task();
        while (next == kNoTask) {
            expire_timers();
            if (m_->cpu.exit != ExitReason::None) {
                end_sleep(static_cast<u32>(cur));
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
                return;
            }
            next = next_task();
            if (next != kNoTask) {
                break;
            }
            const bool can_wake = ExecOps::poll_idle(*this);
            if (abandon_if_removed(b)) {
                return;
            }
            if (m_->cpu.exit != ExitReason::None) {
                end_sleep(static_cast<u32>(cur));
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
                return;
            }
            expire_timers();
            if (m_->cpu.exit != ExitReason::None) {
                end_sleep(static_cast<u32>(cur));
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
                return;
            }
            next = next_task();
            const bool still_timer = task_host_.now_us != nullptr && has_pending_timers();
            if (next == kNoTask && !can_wake && !still_timer && !others_may_run()) {
                end_sleep(static_cast<u32>(cur));
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
                return;
            }
        }
        if (!tasks_[cur].sleeping && !receiving_move()) {
            if (sched_.slot(static_cast<u32>(cur)).state != TaskState::Running) {
                ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
            }
            break;
        }
        if (next == cur) {
            ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
            if (ctrl_c_break()) {
                return;
            }
            if (multi_ && abort_to_boot_task_ && cur == 0) {
                end_sleep(static_cast<u32>(cur));
                end_run(*m_, ExitReason::Unimplemented);
                return;
            }
            continue;
        }
        if (task_host_.switch_to == nullptr || !switch_to_task(next)) {
            end_sleep(static_cast<u32>(cur));
            ExecOps::restore_task_from_wait(*this, b, cur, cur_addr);
            return;
        }
        if (sched_.current() != cur) {
            return;
        }
        if (ctrl_c_break()) {
            return;
        }
        if (abort_to_boot_task_ && cur == 0) {
            end_sleep(static_cast<u32>(cur));
            end_run(*m_, ExitReason::Unimplemented);
            return;
        }
        if (m_->cpu.exit != ExitReason::None) {
            end_sleep(static_cast<u32>(cur));
            return;
        }
    }

    if (cur == 0 && !quiet && m_->cpu.exit == ExitReason::None) {
        const u32 after = ExecOps::signals(*this, b);
        if (b.ok() && (after & SIGBREAKF_CTRL_C) != 0) {
            ExecOps::store_signals(*this, b, after & ~SIGBREAKF_CTRL_C);
            LogLine().text("exec: Delay interrupted by Ctrl+C").send();
            end_run(*m_, ExitReason::Break);
        }
    }
}

bool Exec::sleep_turn(u64 us) {
    return sleep_keeping_exit(us, false);
}

bool Exec::sleep_keeping_exit(u64 us, bool quiet) {
    if (m_ == nullptr || now_us() == 0 || sched_.current() < 0 || native::run_ended(*m_)) {
        return false;
    }
    // Outside any run, an exit left for the caller to report stays, as in
    // lock_semaphore. One the sleep itself sets ends the wait there too.
    CpuState& cpu = m_->cpu;
    const bool outside = m_->jit->run_depth() == 0;
    const CpuState before = cpu;
    if (outside) {
        cpu.exit = ExitReason::None;
    }
    sleep_task(us, quiet);
    if (cpu.exit != ExitReason::None) {
        return false;
    }
    if (outside) {
        cpu.exit = before.exit;
        cpu.pc = before.pc;
        cpu.trap_number = before.trap_number;
        cpu.fault_addr = before.fault_addr;
    }
    return true;
}

u32 Exec::wait_for(u32 mask, u64 us) {
    if (m_ == nullptr || leave_if_removed()) {
        return 0;
    }
    const i32 cur = sched_.current();
    if (!sched_.valid(cur)) {
        return 0;
    }
    Bus b(*m_);
    auto take = [&]() -> u32 {
        const u32 pending = ExecOps::signals(*this, b);
        const u32 got = b.ok() ? pending & mask : 0;
        if (got != 0) {
            ExecOps::store_signals(*this, b, pending & ~got);
        }
        return got;
    };
    const u32 got = take();
    if (got != 0 || us == 0 || !b.ok()) {
        return got;
    }
    tasks_[cur].sleep_signals = mask;
    sleep_us(us);
    tasks_[cur].sleep_signals = 0;
    if (m_->cpu.exit != ExitReason::None || sched_.current() != cur) {
        return 0;
    }
    return take();
}

bool Exec::await_signals(u32 mask, u64 us) {
    if (m_ == nullptr || leave_if_removed() || now_us() == 0 || !may_wait()) {
        return false;
    }
    const i32 cur = sched_.current();
    Bus b(*m_);
    if ((ExecOps::signals(*this, b) & mask) == 0) {
        tasks_[cur].sleep_signals = mask;
        const bool slept = sleep_keeping_exit(us, true);
        tasks_[cur].sleep_signals = 0;
        if (!slept || sched_.current() != cur) {
            return false;
        }
    }
    const u32 pending = ExecOps::signals(*this, b);
    if (b.ok()) {
        ExecOps::store_signals(*this, b, pending & ~mask);
    }
    return b.ok();
}

bool Exec::wait_native(u32 mask, u64 us, NativeWait& out) {
    out = NativeWait{};
    if (m_ == nullptr || leave_if_removed() || now_us() == 0 || !may_wait()) {
        return false;
    }
    const i32 cur = sched_.current();
    Bus b(*m_);
    const u32 before = ExecOps::signals(*this, b);
    if (!b.ok()) {
        return false;
    }
    if (!tasks_[cur].native_wake && (before & mask) == 0 && us != 0) {
        tasks_[cur].sleep_signals = mask;
        tasks_[cur].native_sleep = true;
        const bool slept = sleep_keeping_exit(us, true);
        tasks_[cur].sleep_signals = 0;
        tasks_[cur].native_sleep = false;
        if (!slept || sched_.current() != cur) {
            return false;
        }
    }
    const u32 pending = ExecOps::signals(*this, b);
    if (!b.ok()) {
        return false;
    }
    out.woken = tasks_[cur].native_wake;
    tasks_[cur].native_wake = false;
    out.signals = pending & mask;
    out.timed_out = !out.woken && out.signals == 0;
    return true;
}

void Exec::wake_native(u32 task_addr) {
    if (m_ == nullptr || base_ == 0) {
        return;
    }
    const u32 addr = native::guest_address(*m_, task_addr);
    const i32 id = addr != 0 ? sched_.find(addr) : -1;
    if (id < 0) {
        return;
    }
    tasks_[id].native_wake = true;
    if (tasks_[id].native_sleep && tasks_[id].sleeping &&
        sched_.slot(static_cast<u32>(id)).state == TaskState::Waiting) {
        Bus b(*m_);
        ExecOps::wake_sleeper(*this, b, addr, id);
    }
}

void Exec::signal_current_task(u32 mask) {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    Bus b(*m_);
    if (tasks_[0].task_addr != 0) {
        ExecOps::signal_task(*this, b, tasks_[0].task_addr, mask);
    } else {
        signals_ |= mask;
        if (sched_.slot(0).state == TaskState::Waiting && (mask & SIGBREAKF_CTRL_C) != 0) {
            sched_.wake(0);
            kick_cores();
        }
    }
}

// body of: Signal signal_task
void Exec::signal_task_body(u32 task, u32 mask) {
    if (m_ == nullptr || task == 0) {
        return;
    }
    Bus b(*m_);
    ExecOps::signal_task(*this, b, task, mask);
}

void Exec::reset_task_signals() {
    if (leave_if_removed()) {
        return;
    }
    sig_alloc_ = 0x0000FFFF;
    signals_ = 0;
    port_signals_ = 0;
    every_task_waits_logged_ = false;
    abort_to_boot_task_ = false;
    end_sleep(0);
    tasks_[0].sleep_deadline_us = 0;
    reset_task_state(tasks_[0].task_addr != 0 ? tasks_[0].task_addr : task_);
}

void Exec::set_reply_handler(u32 port, void (*handler)(void* ctx, u32 message), void* ctx) {
    ReplyHandler* free_slot = nullptr;
    for (ReplyHandler& h : reply_handlers_) {
        if (h.port == port) {
            h = ReplyHandler{port, handler, ctx};
            return;
        }
        if (free_slot == nullptr && h.port == 0) {
            free_slot = &h;
        }
    }
    if (free_slot != nullptr) {
        *free_slot = ReplyHandler{port, handler, ctx};
    } else {
        LogLine().text("exec: no room for the reply handler of port ").hex(port).send();
    }
}

bool Exec::forbidden() const {
    if (m_ == nullptr || base_ == 0) {
        return true;
    }
    u32 td = 0;
    u32 id = 0;
    if (!m_->mem.read8(base_ + TDNestCnt, td) || !m_->mem.read8(base_ + IDNestCnt, id)) {
        return true;
    }
    return td != 0xFF || id != 0xFF;
}

void Exec::request_rescue(Rescue op, u32 slot, u32 task_addr) {
    // A slot too large to keep names no task, as the one asked for.
    const u64 request = op == Rescue::None
                            ? 0
                            : static_cast<u64>(op) << kRescueOpShift |
                                  static_cast<u64>(std::min(slot, kRescueSlotMask))
                                      << kRescueSlotShift |
                                  task_addr;
    __atomic_store_n(&rescue_, request, __ATOMIC_RELEASE);
    if (m_ != nullptr) {
        m_->jit->raise_attention();
    }
}

void Exec::run_rescue() {
    if (__atomic_load_n(&interrupts_asked_, __ATOMIC_ACQUIRE) != 0 &&
        __atomic_exchange_n(&interrupts_asked_, 0u, __ATOMIC_ACQ_REL) != 0) {
        wake_interrupts();
    }
    const SchedBusy busy(*this);
    if (rescue_source_ != nullptr && m_ != nullptr &&
        __atomic_load_n(&rescue_, __ATOMIC_ACQUIRE) == 0) {
        rescue_source_(rescue_source_ctx_);
    }
    if (__atomic_load_n(&rescue_, __ATOMIC_ACQUIRE) == 0 || m_ == nullptr) {
        return;
    }
    // The rescue runs on whatever task is running: a task whose Task or
    // lists are damaged must not fault that one. A fault on the way stays
    // the rescue's; only the Stopped of the running task's own end counts.
    CpuState& cpu = m_->cpu;
    const ExitReason exit = cpu.exit;
    const u32 trap_number = cpu.trap_number;
    const u32 fault_addr = cpu.fault_addr;
    run_rescue_now();
    if (cpu.exit != exit && cpu.exit != ExitReason::Stopped) {
        LogLine().text("exec: a fault while ending a task, at ").hex(cpu.fault_addr)
            .text(", was ignored").send();
        cpu.exit = exit;
        cpu.trap_number = trap_number;
        cpu.fault_addr = fault_addr;
    }
}

void Exec::run_rescue_now() {
    const SchedBusy busy(*this);
    // Taken at once: what an interrupt asks from here on is the next request.
    const u64 request = __atomic_exchange_n(&rescue_, 0, __ATOMIC_ACQ_REL);
    const Rescue op = static_cast<Rescue>(request >> kRescueOpShift);
    if (op == Rescue::None) {
        return;
    }
    if (op == Rescue::OneCore || op == Rescue::AllCores) {
        use_one_core(op == Rescue::OneCore);
        return;
    }
    const u32 slot = static_cast<u32>(request >> kRescueSlotShift) & kRescueSlotMask;
    const u32 task = static_cast<u32>(request);
    TaskInfo info;
    const bool found = task_info(slot, info) && info.task_addr == task;
    const i32 id = static_cast<i32>(slot);
    // A task another processor runs or stands on leaves translated code
    // before anything is done to it. One that only has its code ended, and
    // whose processor halts on its stack, is ended there, in the wait or the
    // halt it is in: the request is that processor's.
    const i32 other = found ? core_elsewhere(id) : -1;
    if (other >= 0) {
        m_->jit->pause_world();
        const TaskContext& tc = tasks_[slot];
        if (op == Rescue::End && sched_.slot(slot).core < 0 && (slot == 0 || tc.native_task) &&
            tc.run_state.run_depth != 0) {
            // Left pending for it, unless a newer request has come meanwhile.
            u64 none = 0;
            (void)__atomic_compare_exchange_n(&rescue_, &none, request, false, __ATOMIC_ACQ_REL,
                                              __ATOMIC_RELAXED);
            m_->jit->raise_attention(static_cast<u32>(other));
            evict(static_cast<u32>(other));
            return;
        }
    }
    if (!found) {
        return;
    }
    if (op == Rescue::End) {
        sched_.resume(id);
        end_for_rescue(slot, info);
        kick_cores();
        return;
    }
    if (op == Rescue::Suspend) {
        sched_.suspend(id);
        Bus b(*m_);
        ExecOps::give_up_kept_holds(*this, b);
    } else {
        sched_.resume(id);
        pending_switch() = true;
    }
    if (other >= 0) {
        evict(static_cast<u32>(other));
    }
    kick_cores();
    LogLine()
        .text(op == Rescue::Suspend ? "exec: suspended " : "exec: resumed ")
        .text(info.name)
        .send();
}

void Exec::end_for_rescue(u32 slot, const TaskInfo& info) {
    const i32 id = static_cast<i32>(slot);
    const bool current = id == sched_.current();
    const TaskContext& tc = tasks_[slot];
    // The running task, the boot task, which is never removed, and a shell
    // or the Workbench, whose task outlives the command it runs, only have
    // their 68000 code ended. A task that runs none is left alone.
    if (current && m_->jit->run_depth() != 0) {
        doom_program_of(slot);
        m_->jit->request_stop();
        if (info.state == TaskState::Waiting) {
            end_run(*m_, ExitReason::Stopped);
        }
    } else if (!current && slot == 0 && tc.run_state.run_depth != 0) {
        doom_program_of(slot);
        tasks_[0].run_state.stop = true;
        // A quiet wait, which Ctrl+C leaves alone, ends as well.
        const TaskContext& boot = tasks_[0];
        const u32 quiet = boot.sleeping && boot.sleep_quiet ? boot.sleep_signals : 0;
        signal_task(info.task_addr, SIGBREAKF_CTRL_C | quiet);
    } else if (!current && slot != 0 && tc.native_task && tc.run_state.run_depth != 0) {
        doom_program_of(slot);
        stop_command_of(slot);
    } else if (!current && slot != 0 && !tc.native_task) {
        LogLine().text("exec: removing ").text(info.name).send();
        doom_program_of(slot);
        Bus b(*m_);
        ExecOps::rem_task_id(*this, b, id);
        return;
    } else if ((slot == 0 || tc.native_task) && end_hook_ != nullptr &&
               end_hook_(end_hook_ctx_, info.task_addr)) {
        LogLine().text("exec: closing ").text(info.name).send();
        return;
    } else {
        LogLine().text("exec: cannot end ").text(info.name).send();
        return;
    }
    LogLine().text("exec: ending ").text(info.name).send();
}

// Ends the 68000 code a task that is not running is in, as request_stop
// ends the running task's: the task's next block, or the wait it is in,
// ends with Stopped. A waiting task is woken for it.
void Exec::stop_command_of(u32 slot) {
    TaskContext& tc = tasks_[slot];
    tc.run_state.stop = true;
    tc.cpu.exit = ExitReason::Stopped;
    const i32 id = static_cast<i32>(slot);
    if (sched_.slot(slot).state != TaskState::Waiting) {
        return;
    }
    Bus b(*m_);
    const bool linked = tc.task_addr != 0 && unlink_task(tc.task_addr);
    if (tc.task_addr != 0) {
        b.w8(tc.task_addr + TC_STATE, TS_READY);
    }
    sched_.wake(id);
    if (!linked) {
        rebuild_task_lists();
    } else {
        enqueue(b, base_ + TaskReady, tc.task_addr);
    }
    kick_cores();
}

// Takes a task's node off TaskReady or TaskWait. When its links do not
// lead back to it, as when a program wrote over its Task, nothing is
// written through them: the lists are built again without the task, and
// the answer is false.
bool Exec::unlink_task(u32 addr) {
    const GuestMemory& mem = m_->mem;
    u32 succ = 0;
    u32 pred = 0;
    u32 back = 0;
    u32 forth = 0;
    if (!mem.read32(addr + LN_SUCC, succ) || !mem.read32(addr + LN_PRED, pred) || succ == 0 ||
        pred == 0 || (succ & 1) != 0 || (pred & 1) != 0 || !mem.read32(succ + LN_PRED, back) ||
        !mem.read32(pred + LN_SUCC, forth) || back != addr || forth != addr) {
        LogLine().text("exec: task at ").hex(addr).text(" is off its list").send();
        rebuild_task_lists(addr);
        return false;
    }
    Bus b(*m_);
    remove(b, addr);
    return b.ok();
}

// Builds TaskReady and TaskWait again from the scheduler, each task by its
// priority, as they would be had nothing written over them; the task at
// leave_out, whose node the caller takes care of, is left off.
void Exec::rebuild_task_lists(u32 leave_out) {
    Bus b(*m_);
    new_list(b, base_ + TaskReady, NT_TASK);
    new_list(b, base_ + TaskWait, NT_TASK);
    for (u32 i = 0; i < sched_.size(); ++i) {
        const Scheduler::Slot s = sched_.slot(i);
        const u32 addr = tasks_[i].task_addr != 0 ? tasks_[i].task_addr : s.task_addr;
        // The scheduler's state alone decides: the running task may be
        // waiting, when the rescue runs from its idle poll.
        if (addr == 0 || addr == leave_out) {
            continue;
        }
        if (s.state == TaskState::Ready || shown(i)) {
            enqueue(b, base_ + TaskReady, addr);
        } else if (s.state == TaskState::Waiting) {
            enqueue(b, base_ + TaskWait, addr);
        }
    }
}

void Exec::show_task(u32 slot) {
    const u32 addr = tasks_[slot].task_addr;
    if (addr == 0) {
        return;
    }
    Bus b(*m_);
    b.w8(addr + TC_STATE, TS_READY);
    enqueue(b, base_ + TaskReady, addr);
    if (!shown(slot) && shown_count_ < shown_.size()) {
        shown_[shown_count_++] = slot;
    }
}

bool Exec::shown(u32 slot) const {
    for (u32 i = 0; i < shown_count_; ++i) {
        if (shown_[i] == slot) {
            return true;
        }
    }
    return false;
}

void Exec::hide_task(u32 slot) {
    u32 at = 0;
    while (at < shown_count_ && shown_[at] != slot) {
        ++at;
    }
    if (at == shown_count_) {
        return;
    }
    shown_[at] = shown_[--shown_count_];
    const u32 addr = tasks_[slot].task_addr;
    unlink_task(addr);
    Bus b(*m_);
    b.w8(addr + TC_STATE, TS_RUN);
}

void Exec::list_tasks_elsewhere(bool listed) {
    // A damaged list or Task must not fault the running task.
    CpuState& cpu = m_->cpu;
    const ExitReason exit = cpu.exit;
    const u32 trap_number = cpu.trap_number;
    const u32 fault_addr = cpu.fault_addr;
    if (listed) {
        // In the order of their slots.
        u32 count = 0;
        for (u32 core = 0; core < sched_.core_count(); ++core) {
            const i32 id = sched_.running_on(core);
            if (id < 0 || core == this_core()) {
                continue;
            }
            u32 at = count++;
            while (at > 0 && running_[at - 1] > static_cast<u32>(id)) {
                running_[at] = running_[at - 1];
                --at;
            }
            running_[at] = static_cast<u32>(id);
        }
        for (u32 i = 0; i < count; ++i) {
            show_task(running_[i]);
        }
    } else {
        while (shown_count_ != 0) {
            hide_task(shown_[shown_count_ - 1]);
        }
    }
    if (cpu.exit != exit) {
        LogLine().text("exec: a fault on a task list, at ").hex(cpu.fault_addr)
            .text(", was ignored").send();
        cpu.exit = exit;
        cpu.trap_number = trap_number;
        cpu.fault_addr = fault_addr;
    }
}

// Runs whatever else can, or waits, until the running slot is resumed.
// Returns with it still suspended only when something ends its run, nothing
// can resume it, or the host switched away for good. With several
// processors one that finds nothing else to run halts on the task's stack;
// where the task was preempted in a patch run, it keeps the others out
// meanwhile. A task that waited in one had let them run on.
void Exec::hold_while_suspended(bool preempted) {
    const SchedBusy busy(*this);
    const i32 cur = sched_.current();
    if (cur < 0) {
        return;
    }
    const bool held_before = tasks_[cur].held_in_patch;
    tasks_[cur].held_in_patch = held_before || (preempted && switch_hold_ != 0);
    Bus b(*m_);
    bool held = false;
    while (sched_.slot(static_cast<u32>(cur)).suspended && m_->cpu.exit == ExitReason::None) {
        // Letting another task run would let it into what the patch's
        // caller holds.
        if (switch_hold_ != 0 && !held) {
            held = true;
            TaskInfo info;
            LogLine().text("exec: ")
                .text(task_info(static_cast<u32>(cur), info) ? info.name : "?")
                .text(" suspended in a patch run, other tasks wait").send();
        }
        const i32 next = switch_hold_ != 0 ? kNoTask : next_task();
        if (next != kNoTask && task_host_.switch_to != nullptr) {
            if (!switch_to_task(next) || sched_.current() != cur) {
                return;
            }
            continue;
        }
        if (multi_) {
            queue_current(b);
            sched_.park();
        }
        const bool input = ExecOps::poll_idle(*this, switch_hold_ == 0);
        if (abandon_if_removed(b)) {
            return;
        }
        if (!input && !others_may_run()) {
            break;
        }
        expire_timers();
        run_rescue();
    }
    if (multi_) {
        resume_current(b);
    }
    tasks_[cur].held_in_patch = held_before;
}

void Exec::maybe_preempt() {
    // The scheduler's own code, such as a poll, may run guest code too.
    const bool scheduler_run = sched_busy_ != 0;
    const SchedBusy busy(*this);
    run_rescue();
    follow_off_first();
    const i32 cur = sched_.current();
    // A task another processor removed runs no more. What the scheduler runs
    // while its processor stands on the task's stack still does.
    if (ExecOps::removed_elsewhere(*this, cur)) {
        if (!scheduler_run) {
            end_run(*m_, ExitReason::Stopped);
        }
        return;
    }
    // On a processor's own stack, what a poll runs is no task's to preempt.
    if (cur < 0) {
        return;
    }
    if (sched_.slot(static_cast<u32>(cur)).suspended) {
        hold_while_suspended(!scheduler_run);
    }
    // A Forbid that hands its processor to a gated list's writer does so
    // here, before the task's next instruction.
    if (!scheduler_run && tasks_[cur].forbid_gated &&
        !pass_forbid_gates(GateAt::PreemptHook)) {
        return;
    }
    update_owner();
    if (softint_pending_) {
        run_softints();
    }
    // A Forbid that keeps a pressed gadget from the input it waits for is
    // ended, unlike on AmigaOS (see set_forbid_watch): the task runs on as
    // after a Permit, and the poll below reads the input.
    if (!scheduler_run && forbid_overdue(cur)) {
        end_stuck_forbid(cur);
    }
    // With several processors a library's code run as under Forbid is not
    // preempted either.
    if (forbidden() || (multi_ && forbid_scopes_ != 0)) {
        // One that is to leave the processor does so all the same, if an
        // idle one can go on with it at once.
        if (!scheduler_run && forbid_scopes_ == 0 && switch_hold_ == 0 && must_leave() &&
            move_forbidding(cur)) {
            return;
        }
        // Forbid keeps the vertical blank task out but not the interrupt:
        // the servers run here, in the task that holds it, unless it has
        // interrupts off too.
        if (server_lists_ != 0 && nest_count(IDNestCnt) < 0 && claim_vertb_frame()) {
            call_vertb_servers(true);
        }
        if ((interrupt_source_.serve != nullptr || vector_lines() != 0) &&
            nest_count(IDNestCnt) < 0) {
            serve_interrupts(true);
        }
        if (!scheduler_run && task_host_.forbidden_poll != nullptr &&
            task_host_.slice_over != nullptr && task_host_.slice_over(task_host_.ctx)) {
            const PollScope poll(*this);
            task_host_.forbidden_poll(task_host_.ctx);
        }
        // One processor has no window to tell of an instruction that permits.
        // The chain of blocks ends there, for what is owed then: a switch, or
        // the poll and the preemption of a time slice that has ended.
        if (!multi_) {
            m_->jit->end_chain_at_permit(base_ + IDNestCnt);
        }
        return;
    }
    restart_forbid_clock(cur);
    const bool has_timers = has_pending_timers();
    if (sched_.active_count() <= 1 && !has_timers && !pending_switch() && !must_leave() &&
        !poll_alone_) {
        return;
    }
    const bool slice_ended = poll_at_slice_end();
    if (slice_ended) {
        expire_timers();
    }
    // A switch that is due waits for the patch run to end.
    if (switch_hold_ != 0) {
        return;
    }
    if (must_leave()) {
        pending_switch() = false;
        (void)switch_to_task(kOwnStack);
        return;
    }
    if (task_host_.switch_to == nullptr || sched_.active_count() <= 1) {
        pending_switch() = false;
        return;
    }
    // With tasks on one processor, as the monitor's One core leaves them,
    // a task that writes a gated list keeps its processor from the tasks of
    // its own priority until it lets go, and from every task while a Forbid
    // that handed it the processor waits: as on AmigaOS, where the lock
    // call forbids, the change is done before such a Forbid takes effect.
    // A switch that has to wait is due again at the next look.
    bool looked = false;
    GateHold hold = GateHold::None;
    const auto holding = [&] {
        if (!looked) {
            hold = gate_hold();
            looked = true;
        }
        return hold;
    };
    bool do_switch = false;
    if (pending_switch()) {
        pending_switch() = false;
        if (sched_.should_switch_now()) {
            if (holding() == GateHold::All) {
                pending_switch() = true;
            } else {
                do_switch = true;
            }
        }
    }
    if (!do_switch && slice_ended && sched_.should_preempt() && holding() == GateHold::None) {
        do_switch = true;
    }
    if (!do_switch && multi_ && slice_ended && sched_.should_switch_now() &&
        holding() != GateHold::All) {
        do_switch = true;
    }
    if (do_switch) {
        const i32 next = sched_.pick_next();
        if (next >= 0) {
            switch_to_task(next);
        } else if (multi_) {
            // Another processor runs a higher task, and there is nothing
            // this one may take.
            give_way();
        }
    }
}

bool Exec::poll_at_slice_end() {
    if (task_host_.slice_over == nullptr || !task_host_.slice_over(task_host_.ctx)) {
        return false;
    }
    if (task_host_.poll != nullptr) {
        const PollScope poll(*this);
        task_host_.poll(task_host_.ctx);
    }
    return true;
}

bool Exec::forbid_overdue(i32 cur) {
    if (forbid_watch_.gadget_pressed == nullptr || forbid_watch_.input_waiting == nullptr ||
        task_host_.now_us == nullptr || task_ == 0) {
        return false;
    }
    if (nest_count(TDNestCnt) < 0) {
        restart_forbid_clock(cur);
        return false;
    }
    // The task's own Forbid only: not with Disable as well, nor a library's
    // code run as under Forbid or a patch run.
    if (nest_count(IDNestCnt) >= 0 || forbid_scopes_ != 0 || switch_hold_ != 0) {
        return false;
    }
    TaskContext& tc = tasks_[cur];
    const u64 now = task_host_.now_us(task_host_.ctx);
    if (!tc.forbid_timed) {
        tc.forbid_timed = true;
        tc.forbid_since_us = now;
        return false;
    }
    return now - tc.forbid_since_us > kForbidWatchUs &&
           forbid_watch_.gadget_pressed(forbid_watch_.ctx, task_) &&
           forbid_watch_.input_waiting(forbid_watch_.ctx);
}

void Exec::end_stuck_forbid(i32 cur) {
    Bus b(*m_);
    b.w8(base_ + TDNestCnt, 0xFF);
    b.w8(task_ + TC_TDNESTCNT, 0xFF);
    TaskContext& tc = tasks_[cur];
    tc.td_nest = 0xFF;
    tc.forbid_timed = false;
    if (!tc.forbid_broken) {
        tc.forbid_broken = true;
        TaskInfo info;
        LogLine()
            .text("exec: Forbid of ")
            .text(task_info(static_cast<u32>(cur), info) ? info.name : "?")
            .text(" broken: gadget press waiting for input")
            .send();
    }
    update_owner();
    if (!forbidden() && sched_.should_switch_now()) {
        pending_switch() = true;
    }
    kick_cores();
}

void Exec::restart_forbid_clock(i32 slot) {
    if (slot >= 0 && static_cast<u32>(slot) < tasks_.size()) {
        tasks_[slot].forbid_timed = false;
    }
}

bool Exec::switch_to_task(i32 next_id) {
    const SchedBusy busy(*this);
    // A processor without a task leaves its own stack, and is back there
    // once its task is removed and it may take no other, or once it is to run
    // no task and leaves its one for kOwnStack.
    const i32 from = sched_.current();
    const bool leaves = next_id == kOwnStack;
    const bool takes = next_id >= 0 && from != next_id &&
                       sched_.slot(static_cast<u32>(next_id)).state == TaskState::Ready;
    if ((from < 0 && !multi_) || (leaves ? from < 0 : !takes)) {
        return false;
    }
    Bus b(*m_);
    const u32 from_addr = from >= 0 ? tasks_[from].task_addr : 0;
    // A task that was woken while it could not run, as a suspended one is,
    // is Ready and on TaskReady already.
    const bool was_running =
        from >= 0 && sched_.slot(static_cast<u32>(from)).state == TaskState::Running;
    restart_forbid_clock(from);

    if (leaves) {
        sched_.leave();
    } else if (!sched_.switch_to(next_id)) {
        return false;
    }
    kick_cores();

    if (!store_context(from)) {
        b.stop();
    }

    if (was_running && from_addr != 0) {
        b.w8(from_addr + TC_STATE, TS_READY);
        enqueue(b, base_ + TaskReady, from_addr);
    }
    if (leaves) {
        load_context(-1);
        update_owner();
    } else {
        const u32 to_addr = tasks_[next_id].task_addr;
        if (to_addr != 0) {
            unlink_task(to_addr);
            b.w8(to_addr + TC_STATE, TS_RUN);
        }
        load_identity(b, tasks_[next_id]);
    }

    if (task_host_.slice_over != nullptr) {
        (void)task_host_.slice_over(task_host_.ctx);
    }
    if (task_host_.switch_to != nullptr) {
        const u32 own = TaskHost::kCoreContext + this_core();
        task_host_.switch_to(task_host_.ctx, from >= 0 ? static_cast<u32>(from) : own,
                             leaves ? own : static_cast<u32>(next_id));
    }

    if (from >= 0 && sched_.current() == from) {
        reap_removed();
        load_context(from);
        // Ownership follows the task now loaded, as for a new one in
        // task_main: the Forbid of the task left ends with the switch.
        update_owner();
    }
    return true;
}

bool Exec::store_context(i32 slot) {
    TaskContext& tc = context_of(slot);
    tc.cpu = m_->cpu;
    tc.run_state = m_->jit->save_run_state();
    tc.call_depth = call_depth_;
    tc.sched_busy = sched_busy_;
    tc.switch_hold = switch_hold_;
    tc.internal_calls = internal_calls_;
    tc.load_depth = load_depth_;
    tc.forbid_scopes = forbid_scopes_;
    tc.no_wait = no_wait_;
    tc.mem_handler_runs = mem_handler_runs_;
    tc.poll_nest = poll_nest_;
    Bus b(*m_);
    tc.td_nest = static_cast<u8>(b.r8(base_ + TDNestCnt));
    tc.id_nest = static_cast<u8>(b.r8(base_ + IDNestCnt));
    // Another processor that removed the task may have freed its memory.
    if (tc.task_addr != 0 && !ExecOps::removed_elsewhere(*this, slot)) {
        b.w8(tc.task_addr + TC_TDNESTCNT, tc.td_nest);
        b.w8(tc.task_addr + TC_IDNESTCNT, tc.id_nest);
    }
    return b.ok();
}

void Exec::load_context(i32 slot) {
    const TaskContext& tc = context_of(slot);
    m_->cpu = tc.cpu;
    m_->jit->restore_run_state(tc.run_state);
    call_depth_ = tc.call_depth;
    sched_busy_ = tc.sched_busy;
    switch_hold_ = tc.switch_hold;
    internal_calls_ = tc.internal_calls;
    load_depth_ = tc.load_depth;
    forbid_scopes_ = tc.forbid_scopes;
    no_wait_ = tc.no_wait;
    mem_handler_runs_ = tc.mem_handler_runs;
    poll_nest_ = tc.poll_nest;
    Bus b(*m_);
    load_identity(b, tc);
    private_enter(slot);
}

void Exec::load_identity(Bus& b, const TaskContext& tc) {
    task_ = tc.task_addr;
    b.w32(base_ + ThisTask, task_);
    b.w8(base_ + TDNestCnt, tc.td_nest);
    b.w8(base_ + IDNestCnt, tc.id_nest);
}

void Exec::reap_removed() {
    const SchedBusy busy(*this);
    // A removed task's stack and memory go once no processor runs it or
    // stands on its stack.
    bool lost = false;
    for (i32 id = sched_.next_to_release(); id >= 0; id = sched_.next_to_release()) {
        const u32 i = static_cast<u32>(id);
        if (task_host_.destroy != nullptr) {
            task_host_.destroy(task_host_.ctx, i);
        }
        end_sleep(i);
        sched_.release(id);
        private_.end(u64{1} << 32 | i);
        for (const TaskContext::Owned& block : tasks_[i].owned) {
            free(block.address, block.bytes);
        }
        tasks_[i].owned.clear();
        if (tasks_[i].super_stack != 0) {
            free(tasks_[i].super_stack, tasks_[i].super_stack_bytes);
        }
        tasks_[i].super_stack = 0;
        tasks_[i].super_stack_bytes = 0;
        tasks_[i].super_stack_refused = false;
        if (Program* p = find_program(tasks_[i].program)) {
            p->lost_task = true;
            lost = true;
        }
        tasks_[i].program = 0;
        tasks_[i].program_root = false;
    }
    // A program whose last task is gone is over: once all the memory the
    // tasks themselves held is back.
    for (u32 entry = 0; lost && entry < programs_.size(); ++entry) {
        Program& p = programs_[entry];
        if (p.id != 0 && p.lost_task) {
            p.lost_task = false;
            settle_program(p.id);
        }
    }
}

void Exec::task_main(u32 id) {
    if (m_ == nullptr) {
        return;
    }
    if (id >= TaskHost::kCoreContext) {
        // The processor's own stack, which holds the lock and is loaded.
        if (multi_ && id == TaskHost::kCoreContext + this_core()) {
            idle_loop();
        }
        return;
    }
    if (id >= tasks_.size()) {
        return;
    }
    reap_removed();
    load_context(static_cast<i32>(id));
    update_owner();

    char name[kMaxName];
    if (tasks_[id].native_body != nullptr) {
        void (*body)(void*) = tasks_[id].native_body;
        void* arg = tasks_[id].native_arg;
        tasks_[id].native_body = nullptr;
        tasks_[id].native_arg = nullptr;
        body(arg);
        if (!ExecOps::removed_elsewhere(*this, static_cast<i32>(id))) {
            read_task_name(*m_, task_, name);
            LogLine().text("exec: task ").text(name).text(" ended").send();
        }
    } else if (const ExitReason why = m_->jit->run(tasks_[id].budget);
               !ExecOps::removed_elsewhere(*this, static_cast<i32>(id))) {
        read_task_name(*m_, task_, name);
        LogLine().text("exec: task ").text(name).text(" ended with ")
            .text(m68k::exit_reason_name(why)).send();
        // A task that crashed cannot answer the boot task's command that
        // started it, which may wait for it for good: Ctrl+C, which ends the
        // boot task's Wait, tells that command to give up. Other tasks, the
        // Workbench's among them, see crashed children for themselves.
        const bool crashed = why != ExitReason::None && why != ExitReason::Halt &&
                             why != ExitReason::Returned && why != ExitReason::Break &&
                             why != ExitReason::Stopped;
        if (crashed) {
            LogLine().text("exec: task ").text(name).text(" stopped at pc=").hex(m_->cpu.pc).send();
        }
        const u32 boot_task = tasks_[0].task_addr;
        if (crashed && boot_task != 0 && tasks_[id].parent == boot_task) {
            signal_task(tasks_[id].parent, SIGBREAKF_CTRL_C);
        }
    }
    m_->cpu.exit = ExitReason::None;
    Bus eb(*m_);
    ExecOps::rem_task_id(*this, eb, static_cast<i32>(id));
}

}
