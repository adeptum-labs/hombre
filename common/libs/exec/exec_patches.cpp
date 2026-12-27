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

namespace {

const char* bypass_reason(Bypass why) {
    switch (why) {
    case Bypass::NoStack: return "no stack";
    case Bypass::Scheduler: return "scheduler";
    case Bypass::TooDeep: return "nested too deep";
    case Bypass::RunEnded: return "run ended";
    case Bypass::Count: break;
    }
    return "?";
}

}

bool Exec::function_set_within(u32 lo, u32 hi) const {
    return patches_.references(lo, hi) ||
           std::any_of(retired_.begin(), retired_.end(),
                       [&](u32 function) { return function >= lo && function < hi; });
}

Exec::VectorStub* Exec::stub_of(u32 vec) {
    for (u32 i = 0; i < stub_count_; ++i) {
        if (stubs_[i].vector == vec) {
            return &stubs_[i];
        }
    }
    return nullptr;
}

u32 Exec::vector_stub(u32 vec) const {
    for (u32 i = 0; i < stub_count_; ++i) {
        if (stubs_[i].vector == vec) {
            return stubs_[i].stub;
        }
    }
    return 0;
}

u32 Exec::vector_of_stub(u32 at) const {
    for (u32 i = 0; i < stub_count_; ++i) {
        if (stubs_[i].stub == at) {
            return stubs_[i].vector;
        }
    }
    return at;
}

void Exec::take_patches_off(u32 program) {
    Bus b(*m_);
    bool taken = true;
    // Taking one off can bring another of the program's to the top.
    while (taken) {
        taken = false;
        for (u32 i = patches_.size(); i > 0 && !taken; --i) {
            const PatchRecord record = patches_.at(i - 1);
            if (record.program != program ||
                b.r16(record.vector) != native::kJmpAbsL ||
                b.r32(record.vector + 2) != record.function) {
                continue;
            }
            LogLine().text("exec: taking a patch off ").hex(record.vector).send();
            // A task may be inside the patch: its code stays loaded.
            retired_.push_back(record.function);
            patches_.erase(&patches_.at(i - 1));
            write_vector(record.library, record.vector, record.replaced);
            taken = true;
        }
    }
}

void Exec::forget_vectors(u32 lo, u32 hi) {
    patches_.drop_vectors(lo, hi);
    u32 kept = 0;
    for (u32 i = 0; i < stub_count_; ++i) {
        if (stubs_[i].vector < lo || stubs_[i].vector >= hi) {
            stubs_[kept++] = stubs_[i];
        }
    }
    stub_count_ = kept;
}

u32 Exec::set_vector(u32 lib, u32 vec, u32 function, u32 program, u32 task) {
    Bus b(*m_);
    const u32 w0 = b.r16(vec);
    if (!b.ok()) {
        return 0;
    }
    u32 old = 0;
    if (w0 == native::kJmpAbsL) {
        old = b.r32(vec + 2);
    } else if ((w0 & 0xF000u) == native::kALine) {
        old = ExecOps::stand_in(*this, b, vec);
    } else {
        LogLine().text("exec: SetFunction of an unknown vector at ").hex(vec).send();
    }
    if (old == 0) {
        return 0;
    }
    if (patches_.full() && !patches_.undoes(vec, function, old)) {
        LogLine().text("exec: SetFunction refused: patch list full").send();
        return 0;
    }
    patches_.note({vec, function, old, program, task, lib});
    write_vector(lib, vec, function);
    return old;
}

const FunctionDef* Exec::def_of(u32 vec) const {
    for (u32 i = 0; i < kGates; ++i) {
        if (slots_[i].vector == vec) {
            return kExecGates[i];
        }
    }
    return nullptr;
}

u32 Exec::library_base(const char* name) {
    if (m_ == nullptr || name == nullptr) {
        return 0;
    }
    Bus b(*m_);
    return find_name(b, base_ + LibList, name);
}

