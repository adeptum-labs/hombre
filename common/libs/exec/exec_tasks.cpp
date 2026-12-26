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

#include "../../hardware/rom_image.hpp"

namespace hombre {

using namespace exec_detail;

namespace {

constexpr u32 kTaskMemEntry = 74;  // tc_MemEntry, which dos.hpp names
// The MemEntries RemTask takes from a task's tc_MemEntry, at most.
constexpr u32 kMaxTaskMemEntries = 4096;

}

// --- tasks and signals ---------------------------------------------------

// The exit of the exception with a 68000 vector number.
ExitReason ExecOps::exit_of_vector(u32 vector) {
    switch (vector) {
    case 5: return ExitReason::DivideByZero;
    case 6: return ExitReason::Chk;
    case 8: return ExitReason::Privilege;
    case 4:
    case 10:
    case 11: return ExitReason::Illegal;
    default: return ExitReason::Trap;
    }
}

// An exception whose vector table entry a program took goes through the
// vector table with the frame RTE expects of the model: 6 bytes on a
// 68000, and from the 68020 on the 8 or 12 of its format. The frame lies on
// the task's current stack, or, taken in user mode, on the supervisor
// stack exec gives the task the first time. A vector that is missing or
// odd ends the run as the exception would have.
bool ExecOps::machine_exception(Exec& e, Machine& m) {
    CpuState& cpu = m.cpu;
    const u32 vector = cpu.trap_number;
    Bus b(m);
    const u32 handler = b.r32(vector_table(m) + vector * 4);
    if (!b.ok() || handler == 0 || (handler & 1) != 0) {
        LogLine().text("exec: exception ").dec(vector).text(" has no vector").send();
        return false;
    }
    const u32 was_banked = cpu.banked;
    const u32 was_ssp = cpu.ssp;
    if ((cpu.sr & 0x2000) == 0) {
        (void)e.bank_stacks(cpu);
    }
    const m68k::ExceptionFrame frame = m68k::exception_frame(
        exception_model(m), cpu.sr, cpu.pc, vector, cpu.insn_pc, cpu.fault_addr);
    const u32 top = m68k::exception_stack(cpu);
    const u32 sp = top - frame.bytes;
    if (e.overflows_supervisor_stack(top, frame.bytes)) {
        LogLine().text("exec: exception ").dec(vector)
            .text(" overflows the supervisor stack").send();
        cpu.banked = was_banked;
        cpu.ssp = was_ssp;
        return false;
    }
    if ((sp & 1) != 0 || b.bytes_at(sp, frame.bytes) == nullptr) {
        LogLine().text("exec: exception ").dec(vector)
            .text(": no room for its frame at ").hex(sp).send();
        cpu.banked = was_banked;
        cpu.ssp = was_ssp;
        return false;
    }
    stack_frame(b, sp, frame);
    if (!b.ok()) {
        cpu.banked = was_banked;
        cpu.ssp = was_ssp;
        return false;
    }
    if ((cpu.sr & 0x2000) == 0) {
        cpu.usp = cpu.a[7];
    }
    cpu.a[7] = sp;
    cpu.sr = static_cast<u16>((cpu.sr | 0x2000) & ~0xC000);
    cpu.pc = handler;
    return true;
}

// A processor exception either goes through the vector table, if the
// vector holds a handler a program put there, or to the running task's
// tc_TrapCode, which finds what exec gives it: supervisor mode, and on
// A7 the vector number, then the frame of the model (6 bytes on a
// 68000, 8 or 12 from the 68020 on). The handler takes the number off and
// returns with RTE. Taken in user mode, the frame lies on the task's
// supervisor stack, which exec gives it the first time, and USP holds
// A7 as it was in user mode; taken in supervisor mode, on A7. A task
// with no handler of its own ends, and so does one whose stack has no
// room for the frame. On a boot-block machine only the program that
// owns the machine takes the table: the tasks it starts keep their
// tc_TrapCode, as before.
bool ExecOps::exception_hook(void* ctx) {
    Exec& e = of(ctx);
    if (e.exception_declined_) {
        e.exception_declined_ = false;
        return false;
    }
    if (e.m_ == nullptr || e.task_ == 0) {
        return false;
    }
    Machine& m = *e.m_;
    CpuState& cpu = m.cpu;
    Bus b(m);
    if (e.machine_owner_ == 0 || e.task_ == e.machine_owner_) {
        const u32 vector_handler = b.r32(vector_table(m) + cpu.trap_number * 4);
        if (!b.ok() || vector_handler != kSystemHandler) {
            return machine_exception(e, m);
        }
    }
    const u32 handler = b.r32(e.task_ + TC_TRAPCODE);
    if (!b.ok() || handler == 0 || handler == e.trap_stub_) {
        return false;
    }
    const u32 was_banked = cpu.banked;
    const u32 was_ssp = cpu.ssp;
    if ((cpu.sr & 0x2000) == 0) {
        (void)e.bank_stacks(cpu);
    }
    const m68k::ExceptionFrame frame = m68k::exception_frame(
        exception_model(m), cpu.sr, cpu.pc, cpu.trap_number, cpu.insn_pc, cpu.fault_addr);
    const u32 top = m68k::exception_stack(cpu);
    const u32 sp = top - 4 - frame.bytes;
    const u32 lower = b.r32(e.task_ + TC_SPLOWER);
    const u32 upper = b.r32(e.task_ + TC_SPUPPER);
    // A handler that faults again would otherwise stack frames below the
    // task's stack until memory ran out.
    const bool overflows = (top >= lower && top <= upper && sp < lower) ||
                           e.overflows_supervisor_stack(top, 4 + frame.bytes);
    if (!b.ok() || overflows || (sp & 1) != 0 ||
        b.bytes_at(sp, 4 + frame.bytes) == nullptr) {
        cpu.banked = was_banked;
        cpu.ssp = was_ssp;
        return false;
    }
    if ((cpu.sr & 0x2000) == 0) {
        cpu.usp = cpu.a[7];
    }
    b.w32(sp, cpu.trap_number);
    stack_frame(b, sp + 4, frame);
    cpu.a[7] = sp;
    cpu.sr = static_cast<u16>((cpu.sr | 0x2000) & ~0xC000);
    cpu.pc = handler;
    return true;
}

// Waits for something to become due, as the running task blocks: with
// several processors the lock is dropped for the halt. False when
// nothing outside can wake a task. may_switch is false where the task
// keeps its processor whatever else is ready.
bool ExecOps::poll_idle(Exec& e, bool may_switch) {
    const SchedBusy busy(e);
    if (e.multi_) {
        // Blocking gives the others up, also what the code of a poll that
        // blocks here had claimed, which has it back as it goes on.
        const Exec::PollNest outer = std::exchange(e.poll_nest_, {});
        e.update_owner();
        if (e.task_host_.poll != nullptr) {
            const PollScope poll(e);
            e.task_host_.poll(e.task_host_.ctx);
        }
        e.run_rescue();
        bool input = true;
        if (e.m_->cpu.exit == ExitReason::None &&
            !(may_switch && e.next_task() != Exec::kNoTask)) {
            input = e.idle_core(may_switch);
            if (!e.receiving_move()) {
                e.run_rescue();  // a request the halt ended for
            }
        }
        e.poll_nest_ = outer;
        if (outer.active) {
            e.update_owner();
        }
        return input;
    }
    if (e.task_host_.idle != nullptr) {
        return e.task_host_.idle(e.task_host_.ctx);
    }
    if (e.idle_.poll != nullptr) {
        return e.idle_.poll(e.idle_.ctx);
    }
    return false;
}

// Signals a task exec knows. An address that is not a scheduled task and
// not the boot task may be freed memory and is only logged.
void ExecOps::signal_task(Exec& e, Bus& b, u32 task_addr, u32 mask) {
    const u32 addr = native::guest_address(*e.m_, task_addr);
    if (addr == 0) {
        return;
    }
    if (!known_task(e, addr)) {
        if (e.unknown_signal_addr_ != addr) {
            e.unknown_signal_addr_ = addr;
            LogLine().text("exec: Signal to unknown task ").hex(addr).send();
        }
        return;
    }
    const u32 old = b.r32(addr + TC_SIGRECVD);
    const u32 recvd = old | mask;
    b.w32(addr + TC_SIGRECVD, recvd);
    if (!b.ok()) {
        return;
    }
    const i32 id = e.sched_.find(addr);
    if (id < 0) {
        return;
    }
    if (e.sched_.slot(static_cast<u32>(id)).state == TaskState::Waiting) {
        const u32 wanted = b.r32(addr + TC_SIGWAIT);
        if (!b.ok()) {
            return;
        }
        const bool ctrl_c = (recvd & SIGBREAKF_CTRL_C) != 0;
        // Ctrl+C also cuts a non-boot task's Delay short.
        const bool wake = e.tasks_[id].sleeping
                              ? ((ctrl_c && id != 0 && !e.tasks_[id].sleep_quiet) ||
                                 (recvd & e.tasks_[id].sleep_signals) != 0)
                              : ((recvd & wanted) != 0 || (id == 0 && ctrl_c));
        if (wake) {
            wake_sleeper(e, b, addr, id);
        }
    }
}

// Makes the waiting task at addr, in slot id, ready to run.
void ExecOps::wake_sleeper(Exec& e, Bus& b, u32 addr, i32 id) {
    const bool linked = e.unlink_task(addr);
    b.w8(addr + TC_STATE, TS_READY);
    e.sched_.wake(id);
    if (linked) {
        enqueue(b, e.base_ + TaskReady, addr);
    } else {
        e.rebuild_task_lists();
    }
    if (e.sched_.should_switch_now()) {
        e.pending_switch() = true;
    }
    e.kick_cores();
}

void ExecOps::forbid(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    b.w8(e.base_ + TDNestCnt, b.r8(e.base_ + TDNestCnt) + 1);
    (void)e.pass_forbid_gates(Exec::GateAt::Call);
    e.update_owner();
}

void ExecOps::permit(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    nest(e, m, TDNestCnt, 0xFF);
    if (e.nest_count(TDNestCnt) < 0) {
        e.restart_forbid_clock(e.sched_.current());
    }
    if (!e.forbidden() && e.sched_.should_switch_now()) {
        e.pending_switch() = true;
    }
    e.kick_cores();
}

void ExecOps::enable(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    nest(e, m, IDNestCnt, 0xFF);
    if (e.softint_pending_ && e.at_open_native()) {
        e.run_softints();
    }
    if (!e.forbidden() && e.sched_.should_switch_now()) {
        e.pending_switch() = true;
    }
    e.kick_cores();
}

void ExecOps::add_task_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    const u32 task_raw = m.cpu.a[1];
    const u32 task = native::guest_address(m, task_raw);
    const u32 spawned = e.spawn_body(task, m.cpu.a[2], m.cpu.a[3], false);
    native::set_result(m, spawned != 0 ? task_raw : 0);
}

