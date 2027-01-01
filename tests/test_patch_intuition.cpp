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

// Patches seen by Hombre's own calls to intuition.library and its BOOPSI
// functions.

#include "all_libs_rig.hpp"
#include "abi/hombre_patch.h"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

constexpr u32 kMarker = 0x2A2A2A2A;
constexpr u32 kNewScreen = kData;
constexpr u32 kNewWindow = kData + 0x500;
constexpr u32 kTitle = kData + 0x700;
constexpr u32 kScreenTags = kData + 0x780;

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

void pass_on(HombreCall* call, HombreRegs* regs, void* user) {
    ++*static_cast<u32*>(user);
    hombre_patch_api(HOMBRE_PATCH_ABI)->call_old(call, regs);
}

// A rig with every library in it, intuition's base kept.
struct Libraries {
    Rig r;
    u32 intuition = 0;

    Libraries() {
        make_every_library(r);
        intuition = g_intuition.intuition_base();
    }
};

void install(u32 library, u32 lvo, HombrePatchFn fn, void* user) {
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), library, -static_cast<i32>(lvo), 0, fn,
                               user, "intuition probe"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
}

void install(u32 library, u32 lvo, Seen& seen) { install(library, lvo, record, &seen); }

void put_new_screen(Rig& r) {
    r.put16(kNewScreen + ns_LeftEdge, 0);
    r.put16(kNewScreen + ns_TopEdge, 0);
    r.put16(kNewScreen + ns_Width, 640);
    r.put16(kNewScreen + ns_Height, 400);
    r.put16(kNewScreen + ns_Depth, 2);
    r.put8(kNewScreen + ns_DetailPen, 0);
    r.put8(kNewScreen + ns_BlockPen, 1);
    r.put16(kNewScreen + ns_ViewModes, 0);
    r.put16(kNewScreen + ns_Type, CUSTOMSCREEN);
    r.put32(kNewScreen + ns_Font, 0);
    r.put32(kNewScreen + ns_DefaultTitle, 0);
    r.put32(kNewScreen + ns_CustomBitMap, 0);
}

u32 make_screen(Libraries& l) {
    put_new_screen(l.r);
    const u32 screen = g_intuition.open_screen(kNewScreen, 0);
    CHECK(screen != 0);
    return screen;
}

void put_new_window(Rig& r, u32 screen) {
    r.str(kTitle, "probe");
    r.put16(kNewWindow + nw_LeftEdge, 50);
    r.put16(kNewWindow + nw_TopEdge, 60);
    r.put16(kNewWindow + nw_Width, 200);
    r.put16(kNewWindow + nw_Height, 100);
    r.put8(kNewWindow + nw_DetailPen, 0);
    r.put8(kNewWindow + nw_BlockPen, 1);
    r.put32(kNewWindow + nw_IDCMPFlags, 0);
    r.put32(kNewWindow + nw_Flags, 0);
    r.put32(kNewWindow + nw_Title, kTitle);
    r.put32(kNewWindow + nw_Screen, screen);
    r.put16(kNewWindow + nw_MinWidth, 0);
    r.put16(kNewWindow + nw_MinHeight, 0);
    r.put16(kNewWindow + nw_MaxWidth, 0);
    r.put16(kNewWindow + nw_MaxHeight, 0);
    r.put16(kNewWindow + nw_Type, CUSTOMSCREEN);
}

u32 make_window(Libraries& l, u32 screen) {
    put_new_window(l.r, screen);
    const u32 window = g_intuition.open_window(kNewWindow, 0, false);
    CHECK(window != 0);
    return window;
}

void open_screen_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::OpenScreenTagList, seen);
    CHECK_EQ(g_intuition.open_screen(0x1111, 0x2222), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
}

// A screen's SA_VideoControl tags go through VideoControl's patch once the
// screen is open.
void a_screens_video_control_tags_run_the_patch() {
    Libraries l;
    Seen seen;
    install(g_graphics.graphics_base(), graphics_lvo::VideoControl, seen);
    put_new_screen(l.r);
    l.r.put32(kScreenTags, SA_VideoControl);
    l.r.put32(kScreenTags + 4, 0x3334);
    l.r.put32(kScreenTags + 8, TAG_DONE);
    const u32 screen = g_intuition.open_screen(kNewScreen, kScreenTags);
    CHECK(screen != 0);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], l.r.get32(screen + sc_ViewPort + vp_ColorMap));
    CHECK_EQ(seen.regs.a[1], 0x3334u);
}

