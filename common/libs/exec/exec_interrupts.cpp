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
#include "../../hardware/video_timing.hpp"

namespace hombre {

using namespace exec_detail;

namespace {

// The interrupts with server chains: PORTS, COPER, VERTB, EXTER and NMI.
constexpr u32 kServerInterrupts[] = {3, 4, 5, 13, 15};
// struct Interrupt: its Node, then is_Data and is_Code.
constexpr u32 kIsData = 14;
constexpr u32 kIsCode = 18;
// The tasks that run interrupt code: each Task with its name after it, its
// stack, the signal that wakes it, and the blocks a server may run before
// it is taken off its chain.
constexpr char kVertbName[] = "vertical blank";
constexpr char kInterruptName[] = "interrupts";
constexpr u32 kTaskNameAt = 92;
constexpr u32 kTaskNameBytes = 32;
constexpr u32 kInterruptTaskBytes = kTaskNameAt + kTaskNameBytes;
constexpr u32 kVertbStackBytes = 8192;
constexpr i8 kVertbPriority = 127;
constexpr u32 kVertbWake = 16;
constexpr u32 kInterruptWake = 16;
constexpr u64 kServerBlocks = 1ull << 22;
constexpr u32 kMaxServers = 256;
constexpr u32 kCustomChips = 0xDFF000;

}

bool Exec::enter_interrupt(u32 level) {
    constexpr u32 kAutovectors = 0x60;
    constexpr u32 kHandlerBytes = 2;
    if (m_ == nullptr || task_ == 0 || level < 1 || level > 7) {
        return false;
    }
    CpuState& cpu = m_->cpu;
    const u32 mask = (cpu.sr >> 8) & 7;
    if (level <= mask && level != 7) {
        return false;
    }
    // Disable turns INTENA's master bit off, which holds off every level
    // but the non-maskable one.
    if (level != 7 && nest_count(IDNestCnt) >= 0) {
        return false;
    }
    Bus b(*m_);
    const u32 vector = 24 + level;
    const u32 handler = b.r32(ExecOps::vector_table(*m_) + kAutovectors + level * 4);
    const m68k::ExceptionFrame frame = m68k::exception_frame(
        ExecOps::exception_model(*m_), cpu.sr, cpu.pc, vector, cpu.insn_pc);
    const u32 top = m68k::exception_stack(cpu);
    const u32 sp = top - frame.bytes;
    const u32 lower = b.r32(task_ + TC_SPLOWER);
    const u32 upper = b.r32(task_ + TC_SPUPPER);
    const bool overflows = top >= lower && top <= upper && sp < lower;
    if (!b.ok() || handler == 0 ||
        (handler >= kSystemHandler && handler < kSystemHandlersEnd) || (handler & 1) != 0 ||
        b.bytes_at(handler, kHandlerBytes) == nullptr || overflows || (sp & 1) != 0 ||
        b.bytes_at(sp, frame.bytes) == nullptr) {
        return false;
    }
    if ((cpu.sr & 0x2000) == 0) {
        cpu.usp = cpu.a[7];
    }
    ExecOps::stack_frame(b, sp, frame);
    cpu.a[7] = sp;
    cpu.sr = static_cast<u16>(((cpu.sr | 0x2000) & ~0x8700) | (level << 8));
    cpu.pc = handler;
    return true;
}

u32 Exec::server_chain(u32 num, bool make) {
    u32 index = 0;
    while (index < sizeof kServerInterrupts / sizeof kServerInterrupts[0] &&
           kServerInterrupts[index] != num) {
        ++index;
    }
    if (index == sizeof kServerInterrupts / sizeof kServerInterrupts[0] || m_ == nullptr ||
        base_ == 0) {
        return 0;
    }
    Bus b(*m_);
    if (server_lists_ == 0) {
        if (!make) {
            return 0;
        }
        constexpr u32 count = sizeof kServerInterrupts / sizeof kServerInterrupts[0];
        server_lists_ = alloc_mem(count * LH_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
        if (server_lists_ == 0) {
            return 0;
        }
        // Each chain's list is the iv_Data of its IntVects entry.
        for (u32 i = 0; i < count; ++i) {
            const u32 list = server_lists_ + i * LH_SIZE;
            new_list(b, list, NT_INTERRUPT);
            b.w32(base_ + IntVects + kServerInterrupts[i] * IV_SIZE, list);
        }
    }
    return server_lists_ + index * LH_SIZE;
}

u32 Exec::start_interrupt_task(const char* name, void (*body)(void*), u32& stack_top) {
    const u32 task = alloc_mem(kInterruptTaskBytes, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 stack = alloc_mem(kVertbStackBytes, MEMF_PUBLIC | MEMF_CLEAR);
    Bus b(*m_);
    if (task != 0 && stack != 0) {
        for (u32 i = 0; i + 1 < kTaskNameBytes && name[i] != '\0'; ++i) {
            b.w8(task + kTaskNameAt + i, static_cast<u8>(name[i]));
        }
        b.w8(task + LN_TYPE, NT_TASK);
        b.w8(task + LN_PRI, static_cast<u8>(kVertbPriority));
        b.w32(task + LN_NAME, task + kTaskNameAt);
        b.w32(task + TC_SIGALLOC, 0x0000FFFF | (1u << kVertbWake));
        b.w32(task + TC_SPLOWER, stack);
        b.w32(task + TC_SPUPPER, stack + kVertbStackBytes);
        b.w32(task + TC_SPREG, stack + kVertbStackBytes);
        stack_top = stack + kVertbStackBytes;
        if (b.ok() && spawn_native(task, body, this, kVertbPriority, true) != 0) {
            return task;
        }
    }
    LogLine().text("exec: cannot start the ").text(name).text(" task").send();
    stack_top = 0;
    if (task != 0) {
        free_mem(task, kInterruptTaskBytes);
    }
    if (stack != 0) {
        free_mem(stack, kVertbStackBytes);
    }
    return 0;
}

void Exec::wake_vertb() {
    if (vertb_task_ != 0) {
        signal_task(vertb_task_, 1u << kVertbWake);
        return;
    }
    vertb_task_ = start_interrupt_task(kVertbName, vertb_body, vertb_stack_top_);
}

void Exec::set_interrupt_source(const InterruptSource& source) {
    interrupt_source_ = source;
}

void Exec::wake_interrupts() {
    if (interrupt_source_.serve == nullptr || m_ == nullptr || base_ == 0) {
        return;
    }
    if (interrupt_task_ != 0) {
        signal_task(interrupt_task_, 1u << kInterruptWake);
        return;
    }
    interrupt_task_ = start_interrupt_task(kInterruptName, interrupt_body, interrupt_stack_top_);
}

void Exec::ask_interrupts() {
    if (interrupt_source_.serve == nullptr || m_ == nullptr || m_->jit == nullptr) {
        return;
    }
    __atomic_store_n(&interrupts_asked_, 1u, __ATOMIC_RELEASE);
    m_->jit->raise_attention(this_core());
}

// Waits until the source has work, for as long as its next request is away
// or until it is woken, then serves it.
void Exec::interrupt_body(void* arg) {
    Exec& e = *static_cast<Exec*>(arg);
    for (;;) {
        e.m_->cpu.exit = ExitReason::None;
        const InterruptSource source = e.interrupt_source_;
        const u64 due = source.due_us != nullptr ? source.due_us(source.ctx) : ~0ull;
        if (due != 0) {
            const u64 now = e.now_us();
            if (due == ~0ull) {
                e.wait_for(1u << kInterruptWake, ~0ull);
            } else if (due > now) {
                (void)e.wait_for(1u << kInterruptWake, due - now);
            }
            e.m_->cpu.exit = ExitReason::None;
        }
        e.serve_interrupts(false);
        e.m_->cpu.exit = ExitReason::None;
    }
}

void Exec::serve_interrupts(bool others_out) {
    const InterruptSource source = interrupt_source_;
    if (source.serve == nullptr || m_ == nullptr ||
        (source.due_us != nullptr && source.due_us(source.ctx) != 0)) {
        return;
    }
    // One processor at a time: the other finds the requests taken.
    if (__atomic_exchange_n(&interrupts_serving_, 1u, __ATOMIC_ACQUIRE) != 0) {
        return;
    }
    Bus b(*m_);
    // No other task runs while the handlers do, as with interrupts off.
    const u32 id = b.r8(base_ + IDNestCnt);
    const u32 td = b.r8(base_ + TDNestCnt);
    if (!others_out) {
        b.w8(base_ + IDNestCnt, id + 1);
        update_owner();
    }
    const bool servers_outside = servers_running_;
    servers_running_ = true;
    source.serve(source.ctx);
    // Forbid and Disable do not outlast the handlers.
    b.w8(base_ + IDNestCnt, id);
    b.w8(base_ + TDNestCnt, td);
    if (!others_out) {
        update_owner();
    }
    servers_running_ = servers_outside;
    __atomic_store_n(&interrupts_serving_, 0u, __ATOMIC_RELEASE);
    run_softints();
}

ExitReason Exec::call_interrupt_code(u32 code, u32 data, u32 chips) {
    if (m_ == nullptr || code == 0 || !enter_nested_run()) {
        return ExitReason::None;
    }
    const m68k::CpuState saved = m_->cpu;
    m_->cpu.exit = ExitReason::None;
    m_->cpu.a[0] = chips;
    m_->cpu.a[1] = data;
    m_->cpu.a[5] = code;
    m_->cpu.a[6] = base_;
    if (interrupt_stack_top_ != 0) {
        m_->cpu.a[7] = interrupt_stack_top_;
    }
    ExitReason why = ExitReason::None;
    {
        const GuestRun guest(*this);
        why = m_->jit->call_guest(code, kServerBlocks);
    }
    leave_nested_run();
    m_->cpu = saved;
    return why;
}

// Waits for a server while the chain is empty, and otherwise for the start
// of each frame of the standard the machine runs at. Woken meanwhile, it
// runs the software interrupts that no other place has run yet.
void Exec::vertb_body(void* arg) {
    Exec& e = *static_cast<Exec*>(arg);
    for (;;) {
        e.run_softints();
        e.m_->cpu.exit = ExitReason::None;
        Bus b(*e.m_);
        const u32 list = e.server_chain(kIntVertb, false);
        if (list == 0 || b.r32(b.r32(list + LH_HEAD) + LN_SUCC) == 0) {
            e.wait_for(1u << kVertbWake, ~u64(0));
        } else {
            const u64 now = e.now_us();
            const u64 next = g_video_timing.next_frame_us(now);
            if (next > now) {
                (void)e.wait_for(1u << kVertbWake, next - now);
            }
            e.m_->cpu.exit = ExitReason::None;
            // Woken early, the frame is not due yet and is not claimed; at
            // or after it, a wake on the way does not keep the servers out.
            if (e.claim_vertb_frame()) {
                e.call_vertb_servers();
            }
        }
        e.m_->cpu.exit = ExitReason::None;
    }
}

bool Exec::claim_vertb_frame() {
    const u64 frame = g_video_timing.at(now_us()).frames;
    u64 served = __atomic_load_n(&vertb_frame_, __ATOMIC_RELAXED);
    while (frame > served) {
        if (__atomic_compare_exchange_n(&vertb_frame_, &served, frame, false, __ATOMIC_RELAXED,
                                        __ATOMIC_RELAXED)) {
            return true;
        }
    }
    return false;
}

void Exec::call_vertb_servers(bool others_out) {
    const u32 list = server_chain(kIntVertb, false);
    if (list == 0 || m_ == nullptr) {
        return;
    }
    Bus b(*m_);
    // No other task runs while the chain does, as with interrupts off.
    const u32 id = b.r8(base_ + IDNestCnt);
    const u32 td = b.r8(base_ + TDNestCnt);
    if (!others_out) {
        b.w8(base_ + IDNestCnt, id + 1);
        update_owner();
    }
    const bool servers_outside = servers_running_;
    servers_running_ = true;
    u32 node = b.r32(list + LH_HEAD);
    for (u32 count = 0; b.ok() && count < kMaxServers; ++count) {
        const u32 succ = b.r32(node + LN_SUCC);
        if (!b.ok() || succ == 0) {
            break;
        }
        const u32 code = b.r32(node + kIsCode);
        const u32 data = b.r32(node + kIsData);
        if (b.ok() && code != 0 && enter_nested_run()) {
            const m68k::CpuState saved = m_->cpu;
            m_->cpu.exit = ExitReason::None;
            m_->cpu.a[0] = kCustomChips;
            m_->cpu.a[1] = data;
            m_->cpu.a[5] = code;
            m_->cpu.a[6] = base_;
            m_->cpu.a[7] = vertb_stack_top_ != 0 ? vertb_stack_top_ : saved.a[7];
            ExitReason why = ExitReason::None;
            {
                const GuestRun guest(*this);
                why = m_->jit->call_guest(code, kServerBlocks);
            }
            leave_nested_run();
            m_->cpu = saved;
            if (why != ExitReason::Returned) {
                LogLine().text("exec: took the vertical blank server at ").hex(node)
                    .text(" off its chain: ").text(m68k::exit_reason_name(why)).send();
                remove(b, node);
            }
        }
        node = succ;
    }
    // Forbid and Disable do not outlast the chain.
    b.w8(base_ + IDNestCnt, id);
    b.w8(base_ + TDNestCnt, td);
    if (!others_out) {
        update_owner();
    }
    servers_running_ = servers_outside;
    run_softints();
}

// A node of a list that is not in memory, or that leads out of it, would
// otherwise keep the dispatch from ever ending; the list starts over empty.
bool Exec::queue_softint(Bus& b, u32 node) {
    const u32 type = b.r8(node + LN_TYPE);
    if (!b.ok() || type == NT_SOFTINT) {
        return b.ok();
    }
    const i32 pri = std::clamp(static_cast<i32>(static_cast<i8>(b.r8(node + LN_PRI))), -32, 32);
    const u32 queue = static_cast<u32>((pri + 32) / 16);
    b.w8(node + LN_TYPE, NT_SOFTINT);
    add_tail(b, base_ + SoftInts + queue * SH_SIZE, node);
    if (!b.ok()) {
        return false;
    }
    softint_pending_ = true;
    return true;
}

void Exec::wake_softint_host() {
    // From a native's own code the preempt hook comes right after it returns,
    // unless the caller has interrupts off and may Wait before an Enable.
    if (!softint_pending_ || softint_running_ || servers_running_ ||
        (at_open_native() && sched_busy_ == 0 && nest_count(IDNestCnt) < 0)) {
        return;
    }
    wake_vertb();
}

bool Exec::at_open_native() const {
    if (m_ == nullptr || m_->jit == nullptr) {
        return false;
    }
    const m68k::Jit::RunState state = m_->jit->save_run_state();
    return state.run_depth > 0 && state.open && state.in_block_native;
}

// Runs the software interrupts that wait, highest priority first and in the
// order they came within one. A handler runs as an interrupt at level 1
// does, in supervisor mode with interrupts off for the rest, so a Cause it
// makes, of itself too, waits for this loop rather than nesting. Nothing
// runs while the processor is at level 1 or above, has interrupts off, or
// serves the vertical blank; the next place that allows it runs them. One
// call runs a bounded number, so a handler that causes itself again and
// again leaves the tasks to run in between.
void Exec::run_softints() {
    constexpr u32 kMaxPerRun = 64;
    if (m_ == nullptr || base_ == 0 || !softint_pending_ || softint_running_ ||
        servers_running_ || (m_->cpu.sr & 0x0700) != 0 || nest_count(IDNestCnt) >= 0) {
        return;
    }
    // A fault in a list, or in a handler's node, is no fault of the code the
    // dispatch comes between.
    const ExitReason saved_exit = m_->cpu.exit;
    const u32 saved_fault = m_->cpu.fault_addr;
    const u32 saved_trap = m_->cpu.trap_number;
    const u32 id = nest_count(IDNestCnt) & 0xFFu;
    const u32 td = nest_count(TDNestCnt) & 0xFFu;
    m_->mem.write8(base_ + IDNestCnt, id + 1);
    update_owner();
    softint_running_ = true;
    // The handlers run on the vertical blank servers' stack where there is
    // one, as the Amiga runs them on the system stack: never while a server
    // runs, nor on another processor meanwhile, as the raised Disable keeps
    // the others out. A task's own stack may be too small for them.
    const u32 stack = vertb_stack_top_ != 0 ? vertb_stack_top_ : m_->cpu.a[7];
    bool drained = false;
    for (u32 count = 0; count < kMaxPerRun; ++count) {
        u32 node = 0;
        for (u32 q = SIH_QUEUES; q-- > 0 && node == 0;) {
            Bus b(*m_);
            const u32 list = base_ + SoftInts + q * SH_SIZE;
            const u32 head = b.r32(list + LH_HEAD);
            const u32 succ = b.r32(head + LN_SUCC);
            if (!b.ok()) {
                m_->cpu.exit = ExitReason::None;
                LogLine().text("exec: SoftInts list ").dec(q).text(" broken, emptied").send();
                Bus fresh(*m_);
                new_list(fresh, list, NT_INTERRUPT);
                continue;
            }
            if (succ != 0) {
                node = head;
            }
        }
        if (node == 0) {
            drained = true;
            break;
        }
        // One that cannot run now stays where it waits, for the next place.
        if (m_->jit->save_run_state().stop || !enter_nested_run()) {
            break;
        }
        Bus b(*m_);
        const u32 code = b.r32(node + kIsCode);
        const u32 data = b.r32(node + kIsData);
        remove(b, node);
        b.w8(node + LN_TYPE, NT_INTERRUPT);
        if (!b.ok() || code == 0) {
            // Taken off as far as it goes; a list it broke starts over above.
            m_->cpu.exit = ExitReason::None;
            leave_nested_run();
            continue;
        }
        const m68k::CpuState saved = m_->cpu;
        m_->cpu.exit = ExitReason::None;
        if ((saved.sr & 0x2000) == 0) {
            m_->cpu.usp = saved.a[7];
        }
        m_->cpu.sr = static_cast<u16>((saved.sr & ~0x8700u) | 0x2100u);
        m_->cpu.a[0] = kCustomChips;
        m_->cpu.a[1] = data;
        m_->cpu.a[5] = code;
        m_->cpu.a[6] = base_;
        m_->cpu.a[7] = stack;
        ExitReason why = ExitReason::None;
        {
            const GuestRun guest(*this);
            why = m_->jit->call_guest(code, kServerBlocks);
        }
        leave_nested_run();
        m_->cpu = saved;
        if (why != ExitReason::Returned) {
            LogLine().text("exec: software interrupt at ").hex(node)
                .text(" ended: ").text(m68k::exit_reason_name(why)).send();
        }
    }
    if (drained) {
        softint_pending_ = false;
    }
    softint_running_ = false;
    // Forbid and Disable do not outlast the handlers.
    m_->mem.write8(base_ + IDNestCnt, id);
    m_->mem.write8(base_ + TDNestCnt, td);
    update_owner();
    m_->cpu.exit = saved_exit;
    m_->cpu.fault_addr = saved_fault;
    m_->cpu.trap_number = saved_trap;
}

void Exec::publish_video_standard() {
    if (m_ == nullptr || base_ == 0) {
        return;
    }
    Bus b(*m_);
    const VideoStandard standard = g_video_timing.standard();
    const StandardTiming& timing = timing_of(standard);
    b.w8(base_ + VBlankFrequency, timing.vblank_hz);
    b.w8(base_ + PowerSupplyFrequency, timing.supply_hz);
    b.w32(base_ + ex_EClockFrequency, eclock_hz(standard));
}

}
