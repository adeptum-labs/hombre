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

// Patches seen by Hombre's own calls to gadtools, icon, keymap and
// workbench.library.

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
    u32 text_count = 0;
    char text[64]{};
};

void record(HombreCall* call, HombreRegs* regs, void* user) {
    Seen& seen = *static_cast<Seen*>(user);
    ++seen.calls;
    seen.regs = *regs;
    if (seen.text_count != 0) {
        const u8* chars =
            hombre_patch_api(HOMBRE_PATCH_ABI)->guest_bytes(call, regs->a[0], seen.text_count);
        CHECK(chars != nullptr);
        for (u32 i = 0; i < seen.text_count && i < sizeof seen.text; ++i) {
            seen.text[i] = static_cast<char>(chars[i]);
        }
    }
    regs->d[0] = kMarker;
}

// A rig with every library in it, the bases of the four the gates are in.
struct Libraries {
    Rig r;
    u32 gadtools = 0;
    u32 icon = 0;
    u32 keymap = 0;
    u32 workbench = 0;

    Libraries() {
        make_every_library(r);
        gadtools = g_gadtools.gadtools_base();
        icon = g_icon.base();
        keymap = g_keymap.base();
        workbench = g_workbench.base();
    }
};

void install(u32 library, u32 lvo, Seen& seen) {
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), library, -static_cast<i32>(lvo), 0,
                               record, &seen, "misc probe"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
}

void create_context_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.gadtools, gadtools_lvo::CreateContext, seen);
    CHECK_EQ(g_gadtools.create_context(0x1111), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

void create_gadget_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.gadtools, gadtools_lvo::CreateGadgetA, seen);
    CHECK_EQ(g_gadtools.create_gadget(1, 0x2222, 0x3333, 0x4444), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[0], 1u);
    CHECK_EQ(seen.regs.a[0], 0x2222u);
    CHECK_EQ(seen.regs.a[1], 0x3333u);
    CHECK_EQ(seen.regs.a[2], 0x4444u);
}

void set_gadget_attrs_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.gadtools, gadtools_lvo::GT_SetGadgetAttrsA, seen);
    CHECK(g_gadtools.set_gadget_attrs(0x5555, 0x6666, 0x7777));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x5555u);
    CHECK_EQ(seen.regs.a[1], 0x6666u);
    CHECK_EQ(seen.regs.a[2], 0u);
    CHECK_EQ(seen.regs.a[3], 0x7777u);
}

void free_gadgets_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.gadtools, gadtools_lvo::FreeGadgets, seen);
    g_gadtools.free_gadgets(0x8888);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x8888u);
}

void refresh_window_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.gadtools, gadtools_lvo::GT_RefreshWindow, seen);
    g_gadtools.refresh_window(0x9999);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x9999u);
    CHECK_EQ(seen.regs.a[1], 0u);
}

void create_menus_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.gadtools, gadtools_lvo::CreateMenusA, seen);
    CHECK_EQ(g_gadtools.create_menus(0xAAAA), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0xAAAAu);
    CHECK_EQ(seen.regs.a[1], 0u);
}

void layout_menus_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.gadtools, gadtools_lvo::LayoutMenusA, seen);
    CHECK(g_gadtools.layout_menus(0xBBBB));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0xBBBBu);
    CHECK_EQ(seen.regs.a[1], 0u);
    CHECK_EQ(seen.regs.a[2], 0u);
}

void load_object_runs_the_patch_with_the_path() {
    Libraries l;
    Seen seen;
    seen.text_count = 13;
    install(l.icon, icon_lvo::GetDiskObject, seen);
    CHECK_EQ(g_icon.load_object("RAM:Test.info"), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0] != 0, true);
    CHECK_EQ(std::strncmp(seen.text, "RAM:Test.info", 13), 0);
}

void default_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.icon, icon_lvo::GetDefDiskObject, seen);
    CHECK_EQ(g_icon.default_object(Workbench::kDisk), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[0], Workbench::kDisk);
}

void free_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.icon, icon_lvo::FreeDiskObject, seen);
    g_icon.free_object(0x1234);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1234u);
}

void save_object_runs_the_patch_with_the_path() {
    Libraries l;
    Seen seen;
    seen.text_count = 9;
    install(l.icon, icon_lvo::PutDiskObject, seen);
    u32 error = 0;
    CHECK(g_icon.save_object("RAM:Test", 0x4567, error));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x4567u);
    CHECK_EQ(std::strncmp(seen.text, "RAM:Test", 9), 0);
    CHECK_EQ(error, 0u);
}

