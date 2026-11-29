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

// SetFunction and the record of the patches it put on.

#include "exec_rig.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

constexpr u32 kPatchA = 0x3000;
constexpr u32 kPatchB = 0x3010;
constexpr u32 kPatchC = 0x3020;
constexpr u32 kCaller = 0x2000;
constexpr u32 kOffset = 30;

void native_seven(void*, Machine& m) {
    m.cpu.d[0] = 7;
}

// A library with one native function at -30, and the code of three patches
// that answer 1, 2 and 3.
struct Patched {
    Rig r;
    u32 lib = 0;
    u32 vec = 0;

    Patched() {
        const NativeVector fns[] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                    {nullptr, nullptr}, {native_seven, "Seven"}};
        lib = g_exec.make_native_library("patched.library", kHombreLibVersion, fns, 5);
        CHECK(lib != 0);
        vec = lib - kOffset;
        r.code(kPatchA, {0x7001, 0x4E75});  // MOVEQ #1,D0 ; RTS
        r.code(kPatchB, {0x7002, 0x4E75});
        r.code(kPatchC, {0x7003, 0x4E75});
    }

    u32 set(u32 function, u32 offset = kOffset) {
        r.cpu().a[1] = lib;
        r.cpu().a[0] = 0 - offset;
        r.cpu().d[0] = function;
        CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
        return r.cpu().d[0];
    }

    u32 answer() {
        CHECK_EQ(r.call(lib, kOffset), ExitReason::Halt);
        return r.cpu().d[0];
    }

    bool original() const {
        return (r.get16(vec) & 0xF000u) == 0xA000u && r.get16(vec + 2) == 0x4E75u;
    }
};

void set_function_returns_what_was_there() {
    Patched p;
    const u32 stub = p.set(kPatchA);
    CHECK(stub != 0);
    CHECK_EQ(p.r.get16(stub + 2), 0x4E75u);
    CHECK_EQ(p.set(kPatchB), kPatchA);
    CHECK_EQ(p.answer(), 2u);
    CHECK_EQ(g_exec.patch_records(), 2u);
    CHECK_EQ(g_exec.vector_stub(p.vec), stub);
}

void restoring_brings_the_a_line_back() {
    Patched p;
    const u32 word = p.r.get16(p.vec);
    const u32 stub = p.set(kPatchA);
    CHECK(!p.original());
    CHECK_EQ(p.set(stub), kPatchA);
    CHECK(p.original());
    CHECK_EQ(p.r.get16(p.vec), word);
    CHECK_EQ(g_exec.patch_records(), 0u);
    CHECK_EQ(p.answer(), 7u);
}

// A program under another patch restores what it replaced, sees the other
// program's patch come back, and puts that one back.
void removal_idiom_under_another_patch() {
    Patched p;
    const u32 stub = p.set(kPatchA);
    CHECK_EQ(p.set(kPatchB), kPatchA);
    CHECK_EQ(p.set(stub), kPatchB);
    CHECK_EQ(p.set(kPatchB), stub);
    CHECK_EQ(p.r.get32(p.vec + 2), kPatchB);
    CHECK_EQ(g_exec.patch_records(), 2u);
}

void chain_removed_last_first() {
    Patched p;
    const u32 stub = p.set(kPatchA);
    p.set(kPatchB);
    p.set(kPatchC);
    CHECK_EQ(p.set(kPatchB), kPatchC);
    CHECK_EQ(p.set(kPatchA), kPatchB);
    CHECK_EQ(p.set(stub), kPatchA);
    CHECK(p.original());
    CHECK_EQ(g_exec.patch_records(), 0u);
}

void toggling_leaves_no_record() {
    Patched p;
    const u32 stub = p.set(kPatchA);
    p.set(stub);
    const u32 free_before = g_exec.free_bytes();
    for (u32 i = 0; i < 2000; ++i) {
        CHECK_EQ(p.set(kPatchA), stub);
        CHECK_EQ(p.set(stub), kPatchA);
    }
    CHECK_EQ(g_exec.patch_records(), 0u);
    CHECK_EQ(g_exec.free_bytes(), free_before);
}

void refusals_leave_the_vector_alone() {
    Patched p;
    const u32 word = p.r.get32(p.vec);
    const u32 neg = p.r.get16(p.lib + LIB_NEGSIZE);
    g_lines.clear();
    CHECK_EQ(p.set(0), 0u);
    CHECK_EQ(g_lines.size(), 1u);
    CHECK_EQ(p.set(kPatchA, neg + 6), 0u);
    CHECK_EQ(p.set(kPatchA, kOffset - 1), 0u);
    CHECK_EQ(g_lines.size(), 3u);
    CHECK_EQ(p.r.get32(p.vec), word);
    CHECK_EQ(g_exec.patch_records(), 0u);
}