bool ExecOps::restore_task_from_wait(Exec& e, Bus& b, i32 cur, u32 cur_addr) {
    if (!e.sched_.valid(cur)) {
        b.stop();
        return false;
    }
    e.restart_forbid_clock(cur);
    if (e.sched_.slot(static_cast<u32>(cur)).suspended) {
        e.hold_while_suspended(false);
    }
    const TaskState st = e.sched_.slot(static_cast<u32>(cur)).state;
    if (st == TaskState::Running) {
        if (cur_addr != 0) {
            b.w32(cur_addr + TC_SIGWAIT, 0);
        }
        e.update_owner();
        return true;
    }
    if (st != TaskState::Waiting && st != TaskState::Ready) {
        b.stop();
        return false;
    }
    const bool linked = cur_addr == 0 || e.unlink_task(cur_addr);
    if (cur_addr != 0) {
        b.w8(cur_addr + TC_STATE, TS_RUN);
        b.w32(cur_addr + TC_SIGWAIT, 0);
    }
    if (st == TaskState::Waiting) {
        e.sched_.wake(cur);
    }
    if (!e.sched_.switch_to(cur)) {
        b.stop();
        return false;
    }
    if (!linked) {
        e.rebuild_task_lists();
    }
    e.kick_cores();
    e.update_owner();
    return true;
}

// Wakes the boot task, as every task waits: it takes over, to give its
// command up.
void ExecOps::wake_boot_task(Exec& e, Bus& b) {
    e.abort_to_boot_task_ = true;
    if (e.sched_.slot(0).state == TaskState::Waiting) {
        const u32 boot_addr = e.tasks_[0].task_addr;
        if (boot_addr != 0) {
            e.unlink_task(boot_addr);
            b.w8(boot_addr + TC_STATE, TS_READY);
        }
        e.sched_.wake(0);
        if (boot_addr != 0) {
            enqueue(b, e.base_ + TaskReady, boot_addr);
        }
        e.kick_cores();
    }
}

void ExecOps::switch_away_after_block(Exec& e, Bus& b, i32 cur, u32 cur_addr, bool is_remove) {
    Machine& m = b.machine();
    for (;;) {
        i32 next = e.next_task();
        while (next == Exec::kNoTask) {
            // With several processors a removed task with none to follow
            // it is left at once.
            if (is_remove && e.multi_) {
                e.leave_removed(cur);
                return;
            }
            e.expire_timers();
            if (!is_remove && m.cpu.exit != ExitReason::None) {
                restore_task_from_wait(e, b, cur, cur_addr);
                b.stop();
                return;
            }
            if (is_remove && m.cpu.exit != ExitReason::None) {
                m.cpu.exit = ExitReason::None;
            }
            next = e.next_task();
            if (next != Exec::kNoTask) {
                break;
            }
            const bool can_wake = poll_idle(e);
            // A task removed while it waited is left for good.
            is_remove = is_remove || removed_elsewhere(e, cur);
            if (!is_remove && m.cpu.exit != ExitReason::None) {
                restore_task_from_wait(e, b, cur, cur_addr);
                b.stop();
                return;
            }
            if (is_remove && m.cpu.exit != ExitReason::None) {
                m.cpu.exit = ExitReason::None;
            }
            e.expire_timers();
            if (!is_remove && m.cpu.exit != ExitReason::None) {
                restore_task_from_wait(e, b, cur, cur_addr);
                b.stop();
                return;
            }
            if (is_remove && m.cpu.exit != ExitReason::None) {
                m.cpu.exit = ExitReason::None;
            }
            if (!is_remove && cur == 0 && (signals(e, b) & SIGBREAKF_CTRL_C) != 0 &&
                e.sched_.slot(0).state == TaskState::Waiting && !e.tasks_[0].sleeping) {
                if (cur_addr != 0) {
                    e.unlink_task(cur_addr);
                    b.w8(cur_addr + TC_STATE, TS_READY);
                }
                e.sched_.wake(0);
                if (cur_addr != 0) {
                    enqueue(b, e.base_ + TaskReady, cur_addr);
                }
            }
            next = e.next_task();
            const bool timer_pending = e.task_host_.now_us != nullptr && e.has_pending_timers();
            if (next == Exec::kNoTask && !can_wake && !timer_pending && !e.others_may_run()) {
                if (!is_remove && cur == 0 && e.sched_.active_count() == 1) {
                    if (restore_task_from_wait(e, b, 0, cur_addr)) {
                        LogLine().text("exec: Wait with no signals pending").send();
                        end_run(m, ExitReason::Unimplemented);
                    }
                    b.stop();
                    return;
                }
                note_every_task_waits(e);
                if (cur == 0) {
                    if (restore_task_from_wait(e, b, 0, cur_addr)) {
                        end_run(m, ExitReason::Unimplemented);
                    }
                    b.stop();
                    return;
                }
                wake_boot_task(e, b);
                if (e.boot_elsewhere()) {
                    e.evict(static_cast<u32>(e.core_elsewhere(0)));
                    continue;
                }
                next = 0;
                break;
            }
        }
        if (e.task_host_.switch_to == nullptr) {
            if (is_remove) {
                end_run(m, ExitReason::Returned);
            } else if (restore_task_from_wait(e, b, cur, cur_addr)) {
                end_run(m, ExitReason::Unimplemented);
            }
            b.stop();
            return;
        }
        if (!is_remove && next == cur) {
            if (!restore_task_from_wait(e, b, cur, cur_addr)) {
                b.stop();
            }
            return;
        }
        if (e.switch_to_task(next)) {
            return;
        }
        if (!is_remove) {
            restore_task_from_wait(e, b, cur, cur_addr);
            end_run(m, ExitReason::Unimplemented);
            b.stop();
            return;
        }
    }
}