void close_screen_runs_the_patch() {
    Libraries l;
    const u32 screen = make_screen(l);
    Seen seen;
    install(l.intuition, intuition_lvo::CloseScreen, seen);
    CHECK_EQ(g_intuition.close_screen(screen), true);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], screen);
}

void display_beep_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::DisplayBeep, seen);
    g_intuition.display_beep(0x1111);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

struct BeepOfTwoTasks {
    u32 calls = 0;
};

// The first call beeps again as itself and then as another task.
void beep_as_two_tasks(HombreCall*, HombreRegs*, void* user) {
    BeepOfTwoTasks& p = *static_cast<BeepOfTwoTasks*>(user);
    if (++p.calls != 1) {
        return;
    }
    const u32 task = g_exec.this_task();
    g_intuition.display_beep(0x1111);
    CHECK_EQ(p.calls, 1u);
    g_exec.set_this_task(kData + 0x900);
    g_intuition.display_beep(0x1111);
    g_exec.set_this_task(task);
}

// Only the task inside the patch is kept from calling it again: another
// task's beep reaches it, and so does the next one of the first.
void a_beep_in_the_patch_holds_back_its_own_task_only() {
    Libraries l;
    BeepOfTwoTasks beeps;
    install(l.intuition, intuition_lvo::DisplayBeep, beep_as_two_tasks, &beeps);
    g_intuition.display_beep(0x1111);
    CHECK_EQ(beeps.calls, 2u);
    g_intuition.display_beep(0x1111);
    CHECK_EQ(beeps.calls, 3u);
}

void screen_to_front_runs_the_patch() {
    Libraries l;
    const u32 screen = make_screen(l);
    Seen seen;
    install(l.intuition, intuition_lvo::ScreenToFront, seen);
    g_intuition.screen_to_front(screen);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], screen);
}

void move_screen_runs_the_patch() {
    Libraries l;
    const u32 screen = make_screen(l);
    Seen seen;
    install(l.intuition, intuition_lvo::MoveScreen, seen);
    g_intuition.move_screen(screen, 3, -4);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], screen);
    CHECK_EQ(seen.regs.d[0], 3u);
    CHECK_EQ(seen.regs.d[1], static_cast<u32>(-4));
}

void open_window_runs_the_patch() {
    Libraries l;
    const u32 screen = make_screen(l);
    put_new_window(l.r, screen);
    Seen seen;
    install(l.intuition, intuition_lvo::OpenWindowTagList, seen);
    CHECK_EQ(g_intuition.open_window(kNewWindow, 0x2222, false), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], kNewWindow);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
}

void close_window_runs_the_patch() {
    Libraries l;
    const u32 screen = make_screen(l);
    const u32 window = make_window(l, screen);
    Seen seen;
    install(l.intuition, intuition_lvo::CloseWindow, seen);
    g_intuition.close_window(window);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], window);
}

void build_easy_request_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::BuildEasyRequestArgs, seen);
    CHECK_EQ(g_intuition.build_easy_request(0x1111, 0x2222, 0x3333, 0x4444), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.d[0], 0x3333u);
    CHECK_EQ(seen.regs.a[3], 0x4444u);
}

void sys_req_handler_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::SysReqHandler, seen);
    CHECK_EQ(g_intuition.sys_req_handler(0x1111, 0x2222, true), static_cast<i32>(kMarker));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.d[0], 1u);
}

void free_sys_request_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::FreeSysRequest, seen);
    g_intuition.free_sys_request(0x3333);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x3333u);
}

void easy_request_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::EasyRequestArgs, seen);
    CHECK_EQ(g_intuition.easy_request(0x1111, 0x2222, 0x3333, 0x4444),
             static_cast<i32>(kMarker));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.a[2], 0x3333u);
    CHECK_EQ(seen.regs.a[3], 0x4444u);
}

void auto_request_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::AutoRequest, seen);
    CHECK_EQ(g_intuition.auto_request(0x1111, 0x2222, 0x3333, 0x4444, 0x55, 0x66, 0x77, 0x88),
             true);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.a[2], 0x3333u);
    CHECK_EQ(seen.regs.a[3], 0x4444u);
    CHECK_EQ(seen.regs.d[0], 0x55u);
    CHECK_EQ(seen.regs.d[1], 0x66u);
    CHECK_EQ(seen.regs.d[2], 0x77u);
    CHECK_EQ(seen.regs.d[3], 0x88u);
}

void modify_idcmp_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::ModifyIDCMP, seen);
    CHECK_EQ(g_intuition.modify_idcmp(0x1111, 0x2222), true);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.d[0], 0x2222u);
}

