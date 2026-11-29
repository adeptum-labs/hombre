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

// Every function of every native library and device takes a patch and gives
// the function back.

#include "libs/audio_device.hpp"
#include "libs/console_device.hpp"
#include "libs/cybergraphics.hpp"
#include "libs/dos.hpp"
#include "libs/expansion_library.hpp"
#include "libs/gadtools.hpp"
#include "libs/graphics.hpp"
#include "libs/icon.hpp"
#include "libs/image_dt.hpp"
#include "libs/input_device.hpp"
#include "libs/intuition.hpp"
#include "libs/keymap_library.hpp"
#include "libs/layers.hpp"
#include "libs/picture_dt.hpp"
#include "libs/scsi_device.hpp"
#include "libs/timer_device.hpp"
#include "libs/utility.hpp"
#include "libs/version_library.hpp"
#include "libs/workbench.hpp"
#include "exec_rig.hpp"
#include "ofs_writer.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

// Static storage, as the kernel keeps them.
TimerDevice g_timer;
AudioDevice g_audio;
ScsiDevice g_scsi;
Utility g_utility;
Layers g_layers;
VersionLibrary g_version;
ExpansionLibrary g_expansion;
KeymapLibrary g_keymap;
ConsoleDevice g_console;
InputDevice g_input;
Dos g_dos;
Icon g_icon;
DisplayState g_display;
Graphics g_graphics;
Intuition g_intuition;
GadTools g_gadtools;
CyberGraphics g_cybergraphics;
PictureDataType g_picture;
ImageDataType g_images;
Workbench g_workbench;

void make_every_library(Rig& r) {
    static std::vector<u8> image = build_adf("Cover", false, {});
    static AdfVolume volume;
    CHECK(adf_mount(image.data(), image.size(), volume) == FsError::Ok);
    CHECK(g_timer.init(r.m, g_exec));
    CHECK(g_audio.init(r.m, g_exec));
    CHECK(g_scsi.init(r.m, g_exec, nullptr));
    CHECK(g_utility.init(r.m, g_exec));
    CHECK(g_layers.init(r.m, g_exec));
    CHECK(g_version.init(r.m, g_exec));
    CHECK(g_expansion.init(r.m, g_exec));
    CHECK(g_keymap.init(r.m, g_exec));
    CHECK(g_console.init(r.m, g_exec, g_keymap));
    CHECK(g_input.init(r.m, g_exec));
    CHECK(g_dos.init(r.m, g_exec, volume, nullptr, nullptr));
    CHECK(g_icon.init(r.m, g_exec, g_dos));
    CHECK(g_graphics.init(r.m, g_exec, g_display));
    CHECK(g_intuition.init(r.m, g_exec, g_graphics, g_display));
    CHECK(g_gadtools.init(r.m, g_exec, g_graphics));
    CHECK(g_cybergraphics.init(r.m, g_exec, g_graphics));
    CHECK(g_picture.init(r.m, g_exec, g_graphics, g_intuition));
    CHECK(g_images.init(r.m, g_exec, g_intuition, g_dos));
    CHECK(g_workbench.init(r.m, g_exec, g_dos, g_graphics, g_intuition, g_gadtools, g_icon));
}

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

// The vectors of a list of libraries or devices that lead to a native.
u32 check_list(Rig& r, u32 list, u32& libraries) {
    constexpr u32 kTarget = 0x3000;
    const HombrePatchApi* api = hombre_patch_api(HOMBRE_PATCH_ABI);
    u32 checked = 0;
    for (u32 lib = r.get32(list); r.get32(lib) != 0; lib = r.get32(lib)) {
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
    u32 libraries = 0;
    u32 checked = check_list(r, r.base() + LibList, libraries);
    checked += check_list(r, r.base() + DeviceList, libraries);
    std::printf("%u functions in %u libraries and devices\n", checked, libraries);
    CHECK(libraries >= 12);
    CHECK(checked >= 500);
    // The SetFunction vector's restore is the one record left.
    CHECK_EQ(g_exec.patch_records(), 1u);
}

}  // namespace

int main() {
    every_native_function_takes_a_patch();
    return check::finish("test_patch_coverage");
}