// Notes the MemLists on a removed task's tc_MemEntry, which RemTask
// frees; they may hold the task and its stack, so the memory goes only
// when the slot is released. A task Hombre made starts with that list
// zeroed rather than empty, and one whose tail pred is 0 has none. A
// list that comes back to a node it passed, or holds more than
// kMaxTaskMemEntries entries in all, is taken only that far.
void ExecOps::take_task_mem_entries(Exec& e, Bus& b, u32 slot, u32 task) {
    const u32 list = task + kTaskMemEntry;
    u32 node = b.r32(list + LH_HEAD);
    if (!b.ok() || node == 0 || b.r32(list + LH_TAILPRED) == 0) {
        return;
    }
    std::vector<Exec::TaskContext::Owned>& owned = e.tasks_[slot].owned;
    std::vector<u32> seen;
    u32 entries = 0;
    for (u32 n = 0; node != list + LH_TAIL && n < kMaxMemLists; ++n) {
        if (node == 0 || std::find(seen.begin(), seen.end(), node) != seen.end()) {
            LogLine().text("exec: tc_MemEntry of task ").hex(task).text(" loops").send();
            return;
        }
        seen.push_back(node);
        const u32 next = b.r32(node + LN_SUCC);
        const u32 count = b.r16(node + ML_NUMENTRIES);
        if (!b.ok()) {
            return;
        }
        if (entries + count > kMaxTaskMemEntries) {
            LogLine().text("exec: tc_MemEntry of task ").hex(task).text(" too long").send();
            return;
        }
        entries += count;
        for (u32 i = 0; i < count; ++i) {
            const u32 at = node + ML_ME + i * ME_SIZE;
            owned.push_back({b.r32(at), b.r32(at + ME_LENGTH)});
        }
        owned.push_back({node, ML_ME + count * ME_SIZE});
        node = next;
    }
}

void ExecOps::rem_task_id(Exec& e, Bus& b, i32 target_id) {
    Machine& m = b.machine();
    const i32 cur = e.sched_.current();
    if (!e.sched_.valid(target_id)) {
        return;
    }
    if (target_id == 0) {
        LogLine().text("exec: refusing to RemTask the boot task").send();
        return;
    }
    const Scheduler::Slot slot = e.sched_.slot(static_cast<u32>(target_id));
    const u32 target_addr = slot.task_addr;
    if (removed_elsewhere(e, target_id)) {
        // All that is left for a task another processor removed is for
        // its own processor to leave it.
        if (target_id == cur) {
            switch_away_after_block(e, b, cur, target_addr, true);
        }
        return;
    }
    // A task another processor runs or stands on executes nothing more
    // from here on.
    const i32 other = target_id == cur ? -1 : e.core_elsewhere(target_id);
    if (other >= 0) {
        m.jit->pause_world();
    }
    // The reply ports of its bids go with the task.
    e.remove_sem_waiter(static_cast<u32>(target_id), true);
    // Another task's locks go before the ends of its libraries, which
    // may need them; a task's own, nested in them, once those are done.
    if (target_id != cur) {
        e.remove_sem_waiter(static_cast<u32>(target_id));
        e.release_holds(native::guest_address(m, target_addr), 0);
    }
    if (target_addr != 0) {
        e.drop_timer_requests_of(target_addr);
    }
    e.hide_task(static_cast<u32>(target_id));
    bool relink = false;
    if ((slot.state == TaskState::Ready || slot.state == TaskState::Waiting) &&
        target_addr != 0) {
        relink = !e.unlink_task(target_addr);
    }
    e.remove_sem_waiter(static_cast<u32>(target_id));
    if (target_addr != 0) {
        b.w8(target_addr + TC_STATE, TS_REMOVED);
    }
    e.sched_.remove(target_id);
    e.tasks_[target_id].removed_by_other = target_id != cur;
    if (relink) {
        e.rebuild_task_lists();
    }
    if (target_addr != 0) {
        take_task_mem_entries(e, b, static_cast<u32>(target_id), target_addr);
    }
    if (other >= 0) {
        e.evict(static_cast<u32>(other));
    }
    e.kick_cores();
    e.task_ended(target_addr, target_id == cur);
    if (target_id != cur) {
        e.reap_removed();
        return;
    }
    e.release_holds(native::guest_address(m, target_addr), 0);
    if (e.task_host_.switch_to == nullptr) {
        end_run(m, ExitReason::Returned);
        b.stop();
        return;
    }
    switch_away_after_block(e, b, cur, target_addr, true);
}

void ExecOps::rem_task_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 arg = m.cpu.a[1];
    const i32 target = arg == 0 ? e.sched_.current()
                                : e.sched_.find(native::guest_address(m, arg));
    rem_task_id(e, b, target);
}

// The trap handler exec gives a task: a program's handler passes it the
// exceptions it does not want. The run ends as the exception would have
// ended it. The frame after the vector number is 6 bytes on a 68000;
// from the 68020 on the word at sp + 10 says how much the format takes.
void ExecOps::default_trap(void* ctx, Machine& m) {
    Bus b(m);
    const u32 sp = m.cpu.a[7];
    const u32 vector = b.r32(sp);
    const u16 sr = b.r16(sp + 4);
    const u32 pc = b.r32(sp + 6);
    u32 frame = 6;
    const CpuModel model = exception_model(m);
    if (m68k::from_68020(model)) {
        const u32 bytes =
            m68k::frame_bytes_for_format(static_cast<u16>(b.r16(sp + 10)), model);
        frame = bytes != 0 ? bytes : 8;
    }
    if (!b.ok()) {
        return;
    }
    m.cpu.a[7] = sp + 4 + frame;
    m.cpu.sr = sr;
    m68k::leave_supervisor_stack(m.cpu);
    m.cpu.pc = pc;
    m.cpu.trap_number = vector;
    of(ctx).exception_declined_ = true;
    end_run(m, exit_of_vector(vector));
}

