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

#include "gadtools_internal.hpp"

#include "../utility/utility.hpp"

namespace hombre {

using namespace gadtools_detail;

namespace {

// The private VisualInfo: the screen, the TextAttr of its font, that font
// held open, and a mark that tells one from any other pointer.
constexpr u32 vi_Screen = 0;
constexpr u32 vi_TextAttr = 4;
constexpr u32 kVisualInfoBytes = 16;

constexpr char kGadToolsName[] = "gadtools.library";
constexpr char kIdString[] = "gadtools 60.0 (Hombre)\r\n";

// The DrawBevelBoxA tag that asks for a recessed box.
constexpr u32 GTBB_Recessed = 0x80080033;

}

void GadToolsNatives::get_visual_info(void* ctx, Machine& m) {
    GadTools& g = of(ctx);
    const u32 screen = m.cpu.a[0];
    if (screen == 0) {
        native::set_result(m, 0);
        return;
    }
    const u32 vi = g.exec_->alloc_mem(kVisualInfoBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (vi == 0) {
        native::set_result(m, 0);
        return;
    }
    Bus b(m);
    const u32 attr = b.r32(screen + ndk::sc_Font);
    b.w32(vi + vi_Screen, screen);
    b.w32(vi + vi_TextAttr, attr);
    b.w32(vi + vi_Font, attr != 0 && b.ok() ? g.graphics_->open_font(attr) : 0);
    b.w32(vi + vi_Magic, kVisualInfoMagic);
    if (!b.ok()) {
        native::set_result(m, 0);
        return;
    }
    if (g.visual_info_release_ != 0) {
        g.exec_->claim_for_program(vi, kVisualInfoBytes, g.visual_info_release_);
    }
    native::set_result(m, vi);
}

void GadToolsNatives::release_visual_info(GadTools& g, Bus& b, u32 vi) {
    g.graphics_->close_font(b.r32(vi + vi_Font));
    b.w32(vi + vi_Magic, 0);
    g.exec_->free_mem(vi, kVisualInfoBytes);
}

void GadToolsNatives::free_visual_info(void* ctx, Machine& m) {
    GadTools& g = of(ctx);
    const u32 vi = m.cpu.a[0];
    if (vi == 0) {
        return;
    }
    Bus b(m);
    release_visual_info(g, b, vi);
}

// The VisualInfo of a program exec ends.
void GadToolsNatives::release_program_visual_info(void* ctx, u32 vi) {
    GadTools& g = of(ctx);
    Bus b(*g.machine_);
    if (b.r32(vi + vi_Magic) == kVisualInfoMagic && b.ok()) {
        release_visual_info(g, b, vi);
    }
}

void GadToolsNatives::get_imsg(void* ctx, Machine& m) {
    GadTools& g = of(ctx);
    Bus b(m);
    const u32 port = m.cpu.a[0];
    for (;;) {
        g.draw_pending_levels(b, port);
        g.draw_pending_lists(b, port);
        if (m.cpu.exit != m68k::ExitReason::None) {
            return;  // the run ended inside the program's function or hook
        }
        const u32 message = g.exec_->get_message(port);
        if (!g.is_list_message(b, message)) {
            native::set_result(m, message);
            return;
        }
        g.exec_->reply_message(message);
    }
}

// GT_FilterIMsg: the message at A1, or 0 for one that was only to have a
// list view's rows drawn, which its caller replies.
void GadToolsNatives::filter_imsg(void* ctx, Machine& m) {
    GadTools& g = of(ctx);
    const u32 message = m.cpu.a[1];
    Bus b(m);
    if (!g.is_list_message(b, message)) {
        native::set_result(m, message);
        return;
    }
    const u32 window = b.r32(message + ndk::im_IDCMPWindow);
    if (g.intuition_ != nullptr && g.intuition_->window_open(window)) {
        g.draw_pending_lists(b, b.r32(window + ndk::wd_UserPort));
    }
    native::set_result(m, 0);
}

void GadToolsNatives::reply_imsg(void* ctx, Machine& m) {
    if (m.cpu.a[1] != 0) {
        of(ctx).exec_->reply_message(m.cpu.a[1]);
    }
}

// GT_RefreshWindow: draws every gadtools gadget of the window at A0.
void GadToolsNatives::refresh_window(void* ctx, Machine& m) {
    of(ctx).refresh_window_body(m.cpu.a[0]);
}

void GadToolsNatives::draw_gadgets(GadTools& g, Bus& b, u32 window) {
    const u32 rp = b.r32(window + ndk::wd_RPort);
    u32 gadget = b.r32(window + ndk::wd_FirstGadget);
    for (u32 i = 0; gadget != 0 && i < kMaxChain && b.ok(); ++i) {
        const u32 next = b.r32(gadget + gg_NextGadget);
        if ((b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GADTOOLS) != 0) {
            g.draw_gadget(window, rp, gadget, true);
        }
        gadget = next;
    }
}

// GT_BeginRefresh(window A0) and GT_EndRefresh(window A0, complete D0):
// BeginRefresh and EndRefresh, which hold the window's layers between.
void GadToolsNatives::begin_refresh(void* ctx, Machine& m) {
    refresh_call(ctx, m, intuition_lvo::BeginRefresh);
}

void GadToolsNatives::end_refresh(void* ctx, Machine& m) {
    refresh_call(ctx, m, intuition_lvo::EndRefresh);
}

void GadToolsNatives::refresh_call(void* ctx, Machine& m, u32 lvo) {
    GadTools& g = of(ctx);
    if (g.exec_ == nullptr || g.intuition_ == nullptr) {
        return;
    }
    LibraryCall args;
    args.a[0] = m.cpu.a[0];
    args.d[0] = m.cpu.d[0];
    u32 unused = 0;
    g.exec_->call_library(g.intuition_->intuition_base(), lvo, args, unused);
}

// A raised box: shine on the top and left edges, shadow on the bottom
// and right; GTBB_Recessed swaps them.
void GadToolsNatives::draw_bevel_box(void* ctx, Machine& m) {
    GadTools& g = of(ctx);
    const u32 rp = m.cpu.a[0];
    const i32 left = static_cast<i32>(static_cast<i16>(m.cpu.d[0]));
    const i32 top = static_cast<i32>(static_cast<i16>(m.cpu.d[1]));
    const i32 width = static_cast<i32>(static_cast<i16>(m.cpu.d[2]));
    const i32 height = static_cast<i32>(static_cast<i16>(m.cpu.d[3]));
    if (rp == 0 || width <= 0 || height <= 0) {
        return;
    }
    Bus b(m);
    bool recessed = false;
    u32 at = m.cpu.a[1];
    u32 budget = tags::kMaxTagItems;
    while (const u32 item = tags::next(b, at, budget)) {
        if (b.r32(item) == GTBB_Recessed) {
            recessed = b.r32(item + 4) != 0;
        }
    }
    const RastPortState keep(b, rp);
    const u32 light = recessed ? kShadowPen : kShinePen;
    const u32 dark = recessed ? kShinePen : kShadowPen;
    const i32 right = left + width - 1;
    const i32 bottom = top + height - 1;
    Graphics& gfx = *g.graphics_;
    gfx.set_pens(rp, light, 0, ndk::JAM1);
    gfx.move(rp, left, bottom);
    gfx.draw_line(rp, left, top);
    gfx.draw_line(rp, right, top);
    gfx.set_pens(rp, dark, 0, ndk::JAM1);
    gfx.move(rp, right, top + 1);
    gfx.draw_line(rp, right, bottom);
    gfx.draw_line(rp, left + 1, bottom);
}

namespace {

struct GadToolsFunction {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr GadToolsFunction kGadToolsFunctions[] = {
    {gadtools_lvo::CreateGadgetA, GadToolsNatives::create_gadget, "CreateGadgetA"},
    {gadtools_lvo::FreeGadgets, GadToolsNatives::free_gadgets, "FreeGadgets"},
    {gadtools_lvo::GT_SetGadgetAttrsA, GadToolsNatives::set_gadget_attrs, "GT_SetGadgetAttrsA"},
    {gadtools_lvo::GT_GetGadgetAttrsA, GadToolsNatives::get_gadget_attrs, "GT_GetGadgetAttrsA"},
    {gadtools_lvo::CreateMenusA, GadToolsNatives::create_menus, "CreateMenusA"},
    {gadtools_lvo::FreeMenus, GadToolsNatives::free_menus, "FreeMenus"},
    {gadtools_lvo::LayoutMenuItemsA, GadToolsNatives::layout_menu_items, "LayoutMenuItemsA"},
    {gadtools_lvo::LayoutMenusA, GadToolsNatives::layout_menus, "LayoutMenusA"},
    {gadtools_lvo::GT_GetIMsg, GadToolsNatives::get_imsg, "GT_GetIMsg"},
    {gadtools_lvo::GT_ReplyIMsg, GadToolsNatives::reply_imsg, "GT_ReplyIMsg"},
    {gadtools_lvo::GT_RefreshWindow, GadToolsNatives::refresh_window, "GT_RefreshWindow"},
    {gadtools_lvo::GT_BeginRefresh, GadToolsNatives::begin_refresh, "GT_BeginRefresh"},
    {gadtools_lvo::GT_EndRefresh, GadToolsNatives::end_refresh, "GT_EndRefresh"},
    {gadtools_lvo::GT_FilterIMsg, GadToolsNatives::filter_imsg, "GT_FilterIMsg"},
    {gadtools_lvo::GT_PostFilterIMsg, GadToolsNatives::post_filter_imsg, "GT_PostFilterIMsg"},
    {gadtools_lvo::CreateContext, GadToolsNatives::create_context, "CreateContext"},
    {gadtools_lvo::DrawBevelBoxA, GadToolsNatives::draw_bevel_box, "DrawBevelBoxA"},
    {gadtools_lvo::GetVisualInfoA, GadToolsNatives::get_visual_info, "GetVisualInfoA"},
    {gadtools_lvo::FreeVisualInfo, GadToolsNatives::free_visual_info, "FreeVisualInfo"},
};

}

bool GadTools::init(Machine& m, Exec& exec, Graphics& graphics) {
    machine_ = &m;
    exec_ = &exec;
    graphics_ = &graphics;
    base_ = 0;
    hooked_lists_.clear();
    for (bool& seen : unhandled_kinds_) {
        seen = false;
    }
    visual_info_release_ =
        exec.add_program_releaser(&GadToolsNatives::release_program_visual_info, this);
    for (NativeVector& v : vectors_) {
        v = NativeVector{nullptr, nullptr};
    }
    for (FunctionSlot& s : slots_) {
        s = FunctionSlot{};
    }
    for (const GadToolsFunction& f : kGadToolsFunctions) {
        vectors_[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    const u32 id_string = exec.alloc_mem(sizeof kIdString, ndk::MEMF_PUBLIC);
    if (id_string == 0) {
        return false;
    }
    const u32 base = exec.make_native_library(kGadToolsName, kHombreLibVersion, vectors_,
                                              kVectors, this, ndk::LIB_SIZE, slots_);
    if (base == 0) {
        exec.free_mem(id_string, sizeof kIdString);
        return false;
    }
    Bus b(m);
    for (u32 i = 0; i < sizeof kIdString; ++i) {
        b.w8(id_string + i, static_cast<u8>(kIdString[i]));
    }
    b.w16(base + ndk::LIB_REVISION, kHombreLibRevision);
    b.w32(base + ndk::LIB_IDSTRING, id_string);
    if (!b.ok()) {
        return false;
    }
    base_ = base;
    return true;
}

}
