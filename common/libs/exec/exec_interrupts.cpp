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
constexpr u32 kIntCoper = 4;
// struct Interrupt: its Node, then is_Data and is_Code.
constexpr u32 kIsData = 14;
constexpr u32 kIsCode = 18;
// The Z bit of the condition codes in SR.
constexpr u16 kZeroFlag = 0x0004;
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
// struct IntVector: iv_Data, iv_Code and iv_Node.
constexpr u32 kIvData = 0;
constexpr u32 kIvCode = 4;
constexpr u32 kIvNode = 8;
constexpr u32 kAutovectors = 0x60;
// The processor's interrupt level of each INTREQ bit, 0 for INTEN and the
// NMI entry, which no line of the chips raises.
constexpr u8 kLineLevels[] = {1, 1, 1, 2, 3, 3, 3, 4, 4, 4, 4, 5, 5, 6, 0, 0};
// The lines whose handler, put in place by SetIntVector, the system calls:
// every one but SOFTINT, which is Cause's.
constexpr u16 kVectorLines = 0x3FFB;
// How often one serving goes round the lines that ask.
constexpr u32 kVectorRounds = 8;

}

bool Exec::enter_interrupt(u32 level) {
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
    // but the non-maskable one until the program sets the bit again.
    if (level != 7 && nest_count(IDNestCnt) >= 0 && !master_set_under_disable()) {
        return false;
    }
    Bus b(*m_);
    const u32 vector = 24 + level;
    const u32 handler = b.r32(ExecOps::vector_table(*m_) + kAutovectors + level * 4);
    if (!b.ok() || handler == 0 ||
        (handler >= kSystemHandler && handler < kSystemHandlersEnd) || (handler & 1) != 0 ||
        b.bytes_at(handler, kHandlerBytes) == nullptr) {
        return false;
    }
    const u32 was_banked = cpu.banked;
    const u32 was_ssp = cpu.ssp;
    if ((cpu.sr & 0x2000) == 0) {
        (void)bank_stacks(cpu);
    }
    const m68k::ExceptionFrame frame = m68k::exception_frame(
        ExecOps::exception_model(*m_), cpu.sr, cpu.pc, vector, cpu.insn_pc);
    const u32 top = m68k::exception_stack(cpu);
    const u32 sp = top - frame.bytes;
    const u32 lower = b.r32(task_ + TC_SPLOWER);
    const u32 upper = b.r32(task_ + TC_SPUPPER);
    const bool overflows = (top >= lower && top <= upper && sp < lower) ||
                           overflows_supervisor_stack(top, frame.bytes);
    if (!b.ok() || overflows || (sp & 1) != 0 ||
        b.bytes_at(sp, frame.bytes) == nullptr) {
        cpu.banked = was_banked;
        cpu.ssp = was_ssp;
        return false;
    }
    if ((cpu.sr & 0x2000) == 0) {
        cpu.usp = cpu.a[7];
    }
    ExecOps::stack_frame(b, sp, frame);
    cpu.a[7] = sp;
    cpu.sr = static_cast<u16>(((cpu.sr | 0x2000) & ~0xC700) | (level << 8));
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
        // Each chain's list is the iv_Data of its IntVects entry; an entry
        // SetIntVector changed gets it back when the changes end.
        for (u32 i = 0; i < count; ++i) {
            const u32 list = server_lists_ + i * LH_SIZE;
            new_list(b, list, NT_INTERRUPT);
            if (vector_holds_[kServerInterrupts[i]].count != 0) {
                vector_holds_[kServerInterrupts[i]].data = list;
            } else {
                b.w32(base_ + IntVects + kServerInterrupts[i] * IV_SIZE, list);
            }
        }
    }
    return server_lists_ + index * LH_SIZE;
}