void ExecOps::task_exit_stub(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    rem_task_id(e, b, e.sched_.current());
}

void ExecOps::set_task_pri_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 addr = native::guest_address(m, m.cpu.a[1]);
    if (addr == 0) {
        native::set_result(m, 0);
        return;
    }
    const i8 new_pri = static_cast<i8>(m.cpu.d[0] & 0xFF);
    const i8 old_pri = static_cast<i8>(b.r8(addr + LN_PRI));
    if (!b.ok()) {
        return;
    }
    b.w8(addr + LN_PRI, static_cast<u8>(new_pri));
    const i32 id = e.sched_.find(addr);
    if (id >= 0) {
        const TaskState st = e.sched_.slot(static_cast<u32>(id)).state;
        if (st == TaskState::Ready || e.shown(static_cast<u32>(id))) {
            e.unlink_task(addr);
            e.sched_.set_priority(id, new_pri);
            enqueue(b, e.base_ + TaskReady, addr);
        } else if (st == TaskState::Waiting) {
            e.unlink_task(addr);
            e.sched_.set_priority(id, new_pri);
            enqueue(b, e.base_ + TaskWait, addr);
        } else {
            e.sched_.set_priority(id, new_pri);
        }
        if (e.sched_.should_switch_now()) {
            e.pending_switch() = true;
        }
        e.kick_cores();
    }
    if (b.ok()) {
        native::set_result(m, static_cast<u32>(static_cast<i32>(old_pri)));
    }
}

// The task named name among those processors run, which are on no list
// while nothing keeps their processors out. 0 for none.
u32 ExecOps::find_running(Exec& e, Bus& b, u32 name) {
    // The one in the lowest slot, where several have the name.
    i32 found = -1;
    for (u32 core = 0; core < e.sched_.core_count() && b.ok(); ++core) {
        const i32 id = e.sched_.running_on(core);
        if (id < 0 || (found >= 0 && id > found) || e.tasks_[id].task_addr == 0) {
            continue;
        }
        const u32 task_name = b.r32(e.tasks_[id].task_addr + LN_NAME);
        if (task_name != 0 && b.equals(task_name, name)) {
            found = id;
        }
    }
    return found >= 0 && b.ok() ? e.tasks_[found].task_addr : 0;
}

void ExecOps::find_task(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 name = m.cpu.a[1];
    if (name == 0) {
        native::set_result(m, e.task_);
        return;
    }
    b.r8(name);
    if (!b.ok()) {
        return;
    }
    u32 found = 0;
    if (e.task_ != 0) {
        const u32 task_name = b.r32(e.task_ + LN_NAME);
        if (task_name != 0 && b.equals(task_name, name)) {
            found = e.task_;
        }
    }
    if (found == 0 && b.ok()) {
        found = find_node(b, e.base_ + TaskReady, [&](u32 n) { return b.equals(n, name); });
    }
    if (found == 0 && b.ok()) {
        found = find_node(b, e.base_ + TaskWait, [&](u32 n) { return b.equals(n, name); });
    }
    if (found == 0 && b.ok() && e.multi_) {
        found = find_running(e, b, name);
    }
    if (b.ok()) {
        native::set_result(m, found);
    }
}

void ExecOps::set_signal(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 old = signals(e, b);
    const u32 mask = m.cpu.d[1];
    store_signals(e, b, (old & ~mask) | (m.cpu.d[0] & mask));
    native::set_result(m, old);
}

void ExecOps::signal_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    signal_task(e, b, m.cpu.a[1], m.cpu.d[0]);
}

u32 ExecOps::alloc_signal(Exec& e, Bus& b, u32 signal_num) {
    const u32 alloc = sig_alloc(e, b);
    if (!b.ok()) {
        return 0xFFFFFFFF;
    }
    u32 chosen = 0xFFFFFFFF;
    if (signal_num == 0xFFFFFFFF || signal_num == 0xFF) {
        for (u32 bit = 16; bit < 32; ++bit) {
            if ((alloc & (1u << bit)) == 0) {
                chosen = bit;
                break;
            }
        }
    } else if (signal_num < 32 && (alloc & (1u << signal_num)) == 0) {
        chosen = signal_num;
    }
    if (chosen >= 32) {
        return 0xFFFFFFFF;
    }
    const u32 mask = 1u << chosen;
    store_sig_alloc(e, b, alloc | mask);
    store_signals(e, b, signals(e, b) & ~mask);
    return b.ok() ? chosen : 0xFFFFFFFF;
}

// A signal's number is a byte to both calls: compilers that know them so
// leave whatever was in the rest of D0.
void ExecOps::alloc_signal_lvo(void* ctx, Machine& m) {
    Bus b(m);
    native::set_result(m, alloc_signal(of(ctx), b, sign_extend_byte(m.cpu.d[0])));
}

void ExecOps::alloc_trap(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).alloc_trap_body(m.cpu.d[0]));
}

void ExecOps::free_signal_lvo(void* ctx, Machine& m) {
    Bus b(m);
    free_signal(of(ctx), b, sign_extend_byte(m.cpu.d[0]));
}

