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

#include "exec.hpp"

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

constexpr HombrePatchApi kApi{HOMBRE_PATCH_ABI, sizeof(HombrePatchApi), install,
                              nullptr, nullptr, nullptr, nullptr, nullptr};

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
    const u32 stub = alloc(4, ndk::MEMF_PUBLIC);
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
        free(stub, 4);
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

}  // namespace hombre

extern "C" const HombrePatchApi* hombre_patch_api(uint32_t version) {
    return version == HOMBRE_PATCH_ABI ? &hombre::kApi : nullptr;
}
