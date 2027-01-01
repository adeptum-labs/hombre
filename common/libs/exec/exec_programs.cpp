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

// The program the task in slot started, marked to have its blocks freed
// once its last task is gone. A task that only took its program over from
// its parent is not the program: ending it frees nothing.
void Exec::doom_program_of(u32 slot) {
    const TaskContext& tc = tasks_[slot];
    if (!tc.program_root) {
        return;
    }
    if (Program* p = find_program(tc.program)) {
        p->doomed = true;
        // Before anything of the program is freed.
        take_patches_off(p->id);
        tell_program_ended(p->id);
    }
}

void Exec::tell_program_ended(u32 id) {
    // What the program left on exec's handler lists goes before its memory.
    drop_mem_handlers_of(id);
    if (const Program* p = find_program(id)) {
        drop_copper_servers_of(*p);
    }
    for (const EndHook& h : end_hooks_) {
        if (h.fn != nullptr) {
            h.fn(h.ctx, id);
        }
    }
}

bool Exec::add_program_end_hook(void (*hook)(void* ctx, u32 program), void* ctx) {
    if (hook == nullptr) {
        return false;
    }
    for (EndHook& h : end_hooks_) {
        if (h.fn == hook && h.ctx == ctx) {
            return true;
        }
        if (h.fn == nullptr) {
            h = EndHook{hook, ctx};
            return true;
        }
    }
    return false;
}

bool Exec::program_holds(u32 program, u32 addr) const {
    const i32 entry = program_index_.find(program);
    const Program* const p =
        entry >= 0 ? &programs_[static_cast<u32>(entry)] : nullptr;
    if (p == nullptr || m_ == nullptr) {
        return false;
    }
    if (in_program_code(*p, addr)) {
        return true;
    }
    u32 lo = 0;
    u32 hi = program_blocks_.size();
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (program_blocks_[mid].addr <= addr) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo == 0) {
        return false;
    }
    const ProgramBlock& block = program_blocks_[lo - 1];
    return block.program == program && static_cast<u64>(block.addr) + block.bytes > addr;
}

void Exec::stop_code_of(u32 task) {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    const i32 id = slot_of(native::guest_address(*m_, task));
    if (id < 0) {
        return;
    }
    if (id == sched_.current()) {
        if (m_->jit->run_depth() != 0) {
            m_->jit->request_stop();
        }
        return;
    }
    if (tasks_[id].run_state.run_depth != 0) {
        // On another processor the code runs no further once it is paused.
        const i32 other = core_elsewhere(id);
        if (other >= 0) {
            m_->jit->pause_world();
        }
        stop_command_of(static_cast<u32>(id));
        if (other >= 0) {
            evict(static_cast<u32>(other));
        }
    }
}

bool Exec::let_run(u32 task) {
    if (m_ == nullptr || task_host_.switch_to == nullptr || sched_.current() < 0 ||
        leave_if_removed()) {
        return false;
    }
    const i32 id = slot_of(native::guest_address(*m_, task));
    if (id < 0 || id == sched_.current() ||
        sched_.slot(static_cast<u32>(id)).state != TaskState::Ready || must_leave()) {
        return false;
    }
    // No processor takes a task below one that another runs.
    if (multi_) {
        const i8 pri = sched_.slot(static_cast<u32>(id)).priority;
        for (u32 core = 0; core < sched_.core_count(); ++core) {
            const i32 other = sched_.running_on(core);
            if (other < 0 || core == this_core()) {
                continue;
            }
            const Scheduler::Slot& s = sched_.slot(static_cast<u32>(other));
            if (!s.suspended && s.priority > pri) {
                return false;
            }
        }
    }
    return switch_to_task(id);
}

i32 Exec::slot_of(u32 task) const {
    if (task == 0) {
        return -1;
    }
    const i32 id = sched_.find(task);
    if (id >= 0) {
        return id;
    }
    return task == tasks_[0].task_addr ? 0 : -1;
}

Exec::Program* Exec::find_program(u32 id) {
    // No entry is indexed under 0, which stands for no program.
    const i32 entry = program_index_.find(id);
    return entry >= 0 ? &programs_[static_cast<u32>(entry)] : nullptr;
}