// Waits for any bit in wanted. While none is pending, polls idle or
// switches to the next ready task; ends the run with Break on an unwanted
// Ctrl+C for the boot task, or Unimplemented when nothing can wake.
u32 ExecOps::wait_signals(Exec& e, Bus& b, u32 wanted) {
    Machine& m = b.machine();
    for (;;) {
        if (e.abandon_if_removed(b)) {
            return 0;
        }
        e.expire_timers();
        if (m.cpu.exit != ExitReason::None) {
            b.stop();
            return 0;
        }
        const u32 pending = signals(e, b);
        const u32 got = pending & wanted;
        if (!b.ok()) {
            return 0;
        }
        if (got != 0) {
            store_signals(e, b, pending & ~got);
            return got;
        }
        const i32 cur = e.sched_.current();
        const u32 cur_addr = e.task_;
        const u32 raisable = e.port_signals_ | SIGBREAKF_CTRL_C;
        const bool timer_can_wake = e.task_host_.now_us != nullptr && e.has_pending_timers();
        if (cur == 0 && e.sched_.active_count() == 1 && (wanted & raisable) == 0 &&
            !(wanted != 0 && timer_can_wake)) {
            LogLine().text("exec: Wait with no signals pending").send();
            end_run(m, ExitReason::Unimplemented);
            b.stop();
            return 0;
        }
        if (cur == 0 && e.sched_.active_count() == 1 && e.task_host_.switch_to == nullptr) {
            const bool can_wake = poll_idle(e);
            if (m.cpu.exit != ExitReason::None) {
                b.stop();
                return 0;
            }
            e.expire_timers();
            if (m.cpu.exit != ExitReason::None) {
                b.stop();
                return 0;
            }
            if ((wanted & SIGBREAKF_CTRL_C) == 0) {
                const u32 after = signals(e, b);
                if (!b.ok()) {
                    return 0;
                }
                if ((after & SIGBREAKF_CTRL_C) != 0) {
                    store_signals(e, b, after & ~SIGBREAKF_CTRL_C);
                    LogLine().text("exec: Wait interrupted by Ctrl+C").send();
                    end_run(m, ExitReason::Break);
                    b.stop();
                    return 0;
                }
            }
            const bool still_timer = e.task_host_.now_us != nullptr && e.has_pending_timers();
            if (!can_wake && !still_timer && (signals(e, b) & wanted) == 0) {
                if (m.cpu.exit == ExitReason::None) {
                    LogLine().text("exec: Wait with no signals pending").send();
                    end_run(m, ExitReason::Unimplemented);
                }
                b.stop();
                return 0;
            }
            continue;
        }

        if (cur_addr != 0) {
            b.w32(cur_addr + TC_SIGWAIT, wanted);
            b.w8(cur_addr + TC_STATE, TS_WAIT);
            enqueue(b, e.base_ + TaskWait, cur_addr);
            if (!b.ok()) {
                return 0;
            }
        }
        e.sched_.wait(cur);
        give_up_kept_holds(e, b);
        e.kick_cores();

        i32 next = e.next_task();
        while (next == Exec::kNoTask) {
            e.expire_timers();
            if (m.cpu.exit != ExitReason::None) {
                restore_task_from_wait(e, b, cur, cur_addr);
                b.stop();
                return 0;
            }
            next = e.next_task();
            if (next != Exec::kNoTask) {
                break;
            }
            const bool can_wake = poll_idle(e);
            if (e.abandon_if_removed(b)) {
                return 0;
            }
            if (m.cpu.exit != ExitReason::None) {
                restore_task_from_wait(e, b, cur, cur_addr);
                b.stop();
                return 0;
            }
            e.expire_timers();
            if (m.cpu.exit != ExitReason::None) {
                restore_task_from_wait(e, b, cur, cur_addr);
                b.stop();
                return 0;
            }
            if (cur == 0 && (wanted & SIGBREAKF_CTRL_C) == 0) {
                const u32 after = signals(e, b);
                if ((after & SIGBREAKF_CTRL_C) != 0) {
                    store_signals(e, b, after & ~SIGBREAKF_CTRL_C);
                    restore_task_from_wait(e, b, 0, cur_addr);
                    LogLine().text("exec: Wait interrupted by Ctrl+C").send();
                    end_run(m, ExitReason::Break);
                    b.stop();
                    return 0;
                }
            }
            next = e.next_task();
            const bool still_timer = e.task_host_.now_us != nullptr && e.has_pending_timers();
            if (next == Exec::kNoTask && !can_wake && !still_timer && !e.others_may_run()) {
                if (cur == 0 && e.sched_.active_count() == 1) {
                    if (restore_task_from_wait(e, b, 0, cur_addr)) {
                        LogLine().text("exec: Wait with no signals pending").send();
                        end_run(m, ExitReason::Unimplemented);
                    }
                    b.stop();
                    return 0;
                }
                note_every_task_waits(e);
                if (cur == 0) {
                    if (restore_task_from_wait(e, b, 0, cur_addr)) {
                        end_run(m, ExitReason::Unimplemented);
                    }
                    b.stop();
                    return 0;
                }
                wake_boot_task(e, b);
                if (e.boot_elsewhere()) {
                    e.evict(static_cast<u32>(e.core_elsewhere(0)));
                    continue;
                }
                next = 0;
                break;
            }
        }

        if (next == cur) {
            if (!restore_task_from_wait(e, b, cur, cur_addr)) {
                return 0;
            }
            // The boot task woken where it halted, as every task waited.
            if (e.multi_ && e.abort_to_boot_task_ && cur == 0) {
                end_run(m, ExitReason::Unimplemented);
                b.stop();
                return 0;
            }
            continue;
        }
        if (e.task_host_.switch_to == nullptr || !e.switch_to_task(next)) {
            if (restore_task_from_wait(e, b, cur, cur_addr)) {
                LogLine().text("exec: Wait with no signals pending").send();
                end_run(m, ExitReason::Unimplemented);
            }
            b.stop();
            return 0;
        }
        if (e.sched_.current() != cur) {
            return 0;
        }
        if (cur_addr != 0) {
            b.w32(cur_addr + TC_SIGWAIT, 0);
        }
        if (e.abort_to_boot_task_ && cur == 0) {
            end_run(m, ExitReason::Unimplemented);
            b.stop();
            return 0;
        }
        if (cur == 0 && (wanted & SIGBREAKF_CTRL_C) == 0) {
            const u32 after = signals(e, b);
            if (b.ok() && (after & SIGBREAKF_CTRL_C) != 0) {
                store_signals(e, b, after & ~SIGBREAKF_CTRL_C);
                LogLine().text("exec: Wait interrupted by Ctrl+C").send();
                end_run(m, ExitReason::Break);
                b.stop();
                return 0;
            }
        }
    }
}

void ExecOps::wait(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 got = wait_signals(e, b, m.cpu.d[0]);
    if (b.ok()) {
        native::set_result(m, got);
    }
}

// body of: AddTask add_task_lvo spawn
u32 Exec::spawn_body(u32 task, u32 init_pc, u32 final_pc, bool detached) {
    if (m_ == nullptr) {
        return 0;
    }
    Bus b(*m_);
    if (task == 0) {
        fault_null(b);
        return 0;
    }
    if (sched_.find(task) >= 0) {
        LogLine().text("exec: AddTask of already scheduled task at ").hex(task).send();
        return 0;
    }
    const i8 pri = static_cast<i8>(b.r8(task + LN_PRI));
    const u32 sp_reg = b.r32(task + TC_SPREG);
    const u32 existing_alloc = b.r32(task + TC_SIGALLOC);
    if (!b.ok()) {
        return 0;
    }
    if (!reserve_slot()) {
        LogLine().text("exec: no memory for another task (").dec(sched_.active_count())
            .text(" live)").send();
        return 0;
    }
    const u32 child_sp = sp_reg - 4;
    b.w32(child_sp, final_pc != 0 ? final_pc : task_exit_stub_);
    if (!b.ok()) {
        return 0;
    }
    const i32 id = sched_.add(task, pri);
    if (id < 0) {
        return 0;
    }
    if (task_host_.create != nullptr &&
        !task_host_.create(task_host_.ctx, static_cast<u32>(id))) {
        sched_.remove(id);
        sched_.release(id);
        char name[kMaxName];
        read_task_name(*m_, task, name);
        LogLine().text("exec: no stack for ").text(name).send();
        return 0;
    }
    if (b.r8(task + LN_TYPE) == 0) {
        b.w8(task + LN_TYPE, NT_TASK);
    }
    b.w8(task + TC_STATE, TS_READY);
    b.w8(task + TC_IDNESTCNT, 0xFF);
    b.w8(task + TC_TDNESTCNT, 0xFF);
    if (existing_alloc == 0) {
        b.w32(task + TC_SIGALLOC, 0x0000FFFF);
    }
    if (b.r32(task + TC_TRAPCODE) == 0) {
        b.w32(task + TC_TRAPCODE, trap_stub_);
    }
    b.w32(task + TC_SIGWAIT, 0);
    b.w32(task + TC_SIGRECVD, 0);
    b.w32(task + TC_SPREG, child_sp);
    enqueue(b, base_ + TaskReady, task);
    if (!b.ok()) {
        sched_.remove(id);
        reap_removed();
        return 0;
    }
    end_sleep(static_cast<u32>(id));
    TaskContext& tc = tasks_[id];
    tc = TaskContext{};
    tc.cpu.pc = init_pc;
    tc.cpu.a[7] = child_sp;
    tc.run_state = m68k::Jit::RunState{~0ull, 0};
    tc.call_depth = 0;
    tc.sched_busy = 0;
    tc.switch_hold = 0;
    tc.internal_calls = 0;
    tc.task_addr = task;
    tc.parent = task_;
    tc.budget = ~0ull;
    tc.td_nest = 0xFF;
    tc.id_nest = 0xFF;
    tc.detached = detached;
    // A task a program starts is part of it, unless a library being loaded
    // starts it for itself.
    const i32 creator = sched_.current();
    if (creator >= 0 && creator != id && load_depth_ == 0) {
        tc.program = tasks_[creator].program;
    }
    // A detached task starts with the caller's D0 and A0, which carry a
    // command's argument line.
    if (detached) {
        tc.cpu.d[0] = m_->cpu.d[0];
        tc.cpu.a[0] = m_->cpu.a[0];
    }
    if (sched_.should_switch_now()) {
        pending_switch() = true;
    }
    kick_cores();
    return task;
}