void set_window_titles_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::SetWindowTitles, seen);
    g_intuition.set_window_titles(0x1111, 0x2222, 0x3333, false);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.a[2], 0x3333u);
}

void refresh_window_frame_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::RefreshWindowFrame, seen);
    g_intuition.refresh_window_frame(0x1111);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

void window_to_front_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::WindowToFront, seen);
    g_intuition.window_to_front(0x1111);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

void window_to_back_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::WindowToBack, seen);
    g_intuition.window_to_back(0x1111);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

void window_limits_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::WindowLimits, seen);
    CHECK_EQ(g_intuition.window_limits(0x1111, 0x40, 0x30, 0x200, 0x180), true);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.d[0], 0x40u);
    CHECK_EQ(seen.regs.d[1], 0x30u);
    CHECK_EQ(seen.regs.d[2], 0x200u);
    CHECK_EQ(seen.regs.d[3], 0x180u);
}

void add_glist_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::AddGList, seen);
    CHECK_EQ(g_intuition.add_glist(0x1111, 0x2222, 0x33, 0x44), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.d[0], 0x33u);
    CHECK_EQ(seen.regs.d[1], 0x44u);
}

void remove_glist_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::RemoveGList, seen);
    CHECK_EQ(g_intuition.remove_glist(0x1111, 0x2222, 0x33), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.d[0], 0x33u);
}

void refresh_glist_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::RefreshGList, seen);
    g_intuition.refresh_glist(0x1111, 0x2222, 0x33);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.d[0], 0x33u);
}

void new_modify_prop_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::NewModifyProp, seen);
    g_intuition.new_modify_prop(0x1111, 0x2222, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.d[0], 0x33u);
    CHECK_EQ(seen.regs.d[1], 0x44u);
    CHECK_EQ(seen.regs.d[2], 0x55u);
    CHECK_EQ(seen.regs.d[3], 0x66u);
    CHECK_EQ(seen.regs.d[4], 0x77u);
    CHECK_EQ(seen.regs.d[5], 0x88u);
}

void on_gadget_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::OnGadget, seen);
    g_intuition.on_gadget(0x1111, 0x2222);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
}

void off_gadget_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::OffGadget, seen);
    g_intuition.off_gadget(0x1111, 0x2222);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
}

void activate_string_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::ActivateGadget, seen);
    CHECK_EQ(g_intuition.activate_string(0x1111, 0x2222), true);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
}

void screen_draw_info_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::GetScreenDrawInfo, seen);
    CHECK_EQ(g_intuition.screen_draw_info(0x1111), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

void draw_image_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::DrawImage, seen);
    g_intuition.draw_image(0x1111, 0x2222, 0x33, 0x44);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.d[0], 0x33u);
    CHECK_EQ(seen.regs.d[1], 0x44u);
}

void draw_image_state_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::DrawImageState, seen);
    g_intuition.draw_image_state(0x1111, 0x2222, 0x33, 0x44, 0x55, 0x6666);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.d[0], 0x33u);
    CHECK_EQ(seen.regs.d[1], 0x44u);
    CHECK_EQ(seen.regs.d[2], 0x55u);
    CHECK_EQ(seen.regs.a[2], 0x6666u);
}

void erase_image_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::EraseImage, seen);
    g_intuition.erase_image(0x1111, 0x2222, 0x33, 0x44);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.d[0], 0x33u);
    CHECK_EQ(seen.regs.d[1], 0x44u);
}

void set_menu_strip_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::SetMenuStrip, seen);
    g_intuition.set_menu_strip(0x1111, 0x2222);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
}

void clear_menu_strip_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::ClearMenuStrip, seen);
    g_intuition.clear_menu_strip(0x1111);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

void move_window_to_runs_the_patch_with_the_deltas() {
    Libraries l;
    const u32 screen = make_screen(l);
    const u32 window = make_window(l, screen);
    Seen seen;
    install(l.intuition, intuition_lvo::MoveWindow, seen);
    g_intuition.move_window_to(window, 130, 95);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], window);
    CHECK_EQ(seen.regs.d[0], 80u);
    CHECK_EQ(seen.regs.d[1], 35u);
}

void size_window_to_runs_the_patch_with_the_deltas() {
    Libraries l;
    const u32 screen = make_screen(l);
    const u32 window = make_window(l, screen);
    Seen seen;
    install(l.intuition, intuition_lvo::SizeWindow, seen);
    g_intuition.size_window_to(window, 280, 150);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], window);
    CHECK_EQ(seen.regs.d[0], 80u);
    CHECK_EQ(seen.regs.d[1], 50u);
}