i32 Exec::run_target(u32 target, HombreRegs& regs) {
    CpuState& cpu = m_->cpu;
    const CpuState caller = cpu;
    for (u32 i = 0; i < 8; ++i) {
        cpu.d[i] = regs.d[i];
        if (i < 7) {
            cpu.a[i] = regs.a[i];
        }
    }
    cpu.sr = static_cast<u16>((cpu.sr & ~0x1Fu) | (regs.ccr & 0x1Fu));
    u32 at = 0;
    u16 line = 0;
    bool ran = false;
    ++call_depth_;
    if (ExecOps::native_line(*this, target, at, line)) {
        ran = ExecOps::call_aline(*this, at, static_cast<u16>(line & 0x0FFFu)) &&
              cpu.exit == caller.exit;
    } else {
        ran = m_->jit->call_guest(target, kGuestCallBlocks) == ExitReason::Returned;
    }
    --call_depth_;
    for (u32 i = 0; i < 8; ++i) {
        regs.d[i] = cpu.d[i];
        if (i < 7) {
            regs.a[i] = cpu.a[i];
        }
    }
    regs.ccr = cpu.sr & 0x1Fu;
    // A run that ended stays ended, as it did.
    const ExitReason exit = cpu.exit;
    const u32 trap = cpu.trap_number;
    const u32 fault = cpu.fault_addr;
    cpu = caller;
    if (!ran) {
        cpu.exit = exit;
        cpu.trap_number = trap;
        cpu.fault_addr = fault;
        return HOMBRE_E_FAILED;
    }
    return HOMBRE_OK;
}

i32 Exec::run_for_patch(u32 target, u32 vec, HombreRegs& regs) {
    const u32 original = vector_stub(vec);
    // A patch starts with no exit set: one here ended a call the patch
    // made.
    if (m_->cpu.exit != ExitReason::None) {
        // No 68000 code starts for a run that has ended; a function that
        // starts none still runs, so that cleanup frees what it holds.
        const FunctionDef* def = def_of(vec);
        if (def == nullptr || !def->guest_free || original == 0) {
            regs.d[0] = def != nullptr ? def->failure : 0;
            return HOMBRE_E_FAILED;
        }
        const ExitReason ended = m_->cpu.exit;
        m_->cpu.exit = ExitReason::None;
        const i32 status = run_target(original, regs);
        m_->cpu.exit = ended;
        return status == HOMBRE_OK ? HOMBRE_RAN_ORIGINAL : status;
    }
    u32 at = 0;
    u16 line = 0;
    Bypass why = Bypass::Count;
    const bool native_code = ExecOps::native_line(*this, target, at, line);
    if (native_code ? host_stack_short(*m_) : refused(target, why)) {
        if (original == 0 || host_stack_short(*m_)) {
            return HOMBRE_E_FAILED;
        }
        const i32 status = run_target(original, regs);
        return status == HOMBRE_OK ? HOMBRE_RAN_ORIGINAL : status;
    }
    return run_target(target, regs);
}

i32 Exec::patch_call_old(const NativePatch& patch, u32 outside, HombreRegs& regs) {
    // The call carries on the caller's own request, and claims as it would.
    const u32 inside = internal_calls_;
    internal_calls_ = outside;
    const i32 status = run_for_patch(patch.replaced, patch.vector, regs);
    internal_calls_ = inside;
    return status;
}

i32 Exec::patch_call(u32 library, i32 offset, HombreRegs& regs) {
    Bus b(*m_);
    const u32 down = 0u - static_cast<u32>(offset);
    if (library == 0 || offset >= 0 || (offset & 1) != 0 ||
        down > b.r16(library + LIB_NEGSIZE) || !b.ok()) {
        return HOMBRE_E_VECTOR;
    }
    return run_for_patch(library - down, library - down, regs);
}