u32 Exec::spawn_native(u32 task, void (*body)(void* arg), void* arg, i8 pri, bool detached) {
    if (m_ == nullptr || body == nullptr || leave_if_removed()) {
        return 0;
    }
    Bus b(*m_);
    if (task == 0) {
        fault_null(b);
        return 0;
    }
    if (sched_.find(task) >= 0) {
        LogLine().text("exec: AddTask of already scheduled task at ").hex(task).send();
        return 0;
    }
    const u32 sp_reg = b.r32(task + TC_SPREG);
    const u32 existing_alloc = b.r32(task + TC_SIGALLOC);
    if (!b.ok()) {
        return 0;
    }
    if (!reserve_slot()) {
        LogLine().text("exec: no memory for another task (").dec(sched_.active_count())
            .text(" live)").send();
        return 0;
    }
    const u32 child_sp = sp_reg - 4;
    b.w32(child_sp, task_exit_stub_);
    if (!b.ok()) {
        return 0;
    }
    const i32 id = sched_.add(task, pri);
    if (id < 0) {
        return 0;
    }
    if (task_host_.create != nullptr &&
        !task_host_.create(task_host_.ctx, static_cast<u32>(id))) {
        sched_.remove(id);
        sched_.release(id);
        char name[kMaxName];
        read_task_name(*m_, task, name);
        LogLine().text("exec: no stack for ").text(name).send();
        return 0;
    }
    if (b.r8(task + LN_TYPE) == 0) {
        b.w8(task + LN_TYPE, NT_TASK);
    }
    b.w8(task + LN_PRI, static_cast<u8>(pri));
    b.w8(task + TC_STATE, TS_READY);
    b.w8(task + TC_IDNESTCNT, 0xFF);
    b.w8(task + TC_TDNESTCNT, 0xFF);
    if (existing_alloc == 0) {
        b.w32(task + TC_SIGALLOC, 0x0000FFFF);
    }
    if (b.r32(task + TC_TRAPCODE) == 0) {
        b.w32(task + TC_TRAPCODE, trap_stub_);
    }
    b.w32(task + TC_SIGWAIT, 0);
    b.w32(task + TC_SIGRECVD, 0);
    b.w32(task + TC_SPREG, child_sp);
    enqueue(b, base_ + TaskReady, task);
    if (!b.ok()) {
        sched_.remove(id);
        reap_removed();
        return 0;
    }
    end_sleep(static_cast<u32>(id));
    TaskContext& tc = tasks_[id];
    tc = TaskContext{};
    tc.cpu.a[7] = child_sp;
    tc.run_state = m68k::Jit::RunState{~0ull, 0};
    tc.task_addr = task;
    tc.parent = task_;
    tc.budget = ~0ull;
    tc.detached = detached;
    tc.native_body = body;
    tc.native_arg = arg;
    tc.native_task = true;
    if (sched_.should_switch_now()) {
        pending_switch() = true;
    }
    kick_cores();
    return task;
}

bool Exec::reserve_slot() {
    const i32 id = sched_.next_free();
    if (id < 0) {
        return false;
    }
    const u32 slot = static_cast<u32>(id);
    // The scheduler last: its slots are gone over and each one's record
    // read, so it has no slot before the record is there.
    return tasks_.reserve(slot) &&
           (task_host_.reserve == nullptr || task_host_.reserve(task_host_.ctx, slot)) &&
           sched_.reserve(slot);
}

void Exec::set_task_end_hook(void (*hook)(void* ctx, u32 task, bool self), void* ctx) {
    TaskEndHook* free_slot = nullptr;
    for (TaskEndHook& h : task_end_hooks_) {
        if (h.hook != nullptr && h.ctx == ctx) {
            h = hook != nullptr ? TaskEndHook{hook, ctx} : TaskEndHook{};
            return;
        }
        if (h.hook == nullptr && free_slot == nullptr) {
            free_slot = &h;
        }
    }
    if (hook == nullptr) {
        return;
    }
    if (free_slot == nullptr) {
        LogLine().text("exec: task end hooks full").send();
        return;
    }
    *free_slot = TaskEndHook{hook, ctx};
}

void Exec::task_ended(u32 task, bool self) {
    const NoWait ending(*this);
    if (release_wake_task_ == native::guest_address(*m_, task)) {
        release_wake_task_ = 0;
    }
    for (const TaskEndHook& h : task_end_hooks_) {
        if (h.hook != nullptr) {
            h.hook(h.ctx, task, self);
        }
    }
}

bool Exec::add_timer_hook(const TimerHook& hook) {
    for (TimerHook& h : timer_hooks_) {
        if (h.expire == nullptr || h.ctx == hook.ctx) {
            h = hook;
            return true;
        }
    }
    return false;
}

bool Exec::add_timer_drop_hook(void (*hook)(void* ctx, u32 task), void* ctx) {
    for (DropHook& h : timer_drop_hooks_) {
        if (h.fn == nullptr || (h.fn == hook && h.ctx == ctx)) {
            h = DropHook{hook, ctx};
            return true;
        }
    }
    return false;
}

void Exec::drop_timer_requests_of(u32 task) {
    const NoWait ending(*this);
    for (const DropHook& h : timer_drop_hooks_) {
        if (h.fn != nullptr) {
            h.fn(h.ctx, task);
        }
    }
}

void Exec::set_this_task(u32 task_addr) {
    // With several processors the boot task may be another's: then only its
    // record changes, and what this processor's task is loaded with stays.
    if (multi_ && sched_.current() != 0) {
        const bool listed = shown(0);
        hide_task(0);
        tasks_[0].task_addr = task_addr;
        sched_.set_task_addr(0, task_addr);
        if (listed) {
            show_task(0);
        }
        return;
    }
    task_ = task_addr;
    if (m_ != nullptr) {
        m_->mem.write32(base_ + ThisTask, task_addr);
        tasks_[0].task_addr = task_addr;
        sched_.set_task_addr(0, task_addr);
        if (task_addr != 0) {
            Bus b(*m_);
            b.w8(task_addr + TC_STATE, TS_RUN);
            b.w8(task_addr + TC_TDNESTCNT, b.r8(base_ + TDNestCnt));
            b.w8(task_addr + TC_IDNESTCNT, b.r8(base_ + IDNestCnt));
        }
    }
}

void Exec::set_machine_owner(u32 task_addr) {
    machine_owner_ = task_addr;
}

