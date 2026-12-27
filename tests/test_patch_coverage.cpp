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

// Every function of every native library, device and resource takes a patch
// and gives the function back.

#include "all_libs_rig.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

u32 set_function(Rig& r, u32 lib, u32 offset, u32 function) {
    LibraryCall args;
    args.a[1] = lib;
    args.a[0] = 0 - offset;
    args.d[0] = function;
    u32 old = 0;
    r.cpu().exit = ExitReason::None;
    CHECK(g_exec.call_library(r.base(), exec_lvo::SetFunction, args, old));
    return old;
}

void do_nothing(HombreCall*, HombreRegs*, void*) {}

// The libraries, most of them of classes, which exec makes when they are
// first opened. The open of a datatype fails without datatypes.library, but
// leaves the library made.
void make_class_libraries() {
    for (const char* name : {"gadgets/clicktab.gadget", "gadgets/layout.gadget",
                             "gadgets/button.gadget", "gadgets/space.gadget",
                             "images/bevel.image", "images/label.image", "window.class",
                             "arexx.class", "gadgets/getfile.gadget",
                             "gadgets/getfont.gadget", "gadgets/getscreenmode.gadget",
                             "datatypes/picture.datatype",
                             "datatypes/png.datatype", "datatypes/jpeg.datatype",
                             "datatypes/ilbm24.datatype", "Picasso96API.library"}) {
        (void)g_exec.open_library(name, 0);
    }
}

// The vectors of a list of exec's that lead to a native.
u32 check_list(Rig& r, u32 list, u32& libraries) {
    constexpr u32 kTarget = 0x3000;
    const HombrePatchApi* api = hombre_patch_api(HOMBRE_PATCH_ABI);
    u32 checked = 0;
    for (u32 lib = r.get32(list); r.get32(lib) != 0; lib = r.get32(lib)) {
        // A list of keymaps, without functions.
        if (r.read_str(r.get32(lib + LN_NAME)) == "keymap.resource") {
            continue;
        }
        ++libraries;
        const u32 neg = r.get16(lib + LIB_NEGSIZE);
        bool x86_done = false;
        for (u32 offset = 6; offset <= neg; offset += 6) {
            const u32 vec = lib - offset;
            const u32 word = r.get32(vec);
            const u32 tail = r.get16(vec + 4);
            if ((word >> 28) != 0xA || (word & 0xFFFF) != 0x4E75) {
                continue;
            }
            const u32 stub = set_function(r, lib, offset, kTarget);
            CHECK(stub != 0);
            CHECK_EQ(r.get32(stub), word);
            CHECK_EQ(r.get16(vec), 0x4EF9u);
            CHECK_EQ(r.get32(vec + 2), kTarget);
            // The vector of SetFunction itself cannot restore itself.
            if (lib == r.base() && offset == exec_lvo::SetFunction) {
                g_exec.write_vector(lib, vec, stub);
            } else {
                CHECK_EQ(set_function(r, lib, offset, stub), kTarget);
            }
            CHECK_EQ(r.get32(vec), word);
            CHECK_EQ(r.get16(vec + 4), tail);
            // The x86-64 table is bounded: one function of each library.
            if (!x86_done) {
                x86_done = true;
                const HombrePatchDesc desc{sizeof(HombrePatchDesc), lib,
                                           -static_cast<i32>(offset), 0, do_nothing, nullptr,
                                           "coverage"};
                u32 handle = 0;
                u32 old = 0;
                CHECK_EQ(api->install(&desc, &handle, &old), HOMBRE_OK);
                CHECK_EQ(r.get16(vec), 0x4EF9u);
                CHECK_EQ(api->remove(handle), HOMBRE_OK);
                CHECK_EQ(r.get32(vec), word);
            }
            ++checked;
        }
    }
    return checked;
}

void every_native_function_takes_a_patch() {
    Rig r;
    make_every_library(r);
    make_class_libraries();
    u32 libraries = 0;
    u32 checked = check_list(r, r.base() + LibList, libraries);
    checked += check_list(r, r.base() + DeviceList, libraries);
    checked += check_list(r, r.base() + ResourceList, libraries);
    std::printf("%u functions in %u libraries, devices and resources\n", checked, libraries);
    CHECK(libraries >= 41);
    CHECK(checked >= 1040);
    // The SetFunction vector's restore is the one record left.
    CHECK_EQ(g_exec.patch_records(), 1u);
}

}  // namespace

int main() {
    every_native_function_takes_a_patch();
    return check::finish("test_patch_coverage");
}