bool Exec::server_chain_has_server(u32 num) const {
    if (server_lists_ == 0 || m_ == nullptr) {
        return false;
    }
    u32 index = 0;
    while (index < sizeof kServerInterrupts / sizeof kServerInterrupts[0] &&
           kServerInterrupts[index] != num) {
        ++index;
    }
    if (index == sizeof kServerInterrupts / sizeof kServerInterrupts[0]) {
        return false;
    }
    u32 head = 0;
    u32 succ = 0;
    return m_->mem.read32(server_lists_ + index * LH_SIZE + LH_HEAD, head) &&
           m_->mem.read32(native::guest_address(*m_, head + LN_SUCC), succ) && succ != 0;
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

void Exec::set_chip_lines(const ChipLines& lines) {
    chip_lines_ = lines;
}

bool Exec::has_interrupt_sources() const {
    return interrupt_source_.serve != nullptr || chip_lines_.requests != nullptr;
}

void Exec::wake_interrupts() {
    if (!has_interrupt_sources() || m_ == nullptr || base_ == 0) {
        return;
    }
    if (interrupt_task_ != 0) {
        signal_task(interrupt_task_, 1u << kInterruptWake);
        return;
    }
    interrupt_task_ = start_interrupt_task(kInterruptName, interrupt_body, interrupt_stack_top_);
}

void Exec::ask_interrupts() {
    if (!has_interrupt_sources() || m_ == nullptr || m_->jit == nullptr) {
        return;
    }
    __atomic_store_n(&interrupts_asked_, 1u, __ATOMIC_RELEASE);
    m_->jit->raise_attention(this_core());
}

u32 Exec::set_int_vector(u32 line, u32 data, u32 code, u32 node, u32 task) {
    const u32 entry = base_ + IntVects + line * IV_SIZE;
    u32 old = 0;
    (void)m_->mem.read32(entry + kIvNode, old);
    VectorHold& hold = vector_holds_[line];
    if (hold.count != 0 && node == hold.node) {
        // The Interrupt the entry had before: the system's again.
        release_vector(line);
        return old;
    }
    if (hold.count == 0) {
        hold.node = old;
        (void)m_->mem.read32(entry + kIvData, hold.data);
        (void)m_->mem.read32(entry + kIvCode, hold.code);
    }
    // One put there before comes back, with the task it had: those put
    // there after it have been given back by whoever replaced it.
    u32 at = hold.count;
    for (u32 i = 0; node != 0 && i < hold.count; ++i) {
        if (hold.installs[i].node == node) {
            at = i;
            break;
        }
    }
    if (at == hold.count) {
        if (hold.count == kVectorInstalls) {
            for (u32 i = 1; i < kVectorInstalls; ++i) {
                hold.installs[i - 1] = hold.installs[i];
            }
            --hold.count;
            at = hold.count;
        }
        hold.installs[at].task = task;
    }
    hold.installs[at].node = node;
    hold.installs[at].data = data;
    hold.installs[at].code = code;
    hold.count = at + 1;
    write_vector(line);
    return old;
}

u32 Exec::vector_owner(u32 code) const {
    const u32 task = this_task();
    if (servers_running_ || softint_running_ || task == 0 || task == interrupt_task_ ||
        task == vertb_task_) {
        return task_of_code(code);
    }
    return task;
}

void Exec::write_vector(u32 line) {
    const VectorHold& hold = vector_holds_[line];
    const u32 entry = base_ + IntVects + line * IV_SIZE;
    const VectorInstall now = hold.count != 0 ? hold.installs[hold.count - 1]
                                              : VectorInstall{hold.node, hold.data, hold.code, 0};
    (void)m_->mem.write32(entry + kIvData, now.data);
    (void)m_->mem.write32(entry + kIvCode, now.code);
    (void)m_->mem.write32(entry + kIvNode, now.node);
    stuck_lines_ = static_cast<u16>(stuck_lines_ & ~(1u << line));
    update_vector_lines();
}

void Exec::release_vector(u32 line) {
    VectorHold& hold = vector_holds_[line];
    hold.count = 0;
    write_vector(line);
    hold = VectorHold{};
    if (line == kIntCoper && copper_line_off_due_) {
        copper_server_gone();
    }
}

template <typename Drop>
bool Exec::drop_installs(u32 line, Drop drop) {
    VectorHold& hold = vector_holds_[line];
    if (hold.count == 0) {
        return false;
    }
    const VectorInstall top = hold.installs[hold.count - 1];
    u32 kept = 0;
    for (u32 i = 0; i < hold.count; ++i) {
        if (!drop(hold.installs[i])) {
            hold.installs[kept++] = hold.installs[i];
        }
    }
    if (kept == hold.count) {
        return false;
    }
    hold.count = kept;
    if (kept == 0) {
        release_vector(line);
        return true;
    }
    const VectorInstall& now = hold.installs[kept - 1];
    if (now.node == top.node && now.code == top.code && now.data == top.data) {
        return false;
    }
    write_vector(line);
    return true;
}

void Exec::give_back_vectors_of(u32 task) {
    if (m_ == nullptr || base_ == 0 || task == 0) {
        return;
    }
    for (u32 line = 0; line < kIntVectors; ++line) {
        if (drop_installs(line, [task](const VectorInstall& v) { return v.task == task; })) {
            LogLine().text("exec: interrupt vector ").dec(line)
                .text(" given back for an ended program").send();
        }
    }
    Program* const p = task_ends_program(task) ? find_program(program_of(task)) : nullptr;
    if (p != nullptr && !p->copper_servers_gone) {
        p->copper_servers_gone = true;
        drop_copper_servers_of(*p);
    }
}

// Plain reads and writes: nothing here may end a run.
void Exec::drop_copper_servers_of(const Program& program) {
    const u32 list = server_chain(kIntCoper, false);
    if (list == 0) {
        return;
    }
    GuestMemory& mem = m_->mem;
    const u32 mask = m_->jit->address_mask();
    const auto goes = [&](u32 addr) {
        return addr != 0 && (program.doomed ? program_holds(program.id, addr & mask)
                                            : in_program_code(program, addr & mask));
    };
    u32 node = 0;
    (void)mem.read32(list + LH_HEAD, node);
    for (u32 count = 0; count < kMaxServers; ++count) {
        u32 succ = 0;
        u32 pred = 0;
        u32 code = 0;
        u32 data = 0;
        if (!mem.read32((node + LN_SUCC) & mask, succ) || succ == 0 ||
            !mem.read32((node + LN_PRED) & mask, pred) ||
            !mem.read32((node + kIsCode) & mask, code) ||
            !mem.read32((node + kIsData) & mask, data)) {
            break;
        }
        if (goes(node) || goes(code) || goes(data)) {
            LogLine().text("exec: taking a copper server off ").hex(node).send();
            (void)mem.write32((pred + LN_SUCC) & mask, succ);
            (void)mem.write32((succ + LN_PRED) & mask, pred);
            copper_server_gone();
        }
        node = succ;
    }
}

void Exec::update_vector_lines() {
    u16 lines = 0;
    for (u32 line = 0; line < kIntVectors; ++line) {
        u32 code = 0;
        if ((kVectorLines & (1u << line)) != 0 && vector_holds_[line].count != 0 &&
            m_->mem.read32(base_ + IntVects + line * IV_SIZE + kIvCode, code) && code != 0) {
            lines = static_cast<u16>(lines | (1u << line));
        }
    }
    if (vector_holds_[kIntCoper].count == 0 && server_chain_has_server(kIntCoper)) {
        lines = static_cast<u16>(lines | (1u << kIntCoper));
    }
    __atomic_store_n(&vector_lines_, lines, __ATOMIC_RELEASE);
}

u16 Exec::servable_lines() {
    if (m_ == nullptr || base_ == 0 || vector_lines() == 0) {
        return 0;
    }
    // A write to INTENA or INTREQ since a handler left its request: the
    // handler is called again.
    if (stuck_lines_ != 0 &&
        (chip_lines_.writes == nullptr || chip_lines_.writes(chip_lines_.ctx) != stuck_writes_)) {
        stuck_lines_ = 0;
    }
    const u32 table = ExecOps::vector_table(*m_);
    // As the processor, which takes no interrupt at or below its mask.
    const u32 mask = (m_->cpu.sr >> 8) & 7u;
    u16 lines = 0;
    for (u32 line = 0; line < kIntVectors; ++line) {
        const u16 bit = static_cast<u16>(1u << line);
        u32 code = 0;
        u32 handler = 0;
        if ((kVectorLines & bit) == 0 || (stuck_lines_ & bit) != 0 ||
            kLineLevels[line] <= mask) {
            continue;
        }
        if (vector_holds_[line].count == 0) {
            if (line != kIntCoper || !server_chain_has_server(kIntCoper)) {
                continue;
            }
        } else if (!m_->mem.read32(base_ + IntVects + line * IV_SIZE + kIvCode, code) ||
                   code == 0) {
            continue;
        }
        // A program that put its own handler in the level's autovector
        // takes the level's requests itself.
        if (!m_->mem.read32(table + kAutovectors + kLineLevels[line] * 4, handler) ||
            handler < kSystemHandler || handler >= kSystemHandlersEnd) {
            continue;
        }
        lines = static_cast<u16>(lines | bit);
    }
    return lines;
}

void Exec::note_master_set() {
    const i32 nest = nest_count(IDNestCnt);
    const u64 set = base_ == 0 || task_ == 0 || nest < 0
                        ? 0
                        : u64{task_} << 8 | (static_cast<u32>(nest) & 0xFF);
    __atomic_store_n(&master_set_, set, __ATOMIC_RELAXED);
}

bool Exec::master_set_under_disable() const {
    const u64 set = __atomic_load_n(&master_set_, __ATOMIC_RELAXED);
    return set != 0 && set >> 8 == task_ &&
           (set & 0xFF) == (static_cast<u32>(nest_count(IDNestCnt)) & 0xFF);
}

bool Exec::own_interrupts_held_off(u64 now_us) {
    return interrupts_held_off(now_us) && !master_set_under_disable();
}

bool Exec::interrupts_held_off(u64 now_us) {
    if (base_ == 0 || nest_count(IDNestCnt) < 0 ||
        __atomic_load_n(&servers_running_, __ATOMIC_RELAXED)) {
        __atomic_store_n(&held_off_since_us_, 0, __ATOMIC_RELAXED);
        return false;
    }
    const u64 since = __atomic_load_n(&held_off_since_us_, __ATOMIC_RELAXED);
    if (since == 0) {
        __atomic_store_n(&held_off_since_us_, now_us | 1, __ATOMIC_RELAXED);
        return false;
    }
    return now_us > since && now_us - since >= kHeldOffUs;
}

u16 Exec::served_vector_lines(u64 now_us) {
    const u16 held = vector_lines();
    if (held == 0 || m_ == nullptr || interrupts_held_off(now_us)) {
        return 0;
    }
    // As servable_lines: a line stays stuck until INTENA or INTREQ is
    // written.
    const u16 stuck = chip_lines_.writes != nullptr &&
                              chip_lines_.writes(chip_lines_.ctx) == stuck_writes_
                          ? stuck_lines_
                          : 0;
    const u32 table = ExecOps::vector_table(*m_);
    u16 lines = 0;
    for (u32 line = 0; line < kIntVectors; ++line) {
        const u16 bit = static_cast<u16>(1u << line);
        u32 handler = 0;
        if ((held & bit) != 0 && (stuck & bit) == 0 &&
            m_->mem.read32(table + kAutovectors + kLineLevels[line] * 4, handler) &&
            handler >= kSystemHandler && handler < kSystemHandlersEnd) {
            lines = static_cast<u16>(lines | bit);
        }
    }
    return lines;
}

bool Exec::calls_vertb_servers(u64 now_us) {
    if (server_lists_ == 0 || m_ == nullptr || interrupts_held_off(now_us)) {
        return false;
    }
    return server_chain_has_server(kIntVertb);
}

u64 Exec::vectors_due_us() {
    if (chip_lines_.due_us == nullptr) {
        return ~0ull;
    }
    const u16 lines = servable_lines();
    return lines == 0 ? ~0ull : chip_lines_.due_us(chip_lines_.ctx, lines);
}

u64 Exec::interrupts_due_us() {
    const InterruptSource source = interrupt_source_;
    u64 due = source.serve != nullptr && source.due_us != nullptr ? source.due_us(source.ctx)
                                                                   : ~0ull;
    const u64 vectors = vectors_due_us();
    return vectors < due ? vectors : due;
}

void Exec::tell_serving(u16 lines) {
    if (chip_lines_.serving != nullptr) {
        chip_lines_.serving(chip_lines_.ctx, lines);
    }
}

void Exec::copper_server_gone() {
    update_vector_lines();
    const bool empty = !server_chain_has_server(kIntCoper);
    copper_line_off_due_ = empty && vector_holds_[kIntCoper].count != 0;
    if (empty && !copper_line_off_due_) {
        set_copper_line(false);
    }
}

void Exec::set_copper_line(bool on) {
    if (chip_lines_.enable != nullptr) {
        chip_lines_.enable(chip_lines_.ctx, static_cast<u16>(1u << kIntCoper), on);
    }
}

// Calls the servers of the chain at list in their order. A server that
// does not return is taken off the chain and logged; with stop_on_zero,
// the first server that returns with Z clear ends the walk.
bool Exec::call_servers(u32 list, u32 stack_top, bool stop_on_zero, const char* name) {
    Bus b(*m_);
    bool removed = false;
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
            m_->cpu.a[7] = stack_top != 0 ? stack_top : saved.a[7];
            ExitReason why = ExitReason::None;
            u16 returned_sr = 0;
            {
                const GuestRun guest(*this);
                why = m_->jit->call_guest(code, kServerBlocks, false, &returned_sr);
            }
            leave_nested_run();
            m_->cpu = saved;
            if (why != ExitReason::Returned) {
                LogLine().text("exec: took the ").text(name).text(" server at ").hex(node)
                    .text(" off its chain: ").text(m68k::exit_reason_name(why)).send();
                remove(b, node);
                removed = true;
            } else if (stop_on_zero && (returned_sr & kZeroFlag) == 0) {
                break;
            }
        }
        node = succ;
    }
    return removed;
}

