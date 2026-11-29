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

// Patches seen by what the libraries do for themselves.

#include "all_libs_rig.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

// An AllocMem patch that counts, and passes the call on or answers.
struct Probe {
    u32 calls = 0;
    bool pass = true;
    u32 answer = 0;
};

void probe_alloc(HombreCall* call, HombreRegs* regs, void* user) {
    Probe& probe = *static_cast<Probe*>(user);
    ++probe.calls;
    if (probe.pass) {
        hombre_patch_api(HOMBRE_PATCH_ABI)->call_old(call, regs);
    } else {
        regs->d[0] = probe.answer;
    }
}

void install_probe(Rig& r, Probe& probe) {
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), r.base(),
                               -static_cast<i32>(exec_lvo::AllocMem), 0, probe_alloc, &probe,
                               "probe"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
}

u32 library(const char* name) {
    const u32 base = g_exec.library_base(name);
    CHECK(base != 0);
    return base;
}

u32 allocate_tag_items(Rig& r) {
    r.cpu().d[0] = 4;
    CHECK_EQ(r.call(library("utility.library"), utility_lvo::AllocateTagItems),
             ExitReason::Halt);
    return r.cpu().d[0];
}

u32 alloc_bitmap(Rig& r) {
    r.cpu().d[0] = 32;
    r.cpu().d[1] = 16;
    r.cpu().d[2] = 2;
    r.cpu().d[3] = 0;
    r.cpu().a[0] = 0;
    CHECK_EQ(r.call(library("graphics.library"), graphics_lvo::AllocBitMap),
             ExitReason::Halt);
    return r.cpu().d[0];
}

u32 alloc_file_info(Rig& r) {
    r.cpu().d[1] = DOS_FIB;
    r.cpu().d[2] = 0;
    CHECK_EQ(r.call(library("dos.library"), dos_lvo::AllocDosObject), ExitReason::Halt);
    return r.cpu().d[0];
}

void library_allocations_go_through_alloc_mem() {
    Rig r;
    make_every_library(r);
    Probe probe;
    install_probe(r, probe);
    u32 seen = 0;
    CHECK(allocate_tag_items(r) != 0);
    CHECK(probe.calls > seen);
    seen = probe.calls;
    CHECK(alloc_bitmap(r) != 0);
    CHECK(probe.calls > seen);
    seen = probe.calls;
    CHECK(alloc_file_info(r) != 0);
    CHECK(probe.calls > seen);
}

// A patch that gives nothing, or nonsense, is out of memory to the library.
void a_failing_alloc_mem_patch_fails_the_call_cleanly() {
    for (const u32 answer : {0u, 1u, 0x1235u, 0xFFFFFFF8u, kTestGuestBytes - 8}) {
        Rig r;
        make_every_library(r);
        Probe probe;
        probe.pass = false;
        probe.answer = answer;
        install_probe(r, probe);
        CHECK_EQ(allocate_tag_items(r), 0u);
        CHECK_EQ(alloc_bitmap(r), 0u);
        CHECK_EQ(alloc_file_info(r), 0u);
        CHECK(probe.calls >= 3);
        CHECK_EQ(g_exec.alloc_mem(64, 0), 0u);
    }
}

// An AllocVec as exec lays it out: the size in the longword before the
// block, which therefore sits four bytes past an AllocMem boundary.
void answer_offset_block(HombreCall*, HombreRegs* regs, void* user) {
    regs->d[0] = *static_cast<u32*>(user) + 4;
}

void a_longword_aligned_alloc_vec_block_is_taken() {
    Rig r;
    u32 block = g_exec.raw_alloc(64, MEMF_PUBLIC);
    CHECK(block != 0);
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), r.base(),
                               -static_cast<i32>(exec_lvo::AllocVec), 0, answer_offset_block,
                               &block, "offset vec"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
    CHECK_EQ(g_exec.alloc_vec(32, MEMF_PUBLIC), block + 4);
}

}  // namespace

int main() {
    a_longword_aligned_alloc_vec_block_is_taken();
    library_allocations_go_through_alloc_mem();
    a_failing_alloc_mem_patch_fails_the_call_cleanly();
    return check::finish("test_patch_libs");
}
