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

#include "exec/exec.hpp"

using hombre::m68k::Machine;

// One call of a patch, as the patch sees it.
struct HombreCall {
    hombre::Exec* exec;
    const hombre::NativePatch* patch;
    hombre::u32 outside;  // the internal call count around the patch
};

namespace hombre {

namespace {

// The exec the interface installs on: the last one set up.
Exec* g_patched_exec = nullptr;

i32 install(const HombrePatchDesc* d, u32* handle, u32* old_fn) {
    if (g_patched_exec == nullptr || d == nullptr || handle == nullptr || old_fn == nullptr ||
        d->size < sizeof(HombrePatchDesc) || d->fn == nullptr || d->flags != 0) {
        return HOMBRE_E_ARGS;
    }
    return g_patched_exec->install_patch(*d, *handle, *old_fn);
}

i32 remove(u32 handle) {
    return g_patched_exec == nullptr ? HOMBRE_E_HANDLE : g_patched_exec->remove_patch(handle);
}

i32 call_old(HombreCall* call, HombreRegs* regs) {
    if (call == nullptr || regs == nullptr) {
        return HOMBRE_E_ARGS;
    }
    return call->exec->patch_call_old(*call->patch, call->outside, *regs);
}

i32 call_library(HombreCall* call, u32 library, i32 offset, HombreRegs* regs) {
    if (call == nullptr || regs == nullptr) {
        return HOMBRE_E_ARGS;
    }
    return call->exec->patch_call(library, offset, *regs);
}

uint8_t* guest_bytes(HombreCall* call, u32 addr, u32 length) {
    return call == nullptr ? nullptr : call->exec->guest_pointer(addr, length);
}

u32 find_library(const char* name) {
    return g_patched_exec == nullptr ? 0 : g_patched_exec->library_base(name);
}

constexpr HombrePatchApi kApi{HOMBRE_PATCH_ABI, sizeof(HombrePatchApi), install, remove,
                              call_old, call_library, guest_bytes, find_library};

}  // namespace

void Exec::bind_patch_api() { g_patched_exec = this; }

i32 Exec::install_patch(const HombrePatchDesc& d, u32& handle, u32& old_fn) {
    native::Bus b(*m_);
    const u32 down = 0u - static_cast<u32>(d.offset);
    if (d.library == 0 || d.offset >= 0 || (d.offset & 1) != 0 ||
        down > b.r16(d.library + ndk::LIB_NEGSIZE) || !b.ok()) {
        return HOMBRE_E_VECTOR;
    }
    // A slot is never reused: a caller may still be in the stub of a patch
    // that came off.
    if (native_patch_count_ == kMaxNativePatches || patches_.full()) {
        return HOMBRE_E_FULL;
    }
    const u32 stub = raw_alloc(4, ndk::MEMF_PUBLIC);
    if (stub == 0) {
        return HOMBRE_E_FAILED;
    }
    b.w16(stub, static_cast<u16>(native::kALine | patch_native_id_));
    b.w16(stub + 2, native::kRts);
    NativePatch& patch = native_patches_[native_patch_count_];
    patch = NativePatch{d.fn, d.user, d.library, d.library - down, stub, 0, {}};
    for (u32 i = 0; d.name != nullptr && d.name[i] != '\0' && i + 1 < NativePatch::kName; ++i) {
        patch.name[i] = d.name[i];
    }
    m_->jit->flush();
    // Owned by no program, whatever code the processor was last in.
    patch.replaced = set_vector(d.library, patch.vector, stub, 0, 0);
    if (patch.replaced == 0) {
        raw_free(stub, 4);
        return HOMBRE_E_VECTOR;
    }
    handle = ++native_patch_count_;
    old_fn = patch.replaced;
    LogLine().text("exec: patch ").text(patch.name).text(" installed at ").hex(patch.vector)
        .send();
    return HOMBRE_OK;
}

void Exec::run_native_patch(Machine& m) {
    const u32 stub = m.cpu.pc - 2;
    const NativePatch* patch = nullptr;
    for (u32 i = 0; i < native_patch_count_; ++i) {
        if (native_patches_[i].stub == stub) {
            patch = &native_patches_[i];
        }
    }
    if (patch == nullptr) {
        LogLine().text("exec: no patch at ").hex(stub).send();
        m.cpu.trap_number = 10;
        m.cpu.exit = m68k::ExitReason::Unimplemented;
        return;
    }
    if (patch->removed) {
        // In a block the old function simply takes the stub's place.
        if (!m.jit->continue_at(patch->replaced)) {
            HombreRegs passed{};
            for (u32 i = 0; i < 8; ++i) {
                passed.d[i] = m.cpu.d[i];
                passed.a[i] = m.cpu.a[i];
            }
            passed.ccr = m.cpu.sr & 0x1Fu;
            if (run_for_patch(patch->replaced, patch->vector, passed) >= 0) {
                for (u32 i = 0; i < 8; ++i) {
                    m.cpu.d[i] = passed.d[i];
                    if (i < 7) {
                        m.cpu.a[i] = passed.a[i];
                    }
                }
            }
        }
        return;
    }
    HombreRegs regs{};
    for (u32 i = 0; i < 8; ++i) {
        regs.d[i] = m.cpu.d[i];
        regs.a[i] = m.cpu.a[i];
    }
    regs.ccr = m.cpu.sr & 0x1Fu;
    HombreCall call{this, patch, internal_calls_};
    {
        // What the patch allocates is its own, not the calling program's.
        const InternalCall inside(*this);
        patch->fn(&call, &regs, patch->user);
    }
    for (u32 i = 0; i < 8; ++i) {
        m.cpu.d[i] = regs.d[i];
        if (i < 7) {
            m.cpu.a[i] = regs.a[i];
        }
    }
    m.cpu.sr = static_cast<u16>((m.cpu.sr & ~0x1Fu) | (regs.ccr & 0x1Fu));
}

uint8_t* Exec::guest_pointer(u32 addr, u32 length) {
    const u32 at = native::guest_address(*m_, addr);
    return m_->mem.range_ok(at, length) ? m_->mem.base + at : nullptr;
}

i32 Exec::remove_patch(u32 handle) {
    if (handle == 0 || handle > native_patch_count_ || native_patches_[handle - 1].removed) {
        return HOMBRE_E_HANDLE;
    }
    NativePatch& patch = native_patches_[handle - 1];
    patch.removed = true;
    native::Bus b(*m_);
    // On top of its vector the patch comes off; under another it stays in
    // the chain and passes calls on.
    if (b.r16(patch.vector) == native::kJmpAbsL && b.r32(patch.vector + 2) == patch.stub) {
        u32 replaced = patch.replaced;
        for (u32 i = patches_.size(); i > 0; --i) {
            const PatchRecord& record = patches_.at(i - 1);
            if (record.vector == patch.vector && record.function == patch.stub) {
                replaced = record.replaced;
                patches_.erase(&record);
                break;
            }
        }
        write_vector(patch.library, patch.vector, replaced);
    }
    LogLine().text("exec: patch ").text(patch.name).text(" removed").send();
    return HOMBRE_OK;
}

}  // namespace hombre

extern "C" const HombrePatchApi* hombre_patch_api(uint32_t version) {
    return version == HOMBRE_PATCH_ABI ? &hombre::kApi : nullptr;
}