// A task that removed itself still runs until another takes over: its
// program is not over before then. Nor is that of a removed task a processor
// still runs or stands on.
u32 Exec::task_of_code(u32 addr) const {
    if (m_ == nullptr || addr == 0) {
        return 0;
    }
    for (u32 entry = 0; entry < programs_.size(); ++entry) {
        const u32 id = programs_[entry].id;
        if (id == 0 || !program_holds(id, addr)) {
            continue;
        }
        for (u32 i = 0; i < sched_.size(); ++i) {
            if (tasks_[i].program == id && tasks_[i].program_root && tasks_[i].task_addr != 0) {
                return native::guest_address(*m_, tasks_[i].task_addr);
            }
        }
    }
    return 0;
}

bool Exec::program_alive(u32 id) const {
    for (u32 i = 0; i < sched_.size(); ++i) {
        const TaskState st = sched_.slot(i).state;
        const bool alive = st == TaskState::Ready || st == TaskState::Running ||
                           st == TaskState::Waiting ||
                           (st == TaskState::Removed && sched_.in_use(static_cast<i32>(i)));
        if (alive && tasks_[i].program == id) {
            return true;
        }
    }
    return false;
}

bool Exec::in_program_code(const Program& p, u32 pc) const {
    const GuestMemory& mem = m_->mem;
    for (u32 seglist : p.code) {
        ListLoop loop;
        for (u32 bptr = seglist; bptr != 0 && !loop.met(bptr);) {
            const u64 link = static_cast<u64>(bptr) << 2;
            u32 size = 0;
            u32 next = 0;
            if (link < 4 || link + 4 > mem.ram_size ||
                !mem.read32(static_cast<u32>(link - 4), size) ||
                !mem.read32(static_cast<u32>(link), next)) {
                break;
            }
            if (pc >= link + 4 && pc < link - 4 + static_cast<u64>(size)) {
                return true;
            }
            bptr = next;
        }
    }
    return false;
}

// The program whose code called the native that runs: the running task's,
// when the return address on its stack lies in the program's seglists and
// no library is being loaded. 0 otherwise.
u32 Exec::calling_program() const {
    u32 ret = 0;
    return m_->mem.read32(m_->cpu.a[7] & m_->jit->address_mask(), ret) ? calling_program(ret)
                                                                      : 0;
}

u32 Exec::calling_program(u32 return_address) const {
    if (load_depth_ != 0) {
        return 0;
    }
    const i32 cur = sched_.current();
    if (cur < 0) {
        return 0;
    }
    const u32 id = tasks_[cur].program;
    if (id == 0) {
        return 0;
    }
    const i32 entry = program_index_.find(id);
    const Program* const program =
        entry >= 0 ? &programs_[static_cast<u32>(entry)] : nullptr;
    return program != nullptr &&
                   in_program_code(*program, return_address & m_->jit->address_mask())
               ? id
               : 0;
}

u32 Exec::begin_program(u32 task, u32 seglist, bool fresh) {
    if (m_ == nullptr || leave_if_removed()) {
        return 0;
    }
    const i32 id = slot_of(native::guest_address(*m_, task));
    if (id < 0) {
        return 0;
    }
    TaskContext& tc = tasks_[id];
    if (tc.program != 0 && fresh) {
        if (tc.program_root) {
            end_program(task);
        } else {
            tc.program = 0;
        }
    }
    if (tc.program != 0) {
        if (Program* p = find_program(tc.program)) {
            for (u32& code : p->code) {
                if (code == seglist) {
                    break;
                }
                if (code == 0) {
                    code = seglist;
                    break;
                }
            }
        }
        return 0;
    }
    u32 entry = 0;
    while (entry < programs_.size() && programs_[entry].id != 0) {
        ++entry;
    }
    if (!programs_.reserve(entry) || !program_index_.reserve(program_index_.size() + 1)) {
        LogLine().text("exec: no memory for another program").send();
        return 0;
    }
    Program& p = programs_[entry];
    p = Program{};
    p.id = next_program_++;
    if (next_program_ == 0) {
        next_program_ = 1;
    }
    p.code[0] = seglist;
    (void)program_index_.add(p.id, entry);
    tc.program = p.id;
    tc.program_root = true;
    private_enter(sched_.current());
    return p.id;
}