void change_window_box_runs_the_patch() {
    Libraries l;
    const u32 screen = make_screen(l);
    const u32 window = make_window(l, screen);
    Seen seen;
    install(l.intuition, intuition_lvo::ChangeWindowBox, seen);
    g_intuition.change_window_box(window, 0x11, 0x22, 0x33, 0x44);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], window);
    CHECK_EQ(seen.regs.d[0], 0x11u);
    CHECK_EQ(seen.regs.d[1], 0x22u);
    CHECK_EQ(seen.regs.d[2], 0x33u);
    CHECK_EQ(seen.regs.d[3], 0x44u);
}

void zip_window_runs_the_patch() {
    Libraries l;
    const u32 screen = make_screen(l);
    const u32 window = make_window(l, screen);
    Seen seen;
    install(l.intuition, intuition_lvo::ZipWindow, seen);
    g_intuition.zip_window(window);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], window);
}

void make_class_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::MakeClass, seen);
    CHECK_EQ(g_intuition.boopsi().make_class(0x1111, 0x2222, 0x3333, 0x44, 0x55), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.a[2], 0x3333u);
    CHECK_EQ(seen.regs.d[0], 0x44u);
    CHECK_EQ(seen.regs.d[1], 0x55u);
}

void add_class_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::AddClass, seen);
    g_intuition.boopsi().add_class(0x1111);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

void remove_class_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::RemoveClass, seen);
    g_intuition.boopsi().remove_class(0x1111);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

void free_class_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::FreeClass, seen);
    CHECK_EQ(g_intuition.boopsi().free_class(0x1111), true);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

void new_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::NewObjectA, seen);
    CHECK_EQ(g_intuition.boopsi().new_object(0x1111, 0x2222, 0x3333), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    CHECK_EQ(seen.regs.a[2], 0x3333u);
}

void dispose_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::DisposeObject, seen);
    g_intuition.boopsi().dispose_object(0x1111);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

void set_attrs_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::SetAttrsA, seen);
    CHECK_EQ(g_intuition.boopsi().set_attrs(0x1111, 0x2222, 0), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
    // With a GadgetInfo the call is not one SetAttrsA can make.
    CHECK_EQ(g_intuition.boopsi().set_attrs(0, 0x2222, 0x4444), 0u);
    CHECK_EQ(seen.calls, 1u);
}

void get_attr_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::GetAttr, seen);
    CHECK_EQ(g_intuition.boopsi().get_attr(0x1111, 0x2222, 0x3333), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[0], 0x1111u);
    CHECK_EQ(seen.regs.a[0], 0x2222u);
    CHECK_EQ(seen.regs.a[1], 0x3333u);
}

void next_object_runs_the_patch() {
    Libraries l;
    Seen seen;
    install(l.intuition, intuition_lvo::NextObject, seen);
    CHECK_EQ(g_intuition.boopsi().next_object(0x1111), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x1111u);
}

// The window a patch on ModifyIDCMP closes through CloseWindow.
struct Closer {
    u32 library = 0;
    u32 window = 0;
    u32 calls = 0;
};

void close_window_on_modify(HombreCall* call, HombreRegs* regs, void* user) {
    Closer& closer = *static_cast<Closer*>(user);
    ++closer.calls;
    HombreRegs close{};
    close.a[0] = closer.window;
    hombre_patch_api(HOMBRE_PATCH_ABI)
        ->call(call, closer.library, -static_cast<i32>(intuition_lvo::CloseWindow), &close);
    regs->d[0] = 1;
}

void a_modify_idcmp_patch_closes_the_window() {
    Libraries l;
    const u32 screen = make_screen(l);
    const u32 window = make_window(l, screen);
    Closer closer{l.intuition, window, 0};
    install(l.intuition, intuition_lvo::ModifyIDCMP, close_window_on_modify, &closer);
    CHECK_EQ(g_intuition.modify_idcmp(window, 0xFFFF), true);
    CHECK_EQ(closer.calls, 1u);
    CHECK(!g_intuition.window_open(window));
    CHECK_EQ(l.r.m.cpu.exit, ExitReason::None);
}