// Calls the copper's servers, which 3.1 acknowledges after them, and
// takes the line off when the walk leaves the chain empty.
void Exec::call_copper_servers() {
    const u32 list = server_chain(kIntCoper, false);
    if (list == 0 || m_ == nullptr) {
        return;
    }
    const u16 bit = static_cast<u16>(1u << kIntCoper);
    tell_serving(bit);
    const bool removed = call_servers(list, interrupt_stack_top_, true, "copper");
    if (chip_lines_.clear != nullptr) {
        chip_lines_.clear(chip_lines_.ctx, bit);
    }
    tell_serving(0);
    if (removed) {
        copper_server_gone();
    }
}

// As the system's handlers of the levels: each line that asks has its
// handler called, the highest level first and the lowest line first
// within one, with D1 the lines that ask, until a round finds none. The
// handler clears its request; one that leaves it, and writes neither
// INTENA nor INTREQ, is not called again until such a write.
void Exec::serve_vectors() {
    if (chip_lines_.requests == nullptr || chip_lines_.enter == nullptr) {
        return;
    }
    for (u32 round = 0; round < kVectorRounds; ++round) {
        const u16 asking = chip_lines_.requests(chip_lines_.ctx) & servable_lines();
        if (asking == 0) {
            return;
        }
        const u16 active = chip_lines_.enter(chip_lines_.ctx, asking);
        for (u32 level = 6; level >= 1; --level) {
            for (u32 line = 0; line < kIntVectors; ++line) {
                const u16 bit = static_cast<u16>(1u << line);
                u32 code = 0;
                u32 data = 0;
                u32 node = 0;
                const u32 entry = base_ + IntVects + line * IV_SIZE;
                if ((asking & bit) == 0 || kLineLevels[line] != level) {
                    continue;
                }
                if (vector_holds_[line].count == 0) {
                    if (line == kIntCoper && server_chain_has_server(kIntCoper)) {
                        call_copper_servers();
                    }
                    continue;
                }
                if (!m_->mem.read32(entry + kIvCode, code) ||
                    !m_->mem.read32(entry + kIvData, data) ||
                    !m_->mem.read32(entry + kIvNode, node) || code == 0) {
                    continue;
                }
                const u32 writes =
                    chip_lines_.writes != nullptr ? chip_lines_.writes(chip_lines_.ctx) : 0;
                tell_serving(bit);
                const ExitReason why = call_interrupt_code(code, data, kCustomChips, level, active);
                tell_serving(0);
                if (why == ExitReason::None) {
                    return;
                }
                if (why != ExitReason::Returned) {
                    // A handler that does not return would take every
                    // later request of its line with it.
                    // Only that handler goes, if it is still in place: the
                    // entry may have changed while it ran.
                    LogLine().text("exec: took the handler of interrupt ").dec(line)
                        .text(" off: ").text(m68k::exit_reason_name(why)).send();
                    (void)drop_installs(line, [node, code](const VectorInstall& v) {
                        return v.node == node && v.code == code;
                    });
                    continue;
                }
                const u32 after =
                    chip_lines_.writes != nullptr ? chip_lines_.writes(chip_lines_.ctx) : 0;
                if (after == writes && (chip_lines_.requests(chip_lines_.ctx) & bit) != 0) {
                    stuck_lines_ = static_cast<u16>(stuck_lines_ | bit);
                    stuck_writes_ = after;
                }
            }
        }
    }
}