bool Exec::task_info(u32 slot, TaskInfo& out) const {
    const Scheduler::Slot& s = sched_.slot(slot);
    const TaskContext* const tc = tasks_.get(slot);
    if (m_ == nullptr || tc == nullptr ||
        (s.state != TaskState::Ready && s.state != TaskState::Running &&
         s.state != TaskState::Waiting)) {
        return false;
    }
    out = TaskInfo{};
    out.task_addr = s.task_addr;
    out.state = s.state;
    out.priority = s.priority;
    out.suspended = s.suspended;
    // A task that waits where its processor halts is no longer run by it.
    out.core = s.state == TaskState::Running ? s.core : -1;
    out.last_core = s.last_core;

    // The monitor reads from the interrupt: a fault must not reach the CPU
    // of the code it interrupted, so it lands in a copy.
    m68k::Machine probe = *m_;
    u32 td = 0xFF;
    u32 id = 0xFF;
    if (s.state == TaskState::Running && (!multi_ || static_cast<i32>(slot) == sched_.current())) {
        probe.mem.read8(base_ + TDNestCnt, td);
        probe.mem.read8(base_ + IDNestCnt, id);
    } else {
        td = tc->td_nest;
        id = tc->id_nest;
    }
    out.forbid = td != 0xFF;
    out.disable = id != 0xFF;

    native::Bus b(probe);
    const u32 name = s.task_addr != 0 ? b.r32(s.task_addr + LN_NAME) : 0;
    if (name != 0 && !b.string(name, out.name, sizeof out.name - 1) && !b.ok()) {
        out.name[0] = '\0';
    }
    return true;
}

bool Exec::task_context(u32 slot, m68k::CpuState& cpu, const char*& native) const {
    TaskInfo info;
    if (!task_info(slot, info)) {
        return false;
    }
    // Only the task of this processor is in the machine.
    const bool running = info.state == TaskState::Running &&
                         (!multi_ || static_cast<i32>(slot) == sched_.current());
    cpu = running ? m_->cpu : tasks_[slot].cpu;
    native = running ? m_->jit->current_native() : tasks_[slot].run_state.native;
    return true;
}

void Exec::detach_tasks_of(u32 parent) {
    if (parent == 0 || leave_if_removed()) {
        return;
    }
    const i32 root = m_ != nullptr ? slot_of(native::guest_address(*m_, parent)) : -1;
    if (root >= 0 && tasks_[root].program_root) {
        if (Program* p = find_program(tasks_[root].program)) {
            p->detached = true;
        }
    }
    for (u32 i = 1; i < sched_.size(); ++i) {
        const Scheduler::Slot s = sched_.slot(i);
        if (s.state != TaskState::Free && s.state != TaskState::Removed &&
            tasks_[i].parent == parent) {
            tasks_[i].detached = true;
        }
    }
}

void Exec::end_tasks_of(u32 parent) {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    // Marks the tasks that the task at addr started.
    auto mark_children = [&](u32 addr) {
        for (u32 i = 1; i < sched_.size(); ++i) {
            if (tasks_[i].parent == addr) {
                tasks_[i].parent_ended = true;
            }
        }
    };
    mark_children(parent);
    // Pass after pass, for the children of the ones a pass ended.
    for (bool found = true; found;) {
        found = false;
        for (u32 i = 1; i < sched_.size(); ++i) {
            const Scheduler::Slot s = sched_.slot(i);
            if (s.state == TaskState::Free || s.state == TaskState::Removed ||
                tasks_[i].detached ||
                (!tasks_[i].parent_ended && tasks_[i].parent != parent)) {
                continue;
            }
            // A child another processor runs executes nothing more from
            // here on.
            const i32 other = core_elsewhere(static_cast<i32>(i));
            if (other >= 0) {
                m_->jit->pause_world();
            }
            end_sleep(i);
            tasks_[i].sleep_deadline_us = 0;
            char name[kMaxName];
            read_task_name(*m_, s.task_addr, name);
            LogLine().text("exec: ended task ").text(name).send();
            hide_task(i);
            bool relink = false;
            if (s.task_addr != 0) {
                Bus b(*m_);
                if (s.state == TaskState::Ready || s.state == TaskState::Waiting) {
                    relink = !unlink_task(s.task_addr);
                }
                b.w8(s.task_addr + TC_STATE, TS_REMOVED);
            }
            remove_sem_waiter(i);
            remove_sem_waiter(i, true);
            release_holds(native::guest_address(*m_, s.task_addr), 0);
            if (s.task_addr != 0) {
                drop_timer_requests_of(s.task_addr);
            }
            sched_.remove(static_cast<i32>(i));
            tasks_[i].removed_by_other = static_cast<i32>(i) != sched_.current();
            if (relink) {
                rebuild_task_lists();
            }
            if (other >= 0) {
                evict(static_cast<u32>(other));
            }
            kick_cores();
            task_ended(s.task_addr, false);
            if (s.task_addr != 0) {
                mark_children(s.task_addr);
            }
            found = true;
        }
    }
    reap_removed();
}

void Exec::reset_task_state(u32 task) {
    if (leave_if_removed()) {
        return;
    }
    i32 id = sched_.find(task);
    if (id < 0 && task == tasks_[0].task_addr) {
        id = 0;
    }
    if (id >= 0) {
        tasks_[id].td_nest = 0xFF;
        tasks_[id].id_nest = 0xFF;
    }
    if (m_ == nullptr || base_ == 0 || task == 0) {
        return;
    }
    Bus b(*m_);
    b.w8(task + TC_TDNESTCNT, 0xFF);
    b.w8(task + TC_IDNESTCNT, 0xFF);
    b.w32(task + TC_SIGRECVD, 0);
    b.w32(task + TC_SIGALLOC, 0x0000FFFF);
    if (id >= 0 && id == sched_.current()) {
        b.w8(base_ + TDNestCnt, 0xFF);
        b.w8(base_ + IDNestCnt, 0xFF);
        update_owner();
    }
}

void Exec::reset_nest_counts() {
    reset_task_state(tasks_[0].task_addr != 0 ? tasks_[0].task_addr : task_);
}

bool Exec::bank_stacks(CpuState& cpu) {
    if (cpu.banked != 0) {
        return true;
    }
    const i32 slot = sched_.current();
    if (m_ == nullptr || task_ == 0 || slot < 0) {
        return false;
    }
    TaskContext& tc = tasks_[slot];
    if (tc.super_stack == 0) {
        // Bounds that cannot be read give the smallest stack, not a fault.
        u32 lower = 0;
        u32 upper = 0;
        const bool read = m_->mem.read32(task_ + TC_SPLOWER, lower) &&
                          m_->mem.read32(task_ + TC_SPUPPER, upper);
        u32 bytes = kMinSupervisorStackBytes;
        if (read && upper > lower && upper - lower <= kMaxSupervisorStackBytes) {
            bytes = round8(std::min(std::max(upper - lower, kMinSupervisorStackBytes),
                                    kSupervisorStackCapBytes));
        }
        u32 stack = alloc(bytes, MEMF_PUBLIC);
        if (stack == 0 && bytes > kMinSupervisorStackBytes) {
            bytes = kMinSupervisorStackBytes;
            stack = alloc(bytes, MEMF_PUBLIC);
        }
        if (stack == 0) {
            if (!tc.super_stack_refused) {
                tc.super_stack_refused = true;
                char name[kMaxName];
                read_task_name(*m_, task_, name);
                LogLine().text("exec: no supervisor stack for ").text(name).send();
            }
            return false;
        }
        tc.super_stack = stack;
        tc.super_stack_bytes = bytes;
    }
    cpu.ssp = tc.super_stack + tc.super_stack_bytes;
    cpu.banked = 1;
    return true;
}