// A MoveWindow that calls the old function is one call of the function.
void a_move_window_patch_runs_once_for_one_move() {
    Libraries l;
    const u32 screen = make_screen(l);
    const u32 window = make_window(l, screen);
    g_intuition.change_window_box(window, 10, 20, 100, 50);
    u32 moves = 0;
    install(l.intuition, intuition_lvo::MoveWindow, pass_on, &moves);
    g_intuition.change_window_box(window, 30, 40, 120, 60);
    CHECK_EQ(moves, 0u);
    g_intuition.move_window_to(window, 50, 60);
    CHECK_EQ(moves, 1u);
    CHECK_EQ(l.r.get16(window + wd_LeftEdge), 50u);
    CHECK_EQ(l.r.get16(window + wd_TopEdge), 60u);
}

// A FreeMem patch that replies another message the first time it runs.
struct Replier {
    u32 exec = 0;
    u32 other = 0;
    bool done = false;
};

void reply_other_on_free(HombreCall* call, HombreRegs* regs, void* user) {
    Replier& replier = *static_cast<Replier*>(user);
    if (!replier.done) {
        replier.done = true;
        HombreRegs reply{};
        reply.a[1] = replier.other;
        hombre_patch_api(HOMBRE_PATCH_ABI)
            ->call(call, replier.exec, -static_cast<i32>(exec_lvo::ReplyMsg), &reply);
    }
    hombre_patch_api(HOMBRE_PATCH_ABI)->call_old(call, regs);
}

void a_free_mem_patch_replies_a_second_update_while_one_is_freed() {
    Libraries l;
    const u32 screen = make_screen(l);
    put_new_window(l.r, screen);
    l.r.put32(kNewWindow + nw_IDCMPFlags, IDCMP_IDCMPUPDATE);
    const u32 window = g_intuition.open_window(kNewWindow, 0, false);
    CHECK(window != 0);
    const u32 port = l.r.get32(window + wd_UserPort);
    Boopsi& boopsi = g_intuition.boopsi();
    constexpr u32 kObjectTags = kData + 0x900;
    constexpr u32 kNotifyTags = kData + 0x940;
    l.r.put32(kObjectTags, ICA_TARGET);
    l.r.put32(kObjectTags + 4, ICTARGET_IDCMP);
    l.r.put32(kObjectTags + 8, TAG_DONE);
    const u32 gadget = boopsi.new_object(boopsi.find_class_named("gadgetclass"), 0, kObjectTags);
    CHECK(gadget != 0);
    const u32 info = g_intuition.make_gadget_info(window);
    l.r.put32(kNotifyTags, GA_ID);
    l.r.put32(kNotifyTags + 4, 7);
    l.r.put32(kNotifyTags + 8, TAG_DONE);
    // The patch's own stubs come out of memory before it is measured.
    Replier replier{l.r.base(), 0, true};
    install(l.r.base(), exec_lvo::FreeMem, reply_other_on_free, &replier);
    const u32 free_before = g_exec.free_bytes();
    const u32 notify[] = {OM_NOTIFY, kNotifyTags, info, 0};
    boopsi.send(boopsi.class_of(gadget), gadget, notify, 4);
    boopsi.send(boopsi.class_of(gadget), gadget, notify, 4);
    const u32 first = g_exec.get_message(port);
    const u32 second = g_exec.get_message(port);
    CHECK(first != 0);
    CHECK(second != 0);
    replier.other = first;
    replier.done = false;
    g_exec.reply_message(second);
    CHECK(replier.done);
    CHECK_EQ(g_exec.free_bytes(), free_before);
}

void a_patch_that_calls_on_opens_and_closes_the_same_window() {
    Libraries l;
    const u32 screen = make_screen(l);
    put_new_window(l.r, screen);
    const u32 plain = g_intuition.open_window(kNewWindow, 0, false);
    CHECK(plain != 0);
    u32 opens = 0;
    u32 closes = 0;
    install(l.intuition, intuition_lvo::OpenWindowTagList, pass_on, &opens);
    install(l.intuition, intuition_lvo::CloseWindow, pass_on, &closes);
    const u32 patched = g_intuition.open_window(kNewWindow, 0, true);
    CHECK(patched != 0);
    CHECK_EQ(l.r.get16(patched + wd_LeftEdge), l.r.get16(plain + wd_LeftEdge));
    CHECK_EQ(l.r.get16(patched + wd_TopEdge), l.r.get16(plain + wd_TopEdge));
    CHECK_EQ(l.r.get16(patched + wd_Width), l.r.get16(plain + wd_Width));
    CHECK_EQ(l.r.get16(patched + wd_Height), l.r.get16(plain + wd_Height));
    CHECK(l.r.read_str(l.r.get32(patched + wd_Title)) == "probe");
    g_intuition.close_window(patched);
    CHECK_EQ(opens, 1u);
    CHECK_EQ(closes, 1u);
    CHECK(!g_intuition.window_open(patched));
    g_intuition.close_window(plain);
    CHECK(!g_intuition.window_open(plain));
}