// Waits until a source has work, for as long as its next request is away
// or until it is woken, then serves it.
void Exec::interrupt_body(void* arg) {
    Exec& e = *static_cast<Exec*>(arg);
    for (;;) {
        e.m_->cpu.exit = ExitReason::None;
        const u64 due = e.interrupts_due_us();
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
    if (m_ == nullptr) {
        return;
    }
    const bool cia =
        source.serve != nullptr && (source.due_us == nullptr || source.due_us(source.ctx) == 0);
    const bool chips = vector_lines() != 0 && vectors_due_us() == 0;
    if (!cia && !chips) {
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
    if (cia) {
        source.serve(source.ctx);
    }
    if (chips) {
        serve_vectors();
    }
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

ExitReason Exec::call_interrupt_code(u32 code, u32 data, u32 chips, u32 level, u32 active) {
    if (m_ == nullptr || code == 0 || !enter_nested_run()) {
        return ExitReason::None;
    }
    const m68k::CpuState saved = m_->cpu;
    m_->cpu.exit = ExitReason::None;
    if (level != 0) {
        if ((saved.sr & 0x2000) == 0) {
            m_->cpu.usp = saved.a[7];
        }
        // The mask rises to the level, never falls below what it was.
        const u32 was = (saved.sr >> 8) & 7u;
        const u32 mask = (level & 7u) > was ? (level & 7u) : was;
        m_->cpu.sr = static_cast<u16>((saved.sr & ~0x8700u) | 0x2000u | (mask << 8));
        m_->cpu.d[1] = active;
    }
    m_->cpu.a[0] = chips;
    m_->cpu.a[1] = data;
    m_->cpu.a[5] = code;
    m_->cpu.a[6] = base_;
    if (interrupt_stack_top_ != 0) {
        m_->cpu.a[7] = interrupt_stack_top_;
    } else if (level != 0) {
        m_->cpu.a[7] = m68k::exception_stack(saved);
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
    tell_serving(static_cast<u16>(1u << kIntVertb));
    (void)call_servers(list, vertb_stack_top_, false, "vertical blank");
    tell_serving(0);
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
    // the others out. A task's own stack may be too small for them. Before
    // that stack is there they take the one an exception would, a banked
    // task's supervisor stack in user mode.
    const u32 stack =
        vertb_stack_top_ != 0 ? vertb_stack_top_ : m68k::exception_stack(m_->cpu);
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