void Exec::end_banked_stacks() {
    const i32 slot = sched_.current();
    if (m_ == nullptr || slot < 0) {
        return;
    }
    CpuState& cpu = m_->cpu;
    if (cpu.banked != 0) {
        if ((cpu.sr & 0x2000) != 0) {
            cpu.a[7] = cpu.usp;
        }
        cpu.sr = static_cast<u16>(cpu.sr & 0x001F);
        cpu.banked = 0;
        cpu.ssp = 0;
    }
    TaskContext& tc = tasks_[slot];
    if (tc.super_stack != 0) {
        free(tc.super_stack, tc.super_stack_bytes);
    }
    tc.super_stack = 0;
    tc.super_stack_bytes = 0;
    tc.super_stack_refused = false;
}

bool Exec::supervisor_stack_of(u32 slot, u32& lower, u32& upper) const {
    const TaskContext* const tc = tasks_.get(slot);
    if (tc == nullptr || tc->super_stack == 0) {
        return false;
    }
    lower = tc->super_stack;
    upper = tc->super_stack + tc->super_stack_bytes;
    return true;
}

bool Exec::overflows_supervisor_stack(u32 top, u32 bytes) const {
    const i32 slot = sched_.current();
    u32 lower = 0;
    u32 upper = 0;
    return slot >= 0 && supervisor_stack_of(static_cast<u32>(slot), lower, upper) &&
           top >= lower && top <= upper && top - lower < bytes;
}

bool Exec::enter_nested_run() {
    // Two levels stay free, so the innermost program can still make calls
    // that go into 68000 code, such as opening a library.
    const bool by_count = call_depth_ + 2 >= kMaxCallDepth;
    if (by_count || (m_ != nullptr && host_stack_short(*m_))) {
        log_too_deep(by_count);
        return false;
    }
    ++call_depth_;
    return true;
}

void Exec::leave_nested_run() {
    if (call_depth_ > 0) {
        --call_depth_;
    }
}

bool Exec::may_open_run() const {
    return switch_hold_ == 0 && sched_busy_ == 0 && forbid_scopes_ == 0 && no_wait_ == 0 &&
           !poll_nest_.active && !forbidden();
}

// --- exec's task and signal functions and their gates --------------------

void Exec::signal_task(u32 task, u32 mask) {
    if (leave_if_removed()) {
        return;
    }
    const FunctionSlot& s = slots_[kGateSignal];
    if (patched(s) &&
        call_patched(s, kSignal, base_, args_of<kSignal>(task, mask)).state !=
            CallState::Refused) {
        return;
    }
    signal_task_body(task, mask);
}

u32 Exec::alloc_signal(u32 signal_num) {
    if (leave_if_removed()) {
        return 0xFFFFFFFF;
    }
    const FunctionSlot& s = slots_[kGateAllocSignal];
    if (patched(s)) {
        const CallResult c = call_patched(s, kAllocSignal, base_, args_of<kAllocSignal>(signal_num));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return alloc_signal_body(signal_num);
}

void Exec::free_signal(u32 signal_num) {
    if (leave_if_removed()) {
        return;
    }
    const FunctionSlot& s = slots_[kGateFreeSignal];
    if (patched(s) &&
        call_patched(s, kFreeSignal, base_, args_of<kFreeSignal>(signal_num)).state !=
            CallState::Refused) {
        return;
    }
    free_signal_body(signal_num);
}

u32 Exec::set_signal(u32 value, u32 mask) {
    if (leave_if_removed()) {
        return 0;
    }
    const FunctionSlot& s = slots_[kGateSetSignal];
    if (patched(s)) {
        const CallResult c = call_patched(s, kSetSignal, base_, args_of<kSetSignal>(value, mask));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return set_signal_body(value, mask);
}

u32 Exec::spawn(u32 task, u32 init_pc, u32 final_pc, bool detached) {
    if (leave_if_removed()) {
        return 0;
    }
    const FunctionSlot& s = slots_[kGateAddTask];
    if (patched(s)) {
        const CallResult c =
            call_patched(s, kAddTask, base_, args_of<kAddTask>(task, init_pc, final_pc));
        if (c.state != CallState::Refused) {
            if (detached && c.d0 != 0) {
                detach_spawned(task);
            }
            return c.d0;
        }
    }
    return spawn_body(task, init_pc, final_pc, detached);
}

void Exec::detach_spawned(u32 task) {
    const i32 id = sched_.find(task);
    if (id < 0) {
        return;
    }
    tasks_[id].detached = true;
    tasks_[id].cpu.d[0] = m_->cpu.d[0];
    tasks_[id].cpu.a[0] = m_->cpu.a[0];
}

// body of: AllocSignal
u32 Exec::alloc_signal_body(u32 signal_num) {
    if (m_ == nullptr) {
        return 0xFFFFFFFF;
    }
    Bus b(*m_);
    return ExecOps::alloc_signal(*this, b, signal_num);
}

// body of: SetSignal
u32 Exec::set_signal_body(u32 value, u32 mask) {
    if (m_ == nullptr) {
        return 0;
    }
    Bus b(*m_);
    const u32 old = ExecOps::signals(*this, b);
    ExecOps::store_signals(*this, b, (old & ~mask) | (value & mask));
    return old;
}

// body of: FreeSignal
void Exec::free_signal_body(u32 signal_num) {
    if (m_ == nullptr) {
        return;
    }
    Bus b(*m_);
    ExecOps::free_signal(*this, b, signal_num);
}

u32 Exec::alloc_trap(u32 number) {
    const FunctionSlot& s = slots_[kGateAllocTrap];
    if (patched(s)) {
        const CallResult c = call_patched(s, kAllocTrap, base_, args_of<kAllocTrap>(number));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return alloc_trap_body(number);
}

void Exec::free_trap(u32 number) {
    const FunctionSlot& s = slots_[kGateFreeTrap];
    if (patched(s) &&
        call_patched(s, kFreeTrap, base_, args_of<kFreeTrap>(number)).state !=
            CallState::Refused) {
        return;
    }
    free_trap_body(number);
}

// AllocTrap: a trap of the running task's own pool, tc_TrapAlloc. A task
// whose pool is empty has the trap the system keeps, trap 15, and no other.
// Traps 0 to 15 are the TRAP instructions; -1 asks for
// the lowest that is free. Where there is none the answer is -1.
// body of: AllocTrap alloc_trap
u32 Exec::alloc_trap_body(u32 number) {
    if (m_ == nullptr || task_ == 0) {
        return 0xFFFFFFFFu;
    }
    Bus b(*m_);
    u32 pool = b.r16(task_ + TC_TRAPALLOC);
    pool = pool != 0 ? pool : SYS_TRAPALLOC;
    u32 chosen = number;
    if (number == 0xFFFFFFFFu) {
        chosen = 0;
        while (chosen < 16 && (pool & (1u << chosen)) != 0) {
            ++chosen;
        }
    }
    if (chosen >= 16 || (pool & (1u << chosen)) != 0 || !b.ok()) {
        return 0xFFFFFFFFu;
    }
    b.w16(task_ + TC_TRAPALLOC, static_cast<u16>(pool | (1u << chosen)));
    return b.ok() ? chosen : 0xFFFFFFFFu;
}

// FreeTrap: the trap goes back to the running task's pool. A trap that was
// not allocated, the system's, and a number that is no trap change nothing.
// body of: FreeTrap free_trap
void Exec::free_trap_body(u32 number) {
    if (m_ == nullptr || task_ == 0 || number >= 16) {
        return;
    }
    Bus b(*m_);
    const u32 pool = b.r16(task_ + TC_TRAPALLOC);
    const u32 freed = (pool & ~(1u << number)) | SYS_TRAPALLOC;
    if (b.ok() && pool != 0 && freed != pool) {
        b.w16(task_ + TC_TRAPALLOC, static_cast<u16>(freed));
    }
}

}