void Exec::end_program(u32 task) {
    if (m_ == nullptr || leave_if_removed()) {
        return;
    }
    const i32 id = slot_of(native::guest_address(*m_, task));
    if (id < 0 || !tasks_[id].program_root) {
        return;
    }
    const u32 program = tasks_[id].program;
    tasks_[id].program = 0;
    tasks_[id].program_root = false;
    // The task outlives a command the system monitor ended, so what a
    // task's end drops goes now: a device would otherwise reply a request
    // into the command's memory after it is freed. A command that ends by
    // itself leaves its requests as before.
    const Program* p = find_program(program);
    if (p != nullptr && p->doomed) {
        drop_timer_requests_of(tasks_[id].task_addr);
    }
    release_holds(native::guest_address(*m_, tasks_[id].task_addr), program);
    settle_program(program);
    private_enter(sched_.current());
}

bool Exec::note_view_shown() {
    Program* const program = find_program(program_of(task_));
    if (program == nullptr || program->shows_views) {
        return false;
    }
    program->shows_views = true;
    return true;
}

bool Exec::program_shows_views(u32 program) const {
    const i32 entry = program != 0 ? program_index_.find(program) : -1;
    return entry >= 0 && programs_[static_cast<u32>(entry)].shows_views;
}

void Exec::claim_for_program(u32 addr, u32 bytes, u8 release) {
    if (m_ == nullptr || addr == 0 || bytes == 0 || bytes > 0xFFFFFFF0u ||
        release > kMaxReleasers || (release != 0 && releasers_[release].fn == nullptr) ||
        internal_calls_ != 0) {
        return;
    }
    const u32 program = calling_program();
    if (program != 0) {
        record_program_block(addr, round8(bytes), program, release);
    }
}

void Exec::claim_for_caller(u32 return_address, u32 addr, u32 bytes) {
    if (m_ == nullptr || addr == 0 || bytes == 0 || internal_calls_ != 0) {
        return;
    }
    const u32 program = calling_program(return_address);
    if (program != 0) {
        record_program_block(addr, round8(bytes), program, 0);
    }
}

u8 Exec::add_program_releaser(void (*release)(void* ctx, u32 addr), void* ctx) {
    if (release == nullptr) {
        return 0;
    }
    for (u32 i = 1; i <= kMaxReleasers; ++i) {
        if (releasers_[i].fn == release && releasers_[i].ctx == ctx) {
            return static_cast<u8>(i);
        }
        if (releasers_[i].fn == nullptr) {
            releasers_[i] = Releaser{release, ctx};
            return static_cast<u8>(i);
        }
    }
    return 0;
}

bool Exec::add_kept_list(u32 head, bool bptr_chain) {
    if (head == 0 || kept_list_count_ == kMaxKeptLists) {
        return false;
    }
    kept_lists_[kept_list_count_++] = KeptList{head, bptr_chain};
    return true;
}

bool Exec::add_program_keeper(void (*keep)(void* ctx), void* ctx) {
    if (keep == nullptr) {
        return false;
    }
    for (Keeper& k : keepers_) {
        if (k.keep == keep && k.ctx == ctx) {
            return true;
        }
        if (k.keep == nullptr) {
            k = Keeper{keep, ctx};
            return true;
        }
    }
    return false;
}

