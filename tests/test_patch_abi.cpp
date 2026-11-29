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

// The x86-64 patch interface of abi/hombre_patch.h.

#include "exec_rig.hpp"
#include "abi/hombre_patch.h"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

extern "C" unsigned abi_c_check(void);

namespace {

constexpr u32 kVectors = 5;
constexpr u32 kTripleSlot = 4;  // -30

void native_triple(void*, Machine& m) {
    m.cpu.d[0] = m.cpu.d[1] * 3;
}

constexpr FunctionDef kTriple{30, "Triple", native_triple, 1, {Reg::D1}, false, 0xDEAD, true};

// A library with a gated function and its C++ side.
struct Gated {
    Rig r;
    FunctionSlot slots[kVectors];
    u32 lib = 0;

    Gated() {
        const NativeVector fns[kVectors] = {{nullptr, nullptr}, {nullptr, nullptr},
                                            {nullptr, nullptr}, {nullptr, nullptr},
                                            {native_triple, "Triple"}};
        lib = g_exec.make_native_library("gated.library", kHombreLibVersion, fns, kVectors,
                                         nullptr, LIB_SIZE, slots);
        CHECK(lib != 0);
    }

    // gate: Triple
    u32 triple(u32 v) {
        const FunctionSlot& s = slots[kTripleSlot];
        if (g_exec.patched(s)) {
            const CallResult c = g_exec.call_patched(s, kTriple, lib, args_of<kTriple>(v));
            if (c.state != CallState::Refused) {
                return c.d0;
            }
        }
        return v * 3;
    }
};

struct Seen {
    u32 calls = 0;
    u32 depth = 99;
    HombreRegs regs{};
};

void double_it(HombreCall*, HombreRegs* regs, void* user) {
    Seen& seen = *static_cast<Seen*>(user);
    ++seen.calls;
    seen.depth = g_jit.run_depth();
    seen.regs = *regs;
    regs->d[0] = regs->d[1] * 2;
    regs->d[2] = 0x22;
    regs->a[1] = 0x1111;
    regs->a[7] = 0xBAD0;  // never written back
    regs->ccr = 0x1F;
}

const HombrePatchApi& api() {
    const HombrePatchApi* found = hombre_patch_api(HOMBRE_PATCH_ABI);
    CHECK(found != nullptr);
    return *found;
}

HombrePatchDesc desc(u32 library, i32 offset, HombrePatchFn fn, void* user) {
    return HombrePatchDesc{sizeof(HombrePatchDesc), library, offset, 0, fn, user, "test"};
}

u32 install(const HombrePatchDesc& d) {
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_OK);
    CHECK(handle != 0);
    CHECK(old != 0);
    return handle;
}

void the_header_is_plain_c() {
    CHECK_EQ(abi_c_check(), 0x01020304u);
}

void only_version_one_is_there() {
    Rig r;
    CHECK(hombre_patch_api(0) == nullptr);
    CHECK(hombre_patch_api(2) == nullptr);
    CHECK_EQ(api().version, HOMBRE_PATCH_ABI);
    CHECK_EQ(api().size, sizeof(HombrePatchApi));
}

void install_checks_its_arguments() {
    Gated g;
    Seen seen;
    u32 handle = 0;
    u32 old = 0;
    HombrePatchDesc d = desc(g.lib, -30, double_it, &seen);
    CHECK_EQ(api().install(nullptr, &handle, &old), HOMBRE_E_ARGS);
    CHECK_EQ(api().install(&d, nullptr, &old), HOMBRE_E_ARGS);
    CHECK_EQ(api().install(&d, &handle, nullptr), HOMBRE_E_ARGS);
    d.size = 4;
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_ARGS);
    d = desc(g.lib, -30, nullptr, &seen);
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_ARGS);
    d = desc(g.lib, -30, double_it, &seen);
    d.flags = 1;
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_ARGS);
    for (const i32 offset : {0, 30, -29, -36}) {
        d = desc(g.lib, offset, double_it, &seen);
        CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_VECTOR);
    }
    d = desc(0, -30, double_it, &seen);
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_VECTOR);
    CHECK_EQ(g_exec.patch_records(), 0u);
    CHECK_EQ(handle, 0u);
}

void the_table_holds_256_patches() {
    Gated g;
    Seen seen;
    const HombrePatchDesc d = desc(g.lib, -30, double_it, &seen);
    for (u32 i = 0; i < 256; ++i) {
        install(d);
    }
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_FULL);
}

void a_68000_caller_reaches_the_patch() {
    Gated g;
    Seen seen;
    install(desc(g.lib, -30, double_it, &seen));
    g.r.cpu().d[1] = 21;
    g.r.cpu().a[2] = 0x2222;
    CHECK_EQ(g.r.call(g.lib, 30), ExitReason::Halt);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[1], 21u);
    CHECK_EQ(seen.regs.a[2], 0x2222u);
    CHECK_EQ(seen.regs.a[6], g.lib);
    CHECK_EQ(g.r.cpu().d[0], 42u);
    CHECK_EQ(g.r.cpu().d[2], 0x22u);
    CHECK_EQ(g.r.cpu().a[1], 0x1111u);
    CHECK_EQ(g.r.cpu().a[7], kStack);
    CHECK_EQ(g.r.cpu().sr & 0x1Fu, 0x1Fu);
}

void a_cpp_caller_starts_no_68000_run() {
    Gated g;
    Seen seen;
    install(desc(g.lib, -30, double_it, &seen));
    CHECK_EQ(g.triple(5), 10u);
    CHECK_EQ(seen.depth, 0u);
}

void patches_share_one_native_and_chain() {
    Gated g;
    Seen seen;
    install(desc(g.lib, -30, double_it, &seen));
    const u32 first = g.r.get32(g.lib - 28);
    install(desc(g.lib, -30, double_it, &seen));
    const u32 second = g.r.get32(g.lib - 28);
    CHECK(first != second);
    CHECK_EQ(g.r.get32(first), g.r.get32(second));
    CHECK_EQ(g_exec.patch_records(), 2u);
}

}  // namespace

int main() {
    the_header_is_plain_c();
    only_version_one_is_there();
    install_checks_its_arguments();
    the_table_holds_256_patches();
    a_68000_caller_reaches_the_patch();
    a_cpp_caller_starts_no_68000_run();
    patches_share_one_native_and_chain();
    return check::finish("test_patch_abi");
}