void a_patch_that_calls_on_makes_and_disposes_the_same_object() {
    Libraries l;
    Boopsi& boopsi = g_intuition.boopsi();
    const u32 root = boopsi.root_class();
    CHECK(root != 0);
    const u32 count = l.r.get32(root + cl_ObjectCount);
    const u32 plain = boopsi.new_object(root, 0, 0);
    CHECK(plain != 0);
    u32 makes = 0;
    u32 disposes = 0;
    install(l.intuition, intuition_lvo::NewObjectA, pass_on, &makes);
    install(l.intuition, intuition_lvo::DisposeObject, pass_on, &disposes);
    const u32 patched = boopsi.new_object(root, 0, 0);
    CHECK(patched != 0);
    CHECK_EQ(boopsi.class_of(patched), boopsi.class_of(plain));
    CHECK_EQ(l.r.get32(root + cl_ObjectCount), count + 2);
    boopsi.dispose_object(patched);
    CHECK_EQ(makes, 1u);
    CHECK_EQ(disposes, 1u);
    CHECK_EQ(l.r.get32(root + cl_ObjectCount), count + 1);
    boopsi.dispose_object(plain);
    CHECK_EQ(l.r.get32(root + cl_ObjectCount), count);
}

void an_unpatched_method_runs_its_body() {
    Libraries l;
    const u32 screen = make_screen(l);
    const u32 window = make_window(l, screen);
    CHECK(g_intuition.window_limits(window, 100, 80, 300, 200));
    CHECK_EQ(l.r.get16(window + wd_MinWidth), 100u);
    CHECK_EQ(l.r.get16(window + wd_MinHeight), 80u);
    CHECK_EQ(l.r.get16(window + wd_MaxWidth), 300u);
    CHECK_EQ(l.r.get16(window + wd_MaxHeight), 200u);
}

}  // namespace

int main() {
    open_screen_runs_the_patch();
    a_screens_video_control_tags_run_the_patch();
    close_screen_runs_the_patch();
    display_beep_runs_the_patch();
    a_beep_in_the_patch_holds_back_its_own_task_only();
    screen_to_front_runs_the_patch();
    move_screen_runs_the_patch();
    open_window_runs_the_patch();
    close_window_runs_the_patch();
    build_easy_request_runs_the_patch();
    sys_req_handler_runs_the_patch();
    free_sys_request_runs_the_patch();
    easy_request_runs_the_patch();
    auto_request_runs_the_patch();
    modify_idcmp_runs_the_patch();
    set_window_titles_runs_the_patch();
    refresh_window_frame_runs_the_patch();
    window_to_front_runs_the_patch();
    window_to_back_runs_the_patch();
    window_limits_runs_the_patch();
    add_glist_runs_the_patch();
    remove_glist_runs_the_patch();
    refresh_glist_runs_the_patch();
    new_modify_prop_runs_the_patch();
    on_gadget_runs_the_patch();
    off_gadget_runs_the_patch();
    activate_string_runs_the_patch();
    screen_draw_info_runs_the_patch();
    draw_image_runs_the_patch();
    draw_image_state_runs_the_patch();
    erase_image_runs_the_patch();
    set_menu_strip_runs_the_patch();
    clear_menu_strip_runs_the_patch();
    move_window_to_runs_the_patch_with_the_deltas();
    size_window_to_runs_the_patch_with_the_deltas();
    change_window_box_runs_the_patch();
    zip_window_runs_the_patch();
    make_class_runs_the_patch();
    add_class_runs_the_patch();
    remove_class_runs_the_patch();
    free_class_runs_the_patch();
    new_object_runs_the_patch();
    dispose_object_runs_the_patch();
    set_attrs_runs_the_patch();
    get_attr_runs_the_patch();
    next_object_runs_the_patch();
    a_modify_idcmp_patch_closes_the_window();
    a_move_window_patch_runs_once_for_one_move();
    a_free_mem_patch_replies_a_second_update_while_one_is_freed();
    a_patch_that_calls_on_opens_and_closes_the_same_window();
    a_patch_that_calls_on_makes_and_disposes_the_same_object();
    an_unpatched_method_runs_its_body();
    return check::finish("test_patch_intuition");
}
