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

}