void set_default_keymap_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.keymap, keymap_lvo::SetKeyMapDefault, seen);
    g_keymap.set_default_keymap(0x6789);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x6789u);
    CHECK_EQ(g_keymap.default_keymap(), g_keymap.keymap());
}

void update_workbench_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.workbench, workbench_lvo::UpdateWorkbench, seen);
    const u32 name = l.r.str(kData + 0x400, "SYS:Drawer");
    CHECK(g_workbench.update_workbench(name));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], name);
    CHECK_EQ(seen.regs.a[1], 0u);
    CHECK_EQ(seen.regs.d[0], 0u);
}

void start_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.workbench, workbench_lvo::StartWorkbench, seen);
    CHECK_EQ(g_workbench.start(0x1112, 0x1314), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[0], 0x1112u);
    CHECK_EQ(seen.regs.d[1], 0x1314u);
}

void add_app_window_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.workbench, workbench_lvo::AddAppWindowA, seen);
    CHECK_EQ(g_workbench.add_app_window(1, 0x1516, 0x1718, 0x191A, 0x1B1C), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[0], 1u);
    CHECK_EQ(seen.regs.d[1], 0x1516u);
    CHECK_EQ(seen.regs.a[0], 0x1718u);
    CHECK_EQ(seen.regs.a[1], 0x191Au);
    CHECK_EQ(seen.regs.a[2], 0x1B1Cu);
}

void remove_app_window_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.workbench, workbench_lvo::RemoveAppWindow, seen);
    CHECK(g_workbench.remove_app_window(0x1D1E));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1D1Eu);
}

void add_app_icon_runs_the_patch() {
    Libraries l;
    Seen seen;
    seen.text_count = 6;
    install(l.workbench, workbench_lvo::AddAppIconA, seen);
    const u32 name = l.r.str(kData + 0x500, "MyIcon");
    CHECK_EQ(g_workbench.add_app_icon(2, 0x1F20, name, 0x2122, 0x2324, 0x2526, 0x2728),
             kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[0], 2u);
    CHECK_EQ(seen.regs.d[1], 0x1F20u);
    CHECK_EQ(seen.regs.a[0], name);
    CHECK_EQ(seen.regs.a[1], 0x2122u);
    CHECK_EQ(seen.regs.a[2], 0x2324u);
    CHECK_EQ(seen.regs.a[3], 0x2526u);
    CHECK_EQ(seen.regs.a[4], 0x2728u);
    CHECK_EQ(std::strncmp(seen.text, "MyIcon", 6), 0);
}

void remove_app_icon_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.workbench, workbench_lvo::RemoveAppIcon, seen);
    CHECK(g_workbench.remove_app_icon(0x292A));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x292Au);
}

void add_app_menu_item_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.workbench, workbench_lvo::AddAppMenuItemA, seen);
    CHECK_EQ(g_workbench.add_app_menu_item(3, 0x2B2C, 0x2D2E, 0x2F30, 0x3132), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[0], 3u);
    CHECK_EQ(seen.regs.d[1], 0x2B2Cu);
    CHECK_EQ(seen.regs.a[0], 0x2D2Eu);
    CHECK_EQ(seen.regs.a[1], 0x2F30u);
    CHECK_EQ(seen.regs.a[2], 0x3132u);
}

void remove_app_menu_item_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.workbench, workbench_lvo::RemoveAppMenuItem, seen);
    CHECK(g_workbench.remove_app_menu_item(0x3334));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x3334u);
}

void wb_config_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.workbench, workbench_lvo::WBConfig, seen);
    CHECK_EQ(g_workbench.wb_config(3, 0x3536), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[0], 3u);
    CHECK_EQ(seen.regs.d[1], 0x3536u);
}

}  // namespace

int main() {
    create_context_runs_the_patch();
    create_gadget_runs_the_patch();
    set_gadget_attrs_runs_the_patch();
    free_gadgets_runs_the_patch();
    refresh_window_runs_the_patch();
    create_menus_runs_the_patch();
    layout_menus_runs_the_patch();
    load_object_runs_the_patch_with_the_path();
    default_object_runs_the_patch();
    free_object_runs_the_patch();
    save_object_runs_the_patch_with_the_path();
    set_default_keymap_runs_the_patch();
    update_workbench_runs_the_patch();
    start_runs_the_patch();
    add_app_window_runs_the_patch();
    remove_app_window_runs_the_patch();
    add_app_icon_runs_the_patch();
    remove_app_icon_runs_the_patch();
    add_app_menu_item_runs_the_patch();
    remove_app_menu_item_runs_the_patch();
    wb_config_runs_the_patch();
    return check::finish("test_patch_misc");
}