void Exec::write_vector(u32 lib, u32 vec, u32 function) {
    Bus b(*m_);
    const VectorStub* stands = stub_of(vec);
    if (stands != nullptr && stands->stub == function) {
        b.w32(vec, stands->original);
        b.w16(vec + 4, stands->tail);
    } else {
        b.w16(vec, native::kJmpAbsL);
        b.w32(vec + 2, function);
    }
    b.w8(lib + LIB_FLAGS, static_cast<u8>(b.r8(lib + LIB_FLAGS) | LIBF_CHANGED));
    ExecOps::sum_library(b, lib);
    m_->jit->flush();
}

// --- library calls through the patches -----------------------------------

bool Exec::call_library(u32 base, u32 lvo, const LibraryCall& args, u32& d0, bool endless) {
    if (m_ == nullptr || base == 0 || leave_if_removed()) {
        return false;
    }
    Bus b(*m_);
    // A native function takes the path with its own limits.
    u32 target = 0;
    u16 line = 0;
    Bypass why = Bypass::Count;
    if (!ExecOps::native_line(*this, base - lvo, target, line) && refused(base - lvo, why)) {
        LogLine().text("exec: library call refused: ").text(bypass_reason(why)).send();
        return false;
    }
    return ExecOps::call_vector(*this, b, base, lvo, args, d0, "library", true, nullptr,
                                endless ? ~0ull : kGuestCallBlocks);
}

bool Exec::refused(u32 vec, Bypass& why) const {
    u32 target = 0;
    u16 line = 0;
    const bool native_code = ExecOps::native_line(*this, vec, target, line);
    // A native needs no 68000 stack and one level of nesting, 68000 code a
    // run of its own.
    const bool deep = call_depth_ + (native_code ? 0 : 2) >= kMaxCallDepth;
    if (native::run_ended(*m_)) {
        why = Bypass::RunEnded;
    } else if (sched_busy_ != 0) {
        why = Bypass::Scheduler;
    } else if (deep || host_stack_short(*m_)) {
        why = Bypass::TooDeep;
    } else if (!native_code && !has_stack_room()) {
        why = Bypass::NoStack;
    } else {
        return false;
    }
    return true;
}

bool Exec::has_stack_room() const {
    const u32 sp = m_->cpu.a[7];
    u32 word = 0;
    if (sp < kPatchStackRoom || (sp & 1) != 0 ||
        !m_->mem.read32(sp - kPatchStackRoom, word) || !m_->mem.read32(sp - 4, word)) {
        return false;
    }
    // Inside the stack the task declares, the room must be inside it too,
    // and so it must be inside the supervisor stack exec gave the task.
    u32 lower = 0;
    u32 upper = 0;
    const bool in_task =
        task_ == 0 || !m_->mem.read32(task_ + TC_SPLOWER, lower) ||
        !m_->mem.read32(task_ + TC_SPUPPER, upper) || sp <= lower || sp > upper ||
        sp - kPatchStackRoom >= lower;
    return in_task && !overflows_supervisor_stack(sp, kPatchStackRoom);
}

