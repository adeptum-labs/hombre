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

// Patches seen by Hombre's own calls to utility.library.

#include "all_libs_rig.hpp"
#include "abi/hombre_patch.h"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

constexpr u32 kMarker = 0x2A2A2A2A;

struct Seen {
    u32 calls = 0;
    HombreRegs regs{};
};

void record(HombreCall*, HombreRegs* regs, void* user) {
    Seen& seen = *static_cast<Seen*>(user);
    ++seen.calls;
    seen.regs = *regs;
    regs->d[0] = kMarker;
}

// A rig with every library in it, utility's base kept.
struct Libraries {
    Rig r;
    u32 utility = 0;

    Libraries() {
        make_every_library(r);
        utility = g_utility.utility_base();
    }
};

void install(u32 library, u32 lvo, Seen& seen) {
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), library, -static_cast<i32>(lvo), 0, record,
                               &seen, "utility probe"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
}

void alloc_named_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.utility, utility_lvo::AllocNamedObjectA, seen);
    CHECK_EQ(g_utility.alloc_named_object(0x1111, 0x2222), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
}

void add_named_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.utility, utility_lvo::AddNamedObject, seen);
    CHECK(g_utility.add_named_object(0x3333, 0x4444));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x3333u);
    CHECK_EQ(seen.regs.a[1], 0x4444u);
}

void attempt_rem_named_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.utility, utility_lvo::AttemptRemNamedObject, seen);
    CHECK(g_utility.attempt_rem_named_object(0x5555));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x5555u);
}

void find_named_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.utility, utility_lvo::FindNamedObject, seen);
    CHECK_EQ(g_utility.find_named_object(0x6666, 0x7777, 0x8888), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x6666u);
    CHECK_EQ(seen.regs.a[1], 0x7777u);
    CHECK_EQ(seen.regs.a[2], 0x8888u);
}

void free_named_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.utility, utility_lvo::FreeNamedObject, seen);
    g_utility.free_named_object(0x9999);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x9999u);
}

void named_object_name_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.utility, utility_lvo::NamedObjectName, seen);
    CHECK_EQ(g_utility.named_object_name(0xAAAA), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0xAAAAu);
}

void release_named_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.utility, utility_lvo::ReleaseNamedObject, seen);
    g_utility.release_named_object(0xBBBB);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0xBBBBu);
}

void rem_named_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.utility, utility_lvo::RemNamedObject, seen);
    g_utility.rem_named_object(0xCCCC, 0xDDDD);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0xCCCCu);
    CHECK_EQ(seen.regs.a[1], 0xDDDDu);
}

void get_unique_id_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.utility, utility_lvo::GetUniqueID, seen);
    CHECK_EQ(g_utility.unique_id(), kMarker);
    CHECK_EQ(seen.calls, 1u);
}

void an_unpatched_method_runs_its_body() {
    Libraries l;
    const u32 first = g_utility.unique_id();
    CHECK_EQ(g_utility.unique_id(), first + 1);
}

}  // namespace

int main() {
    alloc_named_object_runs_the_patch();
    add_named_object_runs_the_patch();
    attempt_rem_named_object_runs_the_patch();
    find_named_object_runs_the_patch();
    free_named_object_runs_the_patch();
    named_object_name_runs_the_patch();
    release_named_object_runs_the_patch();
    rem_named_object_runs_the_patch();
    get_unique_id_runs_the_patch();
    an_unpatched_method_runs_its_body();
    return check::finish("test_patch_utility");
}