void a_full_list_refuses_new_patches_only() {
    Patched p;
    u32 last = p.set(0x00100000);
    for (u32 i = 1; i < 1024; ++i) {
        last = 0x00100000 + (i - 1) * 2;
        CHECK_EQ(p.set(0x00100000 + i * 2), last);
    }
    CHECK_EQ(g_exec.patch_records(), 1024u);
    const u32 top = 0x00100000 + 1023 * 2;
    g_lines.clear();
    CHECK_EQ(p.set(0x00200000), 0u);
    CHECK(logged_containing("exec: SetFunction refused"));
    CHECK_EQ(p.r.get32(p.vec + 2), top);
    // Taking the top patch off still works.
    CHECK_EQ(p.set(last), top);
    CHECK_EQ(g_exec.patch_records(), 1023u);
}

void code_stays_while_a_record_names_it() {
    Patched p;
    CHECK(!g_exec.function_set_within(kPatchA, kPatchA + 4));
    const u32 stub = p.set(kPatchA);
    CHECK(g_exec.function_set_within(kPatchA, kPatchA + 4));
    CHECK(g_exec.function_set_within(stub, stub + 4));
    p.set(kPatchB);
    p.set(stub);  // out of order: the records stay
    CHECK(g_exec.function_set_within(kPatchA, kPatchA + 4));
    CHECK(g_exec.function_set_within(kPatchB, kPatchB + 4));
}

void freeing_a_library_drops_its_records() {
    Patched p;
    p.set(kPatchA);
    CHECK_EQ(g_exec.patch_records(), 1u);
    const u32 neg = p.r.get16(p.lib + LIB_NEGSIZE);
    const u32 pos = p.r.get16(p.lib + LIB_POSSIZE);
    g_exec.raw_free(p.lib - neg, neg + pos);
    CHECK_EQ(g_exec.patch_records(), 0u);
    CHECK_EQ(g_exec.vector_stub(p.vec), 0u);
}

void make_functions_over_a_patched_base_drops_records() {
    Patched p;
    p.set(kPatchA);
    p.set(kPatchB, 6);
    CHECK_EQ(g_exec.patch_records(), 2u);
    p.r.put32(kData, kPatchC);
    p.r.put32(kData + 4, 0xFFFFFFFF);
    p.r.cpu().a[0] = p.lib;
    p.r.cpu().a[1] = kData;
    p.r.cpu().a[2] = 0;
    CHECK_EQ(p.r.exec(exec_lvo::MakeFunctions), ExitReason::Halt);
    // Only the vector at -6 was made again.
    CHECK_EQ(g_exec.patch_records(), 1u);
    CHECK_EQ(g_exec.vector_stub(p.lib - 6), 0u);
    CHECK(g_exec.vector_stub(p.vec) != 0);
}

void a_translated_caller_runs_the_new_target() {
    Patched p;
    p.r.code(kCaller, {0x4EAE, disp(kOffset), 0x4EF8, 0x0400});
    g_jit.flush();
    p.r.cpu().a[6] = p.lib;
    CHECK_EQ(p.r.go(kCaller), ExitReason::Halt);
    CHECK_EQ(p.r.cpu().d[0], 7u);
    LibraryCall args;
    args.a[1] = p.lib;
    args.a[0] = 0 - kOffset;
    args.d[0] = kPatchA;
    u32 old = 0;
    CHECK(g_exec.call_library(p.r.base(), exec_lvo::SetFunction, args, old));
    p.r.cpu().a[6] = p.lib;
    CHECK_EQ(p.r.go(kCaller), ExitReason::Halt);
    CHECK_EQ(p.r.cpu().d[0], 1u);
}

}  // namespace

int main() {
    set_function_returns_what_was_there();
    restoring_brings_the_a_line_back();
    removal_idiom_under_another_patch();
    chain_removed_last_first();
    toggling_leaves_no_record();
    refusals_leave_the_vector_alone();
    a_full_list_refuses_new_patches_only();
    code_stays_while_a_record_names_it();
    freeing_a_library_drops_its_records();
    make_functions_over_a_patched_base_drops_records();
    a_translated_caller_runs_the_new_target();
    return check::finish("test_patch_registry");
}