CallResult Exec::call_patched(const FunctionSlot& slot, const FunctionDef& f, u32 base,
                              const LibraryCall& regs) {
    Bus b(*m_);
    Bypass why = Bypass::Count;
    if (refused(slot.vector, why)) {
        ++bypasses_[static_cast<u32>(why)];
        const u8 bit = static_cast<u8>(1u << static_cast<u32>(why));
        if ((slot.logged & bit) == 0) {
            slot.logged = static_cast<u8>(slot.logged | bit);
            char library[kMaxName];
            const bool named = b.string(b.r32(base + LN_NAME), library, sizeof library);
            LogLine().text("exec: ").text(named ? library : "?").text(" ").text(f.name)
                .text(" patched, original run: ").text(bypass_reason(why)).send();
        }
        return {CallState::Refused, 0, 0};
    }
    // The run gets a clean CPU state and a budget of its own, and the
    // caller's come back after it: a patch may run in a native, or while the
    // exit of an ended command is still to be reported.
    CpuState& cpu = m_->cpu;
    m68k::Jit& jit = *m_->jit;
    const ExitReason exit = cpu.exit;
    const u32 pc = cpu.pc;
    const u32 trap = cpu.trap_number;
    const u32 fault = cpu.fault_addr;
    cpu.exit = ExitReason::None;
    cpu.trap_number = 0;
    cpu.fault_addr = 0;
    const u32 depth = jit.run_depth();
    const u64 budget = jit.block_budget();
    jit.set_block_budget(kGuestCallBlocks);
    u32 d0 = 0;
    u32 d1 = 0;
    bool ran = false;
    {
        const InternalCall inside(*this);
        switch_hold_ += depth == 0 ? 1 : 0;
        ran = ExecOps::call_vector(*this, b, base, base - slot.vector, regs, d0, "library",
                                   true, &d1);
        switch_hold_ -= depth == 0 ? 1 : 0;
    }
    const u64 used = kGuestCallBlocks - jit.block_budget();
    jit.set_block_budget(ran && used < budget ? budget - used : ran ? 0 : budget);
    // A monitor ending the task's own 68000 code goes on to end it.
    const bool stopping = !ran && cpu.exit == ExitReason::Stopped && depth != 0;
    if (!ran && !stopping) {
        // The call's bus stopped with the run.
        Bus names(*m_);
        char library[kMaxName];
        const bool named = names.string(names.r32(base + LN_NAME), library, sizeof library);
        LogLine().text("exec: patch on ").text(named ? library : "?").text(" ").text(f.name)
            .text(" ended with ").text(m68k::exit_reason_name(cpu.exit)).text(" at ").hex(cpu.pc)
            .text(" address ").hex(cpu.fault_addr).send();
        quarantine(slot, base);
    }
    cpu.exit = stopping ? ExitReason::Stopped : exit;
    cpu.pc = pc;
    cpu.trap_number = trap;
    cpu.fault_addr = fault;
    if (!ran) {
        return {CallState::Failed, f.failure, 0};
    }
    return {CallState::Ran, d0, f.result_d1 ? d1 : 0};
}

void Exec::quarantine(const FunctionSlot& slot, u32 base) {
    take_vector_back(slot, base);
    // A patched allocator and its patched free function belong together:
    // one left on would meet blocks the other side never made. A group is
    // the functions that share one kind of block, closed by kGates. AllocAbs
    // makes the blocks FreeMem frees, so it goes with AllocMem and FreeMem.
    constexpr Gate kGroups[][5] = {
        {kGateAllocMem, kGateFreeMem, kGateAllocAbs, kGates, kGates},
        {kGateAllocVec, kGateFreeVec, kGates, kGates, kGates},
        {kGateAllocEntry, kGateFreeEntry, kGates, kGates, kGates},
        {kGateAllocate, kGateDeallocate, kGates, kGates, kGates},
        {kGateAllocTrap, kGateFreeTrap, kGates, kGates, kGates},
        {kGateCreatePool, kGateDeletePool, kGateAllocPooled, kGateFreePooled, kGates},
        {kGateAllocSignal, kGateFreeSignal, kGates, kGates, kGates}};
    for (const auto& group : kGroups) {
        bool member = false;
        for (const Gate gate : group) {
            member = member || (gate != kGates && &slot == &slots_[gate]);
        }
        for (const Gate other : group) {
            if (member && other != kGates && &slot != &slots_[other] && patched(slots_[other])) {
                LogLine().text("exec: patch on ").text(kExecGates[other]->name)
                    .text(" taken off with it").send();
                take_vector_back(slots_[other], base_);
            }
        }
    }
}

void Exec::take_vector_back(const FunctionSlot& slot, u32 base) {
    if (const VectorStub* stands = stub_of(slot.vector)) {
        write_vector(base, slot.vector, stands->stub);
        return;
    }
    // Written over without SetFunction.
    Bus b(*m_);
    b.w32(slot.vector, slot.original);
    m_->jit->flush();
}

}