// The index of the first block at or above addr, program_blocks_.size() if
// none is.
u32 Exec::first_block_at_or_after(u32 addr) const {
    u32 lo = 0;
    u32 hi = program_blocks_.size();
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (program_blocks_[mid].addr < addr) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

void Exec::erase_program_block(u32 index) {
    program_blocks_.erase(index);
}

// A block that overlaps one already recorded means the record is wrong
// somewhere: neither stays, so that neither can be freed.
void Exec::record_program_block(u32 addr, u32 bytes, u32 program, u8 release) {
    const u64 end = static_cast<u64>(addr) + bytes;
    u32 at = first_block_at_or_after(addr);
    bool overlapped = false;
    if (at < program_blocks_.size() && program_blocks_[at].addr < end) {
        erase_program_block(at);
        overlapped = true;
    }
    if (at > 0 && static_cast<u64>(program_blocks_[at - 1].addr) + program_blocks_[at - 1].bytes >
                      addr) {
        erase_program_block(at - 1);
        --at;
        overlapped = true;
    }
    if (!overlapped &&
        !program_blocks_.insert(at, ProgramBlock{addr, bytes, program, release, false}) &&
        !blocks_unrecorded_logged_) {
        blocks_unrecorded_logged_ = true;
        LogLine().text("exec: no memory to record a program's blocks").send();
    }
}

void Exec::drop_program_blocks(u32 addr, u32 bytes) {
    if (program_blocks_.empty()) {
        return;
    }
    const u64 end = static_cast<u64>(addr) + ((static_cast<u64>(bytes) + 7) & ~u64(7));
    u32 i = end > 0xFFFFFFFFull ? program_blocks_.size()
                                : first_block_at_or_after(static_cast<u32>(end));
    while (i > 0) {
        const ProgramBlock& block = program_blocks_[i - 1];
        if (static_cast<u64>(block.addr) + block.bytes <= addr) {
            break;
        }
        erase_program_block(i - 1);
        --i;
    }
}

// Frees or forgets the blocks of a program that has no task left.
void Exec::settle_program(u32 id) {
    Program* p = find_program(id);
    if (p == nullptr || program_alive(id)) {
        return;
    }
    // Nothing of the program runs any more, so its private memory goes,
    // whether it ended, crashed or was ended.
    const u32 private_units = private_.end(id);
    if (private_units != 0) {
        LogLine().text("exec: a program ended holding ")
            .dec(private_units * 2)
            .text(" MiB of private memory")
            .send();
    }
    const bool doomed = p->doomed;
    const bool keep_ports = p->uses_commodities;
    if (doomed) {
        // What a device took from the program after the End goes too,
        // while its code and blocks are still known.
        tell_program_ended(id);
        p = find_program(id);
        if (p == nullptr) {
            return;
        }
    }
    program_index_.erase(id, static_cast<u32>(program_index_.find(id)));
    const bool showed_views = p->shows_views;
    *p = Program{};
    if (showed_views && view_program_gone_ != nullptr) {
        view_program_gone_(view_program_gone_ctx_);
    }
    if (doomed) {
        free_program_blocks(id, keep_ports);
        return;
    }
    for (u32 i = 0; i < program_blocks_.size();) {
        if (program_blocks_[i].program == id) {
            erase_program_block(i);
        } else {
            ++i;
        }
    }
}

void Exec::keep_block_holding(u32 addr) {
    const u32 at = first_block_at_or_after(addr == 0xFFFFFFFFu ? addr : addr + 1);
    if (at == 0) {
        return;
    }
    ProgramBlock& block = program_blocks_[at - 1];
    if (static_cast<u64>(block.addr) + block.bytes > addr) {
        block.keep = true;
    }
}

void Exec::keep_blocks_within(u32 lo, u32 hi) {
    if (hi <= lo) {
        return;
    }
    u32 at = first_block_at_or_after(hi);
    while (at > 0) {
        ProgramBlock& block = program_blocks_[at - 1];
        if (static_cast<u64>(block.addr) + block.bytes <= lo) {
            break;
        }
        block.keep = true;
        --at;
    }
}

// Keeps the blocks that hold a node of the exec List at list, and with
// with_messages those that hold a message queued on a port of it.
void Exec::keep_list_nodes(u32 list, bool with_messages) {
    constexpr u32 kMaxNodes = 4096;
    const GuestMemory& mem = m_->mem;
    u32 node = 0;
    if (!mem.read32(list + LH_HEAD, node)) {
        return;
    }
    for (u32 n = 0; n < kMaxNodes; ++n) {
        u32 next = 0;
        if (node == 0 || !mem.read32(node + LN_SUCC, next) || next == 0) {
            return;
        }
        keep_block_holding(node);
        if (with_messages) {
            u32 message = 0;
            mem.read32(node + mp_MsgList + LH_HEAD, message);
            for (u32 k = 0; k < kMaxNodes; ++k) {
                u32 after = 0;
                if (message == 0 || !mem.read32(message + LN_SUCC, after) || after == 0) {
                    break;
                }
                keep_block_holding(message);
                message = after;
            }
        }
        node = next;
    }
}

// What may not go with a program's blocks: a task still alive and its
// stack, a node on a system list, a message on a public port, a semaphore
// another task waits for, a port with a reply handler, code a library
// vector was set to and whatever a library's keeper names.
void Exec::mark_kept_blocks() {
    for (ProgramBlock& block : program_blocks_) {
        block.keep = false;
    }
    const GuestMemory& mem = m_->mem;
    for (u32 i = 0; i < sched_.size(); ++i) {
        const Scheduler::Slot s = sched_.slot(i);
        if (s.state == TaskState::Free ||
            (s.state == TaskState::Removed && !sched_.in_use(static_cast<i32>(i)))) {
            continue;
        }
        const u32 task = tasks_[i].task_addr != 0 ? tasks_[i].task_addr : s.task_addr;
        if (task == 0) {
            continue;
        }
        keep_block_holding(task);
        u32 lower = 0;
        u32 upper = 0;
        if (mem.read32(task + TC_SPLOWER, lower) && mem.read32(task + TC_SPUPPER, upper)) {
            keep_blocks_within(lower, upper);
        }
    }
    for (u32 list : {LibList, DeviceList, ResourceList, SemaphoreList, IntrList, TaskReady,
                     TaskWait}) {
        keep_list_nodes(base_ + list, false);
    }
    keep_list_nodes(base_ + PortList, true);
    for (u32 k = 0; k < kept_list_count_; ++k) {
        const KeptList& kept = kept_lists_[k];
        if (!kept.bptr_chain) {
            keep_list_nodes(kept.head, false);
            continue;
        }
        u32 bptr = 0;
        mem.read32(kept.head, bptr);
        for (u32 n = 0; bptr != 0 && n < 4096; ++n) {
            const u64 node = static_cast<u64>(bptr) << 2;
            if (node + 4 > mem.ram_size) {
                break;
            }
            keep_block_holding(static_cast<u32>(node));
            if (!mem.read32(static_cast<u32>(node), bptr)) {
                break;
            }
        }
    }
    for (const SemWaitQueue& q : sem_queues_) {
        keep_block_holding(q.addr);
    }
    for (const ReplyHandler& h : reply_handlers_) {
        if (h.port != 0) {
            keep_block_holding(h.port);
        }
    }
    for (u32 i = 0; i < patches_.size(); ++i) {
        keep_block_holding(patches_.at(i).function);
        keep_block_holding(patches_.at(i).replaced);
    }
    for (const u32 function : retired_) {
        keep_block_holding(function);
    }
    for (const Keeper& k : keepers_) {
        if (k.keep != nullptr) {
            k.keep(k.ctx);
        }
    }
}

// The message ports among the program's blocks stay, deaf: what still sends
// to one queues on it and signals no task.
void Exec::keep_deaf_ports(u32 id) {
    Bus b(*m_);
    for (u32 i = 0; i < program_blocks_.size(); ++i) {
        ProgramBlock& block = program_blocks_[i];
        if (block.program == id && block.bytes == round8(MP_SIZE) &&
            b.r8(block.addr + LN_TYPE) == NT_MSGPORT) {
            b.w8(block.addr + mp_Flags, PA_IGNORE);
            b.w32(block.addr + mp_SigTask, 0);
            block.keep = true;
        }
    }
}

void Exec::free_program_blocks(u32 id, bool keep_ports) {
    mark_kept_blocks();
    if (keep_ports) {
        keep_deaf_ports(id);
    }
    u32 kept = 0;
    for (u32 i = 0; i < program_blocks_.size();) {
        if (program_blocks_[i].program == id && program_blocks_[i].keep) {
            erase_program_block(i);
            ++kept;
        } else {
            ++i;
        }
    }
    u32 freed = 0;
    u64 freed_bytes = 0;
    // A library's release may free other blocks, and so drop their records:
    // each round looks the next block up again.
    for (;;) {
        u32 i = 0;
        while (i < program_blocks_.size() && program_blocks_[i].program != id) {
            ++i;
        }
        if (i == program_blocks_.size()) {
            break;
        }
        const ProgramBlock block = program_blocks_[i];
        erase_program_block(i);
        ++freed;
        freed_bytes += block.bytes;
        if (block.release == 0) {
            free(block.addr, block.bytes);
        } else {
            const Releaser& r = releasers_[block.release];
            r.fn(r.ctx, block.addr);
        }
    }
    if (freed != 0 || kept != 0) {
        LogLine().text("exec: freed ").dec(freed).text(" blocks, ").dec(static_cast<u32>(freed_bytes))
            .text(" bytes, of an ended program; kept ").dec(kept).send();
    }
}

}
