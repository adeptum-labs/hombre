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

// The BOOPSI classes written in C++: the registry they dispatch through,
// icclass with its loop counter, modelclass and pointerclass; how Intuition
// lays out, feeds and guards the BOOPSI gadgets of its windows; and
// buttongclass, propgclass and strgclass.

#include "gfx_rig.hpp"
#include "libs/keymap_library/keymap_library.hpp"
#include "libs/utility/utility.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using gfx_test::Base;
using gfx_test::GfxRig;
using gfx_test::kData;

namespace {

constexpr u32 kNewScreen = kData;
constexpr u32 kTagList = kData + 0x100;
constexpr u32 kBuffer = kData + 0x300;
constexpr u32 kNewWindow = kData + 0x500;
constexpr u32 kCode = kData + 0x3000;
constexpr u32 kMessage = kData + 0x3100;
// struct IntuiText
constexpr u32 it_FrontPen = 0;
constexpr u32 it_BackPen = 1;
constexpr u32 it_DrawMode = 2;
constexpr u32 it_LeftEdge = 4;
constexpr u32 it_TopEdge = 6;
constexpr u32 it_ITextFont = 8;
constexpr u32 it_IText = 12;
constexpr u32 it_NextText = 16;
// struct DrawInfo
constexpr u32 dri_Pens = 4;
constexpr u32 dri_Font = 8;
constexpr u32 kDrawInfoTextPen = 2;
constexpr u32 kDrawInfoFillTextPen = 6;

Machine* g_machine = nullptr;

u32 open_window(GfxRig& r, u32 idcmp) {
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
    r.cpu().a[0] = kNewScreen;
    CHECK(r.result(Base::Intuition, intuition_lvo::OpenScreen) != 0);
    r.put16(kNewWindow + nw_LeftEdge, 50);
    r.put16(kNewWindow + nw_TopEdge, 50);
    r.put16(kNewWindow + nw_Width, 200);
    r.put16(kNewWindow + nw_Height, 100);
    r.put8(kNewWindow + nw_DetailPen, 0);
    r.put8(kNewWindow + nw_BlockPen, 1);
    r.put32(kNewWindow + nw_IDCMPFlags, idcmp);
    r.put32(kNewWindow + nw_Flags, WFLG_ACTIVATE);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    r.put32(kNewWindow + nw_Title, 0);
    r.put32(kNewWindow + nw_Screen, 0);
    r.put16(kNewWindow + nw_MinWidth, 0);
    r.put16(kNewWindow + nw_MinHeight, 0);
    r.put16(kNewWindow + nw_MaxWidth, 0);
    r.put16(kNewWindow + nw_MaxHeight, 0);
    r.put16(kNewWindow + nw_Type, 0);
    r.cpu().a[0] = kNewWindow;
    const u32 window = r.result(Base::Intuition, intuition_lvo::OpenWindow);
    CHECK(window != 0);
    // The screen's DrawInfo is made on its first use and stays.
    r.cpu().a[0] = r.get32(window + wd_WScreen);
    CHECK(r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo) != 0);
    return window;
}

u32 window_pixel(GfxRig& r, u32 window, i32 x, i32 y) {
    r.cpu().a[1] = r.get32(window + wd_RPort);
    r.cpu().d[0] = static_cast<u32>(x);
    r.cpu().d[1] = static_cast<u32>(y);
    return r.result(Base::Graphics, graphics_lvo::ReadPixel);
}

void put_itext(GfxRig& r, u32 at, i32 left, i32 top, u32 text, u32 next = 0) {
    r.put8(at + it_FrontPen, 2);
    r.put8(at + it_BackPen, 0);
    r.put8(at + it_DrawMode, JAM1);
    r.put16(at + it_LeftEdge, static_cast<u32>(left));
    r.put16(at + it_TopEdge, static_cast<u32>(top));
    r.put32(at + it_ITextFont, 0);
    r.put32(at + it_IText, text);
    r.put32(at + it_NextText, next);
}

u32 pack_xy(i32 x, i32 y) {
    return (static_cast<u32>(x) << 16) | (static_cast<u32>(y) & 0xFFFF);
}

void clear_window(GfxRig& r, u32 window, u32 pen) {
    const u32 rp = r.get32(window + wd_RPort);
    r.graphics.set_pens(rp, pen, 0, JAM1);
    r.graphics.rect_fill(rp, 0, 0, 199, 99);
}

void set_label_pens(GfxRig& r, u32 window, u16 text, u16 fill_text) {
    const u32 screen = r.get32(window + wd_WScreen);
    const u32 info = r.intuition.screen_draw_info(screen);
    CHECK(info != 0);
    const u32 pens = r.get32(info + dri_Pens);
    CHECK(pens != 0);
    r.put16(pens + kDrawInfoTextPen * 2, text);
    r.put16(pens + kDrawInfoFillTextPen * 2, fill_text);
}

void render_gadget_now(GfxRig& r, u32 window, u32 gadget) {
    const u32 info = r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    const u32 msg[] = {GM_RENDER, info, r.get32(info + gi_RastPort), GREDRAW_REDRAW};
    Boopsi& bo = r.intuition.boopsi();
    bo.send(bo.class_of(gadget), gadget, msg, 4);
    r.intuition.free_gadget_info(info);
}

u32 open_font_for_test(GfxRig& r, const char* name, u32 size) {
    r.str(kBuffer + 0x40, name);
    const u32 attr = kBuffer;
    r.put32(attr + ta_Name, kBuffer + 0x40);
    r.put16(attr + ta_YSize, size);
    r.put8(attr + ta_Style, 0);
    r.put8(attr + ta_Flags, 0);
    const u32 font = r.graphics.open_font(attr);
    CHECK(font != 0);
    r.graphics.close_font(font);
    return font;
}

u32 get_msg(GfxRig& r, u32 port) {
    r.cpu().a[0] = port;
    return r.result(Base::Exec, exec_lvo::GetMsg);
}

void reply_msg(GfxRig& r, u32 msg) {
    r.cpu().a[1] = msg;
    CHECK_EQ(r.call(Base::Exec, exec_lvo::ReplyMsg), ExitReason::Halt);
}

// Takes every message off the port: how many were IDCMP_IDCMPUPDATE, and
// the first long pair of the last one's list.
struct Updates {
    u32 count = 0;
    u32 tag = 0;
    u32 data = 0;
};

Updates drain(GfxRig& r, u32 window) {
    const u32 port = r.get32(window + wd_UserPort);
    Updates seen;
    for (u32 msg = get_msg(r, port); msg != 0; msg = get_msg(r, port)) {
        if (r.get32(msg + im_Class) == IDCMP_IDCMPUPDATE) {
            ++seen.count;
            const u32 list = r.get32(msg + im_IAddress);
            seen.tag = r.get32(list);
            seen.data = r.get32(list + 4);
        }
        reply_msg(r, msg);
    }
    return seen;
}

u32 send_notify(GfxRig& r, u32 object, u32 attrs, u32 info) {
    const u32 notify[] = {OM_NOTIFY, attrs, info, 0};
    Boopsi& bo = r.intuition.boopsi();
    return bo.send(bo.class_of(object), object, notify, 4);
}

// What the native test class saw of the last method it got.
struct Seen {
    u32 calls = 0;
    u32 cl = 0;
    u32 object = 0;
    u32 method = 0;
    Boopsi* boopsi = nullptr;
    // gpl_Initial of each GM_LAYOUT, and the ie_Class of each
    // GM_HANDLEINPUT.
    std::vector<u32> layouts;
    std::vector<u32> inputs;
    // Every method, in order.
    std::vector<u32> methods;
};

u32 seen_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Seen& seen = *static_cast<Seen*>(ctx);
    ++seen.calls;
    seen.cl = cl;
    seen.object = object;
    native::Bus b(*g_machine);
    seen.method = b.r32(msg);
    seen.methods.push_back(seen.method);
    switch (seen.method) {
    case 0x7777:
        return 0x1234;
    case GM_LAYOUT:
        seen.layouts.push_back(b.r32(msg + 8));
        return 0;
    case GM_GOACTIVE:
        return GMR_MEACTIVE;
    case GM_HANDLEINPUT: {
        const u32 event = b.r32(msg + 8);
        seen.inputs.push_back(b.r8(event + 4));
        return b.r16(event + 6) == 0xE8 ? GMR_NOREUSE : GMR_MEACTIVE;
    }
    default:
        return seen.boopsi->call_super(cl, object, msg);
    }
}

u64 g_now_us = 0;
u64 fake_clock() { return g_now_us; }

void add_gadget(GfxRig& r, u32 window, u32 gadget) {
    r.cpu().a[0] = window;
    r.cpu().a[1] = gadget;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 0xFFFF;
    r.cpu().d[1] = 1;
    CHECK(r.result(Base::Intuition, intuition_lvo::AddGList) != 0xFFFFFFFF);
    r.cpu().a[0] = gadget;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
}

// A host stack of 64 KiB, measured from where the test starts.
u64 g_stack_start = 0;
u64 g_stack_deepest = 0;
constexpr u64 kSmallStack = 64 * 1024;

u64 small_stack(void*) {
    const u64 here = reinterpret_cast<u64>(__builtin_frame_address(0));
    const u64 used = g_stack_start - here;
    if (used > g_stack_deepest) {
        g_stack_deepest = used;
    }
    return used >= kSmallStack ? 0 : kSmallStack - used;
}

struct Round {
    Boopsi* boopsi = nullptr;
    u32 calls = 0;
};

// Sends every method it gets on to its own object again, a few thousand
// times at most.
u32 round_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Round& round = *static_cast<Round*>(ctx);
    native::Bus b(*g_machine);
    if (b.r32(msg) != 0x7778) {
        return round.boopsi->call_super(cl, object, msg);
    }
    if (++round.calls >= 5000) {
        return 1;
    }
    return round.boopsi->coerce_method(cl, object, msg);
}

// Classes in C++ that call one another without end stop at the host
// stack's end, not past it.
void native_methods_stop_before_the_host_stack_ends() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    Round round;
    round.boopsi = &bo;
    const u32 cl = bo.make_native_class("roundgclass", bo.gadget_class(), 0, round_dispatch,
                                        &round);
    CHECK(cl != 0);
    const u32 object = bo.new_object(cl, 0, 0);
    CHECK(object != 0);
    r.put32(kMessage, 0x7778);
    g_stack_deepest = 0;
    r.jit.set_stack_probe(small_stack, nullptr);
    // The stack starts below the rig, which is large.
    const u32 result = [&] {
        g_stack_start = reinterpret_cast<u64>(__builtin_frame_address(0));
        return bo.coerce_method(cl, object, kMessage);
    }();
    r.jit.set_stack_probe(nullptr, nullptr);
    CHECK_EQ(result, 0u);
    CHECK(round.calls > 1);
    CHECK(round.calls < 5000);
    CHECK(g_stack_deepest < kSmallStack);
    bo.dispose_object(object);
}

void a_native_class_dispatches_without_68000_code() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    Seen seen;
    seen.boopsi = &bo;
    const u32 cl = bo.make_native_class("seengclass", bo.gadget_class(), 4, seen_dispatch, &seen);
    CHECK(cl != 0);
    CHECK_EQ(bo.find_class_named("seengclass"), cl);
    CHECK_EQ(r.get32(cl + cl_Super), bo.gadget_class());
    CHECK_EQ(r.get16(cl + cl_InstOffset), ExtGadget_SIZEOF);

    // From C++, with no nested 68000 run left, the method still reaches
    // the class and its superclass: neither needs one.
    u32 taken = 0;
    while (r.exec.enter_nested_run()) {
        ++taken;
    }
    const u32 g = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Width, 9}, {TAG_DONE, 0}}));
    for (u32 i = 0; i < taken; ++i) {
        r.exec.leave_nested_run();
    }
    CHECK(g != 0);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.method, OM_NEW);
    CHECK_EQ(seen.cl, cl);
    CHECK_EQ(r.get16(g + gg_Width), 9u);
    CHECK_EQ(bo.class_of(g), cl);

    // 68000 code reaches it through h_Entry, as DoMethod does.
    r.put32(kMessage, 0x7777);
    const u16 code[] = {
        0x207C, static_cast<u16>(cl >> 16), static_cast<u16>(cl),           // movea.l #cl,a0
        0x227C, static_cast<u16>(kMessage >> 16), static_cast<u16>(kMessage),  // movea.l #msg,a1
        0x247C, static_cast<u16>(g >> 16), static_cast<u16>(g),             // movea.l #g,a2
        0x2668, 0x0008,                                                   // movea.l 8(a0),a3
        0x4E93,                                                           // jsr (a3)
        0x4EF8, 0x0400,                                                   // jmp $400.w
    };
    for (u32 i = 0; i < sizeof code / sizeof code[0]; ++i) {
        r.put16(kCode + i * 2, code[i]);
    }
    r.jit.flush();
    r.cpu().pc = kCode;
    r.cpu().a[7] = gfx_test::kStack;
    CHECK_EQ(r.jit.run(1000000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x1234u);
    CHECK_EQ(seen.calls, 2u);
    CHECK_EQ(seen.object, g);

    // The class stays while intuition runs.
    bo.dispose_object(g);
    CHECK(!bo.free_class(cl));
    CHECK(!bo.free_class(bo.ic_class()));
}

void icclass_passes_updates_on_to_its_target() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, IDCMP_IDCMPUPDATE);
    const u32 info = r.intuition.make_gadget_info(window);
    const u32 before = r.exec.free_bytes();

    // An object target takes the renamed attribute as OM_UPDATE.
    const u32 target = bo.new_object(bo.gadget_class(), 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    const u32 source = GA_Dummy + 0x300;
    const u32 map = r.tags(kTagList + 0x40, {{source, GA_Width}, {TAG_DONE, 0}});
    r.str(kBuffer, "icclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList + 0x80, {{ICA_TARGET, target}, {ICA_MAP, map}, {TAG_DONE, 0}});
    const u32 ic = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(ic != 0);
    CHECK_EQ(bo.class_of(ic), bo.ic_class());
    CHECK(bo.get_attr(ICA_TARGET, ic, kBuffer + 0x20) != 0);
    CHECK_EQ(r.get32(kBuffer + 0x20), target);
    CHECK(bo.get_attr(ICA_MAP, ic, kBuffer + 0x20) != 0);
    CHECK_EQ(r.get32(kBuffer + 0x20), map);
    send_notify(r, ic, r.tags(kTagList + 0xC0, {{source, 33}, {TAG_DONE, 0}}), info);
    CHECK_EQ(r.get16(target + gg_Width), 33u);

    // ICTARGET_IDCMP: the window hears it, without a GA_ID the object
    // does not have.
    bo.set_attrs(ic, r.tags(kTagList + 0x80, {{ICA_TARGET, ICTARGET_IDCMP}, {TAG_DONE, 0}}), 0);
    send_notify(r, ic, r.tags(kTagList + 0xC0, {{source, 44}, {TAG_DONE, 0}}), info);
    const u32 port = r.get32(window + wd_UserPort);
    const u32 msg = get_msg(r, port);
    CHECK(msg != 0);
    CHECK_EQ(r.get32(msg + im_Class), IDCMP_IDCMPUPDATE);
    const u32 list = r.get32(msg + im_IAddress);
    CHECK_EQ(r.get32(list), GA_Width);
    CHECK_EQ(r.get32(list + 4), 44u);
    CHECK_EQ(r.get32(list + 8), TAG_DONE);
    reply_msg(r, msg);

    bo.dispose_object(ic);
    bo.dispose_object(target);
    CHECK_EQ(r.exec.free_bytes(), before);
    r.intuition.free_gadget_info(info);
}

void the_loop_counter_stops_a_notification_that_comes_round() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, IDCMP_IDCMPUPDATE);
    const u32 info = r.intuition.make_gadget_info(window);

    const u32 ic = bo.new_object(bo.ic_class(), 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    CHECK(ic != 0);
    const u32 setloop[] = {ICM_SETLOOP};
    const u32 clearloop[] = {ICM_CLEARLOOP};
    const u32 checkloop[] = {ICM_CHECKLOOP};
    CHECK_EQ(bo.send(bo.class_of(ic), ic, checkloop, 1), 0u);
    bo.send(bo.class_of(ic), ic, setloop, 1);
    bo.send(bo.class_of(ic), ic, setloop, 1);
    CHECK_EQ(bo.send(bo.class_of(ic), ic, checkloop, 1), 2u);

    // While the counter is up, nothing goes on to the target.
    bo.set_attrs(ic, r.tags(kTagList, {{ICA_TARGET, ICTARGET_IDCMP}, {TAG_DONE, 0}}), 0);
    const u32 attrs = r.tags(kTagList + 0x40, {{GA_Top, 5}, {TAG_DONE, 0}});
    send_notify(r, ic, attrs, info);
    CHECK_EQ(drain(r, window).count, 0u);
    bo.send(bo.class_of(ic), ic, clearloop, 1);
    bo.send(bo.class_of(ic), ic, clearloop, 1);
    bo.send(bo.class_of(ic), ic, clearloop, 1);
    CHECK_EQ(bo.send(bo.class_of(ic), ic, checkloop, 1), 0u);
    send_notify(r, ic, attrs, info);
    CHECK_EQ(drain(r, window).count, 1u);

    // A ring: ic -> model -> ic. The model's member, which tells the
    // window, hears the change once; the ring ends at ic, not at the
    // nesting cap of notifications.
    const u32 member = bo.new_object(
        bo.gadget_class(), 0, r.tags(kTagList + 0x80, {{ICA_TARGET, ICTARGET_IDCMP}, {TAG_DONE, 0}}));
    const u32 model = bo.new_object(bo.model_class(), 0,
                                    r.tags(kTagList + 0xC0, {{ICA_TARGET, ic}, {TAG_DONE, 0}}));
    CHECK(member != 0 && model != 0);
    const u32 add[] = {OM_ADDMEMBER, member};
    bo.send(bo.class_of(model), model, add, 2);
    bo.set_attrs(ic, r.tags(kTagList, {{ICA_TARGET, model}, {TAG_DONE, 0}}), 0);
    send_notify(r, ic, r.tags(kTagList + 0x40, {{GA_Width, 12}, {TAG_DONE, 0}}), info);
    CHECK_EQ(r.get16(member + gg_Width), 12u);
    const Updates seen = drain(r, window);
    CHECK_EQ(seen.count, 1u);
    CHECK_EQ(seen.tag, GA_Width);
    CHECK_EQ(seen.data, 12u);
    CHECK_EQ(bo.send(bo.class_of(ic), ic, checkloop, 1), 0u);
    CHECK_EQ(bo.send(bo.class_of(model), model, checkloop, 1), 0u);

    bo.dispose_object(model);
    bo.dispose_object(ic);
    r.intuition.free_gadget_info(info);
}

void modelclass_broadcasts_to_its_members() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, IDCMP_IDCMPUPDATE);
    const u32 info = r.intuition.make_gadget_info(window);
    const u32 before = r.exec.free_bytes();

    const u32 model = bo.new_object(
        bo.model_class(), 0, r.tags(kTagList, {{ICA_TARGET, ICTARGET_IDCMP}, {TAG_DONE, 0}}));
    CHECK(model != 0);
    CHECK_EQ(r.get32(bo.model_class() + cl_Super), bo.ic_class());
    const u32 first = bo.new_object(bo.gadget_class(), 0, r.tags(kTagList + 0x40, {{TAG_DONE, 0}}));
    const u32 second = bo.new_object(bo.gadget_class(), 0, r.tags(kTagList + 0x40, {{TAG_DONE, 0}}));
    const u32 add_first[] = {OM_ADDMEMBER, first};
    const u32 add_second[] = {OM_ADDMEMBER, second};
    bo.send(bo.class_of(model), model, add_first, 2);
    bo.send(bo.class_of(model), model, add_second, 2);

    const u32 update[] = {OM_UPDATE, r.tags(kTagList + 0x80, {{GA_Height, 21}, {TAG_DONE, 0}}),
                          info, 0};
    bo.send(bo.class_of(model), model, update, 4);
    CHECK_EQ(r.get16(first + gg_Height), 21u);
    CHECK_EQ(r.get16(second + gg_Height), 21u);
    Updates seen = drain(r, window);
    CHECK_EQ(seen.count, 1u);
    CHECK_EQ(seen.tag, GA_Height);

    // A member taken out hears no more.
    const u32 remove_first[] = {OM_REMMEMBER, first};
    bo.send(bo.class_of(model), model, remove_first, 2);
    bo.send(bo.class_of(model), model, remove_first, 2);
    send_notify(r, model, r.tags(kTagList + 0x80, {{GA_Height, 30}, {TAG_DONE, 0}}), info);
    CHECK_EQ(r.get16(first + gg_Height), 21u);
    CHECK_EQ(r.get16(second + gg_Height), 30u);
    CHECK_EQ(drain(r, window).count, 1u);

    // Disposing the model disposes the members it still has.
    bo.dispose_object(model);
    CHECK_EQ(r.get32(bo.gadget_class() + cl_ObjectCount), 1u);
    bo.dispose_object(first);
    CHECK_EQ(r.get32(bo.gadget_class() + cl_ObjectCount), 0u);
    CHECK_EQ(r.get32(bo.model_class() + cl_ObjectCount), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
    r.intuition.free_gadget_info(info);
}

void pointerclass_keeps_its_attributes() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 before = r.exec.free_bytes();
    r.str(kBuffer, "pointerclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList, {{POINTERA_BitMap, 0x4000},
                                    {POINTERA_WordWidth, 1},
                                    {POINTERA_XOffset, static_cast<u32>(-8)},
                                    {POINTERA_YOffset, static_cast<u32>(-7)},
                                    {POINTERA_XResolution, 6},
                                    {POINTERA_YResolution, 2},
                                    {TAG_DONE, 0}});
    const u32 pointer = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(pointer != 0);
    CHECK_EQ(bo.class_of(pointer), bo.pointer_class());
    const auto get = [&](u32 attr) {
        CHECK(bo.get_attr(attr, pointer, kBuffer + 0x20) != 0);
        return r.get32(kBuffer + 0x20);
    };
    CHECK_EQ(get(POINTERA_BitMap), 0x4000u);
    CHECK_EQ(get(POINTERA_WordWidth), 1u);
    CHECK_EQ(get(POINTERA_XOffset), static_cast<u32>(-8));
    CHECK_EQ(get(POINTERA_YOffset), static_cast<u32>(-7));
    CHECK_EQ(get(POINTERA_XResolution), 6u);
    CHECK_EQ(get(POINTERA_YResolution), 2u);
    CHECK_EQ(bo.get_attr(GA_Width, pointer, kBuffer + 0x20), 0u);
    bo.dispose_object(pointer);
    CHECK_EQ(r.exec.free_bytes(), before);
}

// DrawImageState(rp A0, image A1, left D0, top D1, state D2, drawInfo A2)
void draw_image_state_at(GfxRig& r, u32 rp, u32 image, i32 left, i32 top, u32 state) {
    r.cpu().a[0] = rp;
    r.cpu().a[1] = image;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = static_cast<u32>(left);
    r.cpu().d[1] = static_cast<u32>(top);
    r.cpu().d[2] = state;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::DrawImageState), ExitReason::Halt);
}

void fillrectclass_paints_its_pattern_in_the_mode_and_pens() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 fillrect = bo.find_class_named("fillrectclass");
    CHECK(fillrect != 0);
    CHECK_EQ(r.get32(fillrect + cl_Super), bo.find_class_named("imageclass"));
    const u32 window = open_window(r, 0);
    const u32 rp = r.get32(window + wd_RPort);
    const u32 background = window_pixel(r, window, 100, 60);
    constexpr u32 kPattern = kData + 0x700;
    r.put16(kPattern, 0xAAAA);
    r.put16(kPattern + 2, 0x5555);

    const u32 before = r.exec.free_bytes();
    r.str(kBuffer, "fillrectclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList, {{IA_Left, 4}, {IA_Top, 6}, {IA_Width, 8},
                                    {IA_Height, 2}, {IA_FGPen, 2}, {IA_BGPen, 1},
                                    {IA_APattern, kPattern}, {IA_APatSize, 1},
                                    {IA_Mode, JAM2}, {TAG_DONE, 0}});
    const u32 image = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(image != 0);
    CHECK_EQ(bo.class_of(image), fillrect);
    CHECK_EQ(bo.get_attr(IA_APattern, image, kBuffer + 0x40), 0u);
    CHECK_EQ(bo.get_attr(IA_APatSize, image, kBuffer + 0x40), 0u);
    CHECK_EQ(bo.get_attr(IA_Mode, image, kBuffer + 0x40), 0u);
    const auto get = [&](u32 attr) {
        CHECK(bo.get_attr(attr, image, kBuffer + 0x40) != 0);
        return r.get32(kBuffer + 0x40);
    };
    CHECK_EQ(get(IA_FGPen), 2u);
    CHECK_EQ(get(IA_BGPen), 1u);

    // The RastPort's pens, pattern and pattern size are restored.
    r.put8(rp + rp_Mask, 0xFF);
    r.put32(rp + rp_AreaPtrn, kBuffer);
    r.put8(rp + rp_AreaPtSz, 3);
    r.put8(rp + rp_FgPen, 3);
    r.put8(rp + rp_BgPen, 0);
    r.put8(rp + rp_DrawMode, JAM1);
    draw_image_state_at(r, rp, image, 20, 10, IDS_NORMAL);
    const i32 left = 24;
    const i32 top = 16;
    for (i32 y = 0; y < 2; ++y) {
        for (i32 x = 0; x < 8; ++x) {
            const bool set = ((left + x + top + y) & 1) == 0;
            CHECK_EQ(window_pixel(r, window, left + x, top + y), set ? 2u : 1u);
        }
    }
    CHECK_EQ(window_pixel(r, window, left - 1, top), background);
    CHECK_EQ(window_pixel(r, window, left + 8, top), background);
    CHECK_EQ(window_pixel(r, window, left, top - 1), background);
    CHECK_EQ(window_pixel(r, window, left, top + 2), background);
    CHECK_EQ(r.get32(rp + rp_AreaPtrn), kBuffer);
    CHECK_EQ(r.get8(rp + rp_AreaPtSz), 3u);
    CHECK_EQ(r.get8(rp + rp_FgPen), 3u);
    CHECK_EQ(r.get8(rp + rp_BgPen), 0u);
    CHECK_EQ(r.get8(rp + rp_DrawMode), static_cast<u32>(JAM1));

    // In JAM1 the clear bits of the pattern leave what was there, whatever
    // the state says.
    bo.set_attrs(image, r.tags(kTagList, {{IA_Mode, JAM1}, {TAG_DONE, 0}}), 0);
    draw_image_state_at(r, rp, image, 40, 10, IDS_SELECTED);
    CHECK_EQ(window_pixel(r, window, 44, 16), 2u);
    CHECK_EQ(window_pixel(r, window, 45, 16), background);
    CHECK_EQ(window_pixel(r, window, 44, 17), background);
    CHECK_EQ(window_pixel(r, window, 45, 17), 2u);

    // Without a pattern COMPLEMENT turns every pixel of the box over.
    bo.set_attrs(image, r.tags(kTagList, {{IA_APattern, 0}, {IA_Mode, COMPLEMENT},
                                          {TAG_DONE, 0}}), 0);
    draw_image_state_at(r, rp, image, 60, 10, IDS_NORMAL);
    CHECK_EQ(window_pixel(r, window, 64, 16), background ^ 3u);
    CHECK_EQ(window_pixel(r, window, 71, 17), background ^ 3u);

    bo.dispose_object(image);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void fillrectclass_draws_a_frame_at_the_size_it_is_given() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, 0);
    const u32 rp = r.get32(window + wd_RPort);
    const u32 image = bo.new_object(
        bo.find_class_named("fillrectclass"), 0,
        r.tags(kTagList, {{IA_Left, 1}, {IA_Top, 2}, {IA_Width, 30}, {IA_Height, 20},
                          {IA_FGPen, 2}, {TAG_DONE, 0}}));
    CHECK(image != 0);
    const auto point = [](i32 x, i32 y) {
        return (static_cast<u32>(x) << 16) | (static_cast<u32>(y) & 0xFFFF);
    };
    // What the window holds around the two frames before they are drawn.
    const u32 was_40_12 = window_pixel(r, window, 40, 12);
    const u32 was_49_12 = window_pixel(r, window, 49, 12);
    const u32 was_41_11 = window_pixel(r, window, 41, 11);
    const u32 was_41_16 = window_pixel(r, window, 41, 16);
    const u32 was_50_12 = window_pixel(r, window, 50, 12);
    const u32 was_60_25 = window_pixel(r, window, 60, 25);
    const u32 frame[] = {IM_DRAWFRAME, rp, point(40, 10), IDS_SELECTED, kBuffer, point(8, 4)};
    bo.send(bo.class_of(image), image, frame, 6);
    CHECK_EQ(window_pixel(r, window, 41, 12), 2u);
    CHECK_EQ(window_pixel(r, window, 48, 15), 2u);
    CHECK_EQ(window_pixel(r, window, 40, 12), was_40_12);
    CHECK_EQ(window_pixel(r, window, 49, 12), was_49_12);
    CHECK_EQ(window_pixel(r, window, 41, 11), was_41_11);
    CHECK_EQ(window_pixel(r, window, 41, 16), was_41_16);
    CHECK_EQ(window_pixel(r, window, 50, 12), was_50_12);
    CHECK_EQ(window_pixel(r, window, 60, 25), was_60_25);

    // The given frame size is used, even when it is 0: the image's own
    // size does not take its place.
    const u32 zero[] = {IM_DRAWFRAME, rp, point(40, 10), IDS_NORMAL, 0, 0};
    bo.send(bo.class_of(image), image, zero, 6);
    CHECK_EQ(window_pixel(r, window, 41, 12), 2u);
    CHECK_EQ(window_pixel(r, window, 60, 25), was_60_25);
    bo.dispose_object(image);
}

void fillrectclass_defaults_to_an_eighty_by_forty_box() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, 0);
    const u32 rp = r.get32(window + wd_RPort);
    const u32 image = bo.new_object(bo.find_class_named("fillrectclass"), 0, 0);
    CHECK(image != 0);
    const auto get = [&](u32 attr) {
        CHECK(bo.get_attr(attr, image, kBuffer + 0x40) != 0);
        return r.get32(kBuffer + 0x40);
    };
    CHECK_EQ(get(IA_Left), 0u);
    CHECK_EQ(get(IA_Top), 0u);
    CHECK_EQ(get(IA_Width), 80u);
    CHECK_EQ(get(IA_Height), 40u);
    CHECK_EQ(get(IA_FGPen), 0u);
    CHECK_EQ(get(IA_BGPen), 0u);

    // Paint a larger box in pen 1, then the default one over it in pen 0.
    const u32 painter = bo.new_object(
        bo.find_class_named("fillrectclass"), 0,
        r.tags(kTagList, {{IA_Width, 100}, {IA_Height, 60}, {IA_FGPen, 1}, {TAG_DONE, 0}}));
    CHECK(painter != 0);
    draw_image_state_at(r, rp, painter, 0, 0, IDS_NORMAL);
    draw_image_state_at(r, rp, image, 0, 0, IDS_NORMAL);
    CHECK_EQ(window_pixel(r, window, 0, 0), 0u);
    CHECK_EQ(window_pixel(r, window, 79, 39), 0u);
    CHECK_EQ(window_pixel(r, window, 80, 0), 1u);
    CHECK_EQ(window_pixel(r, window, 0, 40), 1u);
    bo.dispose_object(image);
    bo.dispose_object(painter);
}

void fillrectclass_has_no_frame_box() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 image = bo.new_object(bo.find_class_named("fillrectclass"), 0, 0);
    CHECK(image != 0);
    r.put16(kBuffer, 3);
    r.put16(kBuffer + 2, 4);
    r.put16(kBuffer + 4, 20);
    r.put16(kBuffer + 6, 10);
    const u32 words[] = {0x1111, 0x2222, 0x3333, 0x4444};
    for (u32 i = 0; i < 4; ++i) {
        r.put16(kBuffer + 0x20 + i * 2, words[i]);
    }
    const u32 box[] = {IM_FRAMEBOX, kBuffer, kBuffer + 0x20, 0, 0};
    CHECK_EQ(bo.send(bo.class_of(image), image, box, 5), 0u);
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(r.get16(kBuffer + 0x20 + i * 2), words[i]);
    }
    bo.dispose_object(image);
}

void itexticlass_prints_its_itext_chain() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 itext = bo.find_class_named("itexticlass");
    CHECK(itext != 0);
    CHECK_EQ(r.get32(itext + cl_Super), bo.find_class_named("imageclass"));
    const u32 window = open_window(r, 0);
    const u32 rp = r.get32(window + wd_RPort);
    constexpr u32 kFirst = kData + 0x900;
    constexpr u32 kSecond = kData + 0x940;
    constexpr u32 kFirstText = kData + 0x700;
    constexpr u32 kSecondText = kData + 0x710;
    r.str(kFirstText, "I");
    r.str(kSecondText, "|");
    put_itext(r, kFirst, 0, 0, kFirstText, kSecond);
    put_itext(r, kSecond, 8, 0, kSecondText);
    // The texts' own pens and draw modes are not the class's to use.
    r.put8(kFirst + it_FrontPen, 3);
    r.put8(kFirst + it_BackPen, 2);
    r.put8(kFirst + it_DrawMode, COMPLEMENT);
    r.put8(kSecond + it_FrontPen, 3);
    r.put8(kSecond + it_BackPen, 2);
    r.put8(kSecond + it_DrawMode, JAM2);

    // Paint the area in pen 1 so the text's default pen 0 shows.
    r.graphics.set_pens(rp, 1, 0, JAM1);
    r.graphics.rect_fill(rp, 20, 28, 40, 70);
    const u32 was_22_31 = window_pixel(r, window, 22, 31);
    const u32 was_24_38 = window_pixel(r, window, 24, 38);
    const u32 was_29_31 = window_pixel(r, window, 29, 31);
    const u32 was_32_31 = window_pixel(r, window, 32, 31);
    const u32 was_24_61 = window_pixel(r, window, 24, 61);

    const u32 before = r.exec.free_bytes();
    r.str(kBuffer, "itexticlass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList, {{IA_Left, 2}, {IA_Top, 1}, {IA_Data, kFirst},
                                    {TAG_DONE, 0}});
    const u32 image = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(image != 0);
    CHECK_EQ(bo.class_of(image), itext);
    CHECK(bo.get_attr(IA_Data, image, kBuffer + 0x40) != 0);
    CHECK_EQ(r.get32(kBuffer + 0x40), kFirst);

    // The chain draws in JAM1 in its default pen 0; the RastPort's pens stay.
    r.put8(rp + rp_FgPen, 3);
    r.put8(rp + rp_BgPen, 1);
    r.put8(rp + rp_DrawMode, JAM1);
    draw_image_state_at(r, rp, image, 20, 30, IDS_SELECTED);
    CHECK_EQ(window_pixel(r, window, 24, 31), 0u);
    CHECK_EQ(window_pixel(r, window, 24, 32), 0u);
    CHECK_EQ(window_pixel(r, window, 33, 31), 0u);
    CHECK_EQ(window_pixel(r, window, 34, 33), 0u);
    CHECK_EQ(window_pixel(r, window, 22, 31), was_22_31);
    CHECK_EQ(window_pixel(r, window, 24, 38), was_24_38);
    CHECK_EQ(window_pixel(r, window, 29, 31), was_29_31);
    CHECK_EQ(window_pixel(r, window, 32, 31), was_32_31);
    CHECK_EQ(r.get8(rp + rp_FgPen), 3u);
    CHECK_EQ(r.get8(rp + rp_BgPen), 1u);
    CHECK_EQ(r.get8(rp + rp_DrawMode), static_cast<u32>(JAM1));

    // IA_FGPen and IA_Data can be set; the texts' pens still do not count.
    bo.set_attrs(image, r.tags(kTagList, {{IA_FGPen, 2}, {IA_Data, kSecond},
                                          {TAG_DONE, 0}}), 0);
    draw_image_state_at(r, rp, image, 20, 60, IDS_NORMAL);
    CHECK_EQ(window_pixel(r, window, 33, 61), 2u);
    CHECK_EQ(window_pixel(r, window, 24, 61), was_24_61);

    bo.dispose_object(image);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void itexticlass_has_an_eighty_by_forty_box_and_draws_only_with_data() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, 0);
    const u32 rp = r.get32(window + wd_RPort);
    const u32 image = bo.new_object(bo.find_class_named("itexticlass"), 0, 0);
    CHECK(image != 0);
    const auto get = [&](u32 attr) {
        CHECK(bo.get_attr(attr, image, kBuffer + 0x40) != 0);
        return r.get32(kBuffer + 0x40);
    };
    CHECK_EQ(get(IA_Left), 0u);
    CHECK_EQ(get(IA_Top), 0u);
    CHECK_EQ(get(IA_Width), 80u);
    CHECK_EQ(get(IA_Height), 40u);
    CHECK_EQ(get(IA_FGPen), 0u);

    r.graphics.set_pens(rp, 1, 0, JAM1);
    r.graphics.rect_fill(rp, 20, 28, 130, 50);
    const u32 was_24_31 = window_pixel(r, window, 24, 31);
    CHECK_EQ(was_24_31, 1u);
    draw_image_state_at(r, rp, image, 20, 30, IDS_NORMAL);
    CHECK_EQ(window_pixel(r, window, 24, 31), was_24_31);

    constexpr u32 kText = kData + 0x700;
    constexpr u32 kItext = kData + 0x900;
    r.str(kText, "IIIIIIIIIIII");
    put_itext(r, kItext, 0, 0, kText);
    bo.set_attrs(image, r.tags(kTagList, {{IA_Data, kItext}, {TAG_DONE, 0}}), 0);
    draw_image_state_at(r, rp, image, 20, 30, IDS_NORMAL);
    // The last glyph lies beyond the 80 pixel box and is not clipped.
    CHECK_EQ(window_pixel(r, window, 110, 30), 0u);
    CHECK_EQ(get(IA_Width), 80u);
    CHECK_EQ(get(IA_Height), 40u);
    bo.dispose_object(image);
    CHECK(r.read_str(kText) == "IIIIIIIIIIII");
}

void itexticlass_draws_a_frame_like_a_draw() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, 0);
    const u32 rp = r.get32(window + wd_RPort);
    constexpr u32 kText = kData + 0x700;
    constexpr u32 kItext = kData + 0x900;
    r.str(kText, "I");
    put_itext(r, kItext, 0, 0, kText);
    r.put8(kItext + it_FrontPen, 3);
    r.put8(kItext + it_BackPen, 1);
    r.put8(kItext + it_DrawMode, COMPLEMENT);
    const u32 image = bo.new_object(
        bo.find_class_named("itexticlass"), 0,
        r.tags(kTagList, {{IA_Left, 3}, {IA_Top, 2}, {IA_Data, kItext}, {IA_FGPen, 2},
                          {TAG_DONE, 0}}));
    CHECK(image != 0);
    const u32 was_43_22 = window_pixel(r, window, 43, 22);
    const u32 was_43_29 = window_pixel(r, window, 43, 29);
    const auto point = [](i32 x, i32 y) {
        return (static_cast<u32>(x) << 16) | (static_cast<u32>(y) & 0xFFFF);
    };
    const u32 frame[] = {IM_DRAWFRAME, rp, point(40, 20), IDS_SELECTED, kBuffer, point(30, 20)};
    bo.send(bo.class_of(image), image, frame, 6);
    CHECK_EQ(window_pixel(r, window, 45, 22), 2u);
    CHECK_EQ(window_pixel(r, window, 45, 23), 2u);
    CHECK_EQ(window_pixel(r, window, 43, 22), was_43_22);
    CHECK_EQ(window_pixel(r, window, 43, 29), was_43_29);
    bo.dispose_object(image);
}

struct SpyBox {
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;
};

struct FrameSpy {
    Boopsi* boopsi = nullptr;
    bool supports_disable = false;
    bool reject_hit = false;
    std::vector<u32> states;
    std::vector<u32> flags;
    std::vector<SpyBox> boxes;
    std::vector<std::pair<i32, i32>> hits;
};

u32 frame_spy_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    FrameSpy& s = *static_cast<FrameSpy*>(ctx);
    native::Bus b(*g_machine);
    const u32 method = b.r32(msg);
    if (method == OM_GET && b.r32(msg + 4) == IA_SupportsDisable) {
        if (!s.supports_disable) {
            return s.boopsi->call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), 1);
        return b.ok() ? 1 : 0;
    }
    if (method == IM_DRAWFRAME) {
        s.states.push_back(b.r32(msg + 12));
    }
    if (method == IM_FRAMEBOX) {
        s.flags.push_back(b.r32(msg + 16));
        const u32 contents = b.r32(msg + 4);
        s.boxes.push_back(SpyBox{static_cast<i16>(b.r16(contents)),
                                 static_cast<i16>(b.r16(contents + 2)),
                                 static_cast<i16>(b.r16(contents + 4)),
                                 static_cast<i16>(b.r16(contents + 6))});
    }
    if (method == IM_HITFRAME) {
        s.hits.emplace_back(static_cast<i16>(b.r16(msg + 4)),
                            static_cast<i16>(b.r16(msg + 6)));
        if (s.reject_hit) {
            return 0;
        }
    }
    return s.boopsi->call_super(cl, object, msg);
}

u32 make_frame_spy(Boopsi& bo, const char* name, FrameSpy& spy) {
    spy.boopsi = &bo;
    return bo.make_native_class(name, bo.find_class_named("frameiclass"), 0, frame_spy_dispatch,
                                &spy);
}

struct LabelSpy {
    Boopsi* boopsi = nullptr;
    std::vector<u32> states;
    std::vector<std::pair<i32, i32>> places;
};

u32 label_spy_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    LabelSpy& s = *static_cast<LabelSpy*>(ctx);
    native::Bus b(*g_machine);
    if (b.r32(msg) == IM_DRAW) {
        s.states.push_back(b.r32(msg + 12));
        s.places.emplace_back(static_cast<i16>(b.r16(msg + 8)),
                              static_cast<i16>(b.r16(msg + 10)));
        return 0;
    }
    return s.boopsi->call_super(cl, object, msg);
}

u32 make_label_spy(Boopsi& bo, const char* name, LabelSpy& spy) {
    spy.boopsi = &bo;
    return bo.make_native_class(name, bo.image_class(), 0, label_spy_dispatch, &spy);
}

// The frame of each IA_FrameType: how much larger than a box it is, and its
// lines, S the shine pen, D the shadow pen and B the background pen; what a
// dot stands for is left alone.
void frameiclass_sizes_and_draws_each_frame_type() {
    struct Frame {
        u32 type;
        u32 width;
        u32 height;
        const char* rows[9];
    };
    static const Frame kFrames[] = {
        {FRAME_DEFAULT, 54, 13,
         {"SSSSSSSSSSSSSSS.", "SBBBBBBBBBBBBBBD", "SBBBBBBBBBBBBBBD", "SBBBBBBBBBBBBBBD",
          "SBBBBBBBBBBBBBBD", "SBBBBBBBBBBBBBBD", "SBBBBBBBBBBBBBBD", "SBBBBBBBBBBBBBBD",
          ".DDDDDDDDDDDDDDD"}},
        {FRAME_BUTTON, 58, 13,
         {"SSSSSSSSSSSSSSSD", "SSBBBBBBBBBBBBDD", "SSBBBBBBBBBBBBDD", "SSBBBBBBBBBBBBDD",
          "SSBBBBBBBBBBBBDD", "SSBBBBBBBBBBBBDD", "SSBBBBBBBBBBBBDD", "SSBBBBBBBBBBBBDD",
          "SDDDDDDDDDDDDDDD"}},
        {FRAME_RIDGE, 62, 15,
         {"SSSSSSSSSSSSSSSD", "SSDDDDDDDDDDDSDD", "SSDDBBBBBBBBSSDD", "SSDDBBBBBBBBSSDD",
          "SSDDBBBBBBBBSSDD", "SSDDBBBBBBBBSSDD", "SSDDBBBBBBBBSSDD", "SSDSSSSSSSSSSSDD",
          "SDDDDDDDDDDDDDDD"}},
        {FRAME_ICONDROPBOX, 66, 17,
         {"SSSSSSSSSSSSSSSD", "SS............DD", "SS..DDDDDDDS..DD", "SS..DDBBBBSS..DD",
          "SS..DDBBBBSS..DD", "SS..DDBBBBSS..DD", "SS..DSSSSSSS..DD", "SS............DD",
          "SDDDDDDDDDDDDDDD"}},
    };
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, 0);
    const u32 rp = r.get32(window + wd_RPort);
    r.cpu().a[0] = r.get32(window + wd_WScreen);
    const u32 info = r.result(Base::Intuition, intuition_lvo::GetScreenDrawInfo);
    CHECK(info != 0);
    constexpr u32 kShinePen = 3;
    constexpr u32 kShadowPen = 4;
    constexpr u32 kBackgroundPen = 7;
    const u32 pens = r.get32(info + dri_Pens);
    r.put16(pens + kShadowPen * 2, 1);
    r.put16(pens + kShinePen * 2, 2);
    r.put16(pens + kBackgroundPen * 2, 0);
    for (const Frame& frame : kFrames) {
        const u32 image = bo.new_object(
            bo.find_class_named("frameiclass"), 0,
            r.tags(kTagList, {{IA_FrameType, frame.type}, {IA_Width, 16}, {IA_Height, 9},
                              {TAG_DONE, 0}}));
        CHECK(image != 0);
        const u32 contents[] = {10, 20, 50, 9};
        for (u32 i = 0; i < 4; ++i) {
            r.put16(kBuffer + i * 2, contents[i]);
        }
        const u32 box[] = {IM_FRAMEBOX, kBuffer, kBuffer + 0x20, info, 0};
        CHECK_EQ(bo.send(bo.class_of(image), image, box, 5), 1u);
        CHECK_EQ(r.get16(kBuffer + 0x24), frame.width);
        CHECK_EQ(r.get16(kBuffer + 0x26), frame.height);
        CHECK_EQ(r.get16(kBuffer + 0x20), (10 - (frame.width - 50) / 2) & 0xFFFF);
        CHECK_EQ(r.get16(kBuffer + 0x22), 20 - (frame.height - 9) / 2);

        clear_window(r, window, 3);
        const u32 draw[] = {IM_DRAW, rp, 30u << 16 | 20u, IDS_NORMAL, info};
        bo.send(bo.class_of(image), image, draw, 5);
        for (i32 y = -1; y <= 9; ++y) {
            for (i32 x = -1; x <= 16; ++x) {
                const bool inside = x >= 0 && y >= 0 && x < 16 && y < 9;
                const char want = inside ? frame.rows[y][x] : '.';
                const char got = "BDS."[window_pixel(r, window, 30 + x, 20 + y) & 3];
                CHECK_EQ(got, want);
            }
        }
        bo.dispose_object(image);
    }
}

void frbuttonclass_sizes_its_frame_from_the_label() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 button_class = bo.find_class_named("frbuttonclass");
    CHECK(button_class != 0);
    CHECK_EQ(r.get32(button_class + cl_Super), bo.find_class_named("buttongclass"));

    FrameSpy spy;
    const u32 frame_class = make_frame_spy(bo, "contentsframeclass", spy);
    const u32 frame = bo.new_object(frame_class, 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    CHECK(frame != 0);
    r.str(kBuffer, "Hello");
    const u32 text_button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x40, {{GA_Image, frame}, {GA_Text, kBuffer}, {TAG_DONE, 0}}));
    CHECK(text_button != 0);
    CHECK_EQ(r.get16(text_button + gg_Width), 44u);
    CHECK_EQ(r.get16(text_button + gg_Height), 12u);
    CHECK(spy.flags == (std::vector<u32>{0u}));
    CHECK_EQ(spy.boxes.size(), 1u);
    CHECK_EQ(spy.boxes[0].left, 0);
    CHECK_EQ(spy.boxes[0].top, -6);
    CHECK_EQ(spy.boxes[0].width, 40);
    CHECK_EQ(spy.boxes[0].height, 8);

    const u32 bare = bo.new_object(
        button_class, 0, r.tags(kTagList + 0x80, {{GA_Image, frame}, {TAG_DONE, 0}}));
    CHECK(bare != 0);
    CHECK_EQ(r.get16(bare + gg_Width), 80u);
    CHECK_EQ(r.get16(bare + gg_Height), 40u);

    const u32 label_image = bo.new_object(
        bo.image_class(), 0,
        r.tags(kTagList + 0x100, {{IA_Width, 10}, {IA_Height, 6}, {TAG_DONE, 0}}));
    CHECK(label_image != 0);
    const u32 image_button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x140, {{GA_Image, frame}, {GA_LabelImage, label_image},
                                  {TAG_DONE, 0}}));
    CHECK(image_button != 0);
    CHECK_EQ(r.get16(image_button + gg_Width), 14u);
    CHECK_EQ(r.get16(image_button + gg_Height), 10u);
    CHECK_EQ(spy.flags.back(), 0u);
    CHECK_EQ(spy.boxes.back().left, 0);
    CHECK_EQ(spy.boxes.back().top, 0);
    CHECK_EQ(spy.boxes.back().width, 10);
    CHECK_EQ(spy.boxes.back().height, 6);

    constexpr u32 kText = kData + 0x700;
    constexpr u32 kFirst = kData + 0x900;
    constexpr u32 kSecond = kData + 0x940;
    r.str(kText, "I");
    put_itext(r, kFirst, 2, 1, kText, kSecond);
    put_itext(r, kSecond, 12, 10, kText);
    const u32 itext_button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x180, {{GA_Image, frame}, {GA_IntuiText, kFirst}, {TAG_DONE, 0}}));
    CHECK(itext_button != 0);
    CHECK_EQ(r.get16(itext_button + gg_Width), 22u);
    CHECK_EQ(r.get16(itext_button + gg_Height), 21u);
    CHECK_EQ(spy.boxes.back().left, 2);
    CHECK_EQ(spy.boxes.back().top, 1);
    CHECK_EQ(spy.boxes.back().width, 18);
    CHECK_EQ(spy.boxes.back().height, 17);

    // Disposing a button leaves its frame and label.
    bo.dispose_object(text_button);
    bo.dispose_object(bare);
    bo.dispose_object(image_button);
    bo.dispose_object(itext_button);
    CHECK_EQ(r.get32(frame_class + cl_ObjectCount), 1u);
    CHECK(bo.is_object(frame));
    CHECK(bo.is_object(label_image));
    bo.dispose_object(frame);
    bo.dispose_object(label_image);
    CHECK_EQ(r.get32(frame_class + cl_ObjectCount), 0u);
}

void frbuttonclass_moves_and_recentres_its_label() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 button_class = bo.find_class_named("frbuttonclass");
    const u32 window = open_window(r, 0);
    set_label_pens(r, window, 1, 2);
    FrameSpy spy;
    const u32 frame_class = make_frame_spy(bo, "sizeframeclass", spy);
    const u32 frame = bo.new_object(frame_class, 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    constexpr u32 kText = kData + 0x700;
    constexpr u32 kLonger = kData + 0x710;
    r.str(kText, "I");
    r.str(kLonger, "H");

    const u32 button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x40,
               {{GA_Left, 20}, {GA_Top, 20}, {GA_Image, frame}, {GA_Text, kText},
                {GA_Width, 100}, {GA_Height, 50}, {TAG_DONE, 0}}));
    CHECK(button != 0);
    CHECK_EQ(r.get16(button + gg_Width), 12u);
    CHECK_EQ(r.get16(button + gg_Height), 12u);
    CHECK(spy.flags == (std::vector<u32>{0u, FRAMEF_SPECIFY}));
    CHECK_EQ(spy.boxes.size(), 2u);
    for (const SpyBox& box : spy.boxes) {
        CHECK_EQ(box.left, 0);
        CHECK_EQ(box.top, -6);
        CHECK_EQ(box.width, 8);
        CHECK_EQ(box.height, 8);
    }

    // The reverse tag order asks the frame the same way.
    spy.flags.clear();
    spy.boxes.clear();
    const u32 reversed = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x80,
               {{GA_Left, 20}, {GA_Top, 20}, {GA_Image, frame}, {GA_Text, kText},
                {GA_Height, 50}, {GA_Width, 100}, {TAG_DONE, 0}}));
    CHECK(reversed != 0);
    CHECK_EQ(r.get16(reversed + gg_Width), 12u);
    CHECK_EQ(r.get16(reversed + gg_Height), 12u);
    CHECK(spy.flags == (std::vector<u32>{0u, FRAMEF_SPECIFY}));
    bo.dispose_object(reversed);

    clear_window(r, window, 0);
    const u32 was_66_41 = window_pixel(r, window, 66, 41);
    const u32 was_32_20 = window_pixel(r, window, 32, 20);
    render_gadget_now(r, window, button);
    // The requested 100x50 moved the label out of the natural 12x12 gadget.
    CHECK_EQ(window_pixel(r, window, 68, 41), 1u);
    CHECK_EQ(window_pixel(r, window, 66, 41), was_66_41);
    CHECK_EQ(window_pixel(r, window, 24, 22), 0u);
    CHECK_EQ(window_pixel(r, window, 20, 20), 2u);
    CHECK_EQ(window_pixel(r, window, 32, 20), was_32_20);

    // OmSet of the size resizes the gadget and recentres the label.
    bo.set_attrs(button, r.tags(kTagList + 0xc0, {{GA_Width, 40}, {GA_Height, 20},
                                                  {TAG_DONE, 0}}),
                 0);
    CHECK_EQ(r.get16(button + gg_Width), 40u);
    CHECK_EQ(r.get16(button + gg_Height), 20u);
    clear_window(r, window, 0);
    render_gadget_now(r, window, button);
    CHECK_EQ(window_pixel(r, window, 38, 26), 1u);
    CHECK_EQ(window_pixel(r, window, 68, 41), 0u);

    // New text neither resizes nor recentres it.
    bo.set_attrs(button, r.tags(kTagList + 0xc0, {{GA_Text, kLonger}, {TAG_DONE, 0}}), 0);
    CHECK_EQ(r.get16(button + gg_Width), 40u);
    CHECK_EQ(r.get16(button + gg_Height), 20u);
    clear_window(r, window, 0);
    render_gadget_now(r, window, button);
    CHECK_EQ(window_pixel(r, window, 36, 26), 1u);
    CHECK_EQ(window_pixel(r, window, 38, 26), 0u);
    CHECK_EQ(window_pixel(r, window, 40, 26), 1u);

    // New label image neither resizes nor recentres it either.
    LabelSpy label_spy;
    const u32 label_class = make_label_spy(bo, "sizelabelclass", label_spy);
    const u32 label_image = bo.new_object(
        label_class, 0,
        r.tags(kTagList + 0xc0, {{IA_Width, 14}, {IA_Height, 11}, {TAG_DONE, 0}}));
    CHECK(label_image != 0);
    bo.set_attrs(button, r.tags(kTagList + 0xc0, {{GA_LabelImage, label_image},
                                                  {TAG_DONE, 0}}),
                 0);
    CHECK_EQ(r.get16(button + gg_Width), 40u);
    CHECK_EQ(r.get16(button + gg_Height), 20u);
    clear_window(r, window, 0);
    render_gadget_now(r, window, button);
    CHECK_EQ(label_spy.places.size(), 1u);
    CHECK_EQ(label_spy.places[0].first, 36);
    CHECK_EQ(label_spy.places[0].second, 32);

    bo.dispose_object(button);
    bo.dispose_object(label_image);
    bo.dispose_object(frame);
}

void frbuttonclass_draws_labels_in_drawinfo_pens() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 button_class = bo.find_class_named("frbuttonclass");
    const u32 window = open_window(r, 0);
    set_label_pens(r, window, 1, 2);
    FrameSpy spy;
    const u32 frame_spy_class = make_frame_spy(bo, "pensframeclass", spy);
    const u32 frame = bo.new_object(frame_spy_class, 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    constexpr u32 kText = kData + 0x700;
    constexpr u32 kItext = kData + 0x900;
    r.str(kText, "I");
    const u32 button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x40,
               {{GA_Left, 20}, {GA_Top, 20}, {GA_Image, frame}, {GA_Text, kText},
                {TAG_DONE, 0}}));
    CHECK(button != 0);
    clear_window(r, window, 0);
    const u32 was_22_22 = window_pixel(r, window, 22, 22);
    const u32 was_100_80 = window_pixel(r, window, 100, 80);
    render_gadget_now(r, window, button);
    CHECK_EQ(spy.states.back(), 0u);
    CHECK_EQ(window_pixel(r, window, 24, 22), 1u);
    CHECK_EQ(window_pixel(r, window, 22, 22), was_22_22);
    CHECK_EQ(window_pixel(r, window, 100, 80), was_100_80);

    bo.set_attrs(button, r.tags(kTagList + 0x80, {{GA_Selected, 1}, {TAG_DONE, 0}}), 0);
    render_gadget_now(r, window, button);
    CHECK_EQ(spy.states.back(), 1u);
    CHECK_EQ(window_pixel(r, window, 24, 22), 2u);

    // An IntuiText's own pens and mode do not count.
    put_itext(r, kItext, 0, 0, kText);
    r.put8(kItext + it_FrontPen, 3);
    r.put8(kItext + it_BackPen, 2);
    r.put8(kItext + it_DrawMode, COMPLEMENT);
    const u32 itext_button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0xc0,
               {{GA_Left, 20}, {GA_Top, 20}, {GA_Image, frame}, {GA_IntuiText, kItext},
                {TAG_DONE, 0}}));
    CHECK(itext_button != 0);
    clear_window(r, window, 0);
    render_gadget_now(r, window, itext_button);
    CHECK_EQ(window_pixel(r, window, 24, 22), 1u);
    CHECK_EQ(window_pixel(r, window, 22, 22), 0u);

    // A label image draws itself in the frame's centre.
    const u32 label_fill = bo.new_object(
        bo.find_class_named("fillrectclass"), 0,
        r.tags(kTagList + 0x100,
               {{IA_Width, 4}, {IA_Height, 4}, {IA_FGPen, 2}, {TAG_DONE, 0}}));
    CHECK(label_fill != 0);
    const u32 image_button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x140,
               {{GA_Left, 20}, {GA_Top, 20}, {GA_Image, frame}, {GA_LabelImage, label_fill},
                {TAG_DONE, 0}}));
    CHECK(image_button != 0);
    clear_window(r, window, 0);
    const u32 was_21_22 = window_pixel(r, window, 21, 22);
    render_gadget_now(r, window, image_button);
    CHECK_EQ(window_pixel(r, window, 22, 22), 2u);
    CHECK_EQ(window_pixel(r, window, 25, 25), 2u);
    CHECK_EQ(window_pixel(r, window, 21, 22), was_21_22);
    CHECK_EQ(window_pixel(r, window, 26, 22), 0u);

    // A BOOPSI label image gets IM_DRAW with state 0 and 1.
    LabelSpy label_spy;
    const u32 label_class = make_label_spy(bo, "stateimageclass", label_spy);
    const u32 label_image = bo.new_object(
        label_class, 0,
        r.tags(kTagList + 0x180, {{IA_Width, 10}, {IA_Height, 6}, {TAG_DONE, 0}}));
    CHECK(label_image != 0);
    const u32 state_button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x1c0,
               {{GA_Left, 20}, {GA_Top, 20}, {GA_Image, frame}, {GA_LabelImage, label_image},
                {TAG_DONE, 0}}));
    CHECK(state_button != 0);
    clear_window(r, window, 0);
    render_gadget_now(r, window, state_button);
    CHECK(label_spy.states == (std::vector<u32>{0}));
    CHECK_EQ(label_spy.places.back().first, 22);
    CHECK_EQ(label_spy.places.back().second, 22);
    bo.set_attrs(state_button, r.tags(kTagList + 0x200, {{GA_Selected, 1}, {TAG_DONE, 0}}), 0);
    render_gadget_now(r, window, state_button);
    CHECK(label_spy.states == (std::vector<u32>{0, 1}));

    bo.dispose_object(button);
    bo.dispose_object(itext_button);
    bo.dispose_object(image_button);
    bo.dispose_object(state_button);
    bo.dispose_object(label_fill);
    bo.dispose_object(label_image);
    bo.dispose_object(frame);
}

void frbuttonclass_disabled_frames_do_not_ghost() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 button_class = bo.find_class_named("frbuttonclass");
    const u32 window = open_window(r, 0);
    set_label_pens(r, window, 1, 2);
    r.put8(window + wd_DetailPen, 2);
    constexpr u32 kText = kData + 0x700;
    r.str(kText, "I");

    FrameSpy off;
    const u32 off_frame_class = make_frame_spy(bo, "disabledoffframe", off);
    const u32 off_frame =
        bo.new_object(off_frame_class, 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    const u32 off_button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x40,
               {{GA_Left, 20}, {GA_Top, 20}, {GA_Image, off_frame}, {GA_Text, kText},
                {GA_Disabled, 1}, {TAG_DONE, 0}}));
    CHECK(off_button != 0);
    clear_window(r, window, 0);
    render_gadget_now(r, window, off_button);
    CHECK_EQ(off.states.back(), 0u);
    CHECK_EQ(window_pixel(r, window, 24, 22), 1u);
    CHECK_EQ(window_pixel(r, window, 23, 21), 0u);
    bo.set_attrs(off_button, r.tags(kTagList + 0x80, {{GA_Selected, 1}, {TAG_DONE, 0}}), 0);
    clear_window(r, window, 0);
    render_gadget_now(r, window, off_button);
    CHECK_EQ(off.states.back(), 1u);
    CHECK_EQ(window_pixel(r, window, 24, 22), 2u);

    FrameSpy on;
    on.supports_disable = true;
    const u32 on_frame_class = make_frame_spy(bo, "disabledonframe", on);
    const u32 on_frame = bo.new_object(on_frame_class, 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    const u32 on_button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0xc0,
               {{GA_Left, 20}, {GA_Top, 20}, {GA_Image, on_frame}, {GA_Text, kText},
                {GA_Disabled, 1}, {TAG_DONE, 0}}));
    CHECK(on_button != 0);
    clear_window(r, window, 0);
    render_gadget_now(r, window, on_button);
    CHECK_EQ(on.states.back(), static_cast<u32>(IDS_DISABLED));
    CHECK_EQ(window_pixel(r, window, 24, 22), 1u);
    CHECK_EQ(window_pixel(r, window, 23, 21), 0u);
    bo.set_attrs(on_button, r.tags(kTagList + 0x100, {{GA_Selected, 1}, {TAG_DONE, 0}}), 0);
    clear_window(r, window, 0);
    render_gadget_now(r, window, on_button);
    CHECK_EQ(on.states.back(), 8u);
    CHECK_EQ(window_pixel(r, window, 24, 22), 1u);

    bo.dispose_object(off_button);
    bo.dispose_object(on_button);
    bo.dispose_object(off_frame);
    bo.dispose_object(on_frame);
}

void frbuttonclass_hit_tests_the_frame() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 button_class = bo.find_class_named("frbuttonclass");
    const u32 window = open_window(r, 0);
    FrameSpy spy;
    const u32 frame_class = make_frame_spy(bo, "hitframeclass", spy);
    const u32 frame = bo.new_object(
        frame_class, 0,
        r.tags(kTagList, {{IA_Width, 12}, {IA_Height, 12}, {TAG_DONE, 0}}));
    constexpr u32 kText = kData + 0x700;
    r.str(kText, "I");
    const u32 button = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x40, {{GA_Image, frame}, {GA_Text, kText}, {TAG_DONE, 0}}));
    CHECK(button != 0);
    const u32 info = r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    const auto hit = [&](i32 x, i32 y) {
        const u32 msg[] = {GM_HITTEST, info, pack_xy(x, y)};
        return bo.send(bo.class_of(button), button, msg, 3);
    };
    CHECK_EQ(hit(5, 5), GMR_GADGETHIT);
    CHECK_EQ(hit(12, 5), 0u);
    CHECK_EQ(spy.hits.size(), 2u);
    CHECK_EQ(spy.hits[0].first, 5);
    CHECK_EQ(spy.hits[0].second, 5);
    spy.reject_hit = true;
    CHECK_EQ(hit(5, 5), 0u);

    r.intuition.free_gadget_info(info);
    bo.dispose_object(button);
    bo.dispose_object(frame);
}

void frbuttonclass_measures_labels_in_drawinfo_or_default_font() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 button_class = bo.find_class_named("frbuttonclass");
    const u32 frame_class = bo.find_class_named("frameiclass");
    const u32 window = open_window(r, 0);
    const u32 screen = r.get32(window + wd_WScreen);
    const u32 screen_di = r.intuition.screen_draw_info(screen);
    CHECK(screen_di != 0);
    CHECK_EQ(r.get32(screen_di + dri_Font), r.graphics.topaz_font());

    const u32 topaz9 = open_font_for_test(r, "topaz.font", 9);
    CHECK(topaz9 != r.graphics.topaz_font());
    r.graphics.set_default_font(topaz9);
    CHECK_EQ(r.graphics.default_font(), topaz9);
    const u32 frame = bo.new_object(frame_class, 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    constexpr u32 kText = kData + 0x700;
    r.str(kText, "Hello");
    const u32 without_di = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x40, {{GA_Image, frame}, {GA_Text, kText}, {TAG_DONE, 0}}));
    CHECK(without_di != 0);
    CHECK_EQ(r.get16(without_di + gg_Width), 54u);
    CHECK_EQ(r.get16(without_di + gg_Height), 13u);
    const u32 with_di = bo.new_object(
        button_class, 0,
        r.tags(kTagList + 0x80,
               {{GA_Image, frame}, {GA_Text, kText}, {GA_DrawInfo, screen_di}, {TAG_DONE, 0}}));
    CHECK(with_di != 0);
    CHECK_EQ(r.get16(with_di + gg_Width), 44u);
    CHECK_EQ(r.get16(with_di + gg_Height), 12u);

    bo.dispose_object(without_di);
    bo.dispose_object(with_di);
    bo.dispose_object(frame);
}

struct GroupEvent {
    u32 object = 0;
    u32 method = 0;
    i32 x = 0;
    i32 y = 0;
};

struct GroupMemberSpy {
    Boopsi* boopsi = nullptr;
    bool reject_hit = false;
    std::vector<GroupEvent> events;
    std::vector<u32> renders;
};

u32 group_member_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    GroupMemberSpy& s = *static_cast<GroupMemberSpy*>(ctx);
    native::Bus b(*g_machine);
    const u32 method = b.r32(msg);
    GroupEvent event{object, method, 0, 0};
    if (method == GM_HITTEST) {
        event.x = static_cast<i16>(b.r16(msg + 8));
        event.y = static_cast<i16>(b.r16(msg + 10));
        s.events.push_back(event);
        return s.reject_hit ? 0 : GMR_GADGETHIT;
    }
    if (method == GM_GOACTIVE || method == GM_HANDLEINPUT) {
        event.x = static_cast<i16>(b.r16(msg + 16));
        event.y = static_cast<i16>(b.r16(msg + 18));
        s.events.push_back(event);
        if (method == GM_HANDLEINPUT) {
            const u32 input = b.r32(msg + 8);
            // IECLASS_RAWMOUSE and IECODE_LBUTTON | IECODE_UP_PREFIX.
            if (b.r8(input + 4) == 2 && b.r16(input + 6) == 0xE8u) {
                const i32 width = static_cast<i16>(b.r16(object + gg_Width));
                const i32 height = static_cast<i16>(b.r16(object + gg_Height));
                const bool over = event.x >= 0 && event.y >= 0 && event.x < width &&
                                  event.y < height;
                return over ? (GMR_NOREUSE | GMR_VERIFY) : GMR_NOREUSE;
            }
        }
        return GMR_MEACTIVE;
    }
    if (method == GM_GOINACTIVE) {
        s.events.push_back(event);
        return 0;
    }
    if (method == GM_RENDER) {
        s.renders.push_back(object);
        return 0;
    }
    s.events.push_back(event);
    return s.boopsi->call_super(cl, object, msg);
}

u32 make_group_member(Boopsi& bo, const char* name, GroupMemberSpy& spy) {
    spy.boopsi = &bo;
    return bo.make_native_class(name, bo.gadget_class(), 0, group_member_dispatch, &spy);
}

usize group_method_index(const GroupMemberSpy& spy, u32 object, u32 method, usize from = 0) {
    for (usize i = from; i < spy.events.size(); ++i) {
        if (spy.events[i].object == object && spy.events[i].method == method) {
            return i;
        }
    }
    return spy.events.size();
}

struct GroupPosted {
    u32 cls = 0;
    u32 code = 0;
    u32 address = 0;
};

std::vector<GroupPosted> group_posts(GfxRig& r, u32 window) {
    const u32 port = r.get32(window + wd_UserPort);
    std::vector<GroupPosted> posts;
    for (u32 msg = get_msg(r, port); msg != 0; msg = get_msg(r, port)) {
        posts.push_back(GroupPosted{r.get32(msg + im_Class), r.get16(msg + im_Code),
                                    r.get32(msg + im_IAddress)});
        reply_msg(r, msg);
    }
    return posts;
}

void groupgclass_manages_members_sizes_and_positions() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 group_class = bo.find_class_named("groupgclass");
    CHECK(group_class != 0);
    CHECK_EQ(r.get32(group_class + cl_Super), bo.gadget_class());
    GroupMemberSpy spy;
    const u32 member_class = make_group_member(bo, "groupmemberclass", spy);
    CHECK(member_class != 0);
    const u32 before = r.exec.free_bytes();

    const u32 group = bo.new_object(
        group_class, 0, r.tags(kTagList, {{GA_Width, 80}, {GA_Height, 60}, {TAG_DONE, 0}}));
    CHECK(group != 0);
    CHECK_EQ(r.get16(group + gg_Width), 0u);
    CHECK_EQ(r.get16(group + gg_Height), 0u);
    const u32 m1 = bo.new_object(
        member_class, 0,
        r.tags(kTagList + 0x40, {{GA_Left, 5}, {GA_Top, 10}, {GA_Width, 20}, {GA_Height, 15},
                                 {TAG_DONE, 0}}));
    const u32 m2 = bo.new_object(
        member_class, 0,
        r.tags(kTagList + 0x80, {{GA_Left, 10}, {GA_Top, 10}, {GA_Width, 20}, {GA_Height, 15},
                                 {TAG_DONE, 0}}));
    CHECK(m1 != 0 && m2 != 0);

    spy.events.clear();
    const u32 add1[] = {OM_ADDMEMBER, m1};
    CHECK_EQ(bo.send(bo.class_of(group), group, add1, 2), 1u);
    CHECK_EQ(spy.events.size(), 2u);
    CHECK_EQ(spy.events[0].object, m1);
    CHECK_EQ(spy.events[0].method, OM_ADDTAIL);
    CHECK_EQ(spy.events[1].object, m1);
    CHECK_EQ(spy.events[1].method, OM_SET);
    CHECK_EQ(r.get16(m1 + gg_LeftEdge), 5u);
    CHECK_EQ(r.get16(m1 + gg_TopEdge), 10u);
    CHECK_EQ(r.get16(group + gg_Width), 25u);
    CHECK_EQ(r.get16(group + gg_Height), 25u);

    const u32 add2[] = {OM_ADDMEMBER, m2};
    CHECK_EQ(bo.send(bo.class_of(group), group, add2, 2), 1u);
    CHECK_EQ(r.get16(m2 + gg_LeftEdge), 10u);
    CHECK_EQ(r.get16(m2 + gg_TopEdge), 10u);
    CHECK_EQ(r.get16(group + gg_Width), 30u);
    CHECK_EQ(r.get16(group + gg_Height), 25u);

    const u32 rem2[] = {OM_REMMEMBER, m2};
    CHECK_EQ(bo.send(bo.class_of(group), group, rem2, 2), 1u);
    CHECK_EQ(r.get16(m2 + gg_LeftEdge), 10u);
    CHECK_EQ(r.get16(m2 + gg_TopEdge), 10u);
    CHECK_EQ(r.get16(group + gg_Width), 30u);
    CHECK_EQ(r.get16(group + gg_Height), 25u);
    CHECK_EQ(bo.send(bo.class_of(group), group, add2, 2), 1u);
    CHECK_EQ(r.get16(m2 + gg_LeftEdge), 10u);
    CHECK_EQ(r.get16(m2 + gg_TopEdge), 10u);

    spy.events.clear();
    CHECK_EQ(bo.set_attrs(group, r.tags(kTagList, {{GA_Left, 10}, {GA_Top, 20}, {TAG_DONE, 0}}),
                          0),
             0u);
    CHECK_EQ(r.get16(group + gg_LeftEdge), 10u);
    CHECK_EQ(r.get16(group + gg_TopEdge), 20u);
    CHECK_EQ(r.get16(m1 + gg_LeftEdge), 15u);
    CHECK_EQ(r.get16(m1 + gg_TopEdge), 30u);
    CHECK_EQ(r.get16(m2 + gg_LeftEdge), 20u);
    CHECK_EQ(r.get16(m2 + gg_TopEdge), 30u);
    CHECK_EQ(spy.events.size(), 2u);
    for (const GroupEvent& event : spy.events) {
        CHECK_EQ(event.method, OM_SET);
    }
    CHECK(spy.renders.empty());

    spy.events.clear();
    CHECK_EQ(bo.set_attrs(group, r.tags(kTagList, {{GA_Left, 10}, {GA_Top, 20}, {TAG_DONE, 0}}),
                          0),
             0u);
    CHECK(spy.events.empty());

    CHECK_EQ(bo.send(bo.class_of(group), group, rem2, 2), 1u);
    CHECK_EQ(r.get16(m2 + gg_LeftEdge), 20u);
    CHECK_EQ(r.get16(m2 + gg_TopEdge), 30u);
    CHECK_EQ(bo.send(bo.class_of(group), group, add2, 2), 1u);
    CHECK_EQ(r.get16(m2 + gg_LeftEdge), 30u);
    CHECK_EQ(r.get16(m2 + gg_TopEdge), 50u);
    CHECK_EQ(r.get16(group + gg_Width), 40u);
    CHECK_EQ(r.get16(group + gg_Height), 45u);

    spy.events.clear();
    bo.set_attrs(group,
                 r.tags(kTagList, {{GA_Width, 70}, {GA_Height, 50}, {GA_Disabled, 1},
                                   {GA_Selected, 1}, {GA_ID, 7}, {TAG_DONE, 0}}),
                 0);
    CHECK_EQ(r.get16(group + gg_Width), 70u);
    CHECK_EQ(r.get16(group + gg_Height), 50u);
    CHECK_EQ(r.get16(group + gg_GadgetID), 7u);
    CHECK((r.get16(group + gg_Flags) & (GFLG_DISABLED | GFLG_SELECTED)) != 0);
    CHECK(spy.events.empty());
    CHECK_EQ(r.get16(m1 + gg_GadgetID), 0u);
    CHECK_EQ(r.get16(m1 + gg_Flags) & (GFLG_DISABLED | GFLG_SELECTED), 0u);

    spy.events.clear();
    const u32 update[] = {OM_UPDATE, r.tags(kTagList, {{GA_ID, 9}, {TAG_DONE, 0}}), 0, 0};
    bo.send(bo.class_of(group), group, update, 4);
    CHECK(spy.events.empty());
    CHECK_EQ(r.get16(m1 + gg_GadgetID), 0u);

    const u32 help[] = {GM_HELPTEST, 0, 0};
    CHECK_EQ(bo.send(bo.class_of(group), group, help, 3), GMR_HELPHIT);
    CHECK(spy.events.empty());
    const u32 layout[] = {GM_LAYOUT, 0, 1};
    CHECK_EQ(bo.send(bo.class_of(group), group, layout, 3), 0u);
    CHECK(spy.events.empty());

    spy.events.clear();
    bo.dispose_object(group);
    for (const u32 member : {m1, m2}) {
        const usize removed = group_method_index(spy, member, OM_REMOVE);
        const usize disposed = group_method_index(spy, member, OM_DISPOSE);
        CHECK(removed < spy.events.size());
        CHECK(disposed < spy.events.size());
        CHECK(removed < disposed);
    }
    CHECK_EQ(r.get32(group_class + cl_ObjectCount), 0u);
    CHECK_EQ(r.get32(member_class + cl_ObjectCount), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void groupgclass_moves_nested_groups_with_it() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 group_class = bo.find_class_named("groupgclass");
    GroupMemberSpy spy;
    const u32 member_class = make_group_member(bo, "nestedmemberclass", spy);
    const u32 before = r.exec.free_bytes();
    const u32 outer = bo.new_object(group_class, 0, 0);
    const u32 inner = bo.new_object(group_class, 0, 0);
    const u32 child = bo.new_object(
        member_class, 0,
        r.tags(kTagList, {{GA_Left, 3}, {GA_Top, 4}, {GA_Width, 10}, {GA_Height, 6},
                          {TAG_DONE, 0}}));
    CHECK(outer != 0 && inner != 0 && child != 0);

    const u32 add_child[] = {OM_ADDMEMBER, child};
    CHECK_EQ(bo.send(group_class, inner, add_child, 2), 1u);
    CHECK_EQ(r.get16(inner + gg_Width), 13u);
    CHECK_EQ(r.get16(inner + gg_Height), 10u);
    const u32 add_inner[] = {OM_ADDMEMBER, inner};
    CHECK_EQ(bo.send(group_class, outer, add_inner, 2), 1u);
    CHECK_EQ(r.get16(inner + gg_LeftEdge), 0u);
    CHECK_EQ(r.get16(inner + gg_TopEdge), 0u);
    CHECK_EQ(r.get16(outer + gg_Width), 13u);
    CHECK_EQ(r.get16(outer + gg_Height), 10u);

    spy.events.clear();
    CHECK_EQ(bo.set_attrs(outer, r.tags(kTagList, {{GA_Left, 5}, {GA_Top, 7}, {TAG_DONE, 0}}),
                          0),
             0u);
    CHECK_EQ(r.get16(outer + gg_LeftEdge), 5u);
    CHECK_EQ(r.get16(outer + gg_TopEdge), 7u);
    CHECK_EQ(r.get16(inner + gg_LeftEdge), 5u);
    CHECK_EQ(r.get16(inner + gg_TopEdge), 7u);
    CHECK_EQ(r.get16(child + gg_LeftEdge), 8u);
    CHECK_EQ(r.get16(child + gg_TopEdge), 11u);
    CHECK_EQ(r.get16(inner + gg_Width), 13u);
    CHECK_EQ(r.get16(outer + gg_Width), 13u);
    CHECK_EQ(spy.events.size(), 1u);
    CHECK_EQ(spy.events[0].method, OM_SET);
    CHECK(spy.renders.empty());

    bo.dispose_object(outer);
    CHECK_EQ(r.get32(group_class + cl_ObjectCount), 0u);
    CHECK_EQ(r.get32(member_class + cl_ObjectCount), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void groupgclass_forwards_render_and_mouse_input() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 group_class = bo.find_class_named("groupgclass");
    GroupMemberSpy spy;
    const u32 member_class = make_group_member(bo, "inputmemberclass", spy);
    const u32 window = open_window(r, IDCMP_GADGETDOWN | IDCMP_GADGETUP);
    const u32 group = bo.new_object(
        group_class, 0,
        r.tags(kTagList, {{GA_Immediate, 1}, {GA_RelVerify, 1}, {TAG_DONE, 0}}));
    const u32 m1 = bo.new_object(
        member_class, 0,
        r.tags(kTagList + 0x40, {{GA_Left, 5}, {GA_Top, 10}, {GA_Width, 20}, {GA_Height, 15},
                                 {TAG_DONE, 0}}));
    const u32 m2 = bo.new_object(
        member_class, 0,
        r.tags(kTagList + 0x80, {{GA_Left, 10}, {GA_Top, 10}, {GA_Width, 20}, {GA_Height, 15},
                                 {TAG_DONE, 0}}));
    const u32 add1[] = {OM_ADDMEMBER, m1};
    const u32 add2[] = {OM_ADDMEMBER, m2};
    bo.send(group_class, group, add1, 2);
    bo.send(group_class, group, add2, 2);
    bo.set_attrs(group, r.tags(kTagList + 0xc0, {{GA_Left, 20}, {GA_Top, 30}, {TAG_DONE, 0}}),
                 0);
    add_gadget(r, window, group);
    spy.renders.clear();
    render_gadget_now(r, window, group);
    CHECK(spy.renders == (std::vector<u32>{m1, m2}));

    // The first member added wins their overlap; input points are relative
    // to it.
    spy.events.clear();
    r.intuition.pointer_event(82, 92, 1, 1, 0, true);
    CHECK_EQ(spy.events.size(), 3u);
    CHECK_EQ(spy.events[0].object, m1);
    CHECK_EQ(spy.events[0].method, GM_HITTEST);
    CHECK_EQ(spy.events[0].x, 7);
    CHECK_EQ(spy.events[0].y, 2);
    CHECK_EQ(spy.events[1].object, m1);
    CHECK_EQ(spy.events[1].method, GM_GOACTIVE);
    CHECK_EQ(spy.events[1].x, 7);
    CHECK_EQ(spy.events[1].y, 2);
    CHECK_EQ(spy.events[2].object, m1);
    CHECK_EQ(spy.events[2].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[2].x, 7);
    CHECK_EQ(spy.events[2].y, 2);
    std::vector<GroupPosted> posts = group_posts(r, window);
    CHECK_EQ(posts.size(), 1u);
    CHECK_EQ(posts[0].cls, IDCMP_GADGETDOWN);
    CHECK_EQ(posts[0].address, group);

    spy.events.clear();
    r.intuition.pointer_event(83, 93, 1, 0, 0, true);
    CHECK_EQ(spy.events.size(), 1u);
    CHECK_EQ(spy.events[0].object, m1);
    CHECK_EQ(spy.events[0].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[0].x, 8);
    CHECK_EQ(spy.events[0].y, 3);

    spy.events.clear();
    r.intuition.pointer_event(82, 92, 0, 0, 1, false);
    CHECK_EQ(spy.events[0].object, m1);
    CHECK_EQ(spy.events[0].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[0].x, 7);
    CHECK_EQ(spy.events[0].y, 2);
    CHECK_EQ(group_method_index(spy, m1, GM_GOINACTIVE) < spy.events.size(), true);
    posts = group_posts(r, window);
    CHECK_EQ(posts.size(), 1u);
    CHECK_EQ(posts[0].cls, IDCMP_GADGETUP);
    CHECK_EQ(posts[0].address, group);

    // Released outside the pressed member: no GADGETUP.
    r.intuition.pointer_event(82, 92, 1, 1, 0, true);
    group_posts(r, window);
    spy.events.clear();
    r.intuition.pointer_event(72, 82, 0, 0, 1, false);
    CHECK_EQ(spy.events[0].object, m1);
    CHECK_EQ(spy.events[0].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[0].x, -3);
    CHECK_EQ(spy.events[0].y, -8);
    CHECK(group_posts(r, window).empty());

    // A gap between the members activates nothing.
    spy.events.clear();
    r.intuition.pointer_event(72, 82, 1, 1, 0, true);
    CHECK(spy.events.empty());
    CHECK(group_posts(r, window).empty());
    r.intuition.pointer_event(72, 82, 0, 0, 1, false);

    // A disabled member and a disabled group activate nothing.
    bo.set_attrs(m2, r.tags(kTagList + 0x100, {{GA_Disabled, 1}, {TAG_DONE, 0}}), 0);
    spy.events.clear();
    r.intuition.pointer_event(97, 92, 1, 1, 0, true);
    CHECK(spy.events.empty());
    CHECK(group_posts(r, window).empty());
    r.intuition.pointer_event(97, 92, 0, 0, 1, false);
    bo.set_attrs(group, r.tags(kTagList + 0x140, {{GA_Disabled, 1}, {TAG_DONE, 0}}), 0);
    spy.events.clear();
    r.intuition.pointer_event(82, 92, 1, 1, 0, true);
    CHECK(spy.events.empty());
    CHECK(group_posts(r, window).empty());
    r.intuition.pointer_event(82, 92, 0, 0, 1, false);
}

void groupgclass_nested_input_reports_the_outer_group() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 group_class = bo.find_class_named("groupgclass");
    GroupMemberSpy spy;
    const u32 member_class = make_group_member(bo, "nestedinputmemberclass", spy);
    const u32 window = open_window(r, IDCMP_GADGETDOWN | IDCMP_GADGETUP);
    const u32 outer = bo.new_object(
        group_class, 0,
        r.tags(kTagList, {{GA_Immediate, 1}, {GA_RelVerify, 1}, {TAG_DONE, 0}}));
    const u32 inner = bo.new_object(group_class, 0, 0);
    const u32 member = bo.new_object(
        member_class, 0,
        r.tags(kTagList + 0x40, {{GA_Left, 5}, {GA_Top, 5}, {GA_Width, 10}, {GA_Height, 10},
                                 {TAG_DONE, 0}}));
    const u32 add_member[] = {OM_ADDMEMBER, member};
    const u32 add_inner[] = {OM_ADDMEMBER, inner};
    CHECK_EQ(bo.send(group_class, inner, add_member, 2), 1u);
    CHECK_EQ(bo.send(group_class, outer, add_inner, 2), 1u);
    bo.set_attrs(outer, r.tags(kTagList + 0x80, {{GA_Left, 20}, {GA_Top, 30}, {TAG_DONE, 0}}),
                 0);
    CHECK_EQ(r.get16(member + gg_LeftEdge), 25u);
    CHECK_EQ(r.get16(member + gg_TopEdge), 35u);
    add_gadget(r, window, outer);
    group_posts(r, window);
    spy.events.clear();

    r.intuition.pointer_event(80, 90, 1, 1, 0, true);
    CHECK_EQ(spy.events.size(), 3u);
    CHECK_EQ(spy.events[0].object, member);
    CHECK_EQ(spy.events[0].method, GM_HITTEST);
    CHECK_EQ(spy.events[0].x, 5);
    CHECK_EQ(spy.events[0].y, 5);
    CHECK_EQ(spy.events[1].object, member);
    CHECK_EQ(spy.events[1].method, GM_GOACTIVE);
    CHECK_EQ(spy.events[2].object, member);
    CHECK_EQ(spy.events[2].method, GM_HANDLEINPUT);
    CHECK_EQ(spy.events[2].x, 5);
    CHECK_EQ(spy.events[2].y, 5);
    std::vector<GroupPosted> posts = group_posts(r, window);
    CHECK_EQ(posts.size(), 1u);
    CHECK_EQ(posts[0].cls, IDCMP_GADGETDOWN);
    CHECK_EQ(posts[0].address, outer);

    r.intuition.pointer_event(80, 90, 0, 0, 1, false);
    posts = group_posts(r, window);
    CHECK_EQ(posts.size(), 1u);
    CHECK_EQ(posts[0].cls, IDCMP_GADGETUP);
    CHECK_EQ(posts[0].address, outer);
}

void groupgclass_uses_only_its_own_activation_flags() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 group_class = bo.find_class_named("groupgclass");
    GroupMemberSpy spy;
    const u32 member_class = make_group_member(bo, "flagmemberclass", spy);
    const u32 window = open_window(r, IDCMP_GADGETDOWN | IDCMP_GADGETUP);
    const u32 group = bo.new_object(group_class, 0, 0);
    const u32 member = bo.new_object(
        member_class, 0,
        r.tags(kTagList + 0x40, {{GA_Left, 5}, {GA_Top, 5}, {GA_Width, 10}, {GA_Height, 10},
                                 {GA_Immediate, 1}, {GA_RelVerify, 1}, {TAG_DONE, 0}}));
    const u32 add[] = {OM_ADDMEMBER, member};
    bo.send(group_class, group, add, 2);
    bo.set_attrs(group, r.tags(kTagList + 0x80, {{GA_Left, 20}, {GA_Top, 20}, {TAG_DONE, 0}}),
                 0);
    add_gadget(r, window, group);
    group_posts(r, window);

    r.intuition.pointer_event(80, 80, 1, 1, 0, true);
    r.intuition.pointer_event(80, 80, 0, 0, 1, false);
    CHECK(group_posts(r, window).empty());

    bo.set_attrs(group, r.tags(kTagList + 0xc0, {{GA_Immediate, 1}, {GA_RelVerify, 1},
                                                  {TAG_DONE, 0}}),
                 0);
    r.intuition.pointer_event(80, 80, 1, 1, 0, true);
    std::vector<GroupPosted> posts = group_posts(r, window);
    CHECK_EQ(posts.size(), 1u);
    CHECK_EQ(posts[0].cls, IDCMP_GADGETDOWN);
    CHECK_EQ(posts[0].address, group);
    r.intuition.pointer_event(80, 80, 0, 0, 1, false);
    posts = group_posts(r, window);
    CHECK_EQ(posts.size(), 1u);
    CHECK_EQ(posts[0].cls, IDCMP_GADGETUP);
    CHECK_EQ(posts[0].address, group);
}

void groupgclass_untrusted_lists_end() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 group_class = bo.find_class_named("groupgclass");
    GroupMemberSpy spy;
    const u32 member_class = make_group_member(bo, "loopmemberclass", spy);
    const u32 before = r.exec.free_bytes();
    const u32 render[] = {GM_RENDER, 0, 0, GREDRAW_REDRAW};

    // A group added to itself ends.
    const u32 self_group = bo.new_object(group_class, 0, 0);
    const u32 self_add[] = {OM_ADDMEMBER, self_group};
    CHECK_EQ(bo.send(group_class, self_group, self_add, 2), 1u);
    CHECK_EQ(bo.send(group_class, self_group, render, 4), 0u);
    bo.dispose_object(self_group);

    // A member list made into a loop ends.
    const u32 group = bo.new_object(group_class, 0, 0);
    const u32 m1 = bo.new_object(
        member_class, 0,
        r.tags(kTagList, {{GA_Width, 10}, {GA_Height, 10}, {TAG_DONE, 0}}));
    const u32 m2 = bo.new_object(
        member_class, 0,
        r.tags(kTagList + 0x40, {{GA_Width, 10}, {GA_Height, 10}, {TAG_DONE, 0}}));
    const u32 add1[] = {OM_ADDMEMBER, m1};
    const u32 add2[] = {OM_ADDMEMBER, m2};
    bo.send(group_class, group, add1, 2);
    bo.send(group_class, group, add2, 2);
    r.put32(m2 - Object_SIZEOF, m1 - Object_SIZEOF);
    spy.renders.clear();
    CHECK_EQ(bo.send(group_class, group, render, 4), 0u);
    CHECK(spy.renders == (std::vector<u32>{m1, m2}));
    CHECK_EQ(bo.set_attrs(group, r.tags(kTagList + 0x80, {{GA_Left, 5}, {TAG_DONE, 0}}), 0),
             0u);
    CHECK_EQ(r.get16(m1 + gg_LeftEdge), 5u);
    CHECK_EQ(r.get16(m2 + gg_LeftEdge), 5u);
    bo.dispose_object(group);
    CHECK_EQ(r.get32(group_class + cl_ObjectCount), 0u);
    CHECK_EQ(r.get32(member_class + cl_ObjectCount), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
}

// Groups in groups have no limit of their own, and two that hold one another
// end at the host stack's end.
void groupgclass_nests_as_deep_as_the_stack_allows() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 group_class = bo.find_class_named("groupgclass");
    GroupMemberSpy spy;
    const u32 member_class = make_group_member(bo, "deepmemberclass", spy);
    const u32 render[] = {GM_RENDER, 0, 0, GREDRAW_REDRAW};
    const u32 leaf = bo.new_object(
        member_class, 0, r.tags(kTagList, {{GA_Width, 10}, {GA_Height, 6}, {TAG_DONE, 0}}));
    CHECK(leaf != 0);
    u32 outer = leaf;
    for (u32 i = 0; i < 100; ++i) {
        const u32 group = bo.new_object(group_class, 0, 0);
        const u32 add[] = {OM_ADDMEMBER, outer};
        CHECK_EQ(bo.send(group_class, group, add, 2), 1u);
        outer = group;
    }
    // OM_UPDATE moves a group as OM_SET does.
    const u32 update[] = {OM_UPDATE,
                          r.tags(kTagList, {{GA_Left, 5}, {GA_Top, 7}, {TAG_DONE, 0}}), 0, 0};
    bo.send(group_class, outer, update, 4);
    CHECK_EQ(r.get16(leaf + gg_LeftEdge), 5u);
    CHECK_EQ(r.get16(leaf + gg_TopEdge), 7u);
    bo.send(group_class, outer, render, 4);
    CHECK(spy.renders == (std::vector<u32>{leaf}));
    bo.dispose_object(outer);
    CHECK_EQ(r.get32(group_class + cl_ObjectCount), 0u);
    CHECK_EQ(r.get32(member_class + cl_ObjectCount), 0u);

    const u32 one = bo.new_object(group_class, 0, 0);
    const u32 two = bo.new_object(group_class, 0, 0);
    const u32 add_two[] = {OM_ADDMEMBER, two};
    CHECK_EQ(bo.send(group_class, one, add_two, 2), 1u);
    // The list of two, forged to name one.
    const u32 list = two + r.get16(group_class + cl_InstOffset);
    const u32 node = one - Object_SIZEOF;
    r.put32(list, node);
    r.put32(list + 8, node);
    r.put32(node, list + 4);
    r.put32(node + 4, list);
    g_stack_deepest = 0;
    r.jit.set_stack_probe(small_stack, nullptr);
    const u32 result = [&] {
        g_stack_start = reinterpret_cast<u64>(__builtin_frame_address(0));
        return bo.send(group_class, one, render, 4);
    }();
    r.jit.set_stack_probe(nullptr, nullptr);
    CHECK_EQ(result, 0u);
    CHECK(g_stack_deepest > 0 && g_stack_deepest < kSmallStack);
}

struct Partner {
    Boopsi* boopsi = nullptr;
    u32 partner = 0;
    u32 disposed = 0;
};

// Takes its partner out of the group and disposes it as it goes itself.
u32 partner_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Partner& p = *static_cast<Partner*>(ctx);
    native::Bus b(*g_machine);
    if (b.r32(msg) == OM_DISPOSE) {
        ++p.disposed;
        if (const u32 other = std::exchange(p.partner, 0); other != 0 && other != object) {
            const u32 remove[] = {OM_REMOVE};
            p.boopsi->send(p.boopsi->class_of(other), other, remove, 1);
            p.boopsi->dispose_object(other);
        }
    }
    return p.boopsi->call_super(cl, object, msg);
}

void groupgclass_disposes_each_member_once() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u32 group_class = bo.find_class_named("groupgclass");
    Partner partner;
    partner.boopsi = &bo;
    const u32 cl =
        bo.make_native_class("partnerclass", bo.gadget_class(), 0, partner_dispatch, &partner);
    const u32 before = r.exec.free_bytes();
    const u32 group = bo.new_object(group_class, 0, 0);
    u32 members[3];
    for (u32& member : members) {
        member = bo.new_object(cl, 0, 0);
        const u32 add[] = {OM_ADDMEMBER, member};
        bo.send(group_class, group, add, 2);
    }
    partner.partner = members[1];
    bo.dispose_object(group);
    CHECK_EQ(partner.disposed, 3u);
    CHECK_EQ(r.get32(cl + cl_ObjectCount), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void gm_layout_goes_to_gadgets_with_a_relative_box() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    Seen seen;
    seen.boopsi = &bo;
    const u32 cl = bo.make_native_class("layoutgclass", bo.gadget_class(), 0, seen_dispatch, &seen);
    const u32 window = open_window(r, 0);

    // A box of its own: no layout.
    const u32 fixed = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Width, 10}, {GA_Height, 10},
                                                            {TAG_DONE, 0}}));
    add_gadget(r, window, fixed);
    CHECK(seen.layouts.empty());

    // GA_RelWidth and GA_RelSpecial both get it as they join the window.
    const u32 wide = bo.new_object(cl, 0, r.tags(kTagList, {{GA_RelWidth, static_cast<u32>(-20)},
                                                           {GA_Height, 10}, {TAG_DONE, 0}}));
    add_gadget(r, window, wide);
    CHECK_EQ(seen.layouts.size(), 1u);
    CHECK_EQ(seen.layouts[0], 1u);
    const u32 special = bo.new_object(cl, 0, r.tags(kTagList, {{GA_RelSpecial, 1}, {GA_Width, 4},
                                                              {GA_Height, 4}, {TAG_DONE, 0}}));
    CHECK_EQ(r.get16(special + gg_Flags) & GFLG_RELSPECIAL, GFLG_RELSPECIAL);
    add_gadget(r, window, special);
    CHECK_EQ(seen.layouts.size(), 2u);

    // A new size sends it again, not initial, to both.
    CHECK(r.intuition.window_limits(window, 50, 50, 400, 300));
    r.intuition.size_window_to(window, 300, 150);
    CHECK_EQ(r.get16(window + wd_Width), 300u);
    CHECK_EQ(seen.layouts.size(), 4u);
    CHECK_EQ(seen.layouts[2], 0u);
    CHECK_EQ(seen.layouts[3], 0u);

    // A window opened with the gadget lays it out before drawing it.
    seen.layouts.clear();
    const u32 other = bo.new_object(cl, 0, r.tags(kTagList, {{GA_RelHeight, static_cast<u32>(-4)},
                                                            {GA_Width, 10}, {TAG_DONE, 0}}));
    r.put32(kNewWindow + nw_FirstGadget, other);
    r.cpu().a[0] = kNewWindow;
    const u32 second = r.result(Base::Intuition, intuition_lvo::OpenWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(second != 0);
    CHECK_EQ(seen.layouts.size(), 1u);
    CHECK_EQ(seen.layouts[0], 1u);
}

void the_active_custom_gadget_gets_timer_events() {
    GfxRig r;
    g_machine = &r.machine;
    g_now_us = 1000000;
    r.intuition.set_clock(fake_clock);
    Boopsi& bo = r.intuition.boopsi();
    Seen seen;
    seen.boopsi = &bo;
    const u32 cl = bo.make_native_class("tickgclass", bo.gadget_class(), 0, seen_dispatch, &seen);
    const u32 window = open_window(r, 0);
    const u32 g = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 20},
                                                        {GA_Width, 30}, {GA_Height, 12},
                                                        {TAG_DONE, 0}}));
    add_gadget(r, window, g);

    // Nothing to send while no gadget has the input.
    r.intuition.intui_ticks();
    CHECK(seen.inputs.empty());
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    CHECK(seen.inputs == (std::vector<u32>{2}));
    g_now_us += 100000;
    r.intuition.intui_ticks();
    CHECK(seen.inputs == (std::vector<u32>{2, 6}));
    // At most ten a second.
    r.intuition.intui_ticks();
    CHECK(seen.inputs == (std::vector<u32>{2, 6}));
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    CHECK(seen.inputs == (std::vector<u32>{2, 6, 2}));
    g_now_us += 100000;
    r.intuition.intui_ticks();
    CHECK(seen.inputs == (std::vector<u32>{2, 6, 2}));
}

// The window's IDCMP_IDCMPUPDATE messages and GADGETUPs, in order.
struct Heard {
    std::vector<u32> updates;  // the data of the first pair
    std::vector<u32> tags;     // the tag of the first pair
    u32 gadget_ups = 0;
    u32 up_code = 0;
};

Heard hear(GfxRig& r, u32 window) {
    const u32 port = r.get32(window + wd_UserPort);
    Heard heard;
    for (u32 msg = get_msg(r, port); msg != 0; msg = get_msg(r, port)) {
        const u32 cls = r.get32(msg + im_Class);
        if (cls == IDCMP_IDCMPUPDATE) {
            const u32 list = r.get32(msg + im_IAddress);
            heard.tags.push_back(r.get32(list));
            heard.updates.push_back(r.get32(list + 4));
        } else if (cls == IDCMP_GADGETUP) {
            ++heard.gadget_ups;
            heard.up_code = r.get16(msg + im_Code);
        }
        reply_msg(r, msg);
    }
    return heard;
}

void buttongclass_repeats_while_held() {
    GfxRig r;
    g_now_us = 1000000;
    r.intuition.set_clock(fake_clock);
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, IDCMP_IDCMPUPDATE | IDCMP_GADGETUP);
    const u32 arrow = bo.new_object(bo.sysi_class(), 0,
                                    r.tags(kTagList, {{SYSIA_Which, UPIMAGE}, {TAG_DONE, 0}}));
    CHECK(arrow != 0);
    r.str(kBuffer, "buttongclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList + 0x40, {{GA_Left, 20}, {GA_Top, 20}, {GA_Image, arrow},
                                           {GA_ID, 5}, {GA_RelVerify, 1},
                                           {ICA_TARGET, ICTARGET_IDCMP}, {TAG_DONE, 0}});
    const u32 button = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(button != 0);
    CHECK_EQ(r.get32(bo.class_of(button) + cl_Super), bo.gadget_class());
    // The image's size.
    CHECK_EQ(r.get16(button + gg_Width), 14u);
    CHECK_EQ(r.get16(button + gg_Height), 11u);
    add_gadget(r, window, button);

    // The press selects it and tells the window its GA_ID.
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, GFLG_SELECTED);
    Heard heard = hear(r, window);
    CHECK_EQ(heard.updates.size(), 1u);
    CHECK_EQ(heard.tags[0], GA_ID);
    CHECK_EQ(heard.updates[0], 5u);

    // Each timer event while held says it again.
    for (u32 i = 0; i < 3; ++i) {
        g_now_us += 100000;
        r.intuition.intui_ticks();
    }
    CHECK_EQ(hear(r, window).updates.size(), 3u);

    // Off the button it shows released and still tells its ID, made
    // negative; back on, it repeats the positive one again.
    r.intuition.pointer_event(150, 120, 1, 0, 0, true);
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, 0u);
    g_now_us += 100000;
    r.intuition.intui_ticks();
    heard = hear(r, window);
    CHECK_EQ(heard.updates.size(), 1u);
    CHECK_EQ(heard.updates[0], 0u - 5u);
    r.intuition.pointer_event(76, 76, 1, 0, 0, true);
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, GFLG_SELECTED);

    // Let go over it: a last update and the GADGETUP.
    r.intuition.pointer_event(76, 76, 0, 0, 1, false);
    CHECK_EQ(r.get16(button + gg_Flags) & GFLG_SELECTED, 0u);
    heard = hear(r, window);
    CHECK_EQ(heard.updates.size(), 1u);
    CHECK_EQ(heard.updates[0], 5u);
    CHECK_EQ(heard.gadget_ups, 1u);
    CHECK_EQ(heard.up_code, 5u);

    // Let go off it: its negative ID, and no GADGETUP.
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    hear(r, window);
    r.intuition.pointer_event(150, 120, 0, 0, 1, true);
    heard = hear(r, window);
    CHECK_EQ(heard.updates.size(), 1u);
    CHECK_EQ(heard.updates[0], 0u - 5u);
    CHECK_EQ(heard.gadget_ups, 0u);
}

u32 get(GfxRig& r, u32 attr, u32 object) {
    CHECK(r.intuition.boopsi().get_attr(attr, object, kBuffer + 0x40) != 0);
    return r.get32(kBuffer + 0x40);
}

void propgclass_counts_lines_and_follows_the_knob() {
    GfxRig r;
    g_now_us = 1000000;
    r.intuition.set_clock(fake_clock);
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, IDCMP_IDCMPUPDATE | IDCMP_GADGETUP);
    r.str(kBuffer, "propgclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 20}, {GA_Width, 16},
                                    {GA_Height, 100}, {GA_RelVerify, 1}, {GA_ID, 3},
                                    {PGA_Freedom, FREEVERT}, {PGA_Total, 100},
                                    {PGA_Visible, 10}, {PGA_Top, 45},
                                    {ICA_TARGET, ICTARGET_IDCMP}, {TAG_DONE, 0}});
    const u32 prop = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(prop != 0);
    const u32 pi = r.get32(prop + gg_SpecialInfo);
    CHECK(pi != 0);
    CHECK_EQ(r.get16(pi + pi_Flags) & (FREEVERT | FREEHORIZ | AUTOKNOB), FREEVERT | AUTOKNOB);
    CHECK_EQ(r.get16(pi + pi_VertBody), 10u * 0xFFFF / 100);
    CHECK_EQ(r.get16(pi + pi_VertPot), 45u * 0xFFFF / 90);
    CHECK_EQ(get(r, PGA_Top, prop), 45u);
    CHECK_EQ(get(r, PGA_Total, prop), 100u);
    CHECK_EQ(get(r, PGA_Visible, prop), 10u);
    // A top past the end stops at the last page.
    bo.set_attrs(prop, r.tags(kTagList, {{PGA_Top, 500}, {TAG_DONE, 0}}), 0);
    CHECK_EQ(get(r, PGA_Top, prop), 90u);
    CHECK_EQ(r.get16(pi + pi_VertPot), 0xFFFFu);
    CHECK(bo.set_attrs(prop, r.tags(kTagList, {{PGA_Top, 45}, {TAG_DONE, 0}}), 0) != 0);
    // Setting what it has already changes nothing.
    CHECK_EQ(bo.set_attrs(prop, r.tags(kTagList, {{PGA_Top, 45}, {TAG_DONE, 0}}), 0), 0u);
    add_gadget(r, window, prop);

    // The box is window rows 20..119; inside it rows 21..118 carry the
    // knob, 9 rows high, with 89 rows of travel: at 45 of 90 it starts at
    // row 21 + 44.
    const i32 knob_top = 50 + 21 + 44;
    r.intuition.pointer_event(78, knob_top + 4, 1, 1, 0, true);
    CHECK_EQ(r.get16(pi + pi_Flags) & KNOBHIT, KNOBHIT);
    CHECK(hear(r, window).updates.empty());
    r.intuition.pointer_event(78, knob_top + 24, 1, 0, 0, true);
    const u32 dragged = get(r, PGA_Top, prop);
    CHECK(dragged > 45u);
    Heard heard = hear(r, window);
    CHECK_EQ(heard.updates.size(), 1u);
    CHECK_EQ(heard.tags[0], PGA_Top);
    CHECK_EQ(heard.updates[0], dragged);
    r.intuition.pointer_event(78, knob_top + 24, 0, 0, 1, false);
    CHECK_EQ(r.get16(pi + pi_Flags) & KNOBHIT, 0u);
    heard = hear(r, window);
    CHECK_EQ(heard.updates.size(), 1u);
    CHECK_EQ(heard.updates[0], dragged);
    CHECK_EQ(heard.gadget_ups, 1u);
    CHECK_EQ(heard.up_code, dragged);

    // A press above the knob moves it a page up, and each timer event
    // while held another, until the knob reaches the pointer.
    bo.set_attrs(prop, r.tags(kTagList, {{PGA_Top, 90}, {TAG_DONE, 0}}), 0);
    r.intuition.pointer_event(78, 50 + 22, 1, 1, 0, true);
    CHECK_EQ(get(r, PGA_Top, prop), 80u);
    g_now_us += 100000;
    r.intuition.intui_ticks();
    CHECK_EQ(get(r, PGA_Top, prop), 70u);
    for (u32 i = 0; i < 20; ++i) {
        g_now_us += 100000;
        r.intuition.intui_ticks();
    }
    CHECK_EQ(get(r, PGA_Top, prop), 0u);
    r.intuition.pointer_event(78, 50 + 22, 0, 0, 1, false);
    heard = hear(r, window);
    CHECK(heard.updates.size() >= 3u);
    CHECK_EQ(heard.updates.back(), 0u);
}

// strgclass carries its StringInfo and StringExtend as instance data and
// fills them from the STRINGA_ attributes.
void strgclass_keeps_its_string_info_and_attributes() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 before = r.exec.free_bytes();
    r.str(kBuffer, "strgclass");
    r.str(kBuffer + 0x80, "hello");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList, {{STRINGA_MaxChars, 20},
                                    {STRINGA_TextVal, kBuffer + 0x80}, {TAG_DONE, 0}});
    const u32 gadget = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(gadget != 0);
    CHECK_EQ(bo.class_of(gadget), bo.find_class_named("strgclass"));
    const u32 si = r.get32(gadget + gg_SpecialInfo);
    CHECK(si >= gadget + ExtGadget_SIZEOF);
    CHECK(si < gadget + ExtGadget_SIZEOF + StringInfo_SIZEOF);
    const u32 buffer = r.get32(si + si_Buffer);
    CHECK(buffer != 0);
    CHECK(r.read_str(buffer) == "hello");
    CHECK_EQ(r.get16(si + si_NumChars), 5u);
    CHECK_EQ(r.get16(si + si_MaxChars), 20u);
    CHECK(r.get32(si + si_Extension) != 0);
    CHECK((r.get16(gadget + gg_Activation) & GACT_STRINGEXTEND) != 0);
    CHECK_EQ(get(r, STRINGA_TextVal, gadget), buffer);

    // Thirty characters do not fit a field of twenty: nineteen stay.
    r.str(kBuffer + 0x100, "abcdefghijklmnopqrstuvwxyz0123");
    CHECK(bo.set_attrs(gadget, r.tags(kTagList, {{STRINGA_TextVal, kBuffer + 0x100},
                                                  {TAG_DONE, 0}}), 0) != 0);
    CHECK(r.read_str(buffer) == "abcdefghijklmnopqrs");
    CHECK_EQ(r.get16(si + si_NumChars), 19u);
    CHECK_EQ(r.get8(buffer + 19), 0u);

    // A long value is the number and its decimal text.
    CHECK(bo.set_attrs(gadget, r.tags(kTagList, {{STRINGA_LongVal, static_cast<u32>(-1234)},
                                                  {TAG_DONE, 0}}), 0) != 0);
    CHECK((r.get16(gadget + gg_Activation) & GACT_LONGINT) != 0);
    CHECK_EQ(r.get32(si + si_LongInt), static_cast<u32>(-1234));
    CHECK(r.read_str(buffer) == "-1234");
    CHECK_EQ(get(r, STRINGA_LongVal, gadget), static_cast<u32>(-1234));
    // Setting what it has already changes nothing.
    CHECK_EQ(bo.set_attrs(gadget, r.tags(kTagList, {{STRINGA_LongVal, static_cast<u32>(-1234)},
                                                    {TAG_DONE, 0}}), 0), 0u);

    bo.dispose_object(gadget);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void strgclass_owns_only_the_buffers_it_makes() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    r.str(kBuffer, "strgclass");

    // Without a size the text holds 128 characters, with a long value 15.
    const u32 free_before = r.exec.free_bytes();
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList, {{TAG_DONE, 0}});
    const u32 plain = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(plain != 0);
    const u32 plain_info = r.get32(plain + gg_SpecialInfo);
    CHECK_EQ(r.get16(plain_info + si_MaxChars), 128u);
    // Its own buffers given back to it stay its own, and go with it.
    bo.set_attrs(plain, r.tags(kTagList, {{STRINGA_Buffer, r.get32(plain_info + si_Buffer)},
                                          {STRINGA_UndoBuffer,
                                           r.get32(plain_info + si_UndoBuffer)},
                                          {TAG_DONE, 0}}),
                 0);
    bo.dispose_object(plain);
    CHECK_EQ(r.exec.free_bytes(), free_before);

    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList, {{STRINGA_LongVal, static_cast<u32>(-1)}, {TAG_DONE, 0}});
    const u32 long_int = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(long_int != 0);
    const u32 long_info = r.get32(long_int + gg_SpecialInfo);
    CHECK_EQ(r.get16(long_info + si_MaxChars), 15u);
    CHECK(r.read_str(r.get32(long_info + si_Buffer)) == "-1");
    bo.dispose_object(long_int);

    // A buffer the caller gives stays the caller's, as it was: it is still
    // allocated once the object is gone.
    const u32 pattern = r.exec.raw_alloc(8, MEMF_PUBLIC);
    CHECK(pattern != 0);
    r.put32(pattern, 0xA5A5A5A5);
    r.put32(pattern + 4, 0x5A5A5A5A);
    const u32 before = r.exec.free_bytes();
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = r.tags(kTagList, {{STRINGA_MaxChars, 8}, {STRINGA_Buffer, pattern},
                                    {TAG_DONE, 0}});
    const u32 made = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(made != 0);
    const u32 info = r.get32(made + gg_SpecialInfo);
    CHECK_EQ(r.get32(info + si_Buffer), pattern);
    bo.dispose_object(made);
    CHECK_EQ(r.exec.free_bytes(), before);
    CHECK_EQ(r.get32(pattern), 0xA5A5A5A5u);
    CHECK_EQ(r.get32(pattern + 4), 0x5A5A5A5Au);
}

// A dispatcher in 68000 code, at kCode + 0x180, that passes every method
// on to its superclass.
constexpr u32 kStrgDispatcher = kCode + 0x180;

void put_strg_dispatcher(GfxRig& r) {
    const u16 code[] = {
        0x2F0B,          // move.l a3,-(sp)
        0x2068, 0x0018,  // movea.l cl_Super(a0),a0
        0x2668, 0x0008,  // movea.l h_Entry(a0),a3
        0x4E93,          // jsr (a3)
        0x265F,          // movea.l (sp)+,a3
        0x4E75,          // rts
    };
    for (u32 i = 0; i < sizeof code / sizeof code[0]; ++i) {
        r.put16(kStrgDispatcher + i * 2, code[i]);
    }
    r.jit.flush();
}

void a_strgclass_subclass_reaches_the_same_string_info() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    put_strg_dispatcher(r);
    r.str(kBuffer, "strgclass");
    const u32 cl = bo.make_class(0, kBuffer, 0, 0, 0);
    CHECK(cl != 0);
    r.put32(cl + h_Entry, kStrgDispatcher);
    r.str(kBuffer + 0x80, "sub");
    const u32 object = bo.new_object(cl, 0, r.tags(kTagList, {{STRINGA_MaxChars, 10},
                                                              {STRINGA_TextVal, kBuffer + 0x80},
                                                              {TAG_DONE, 0}}));
    CHECK(object != 0);
    const u32 si = r.get32(object + gg_SpecialInfo);
    CHECK(si != 0);
    CHECK_EQ(r.get16(si + si_MaxChars), 10u);
    CHECK(r.read_str(r.get32(si + si_Buffer)) == "sub");
    bo.dispose_object(object);
}

// Raw key codes and the Shift qualifier.
constexpr u16 kKeyA = 0x20;
constexpr u16 kKeyB = 0x35;
constexpr u16 kKeyC = 0x33;
constexpr u16 kKeyX = 0x32;
constexpr u16 kKeyQ = 0x10;
constexpr u16 kKeyH = 0x25;
constexpr u16 kKeyJ = 0x26;
constexpr u16 kKeyM = 0x37;
constexpr u16 kKey0 = 0x0A;
constexpr u16 kKey1 = 0x01;
constexpr u16 kKey2 = 0x02;
constexpr u16 kKey4 = 0x04;
constexpr u16 kKeyMinus = 0x0B;
constexpr u16 kKeyBackspace = 0x41;
constexpr u16 kKeyReturn = 0x44;
constexpr u16 kKeyTab = 0x42;
constexpr u16 kKeyEsc = 0x45;
constexpr u16 kKeyDelete = 0x46;
constexpr u16 kKeyHelp = 0x5F;
constexpr u16 kKeyF1 = 0x50;
constexpr u16 kKeyUpArrow = 0x4C;
constexpr u16 kKeyDownArrow = 0x4D;
constexpr u16 kKeyRight = 0x4E;
constexpr u16 kKeyLeft = 0x4F;
constexpr u16 kKeyUp = 0x80;
constexpr u16 kShift = 0x0001;
constexpr u16 kCtrl = 0x0008;
constexpr u16 kAlt = 0x0010;
constexpr u16 kLAmiga = 0x0040;
constexpr u16 kRAmiga = 0x0080;

// A key pressed and let go.
void tap(GfxRig& r, u16 code, u16 qualifier = 0) {
    r.intuition.raw_key(code, qualifier);
    r.intuition.raw_key(code | kKeyUp, qualifier);
}

// What the window heard of a string gadget: its GADGETUPs with their
// codes, its RAWKEYs, and the IDCMPUPDATE lists as tag and data pairs.
struct Typed {
    std::vector<u32> ups;
    u32 raw_keys = 0;
    std::vector<std::vector<std::pair<u32, u32>>> updates;
};

Typed typed(GfxRig& r, u32 window) {
    const u32 port = r.get32(window + wd_UserPort);
    Typed heard;
    for (u32 msg = get_msg(r, port); msg != 0; msg = get_msg(r, port)) {
        const u32 cls = r.get32(msg + im_Class);
        if (cls == IDCMP_GADGETUP) {
            heard.ups.push_back(r.get16(msg + im_Code));
        } else if (cls == IDCMP_RAWKEY) {
            ++heard.raw_keys;
        } else if (cls == IDCMP_IDCMPUPDATE) {
            std::vector<std::pair<u32, u32>> pairs;
            u32 list = r.get32(msg + im_IAddress);
            for (u32 i = 0; i < 8 && r.get32(list) != TAG_DONE; ++i, list += 8) {
                pairs.emplace_back(r.get32(list), r.get32(list + 4));
            }
            heard.updates.push_back(pairs);
        }
        reply_msg(r, msg);
    }
    return heard;
}

u32 make_string(GfxRig& r, i32 top, u32 id, std::initializer_list<std::pair<u32, u32>> more) {
    std::vector<std::pair<u32, u32>> tags = {
        {GA_Left, 20},  {GA_Top, static_cast<u32>(top)}, {GA_Width, 100},
        {GA_Height, 12}, {GA_ID, id},                    {GA_RelVerify, 1},
        {ICA_TARGET, ICTARGET_IDCMP}};
    tags.insert(tags.end(), more.begin(), more.end());
    tags.emplace_back(TAG_DONE, 0);
    r.str(kBuffer, "strgclass");
    r.cpu().a[0] = 0;
    r.cpu().a[1] = kBuffer;
    r.cpu().a[2] = kTagList;
    for (usize i = 0; i < tags.size(); ++i) {
        r.put32(kTagList + i * 8, tags[i].first);
        r.put32(kTagList + i * 8 + 4, tags[i].second);
    }
    const u32 gadget = r.result(Base::Intuition, intuition_lvo::NewObjectA);
    CHECK(gadget != 0);
    return gadget;
}

u32 make_plain_string(GfxRig& r, i32 top, u32 max_chars) {
    const u32 gadget = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 si = r.exec.raw_alloc(StringInfo_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 buffer = r.exec.raw_alloc(max_chars, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 undo = r.exec.raw_alloc(max_chars, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(gadget != 0 && si != 0 && buffer != 0 && undo != 0);
    r.put16(gadget + gg_LeftEdge, 20);
    r.put16(gadget + gg_TopEdge, static_cast<u32>(top));
    r.put16(gadget + gg_Width, 100);
    r.put16(gadget + gg_Height, 12);
    r.put16(gadget + gg_Flags, GFLG_GADGHCOMP);
    r.put16(gadget + gg_Activation, GACT_RELVERIFY);
    r.put16(gadget + gg_GadgetType, GTYP_STRGADGET);
    r.put32(gadget + gg_SpecialInfo, si);
    r.put32(si + si_Buffer, buffer);
    r.put32(si + si_UndoBuffer, undo);
    r.put16(si + si_MaxChars, max_chars);
    return gadget;
}

std::string text_of(GfxRig& r, u32 gadget) {
    return r.read_str(r.get32(r.get32(gadget + gg_SpecialInfo) + si_Buffer));
}

// A click puts the strgclass gadget in charge of the keys: they edit its
// text and go to no window as RAWKEY. Return ends the editing with a
// GADGETUP and tells the targets the text.
void strgclass_edits_its_text_with_keys() {
    GfxRig r;
    KeymapLibrary keymaps;
    CHECK(keymaps.init(r.machine, r.exec));
    r.intuition.set_keymap_library(&keymaps);
    const u32 window = open_window(r, IDCMP_IDCMPUPDATE | IDCMP_GADGETUP | IDCMP_RAWKEY);
    const u32 gadget = make_string(r, 20, 7, {{STRINGA_MaxChars, 20},
                                              {STRINGA_Pens, 0x0302}});
    const u32 extend = r.get32(r.get32(gadget + gg_SpecialInfo) + si_Extension);
    // The text pen, then the background's.
    CHECK_EQ(r.get8(extend + sex_Pens), 2u);
    CHECK_EQ(r.get8(extend + sex_Pens + 1), 3u);
    add_gadget(r, window, gadget);

    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    CHECK(r.intuition.gadget_has_keys());
    tap(r, kKeyA);
    tap(r, kKeyB);
    tap(r, kKeyBackspace);
    tap(r, kKeyC);
    CHECK(text_of(r, gadget) == "ac");
    Typed heard = typed(r, window);
    CHECK_EQ(heard.raw_keys, 0u);
    CHECK(heard.ups.empty());
    CHECK(heard.updates.empty());

    r.intuition.raw_key(kKeyReturn, 0);
    CHECK(!r.intuition.gadget_has_keys());
    CHECK(text_of(r, gadget) == "ac");
    heard = typed(r, window);
    CHECK_EQ(heard.raw_keys, 0u);
    CHECK(heard.ups == std::vector<u32>{0});
    CHECK_EQ(heard.updates.size(), 1u);
    if (heard.updates.size() == 1) {
        const auto& pairs = heard.updates[0];
        CHECK(std::find(pairs.begin(), pairs.end(), std::make_pair(GA_ID, 7u)) != pairs.end());
        CHECK(std::find(pairs.begin(), pairs.end(),
                        std::make_pair(STRINGA_TextVal, r.get32(r.get32(gadget + gg_SpecialInfo) +
                                                                si_Buffer))) != pairs.end());
    }

    // The keys go to the window again; the release of Return is swallowed.
    r.intuition.raw_key(kKeyReturn | kKeyUp, 0);
    CHECK_EQ(typed(r, window).raw_keys, 0u);
    tap(r, kKeyA);
    CHECK_EQ(typed(r, window).raw_keys, 2u);
    CHECK(text_of(r, gadget) == "ac");
}

// ActivateGadget keeps the cursor where it is. An integer gadget ends with
// its number as the text shows it, without the zeros in front.
void an_integer_strgclass_ends_with_its_number() {
    GfxRig r;
    KeymapLibrary keymaps;
    CHECK(keymaps.init(r.machine, r.exec));
    r.intuition.set_keymap_library(&keymaps);
    const u32 window = open_window(r, IDCMP_IDCMPUPDATE | IDCMP_GADGETUP);
    const u32 gadget = make_string(r, 20, 4, {{STRINGA_LongVal, 0}});
    const u32 si = r.get32(gadget + gg_SpecialInfo);
    add_gadget(r, window, gadget);
    r.put16(si + si_BufferPos, 1);
    r.cpu().a[0] = gadget;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK(r.result(Base::Intuition, intuition_lvo::ActivateGadget) != 0);
    CHECK(r.intuition.gadget_has_keys());
    CHECK_EQ(r.get16(si + si_BufferPos), 1u);
    tap(r, kKeyBackspace);
    tap(r, kKey0);
    tap(r, kKey0);
    tap(r, kKey4);
    tap(r, kKey2);
    tap(r, kKeyA);  // no digit: left out
    CHECK(text_of(r, gadget) == "0042");
    tap(r, kKeyReturn);
    CHECK(text_of(r, gadget) == "42");
    CHECK_EQ(r.get32(si + si_LongInt), 42u);
    const Typed heard = typed(r, window);
    CHECK(heard.ups == std::vector<u32>{0});
    CHECK_EQ(heard.updates.size(), 1u);
    if (heard.updates.size() == 1) {
        const auto& pairs = heard.updates[0];
        CHECK(std::find(pairs.begin(), pairs.end(), std::make_pair(STRINGA_LongVal, 42u)) !=
              pairs.end());
    }
}

// A buffer given with text in it holds that text: NumChars counts it, at
// most MaxChars - 1 bytes, and the keys add to it.
void strgclass_counts_the_text_its_buffer_holds() {
    GfxRig r;
    KeymapLibrary keymaps;
    CHECK(keymaps.init(r.machine, r.exec));
    r.intuition.set_keymap_library(&keymaps);
    const u32 window = open_window(r, IDCMP_GADGETUP);
    const u32 text = kData + 0x2000;
    r.str(text, "hey");
    const u32 gadget = make_string(r, 20, 1, {{STRINGA_MaxChars, 10}, {STRINGA_Buffer, text}});
    const u32 si = r.get32(gadget + gg_SpecialInfo);
    CHECK_EQ(r.get16(si + si_NumChars), 3u);
    add_gadget(r, window, gadget);
    r.put16(si + si_BufferPos, 3);
    r.cpu().a[0] = gadget;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK(r.result(Base::Intuition, intuition_lvo::ActivateGadget) != 0);
    tap(r, kKeyA);
    CHECK(text_of(r, gadget) == "heya");
    tap(r, kKeyReturn);

    // Another buffer: its text, the cursor and display position within it.
    const u32 other = kData + 0x2100;
    r.str(other, "abcdefghijklmn");
    r.put16(si + si_BufferPos, 4);
    r.put16(si + si_DispPos, 2);
    Boopsi& bo = r.intuition.boopsi();
    bo.set_attrs(gadget, r.tags(kTagList, {{STRINGA_Buffer, other}, {TAG_DONE, 0}}), 0);
    CHECK_EQ(r.get16(si + si_NumChars), 9u);
    r.str(other, "ab");
    bo.set_attrs(gadget, r.tags(kTagList, {{STRINGA_Buffer, other}, {TAG_DONE, 0}}), 0);
    CHECK_EQ(r.get16(si + si_NumChars), 2u);
    CHECK_EQ(r.get16(si + si_BufferPos), 2u);
    CHECK_EQ(r.get16(si + si_DispPos), 2u);

    // Text the program writes there itself counts once the gadget is drawn.
    r.str(other, "abcd");
    r.cpu().a[0] = gadget;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    r.cpu().d[0] = 1;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
    CHECK_EQ(r.get16(si + si_NumChars), 4u);
}

// Tab ends the editing and goes on to the next gadget of the tab cycle,
// Shift-Tab back to the one before; Esc does nothing, and a click outside
// ends the editing for the click to go on, both without a GADGETUP.
void strgclass_tab_cycles_and_esc_and_clicks_end_it() {
    GfxRig r;
    KeymapLibrary keymaps;
    CHECK(keymaps.init(r.machine, r.exec));
    r.intuition.set_keymap_library(&keymaps);
    const u32 window = open_window(r, IDCMP_IDCMPUPDATE | IDCMP_GADGETUP);
    const u32 first = make_string(r, 20, 1, {{GA_TabCycle, 1}});
    const u32 skipped = make_string(r, 40, 2, {});
    const u32 second = make_string(r, 60, 3, {{GA_TabCycle, 1}});
    CHECK((r.get16(first + gg_Flags) & GFLG_TABCYCLE) != 0);
    add_gadget(r, window, first);
    add_gadget(r, window, skipped);
    add_gadget(r, window, second);

    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    tap(r, kKeyA);
    tap(r, kKeyTab);
    Typed heard = typed(r, window);
    CHECK(heard.ups == std::vector<u32>{0x09});
    CHECK(r.intuition.gadget_has_keys());
    tap(r, kKeyB);
    CHECK(text_of(r, first) == "a");
    CHECK(text_of(r, skipped).empty());
    CHECK(text_of(r, second) == "b");

    // Back to the first, the cursor at the end of its text.
    tap(r, kKeyTab, kShift);
    tap(r, kKeyC);
    CHECK(text_of(r, first) == "ac");
    CHECK(text_of(r, second) == "b");

    // Esc does nothing.
    tap(r, kKeyX);
    CHECK(text_of(r, first) == "acx");
    tap(r, kKeyEsc);
    CHECK(r.intuition.gadget_has_keys());
    CHECK(text_of(r, first) == "acx");
    // Only Shift-Tab was heard.
    heard = typed(r, window);
    CHECK(heard.ups == std::vector<u32>{0x09});
    CHECK_EQ(heard.updates.size(), 1u);

    // A click on the second while the first is edited: the first ends as
    // it is, unheard, and the second is edited.
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
    tap(r, kKeyB);
    r.intuition.pointer_event(75, 115, 1, 1, 0, true);
    r.intuition.pointer_event(75, 115, 0, 0, 1, false);
    CHECK(r.intuition.gadget_has_keys());
    heard = typed(r, window);
    CHECK(heard.ups.empty());
    CHECK(heard.updates.empty());
    tap(r, kKeyC);
    CHECK(text_of(r, first).size() == 4u);
    CHECK(text_of(r, second).find('c') != std::string::npos);
    tap(r, kKeyReturn);
    CHECK(typed(r, window).ups == std::vector<u32>{0});
}

// Raw keys edit a plain string gadget and a strgclass as 3.1 does: cursor,
// Backspace and Del with Shift, control codes, Right Amiga X and Q, other
// Amiga letters, Alt, the keys that do nothing, full and integer beeps,
// NumChars, LongInt and the selected flag.
// A hook of SetEditHook is called once for every key pressed, with its
// event, and one that passes it on to the hook before changes nothing.
void string_gadgets_edit_raw_keys_as_31_does() {
    struct RawCase {
        const char* start;
        u32 cursor;
        u16 key;
        u16 qualifier;
        const char* text;
        u32 after;
        u32 beeps;
        bool long_int = false;
        i32 value = 0;
    };
    const RawCase cases[] = {
        {"abcd", 2, kKeyLeft, kShift, "abcd", 0, 0},
        {"abcd", 2, kKeyRight, kShift, "abcd", 4, 0},
        {"abcd", 2, kKeyLeft, 0, "abcd", 1, 0},
        {"abcd", 2, kKeyRight, 0, "abcd", 3, 0},
        {"abcd", 0, kKeyLeft, 0, "abcd", 0, 0},
        {"abcd", 4, kKeyRight, 0, "abcd", 4, 0},
        {"abcd", 2, kKeyBackspace, 0, "acd", 1, 0},
        {"abcd", 0, kKeyBackspace, 0, "abcd", 0, 0},
        {"abcd", 1, kKeyDelete, 0, "acd", 1, 0},
        {"abcd", 4, kKeyDelete, 0, "abcd", 4, 0},
        {"abcd", 2, kKeyBackspace, kShift, "cd", 0, 0},
        {"abcd", 2, kKeyDelete, kShift, "ab", 2, 0},
        {"abcd", 2, kKeyH, kCtrl, "acd", 1, 0},
        {"abcd", 2, kKeyX, kCtrl, "", 0, 0},
        {"abcd", 2, kKeyJ, kCtrl, "abcd", 2, 0},
        {"abcd", 2, kKeyX, kRAmiga, "", 0, 0},
        {"abcd", 2, kKeyX, kLAmiga, "abxcd", 3, 0},
        {"abcd", 2, kKeyA, kRAmiga, "abacd", 3, 0},
        {"abcd", 2, kKeyEsc, 0, "abcd", 2, 0},
        {"abcd", 2, kKeyHelp, 0, "abcd", 2, 0},
        {"abcd", 2, kKeyF1, 0, "abcd", 2, 0},
        {"abcd", 2, kKeyUpArrow, 0, "abcd", 2, 0},
        {"abcd", 2, kKeyDownArrow, 0, "abcd", 2, 0},
        {"abcd", 2, kKeyTab, 0, "abcd", 2, 0},
        {"abcde", 5, kKeyA, 0, "abcde", 5, 1},
        {"cd", 1, kKeyA, 0, "cad", 2, 0},
        {"12", 2, kKey4, 0, "124", 3, 0, true, 124},
        {"12", 1, kKeyA, 0, "12", 1, 1, true, 12},
        {"12", 1, kKeyMinus, 0, "12", 1, 1, true, 12},
        {"", 0, kKeyMinus, 0, "-", 1, 0, true, 0},
        {"-1", 0, kKeyMinus, 0, "-1", 0, 1, true, -1},
        {"-1", 2, kKeyMinus, 0, "-1", 2, 1, true, -1},
        {"-", 1, kKey1, 0, "-1", 2, 0, true, -1},
    };
    for (const u32 kind : {0u, 1u, 2u, 3u}) {
        const bool strgclass = (kind & 1) != 0;
        const bool hooked = (kind & 2) != 0;
        GfxRig r;
        KeymapLibrary keymaps;
        CHECK(keymaps.init(r.machine, r.exec));
        r.intuition.set_keymap_library(&keymaps);
        const u32 window = open_window(r, 0);
        const u32 gadget =
            strgclass ? make_string(r, 20, 1, {{STRINGA_MaxChars, 6}})
                      : make_plain_string(r, 20, 6);
        add_gadget(r, window, gadget);
        const u32 si = r.get32(gadget + gg_SpecialInfo);
        const u32 buffer = r.get32(si + si_Buffer);
        const u16 base_activation = r.get16(gadget + gg_Activation);
        constexpr u32 kPatch = kData + 0x4000;
        constexpr u32 kBeeps = kData + 0x4100;
        const u16 patch[] = {0x52B9, static_cast<u16>(kBeeps >> 16),
                             static_cast<u16>(kBeeps), 0x4E75};
        for (u32 i = 0; i < 4; ++i) {
            r.put16(kPatch + i * 2, patch[i]);
        }
        r.jit.flush();
        r.cpu().a[1] = r.base(Base::Intuition);
        r.cpu().a[0] = 0u - intuition_lvo::DisplayBeep;
        r.cpu().d[0] = kPatch;
        CHECK(r.result(Base::Exec, exec_lvo::SetFunction) != 0);
        constexpr u32 kHook = kData + 0x4200;
        constexpr u32 kHookCode = kData + 0x4220;
        constexpr u32 kCalls = kData + 0x4280;
        constexpr u32 kSeenCode = kData + 0x4284;
        constexpr u32 kSeenEvent = kData + 0x4288;
        u32 own = 0;
        if (hooked) {
            r.put32(kHook + 8, kHookCode);
            r.cpu().a[0] = kHook;
            own = r.result(Base::Intuition, intuition_lvo::SetEditHook);
            CHECK(own != 0);
            // addq.l #1,kCalls; move.w sgw_Code(a2),kSeenCode; movea.l
            // sgw_IEvent(a2),a0; move.l ie_Class(a0),kSeenEvent; then on to
            // the hook there was.
            const u16 hook[] = {0x52B9, static_cast<u16>(kCalls >> 16),
                                static_cast<u16>(kCalls),
                                0x33EA, 0x0018, static_cast<u16>(kSeenCode >> 16),
                                static_cast<u16>(kSeenCode),
                                0x206A, 0x0014,
                                0x23E8, 0x0004, static_cast<u16>(kSeenEvent >> 16),
                                static_cast<u16>(kSeenEvent),
                                0x207C, static_cast<u16>(own >> 16), static_cast<u16>(own),
                                0x2F28, 0x0008, 0x4E75};
            for (u32 n = 0; n < sizeof hook / sizeof hook[0]; ++n) {
                r.put16(kHookCode + n * 2, hook[n]);
            }
            r.jit.flush();
        }
        const auto active = [&] {
            return strgclass ? r.intuition.gadget_has_keys() : r.intuition.string_active();
        };
        const auto load = [&](const char* text, u32 cursor, bool long_int) {
            r.str(buffer, text);
            r.put16(si + si_NumChars, static_cast<u32>(std::strlen(text)));
            r.put16(si + si_BufferPos, cursor);
            r.put16(si + si_DispPos, 0);
            r.put32(si + si_LongInt, static_cast<u32>(std::atoi(text)));
            r.put16(gadget + gg_Activation, base_activation | (long_int ? GACT_LONGINT : 0));
            if (!active()) {
                r.cpu().a[0] = gadget;
                r.cpu().a[1] = window;
                r.cpu().a[2] = 0;
                CHECK(r.result(Base::Intuition, intuition_lvo::ActivateGadget) != 0);
            }
            CHECK(active());
            CHECK((r.get16(gadget + gg_Flags) & GFLG_SELECTED) != 0);
        };
        for (const RawCase& c : cases) {
            load(c.start, c.cursor, c.long_int);
            r.put32(kBeeps, 0);
            r.put32(kCalls, 0);
            tap(r, c.key, c.qualifier);
            if (hooked) {
                CHECK_EQ(r.get32(kCalls), 1u);
                CHECK_EQ(r.get32(kSeenEvent), 0x01000000u | c.key);
            }
            CHECK(text_of(r, gadget) == c.text);
            CHECK_EQ(r.get16(si + si_NumChars), static_cast<u32>(std::strlen(c.text)));
            CHECK_EQ(r.get16(si + si_BufferPos), c.after);
            CHECK_EQ(r.get32(kBeeps), c.beeps);
            CHECK(active());
            CHECK((r.get16(gadget + gg_Flags) & GFLG_SELECTED) != 0);
            if (c.long_int) {
                CHECK_EQ(r.get32(si + si_LongInt), static_cast<u32>(c.value));
            }
        }

        // Alt gives what the keymap gives: 1 with Alt is a superscript one.
        load("ab", 1, false);
        r.put32(kBeeps, 0);
        tap(r, kKey1, kAlt);
        CHECK(r.read_str(buffer) == std::string("a\xB9" "b"));
        CHECK_EQ(r.get16(si + si_BufferPos), 2u);
        CHECK_EQ(r.get32(kBeeps), 0u);

        if (hooked) {
            // The Code is the character of a key that gives one, else 0.
            CHECK_EQ(r.get16(kSeenCode), 0xB9u);
            tap(r, kKeyLeft);
            CHECK_EQ(r.get16(kSeenCode), 0u);
            // A Code the hook changes is what is typed.
            load("ab", 1, false);
            const u16 changes[] = {0x357C, 0x005A, 0x0018,  // move.w #'Z',sgw_Code(a2)
                                   0x4E71, 0x4E71, 0x4E71, 0x4E71};
            for (u32 n = 0; n < 7; ++n) {
                r.put16(kHookCode + n * 2, changes[n]);
            }
            r.jit.flush();
            tap(r, kKeyA);
            CHECK(text_of(r, gadget) == "aZb");
            r.cpu().a[0] = own;
            CHECK_EQ(r.result(Base::Intuition, intuition_lvo::SetEditHook), kHook);
        }

        // Return ends the editing and clears the selected look.
        tap(r, kKeyReturn);
        CHECK(!active());
        CHECK_EQ(r.get16(gadget + gg_Flags) & GFLG_SELECTED, 0u);

        // Right Amiga-Q restores the text of activation, cursor at 0.
        load("abc", 1, false);
        tap(r, kKeyA);
        CHECK(text_of(r, gadget) == "aabc");
        r.put32(kBeeps, 0);
        tap(r, kKeyQ, kRAmiga);
        CHECK(text_of(r, gadget) == "abc");
        CHECK_EQ(r.get16(si + si_BufferPos), 0u);
        CHECK_EQ(r.get32(kBeeps), 0u);
        tap(r, kKeyX, kRAmiga);
        CHECK(text_of(r, gadget).empty());
        tap(r, kKeyQ, kRAmiga);
        CHECK(text_of(r, gadget) == "abc");
        CHECK_EQ(r.get16(si + si_BufferPos), 0u);

        // A click in the gadget meanwhile keeps the text to restore.
        tap(r, kKeyX);
        CHECK(text_of(r, gadget) == "xabc");
        r.intuition.pointer_event(71, 75, 1, 1, 0, true);
        r.intuition.pointer_event(71, 75, 0, 0, 1, false);
        CHECK(active());
        CHECK_EQ(r.get16(si + si_BufferPos), 0u);
        tap(r, kKeyQ, kRAmiga);
        CHECK(text_of(r, gadget) == "abc");

        // Ctrl-M ends the editing; Tab without tab cycling does nothing.
        tap(r, kKeyM, kCtrl);
        CHECK(!active());
        CHECK_EQ(r.get16(gadget + gg_Flags) & GFLG_SELECTED, 0u);
        CHECK(text_of(r, gadget) == "abc");
        load("ab", 1, false);
        tap(r, kKeyTab);
        CHECK(active());
        CHECK(text_of(r, gadget) == "ab");
        CHECK_EQ(r.get16(si + si_BufferPos), 1u);
        tap(r, kKeyReturn);
        CHECK(!active());
    }
}

// A gadget that passes the input on as soon as it gets it, a thousand
// times at most, counting each GM_GOACTIVE.
struct Passer {
    Boopsi* boopsi = nullptr;
    u32 go_active = 0;
};

u32 passer_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Passer& passer = *static_cast<Passer*>(ctx);
    native::Bus b(*g_machine);
    if (b.r32(msg) == GM_GOACTIVE) {
        ++passer.go_active;
        return passer.go_active < 1000 ? GMR_NOREUSE | GMR_NEXTACTIVE : GMR_MEACTIVE;
    }
    return passer.boopsi->call_super(cl, object, msg);
}

// Gadgets of the tab cycle that each pass the input on at once get it
// once each, and then none has it.
void gadgets_passing_the_input_round_each_get_it_once() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    Passer passer;
    passer.boopsi = &bo;
    const u32 cl = bo.make_native_class("passgclass", bo.gadget_class(), 0, passer_dispatch,
                                        &passer);
    CHECK(cl != 0);
    const u32 window = open_window(r, 0);
    const u32 first = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 20},
                                                            {GA_Width, 30}, {GA_Height, 12},
                                                            {GA_TabCycle, 1}, {TAG_DONE, 0}}));
    const u32 second = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 40},
                                                             {GA_Width, 30}, {GA_Height, 12},
                                                             {GA_TabCycle, 1}, {TAG_DONE, 0}}));
    CHECK((r.get16(second + gg_Flags) & GFLG_TABCYCLE) != 0);
    add_gadget(r, window, first);
    add_gadget(r, window, second);
    r.cpu().a[0] = first;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    CHECK_EQ(r.result(Base::Intuition, intuition_lvo::ActivateGadget), 0u);
    CHECK_EQ(passer.go_active, 3u);
    CHECK(!r.intuition.gadget_has_keys());
}

// A gadget whose hit test makes another gadget the active one, as a
// program's dispatcher may, and which notes who gets the input events.
struct Grabber {
    Boopsi* boopsi = nullptr;
    Intuition* intuition = nullptr;
    u32 window = 0;
    u32 activate = 0;  // made active by the hit test
    std::vector<u32> inputs;
    std::vector<u32> ended;  // each GM_GOINACTIVE's object
};

u32 grabber_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Grabber& grabber = *static_cast<Grabber*>(ctx);
    native::Bus b(*g_machine);
    switch (b.r32(msg)) {
    case GM_HITTEST:
        if (grabber.activate != 0 && grabber.activate != object) {
            grabber.intuition->activate_string(grabber.activate, grabber.window);
        }
        return GMR_GADGETHIT;
    case GM_GOACTIVE:
        return GMR_MEACTIVE;
    case GM_HANDLEINPUT:
        grabber.inputs.push_back(object);
        return b.r16(b.r32(msg + 8) + 6) == 0xE8 ? GMR_NOREUSE : GMR_MEACTIVE;
    case GM_GOINACTIVE:
        grabber.ended.push_back(object);
        return 0;
    default:
        return grabber.boopsi->call_super(cl, object, msg);
    }
}

// A gadget made active while another is hit keeps the input; the hit one
// leaves nothing of its own behind.
void a_gadget_made_active_during_a_hit_test_keeps_the_input() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    Grabber grabber;
    grabber.boopsi = &bo;
    grabber.intuition = &r.intuition;
    const u32 cl = bo.make_native_class("grabgclass", bo.gadget_class(), 0, grabber_dispatch,
                                        &grabber);
    CHECK(cl != 0);
    const u32 window = open_window(r, 0);
    grabber.window = window;
    const u32 hit = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 20},
                                                          {GA_Width, 30}, {GA_Height, 12},
                                                          {TAG_DONE, 0}}));
    const u32 other = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 40},
                                                            {GA_Width, 30}, {GA_Height, 12},
                                                            {TAG_DONE, 0}}));
    add_gadget(r, window, hit);
    add_gadget(r, window, other);
    grabber.activate = other;
    const u32 before = r.exec.free_bytes();
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    CHECK(r.intuition.gadget_has_keys());
    r.intuition.raw_key(0x20, 0);
    CHECK(grabber.inputs == std::vector<u32>{other});
    r.intuition.raw_key(0xE8, 0);
    CHECK(!r.intuition.gadget_has_keys());
    CHECK_EQ(r.exec.free_bytes(), before);
    r.intuition.pointer_event(75, 75, 0, 0, 1, false);
}

u32 activate_gadget(GfxRig& r, u32 gadget, u32 window) {
    r.cpu().a[0] = gadget;
    r.cpu().a[1] = window;
    r.cpu().a[2] = 0;
    return r.result(Base::Intuition, intuition_lvo::ActivateGadget);
}

// ActivateGadget moves the input from the gadget that has it, a BOOPSI
// one or a string gadget of the old kind, which ends first: only one
// gadget has the keys.
void activate_gadget_moves_the_input_from_the_active_gadget() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    Grabber grabber;
    grabber.boopsi = &bo;
    grabber.intuition = &r.intuition;
    const u32 cl = bo.make_native_class("grabgclass", bo.gadget_class(), 0, grabber_dispatch,
                                        &grabber);
    CHECK(cl != 0);
    const u32 window = open_window(r, 0);
    const u32 one = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 20},
                                                          {GA_Width, 30}, {GA_Height, 12},
                                                          {TAG_DONE, 0}}));
    const u32 two = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 40},
                                                          {GA_Width, 30}, {GA_Height, 12},
                                                          {TAG_DONE, 0}}));
    add_gadget(r, window, one);
    add_gadget(r, window, two);
    CHECK(activate_gadget(r, one, window) != 0);
    r.intuition.raw_key(0x20, 0);
    CHECK(activate_gadget(r, two, window) != 0);
    CHECK(grabber.ended == std::vector<u32>{one});
    r.intuition.raw_key(0x20, 0);
    CHECK((grabber.inputs == std::vector<u32>{one, two}));

    // A string gadget of the old kind.
    const u32 gadget = r.exec.raw_alloc(Gadget_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 si = r.exec.raw_alloc(StringInfo_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 buffer = r.exec.raw_alloc(20, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(si + si_Buffer, buffer);
    r.put16(si + si_MaxChars, 20);
    r.put16(gadget + gg_LeftEdge, 20);
    r.put16(gadget + gg_TopEdge, 60);
    r.put16(gadget + gg_Width, 100);
    r.put16(gadget + gg_Height, 10);
    r.put16(gadget + gg_GadgetType, GTYP_STRGADGET);
    r.put32(gadget + gg_SpecialInfo, si);
    add_gadget(r, window, gadget);
    CHECK(activate_gadget(r, gadget, window) != 0);
    CHECK((grabber.ended == std::vector<u32>{one, two}));
    CHECK(!r.intuition.gadget_has_keys());
    CHECK(r.intuition.string_active());
    CHECK(activate_gadget(r, one, window) != 0);
    CHECK(!r.intuition.string_active());
    CHECK(r.intuition.gadget_has_keys());
}

// The index of the first method of seen equal to method from at on, or
// the count when there is none.
usize first_of(const Seen& seen, u32 method, usize from = 0) {
    for (usize i = from; i < seen.methods.size(); ++i) {
        if (seen.methods[i] == method) {
            return i;
        }
    }
    return seen.methods.size();
}

usize count_of(const Seen& seen, u32 method) {
    usize n = 0;
    for (const u32 m : seen.methods) {
        n += m == method ? 1 : 0;
    }
    return n;
}

void a_gadget_is_laid_out_before_it_is_drawn_and_once_per_resize() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    Seen seen;
    seen.boopsi = &bo;
    const u32 cl = bo.make_native_class("ordergclass", bo.gadget_class(), 0, seen_dispatch, &seen);
    open_window(r, 0);

    // OpenWindow: GM_LAYOUT, then GM_RENDER.
    const u32 g = bo.new_object(cl, 0, r.tags(kTagList, {{GA_RelWidth, static_cast<u32>(-20)},
                                                        {GA_Top, 20}, {GA_Height, 10},
                                                        {TAG_DONE, 0}}));
    r.put32(kNewWindow + nw_FirstGadget, g);
    r.put32(kNewWindow + nw_Flags, WFLG_ACTIVATE | WFLG_SIZEGADGET | WFLG_DRAGBAR);
    r.put16(kNewWindow + nw_MinWidth, 50);
    r.put16(kNewWindow + nw_MinHeight, 50);
    r.put16(kNewWindow + nw_MaxWidth, 600);
    r.put16(kNewWindow + nw_MaxHeight, 380);
    seen.methods.clear();
    r.cpu().a[0] = kNewWindow;
    const u32 window = r.result(Base::Intuition, intuition_lvo::OpenWindow);
    r.put32(kNewWindow + nw_FirstGadget, 0);
    CHECK(window != 0);
    CHECK(first_of(seen, GM_LAYOUT) < first_of(seen, GM_RENDER));
    CHECK(first_of(seen, GM_RENDER) < seen.methods.size());

    // SizeWindow-like: laid out, then drawn.
    seen.methods.clear();
    r.intuition.size_window_to(window, 260, 120);
    CHECK_EQ(count_of(seen, GM_LAYOUT), 1u);
    CHECK(first_of(seen, GM_LAYOUT) < first_of(seen, GM_RENDER));

    // ChangeWindowBox that moves and grows: one layout.
    seen.methods.clear();
    r.cpu().a[0] = window;
    r.cpu().d[0] = 10;
    r.cpu().d[1] = 10;
    r.cpu().d[2] = 300;
    r.cpu().d[3] = 200;
    CHECK_EQ(r.call(Base::Intuition, intuition_lvo::ChangeWindowBox), ExitReason::Halt);
    CHECK_EQ(r.get16(window + wd_Width), 300u);
    CHECK_EQ(count_of(seen, GM_LAYOUT), 1u);
    CHECK(first_of(seen, GM_LAYOUT) < first_of(seen, GM_RENDER));
    CHECK(first_of(seen, GM_RENDER, first_of(seen, GM_LAYOUT)) < seen.methods.size());

    // A size drag lays out once, at its end, and draws the gadget then: a
    // relative gadget is not drawn in a box it was not laid out for.
    seen.methods.clear();
    const i32 corner_x = 10 + 300 - 3;
    const i32 corner_y = 10 + 200 - 3;
    r.intuition.pointer_event(corner_x, corner_y, 1, 1, 0, true);
    r.intuition.pointer_event(corner_x - 20, corner_y - 10, 1, 0, 0, true);
    r.intuition.pointer_event(corner_x - 40, corner_y - 20, 1, 0, 0, true);
    CHECK_EQ(r.get16(window + wd_Width), 260u);
    CHECK_EQ(count_of(seen, GM_LAYOUT), 0u);
    CHECK_EQ(count_of(seen, GM_RENDER), 0u);
    seen.methods.clear();
    r.intuition.pointer_event(corner_x - 40, corner_y - 20, 0, 0, 1, false);
    CHECK_EQ(count_of(seen, GM_LAYOUT), 1u);
    CHECK_EQ(seen.layouts.back(), 0u);
    CHECK(first_of(seen, GM_RENDER, first_of(seen, GM_LAYOUT)) < seen.methods.size());
}

// A dispatcher in 68000 code, at kCode, for a subclass of modelclass that
// asks itself ICM_CHECKLOOP on each OM_UPDATE: counts at kLoopsSeen the
// updates it drops because the loop counter is up, and passes every other
// method and update to modelclass.
constexpr u32 kModelDispatcher = kCode;
constexpr u32 kLoopsSeen = kCode + 0xF0;

void put_model_dispatcher(GfxRig& r) {
    const u16 code[] = {
        0x2011,                          // move.l (a1),d0
        0x0C80, 0x0000, 0x0108,          // cmpi.l #OM_UPDATE,d0
        0x662A,                          // bne.s super
        0x48E7, 0x00E0,                  // movem.l a0-a2,-(sp)
        0x2F3C, 0x0000, 0x0404,          // move.l #ICM_CHECKLOOP,-(sp)
        0x224F,                          // movea.l sp,a1
        0x2068, 0x0018,                  // movea.l cl_Super(a0),a0
        0x2668, 0x0008,                  // movea.l h_Entry(a0),a3
        0x4E93,                          // jsr (a3)
        0x588F,                          // addq.l #4,sp
        0x4CDF, 0x0700,                  // movem.l (sp)+,a0-a2
        0x4A80,                          // tst.l d0
        0x670A,                          // beq.s super
        0x52B9, static_cast<u16>(kLoopsSeen >> 16), static_cast<u16>(kLoopsSeen),
        0x7000, 0x4E75,                  // moveq #0,d0; rts
        0x2068, 0x0018,                  // super: movea.l cl_Super(a0),a0
        0x2F28, 0x0008, 0x4E75,          // move.l h_Entry(a0),-(sp); rts
    };
    for (u32 i = 0; i < sizeof code / sizeof code[0]; ++i) {
        r.put16(kModelDispatcher + i * 2, code[i]);
    }
    r.put32(kLoopsSeen, 0);
    r.jit.flush();
}

void a_68000_model_subclass_sees_the_loop_during_a_broadcast() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    put_model_dispatcher(r);
    const u32 cl = bo.make_class(0, 0, bo.model_class(), 4, 0);
    CHECK(cl != 0);
    r.put32(cl + h_Entry, kModelDispatcher);
    const u32 model = bo.new_object(cl, 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    CHECK(model != 0);
    // A member that sends the update straight back, and one that keeps it.
    const u32 back = bo.new_object(bo.ic_class(), 0,
                                   r.tags(kTagList, {{ICA_TARGET, model}, {TAG_DONE, 0}}));
    const u32 keeper = bo.new_object(bo.gadget_class(), 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    const u32 add_back[] = {OM_ADDMEMBER, back};
    const u32 add_keeper[] = {OM_ADDMEMBER, keeper};
    bo.send(cl, model, add_back, 2);
    bo.send(cl, model, add_keeper, 2);

    const u32 update[] = {OM_UPDATE, r.tags(kTagList + 0x40, {{GA_Width, 17}, {TAG_DONE, 0}}), 0,
                          0};
    bo.send(cl, model, update, 4);
    CHECK_EQ(r.get16(keeper + gg_Width), 17u);
    CHECK_EQ(r.get32(kLoopsSeen), 1u);
    const u32 checkloop[] = {ICM_CHECKLOOP};
    CHECK_EQ(bo.send(cl, model, checkloop, 1), 0u);
    bo.dispose_object(model);
    CHECK_EQ(r.get32(bo.gadget_class() + cl_ObjectCount), 0u);
    CHECK_EQ(r.get32(bo.ic_class() + cl_ObjectCount), 0u);
}

// A gadgetclass subclass in 68000 code at kCode + 0x100: method $7000
// answers $55, every other goes to gadgetclass.
constexpr u32 kPlainDispatcher = kCode + 0x100;

u32 over_68000_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Boopsi*>(ctx)->call_super(cl, object, msg);
}

void a_native_class_over_a_68000_superclass() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u16 code[] = {
        0x0C91, 0x0000, 0x7000,  // cmpi.l #$7000,(a1)
        0x6604,                  // bne.s super
        0x7055, 0x4E75,          // moveq #$55,d0; rts
        0x2068, 0x0018,          // super: movea.l cl_Super(a0),a0
        0x2F28, 0x0008, 0x4E75,  // move.l h_Entry(a0),-(sp); rts
    };
    for (u32 i = 0; i < sizeof code / sizeof code[0]; ++i) {
        r.put16(kPlainDispatcher + i * 2, code[i]);
    }
    r.jit.flush();
    const u32 middle = bo.make_class(0, 0, bo.gadget_class(), 4, 0);
    r.put32(middle + h_Entry, kPlainDispatcher);
    const u32 top = bo.make_native_class("overgclass", middle, 4, over_68000_dispatch, &bo);
    CHECK(top != 0);
    CHECK_EQ(r.get16(top + cl_InstOffset), ExtGadget_SIZEOF + 4);
    const u32 g = bo.new_object(top, 0, r.tags(kTagList, {{GA_Width, 23}, {TAG_DONE, 0}}));
    CHECK(g != 0);
    CHECK_EQ(r.get16(g + gg_Width), 23u);
    const u32 ask[] = {0x7000};
    CHECK_EQ(bo.send(top, g, ask, 1), 0x55u);
    bo.dispose_object(g);
    CHECK_EQ(r.get32(top + cl_ObjectCount), 0u);
}

// A gadgetclass subclass in 68000 code at kCode + 0x140 that sends every
// method to its superclass with a JSR, as DoSuperMethod does.
constexpr u32 kSuperCaller = kCode + 0x140;

void put_super_caller(GfxRig& r) {
    const u16 code[] = {
        0x2F0B,          // move.l a3,-(sp)
        0x2068, 0x0018,  // movea.l cl_Super(a0),a0
        0x2668, 0x0008,  // movea.l h_Entry(a0),a3
        0x4E93,          // jsr (a3)
        0x265F,          // movea.l (sp)+,a3
        0x4E75,          // rts
    };
    for (u32 i = 0; i < sizeof code / sizeof code[0]; ++i) {
        r.put16(kSuperCaller + i * 2, code[i]);
    }
    r.jit.flush();
}

// A native class that answers method $7001 with $66 and passes every
// other on.
struct PassOn {
    Boopsi* boopsi = nullptr;
    u32 calls = 0;
};

u32 pass_on_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    PassOn& s = *static_cast<PassOn*>(ctx);
    ++s.calls;
    native::Bus b(*g_machine);
    if (b.r32(msg) == 0x7001) {
        return 0x66;
    }
    return s.boopsi->pass_on(cl, object, msg);
}

// Takes every nested 68000 run exec has left but keep; returns how many.
u32 take_nested_runs(GfxRig& r, u32 keep) {
    u32 taken = 0;
    while (r.exec.enter_nested_run()) {
        ++taken;
    }
    for (u32 i = 0; i < keep && taken > 0; ++i) {
        r.exec.leave_nested_run();
        --taken;
    }
    return taken;
}

void give_back_nested_runs(GfxRig& r, u32 taken) {
    for (u32 i = 0; i < taken; ++i) {
        r.exec.leave_nested_run();
    }
}

void a_native_class_passes_a_method_on_to_68000_code_without_nesting() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    const u16 plain[] = {
        0x0C91, 0x0000, 0x7000,  // cmpi.l #$7000,(a1)
        0x6604,                  // bne.s super
        0x7055, 0x4E75,          // moveq #$55,d0; rts
        0x2068, 0x0018,          // super: movea.l cl_Super(a0),a0
        0x2F28, 0x0008, 0x4E75,  // move.l h_Entry(a0),-(sp); rts
    };
    for (u32 i = 0; i < sizeof plain / sizeof plain[0]; ++i) {
        r.put16(kPlainDispatcher + i * 2, plain[i]);
    }
    put_super_caller(r);
    PassOn s;
    s.boopsi = &bo;
    // 68000 code over the native class over 68000 code over gadgetclass.
    const u32 bottom = bo.make_class(0, 0, bo.gadget_class(), 4, 0);
    r.put32(bottom + h_Entry, kPlainDispatcher);
    const u32 middle = bo.make_native_class("passgclass", bottom, 4, pass_on_dispatch, &s);
    CHECK(middle != 0);
    const u32 top = bo.make_class(0, 0, middle, 4, 0);
    r.put32(top + h_Entry, kSuperCaller);

    // With one nested run left, which the top class takes, OM_NEW goes
    // all the way down to gadgetclass.
    u32 taken = take_nested_runs(r, 1);
    const u32 g = bo.new_object(top, 0, r.tags(kTagList, {{GA_Width, 31}, {TAG_DONE, 0}}));
    CHECK(g != 0);
    CHECK_EQ(r.get16(g + gg_Width), 31u);
    const u32 ask[] = {0x7000};
    CHECK_EQ(bo.send(top, g, ask, 1), 0x55u);
    const u32 own[] = {0x7001};
    CHECK_EQ(bo.send(top, g, own, 1), 0x66u);
    CHECK_EQ(s.calls, 3u);
    give_back_nested_runs(r, taken);

    // 68000 code with no nested run left at all reaches the bottom class
    // through the native one.
    constexpr u32 kAsk = kCode + 0x200;
    r.put32(kAsk, 0x7000);
    const u16 code[] = {
        0x207C, static_cast<u16>(top >> 16), static_cast<u16>(top),   // movea.l #top,a0
        0x227C, static_cast<u16>(kAsk >> 16), static_cast<u16>(kAsk),  // movea.l #msg,a1
        0x247C, static_cast<u16>(g >> 16), static_cast<u16>(g),               // movea.l #g,a2
        0x2668, 0x0008,                                                     // movea.l 8(a0),a3
        0x4E93,                                                             // jsr (a3)
        0x4EF8, 0x0400,                                                     // jmp $400.w
    };
    for (u32 i = 0; i < sizeof code / sizeof code[0]; ++i) {
        r.put16(kCode + i * 2, code[i]);
    }
    r.jit.flush();
    taken = take_nested_runs(r, 0);
    r.cpu().pc = kCode;
    r.cpu().a[7] = gfx_test::kStack;
    CHECK_EQ(r.jit.run(1000000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x55u);
    CHECK_EQ(r.cpu().a[2], g);
    CHECK_EQ(s.calls, 4u);

    // Sent from C++, the method is passed on with a nested run of its own,
    // which it cannot have without one left.
    CHECK_EQ(bo.send(middle, g, ask, 1), 0u);
    give_back_nested_runs(r, taken);
    CHECK_EQ(bo.send(middle, g, ask, 1), 0x55u);

    // Called by its A-line id from C++, as a device vector is, the class
    // passes the method on with a nested run and answers it itself.
    const u16 id = static_cast<u16>(r.get16(r.get32(middle + h_Entry)) & 0x0FFF);
    r.cpu().a[0] = middle;
    r.cpu().a[1] = kAsk;
    r.cpu().a[2] = g;
    r.cpu().d[0] = 0;
    r.cpu().pc = 0x1234;
    CHECK(r.jit.call_native(id));
    CHECK_EQ(r.cpu().d[0], 0x55u);
    CHECK_EQ(r.cpu().pc, 0x1234u);
    bo.dispose_object(g);
    CHECK_EQ(r.get32(top + cl_ObjectCount), 0u);
    CHECK_EQ(r.get32(middle + cl_ObjectCount), 0u);
}

// A native class whose run ends inside it (a fault in what it called)
// sends nothing more: its superclass in 68000 code does not run.
u32 ending_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    g_machine->cpu.exit = ExitReason::BusError;
    return static_cast<Boopsi*>(ctx)->call_super(cl, object, msg);
}

void an_ended_run_calls_no_superclass() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    constexpr u32 kMarker = kCode + 0x300;
    constexpr u32 kMarking = kCode + 0x180;
    const u16 marking[] = {
        0x23FC, 0x0000, 0x0001,                                              // move.l #1,
        static_cast<u16>(kMarker >> 16), static_cast<u16>(kMarker),          //   kMarker
        0x4E75,                                                              // rts
    };
    for (u32 i = 0; i < sizeof marking / sizeof marking[0]; ++i) {
        r.put16(kMarking + i * 2, marking[i]);
    }
    const u32 bottom = bo.make_class(0, 0, bo.gadget_class(), 0, 0);
    r.put32(bottom + h_Entry, kMarking);
    const u32 top = bo.make_native_class("endinggclass", bottom, 0, ending_dispatch, &bo);
    CHECK(top != 0);
    r.put32(kMarker, 0);
    constexpr u32 kAsk = kCode + 0x200;
    r.put32(kAsk, 0x7000);
    const u16 code[] = {
        0x207C, static_cast<u16>(top >> 16), static_cast<u16>(top),     // movea.l #top,a0
        0x227C, static_cast<u16>(kAsk >> 16), static_cast<u16>(kAsk),  // movea.l #msg,a1
        0x2668, 0x0008,                                                 // movea.l 8(a0),a3
        0x4E93,                                                         // jsr (a3)
        0x4EF8, 0x0400,                                                 // jmp $400.w
    };
    for (u32 i = 0; i < sizeof code / sizeof code[0]; ++i) {
        r.put16(kCode + i * 2, code[i]);
    }
    r.jit.flush();
    r.cpu().pc = kCode;
    r.cpu().a[7] = gfx_test::kStack;
    CHECK_EQ(r.jit.run(1000000), ExitReason::BusError);
    CHECK_EQ(r.get32(kMarker), 0u);
    // From C++ outside any run the same superclass runs.
    const u32 msg[] = {0x7000};
    bo.send(bottom, 0, msg, 1);
    CHECK_EQ(r.get32(kMarker), 1u);
}

void a_native_class_passes_a_method_on_to_a_native_superclass() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    put_super_caller(r);
    PassOn s;
    s.boopsi = &bo;
    const u32 middle = bo.make_native_class("passgclass", bo.gadget_class(), 4, pass_on_dispatch,
                                            &s);
    CHECK(middle != 0);
    const u32 top = bo.make_class(0, 0, middle, 4, 0);
    r.put32(top + h_Entry, kSuperCaller);
    const u32 g = bo.new_object(top, 0, r.tags(kTagList, {{GA_Width, 12}, {TAG_DONE, 0}}));
    CHECK(g != 0);
    CHECK_EQ(r.get16(g + gg_Width), 12u);
    const u32 own[] = {0x7001};
    CHECK_EQ(bo.send(top, g, own, 1), 0x66u);
    bo.dispose_object(g);
    CHECK_EQ(r.get32(top + cl_ObjectCount), 0u);
    CHECK_EQ(s.calls, 3u);
}

// What the member class does with an OM_UPDATE: counts it, and may take
// another member out, take itself out and dispose of itself, or end the
// task it runs in.
struct Member {
    Boopsi* boopsi = nullptr;
    u32 model = 0;
    u32 remove_next = 0;
    bool dispose_self = false;
    bool end_task = false;
    std::vector<u32> updated;
};

u32 member_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Member& s = *static_cast<Member*>(ctx);
    native::Bus b(*g_machine);
    if (b.r32(msg) != OM_UPDATE) {
        return s.boopsi->call_super(cl, object, msg);
    }
    s.updated.push_back(object);
    if (s.remove_next != 0) {
        const u32 remove[] = {OM_REMMEMBER, s.remove_next};
        s.remove_next = 0;
        s.boopsi->send(s.boopsi->class_of(s.model), s.model, remove, 2);
    }
    if (s.dispose_self) {
        s.dispose_self = false;
        const u32 remove[] = {OM_REMMEMBER, object};
        s.boopsi->send(s.boopsi->class_of(s.model), s.model, remove, 2);
        s.boopsi->dispose_object(object);
    }
    if (s.end_task) {
        s.end_task = false;
        s.boopsi->task_ended(0);
    }
    return 0;
}

void members_may_leave_or_go_during_a_broadcast() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    Member s;
    s.boopsi = &bo;
    const u32 cl = bo.make_native_class("memberclass", bo.root_class(), 0, member_dispatch, &s);
    const u32 model = bo.new_object(bo.model_class(), 0, r.tags(kTagList, {{TAG_DONE, 0}}));
    s.model = model;
    u32 m[3];
    for (u32& member : m) {
        member = bo.new_object(cl, 0, r.tags(kTagList, {{TAG_DONE, 0}}));
        const u32 add[] = {OM_ADDMEMBER, member};
        bo.send(bo.class_of(model), model, add, 2);
    }
    const u32 update[] = {OM_UPDATE, r.tags(kTagList + 0x40, {{GA_ID, 1}, {TAG_DONE, 0}}), 0, 0};

    // The first takes the second out: the third still hears it.
    s.remove_next = m[1];
    bo.send(bo.class_of(model), model, update, 4);
    CHECK(s.updated == (std::vector<u32>{m[0], m[2]}));

    // A member that leaves and disposes of itself: the rest go on.
    s.updated.clear();
    s.dispose_self = true;
    bo.send(bo.class_of(model), model, update, 4);
    CHECK(s.updated == (std::vector<u32>{m[0], m[2]}));
    s.updated.clear();
    bo.send(bo.class_of(model), model, update, 4);
    CHECK(s.updated == (std::vector<u32>{m[2]}));

    // A task that ends inside the broadcast leaves the loop counter down.
    s.end_task = true;
    bo.send(bo.class_of(model), model, update, 4);
    const u32 checkloop[] = {ICM_CHECKLOOP};
    CHECK_EQ(bo.send(bo.class_of(model), model, checkloop, 1), 0u);
    s.updated.clear();
    bo.send(bo.class_of(model), model, update, 4);
    CHECK(s.updated == (std::vector<u32>{m[2]}));

    // A removed node keeps its successor for a walker standing on it.
    const u32 node = m[1] - Object_SIZEOF;
    CHECK(r.get32(node) != 0);
    CHECK_EQ(r.get32(node + 4), 0u);
    bo.dispose_object(m[1]);
    bo.dispose_object(model);
    CHECK_EQ(r.get32(cl + cl_ObjectCount), 0u);
}

void modelclass_has_no_member_limit() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    Member s;
    s.boopsi = &bo;
    const u32 cl = bo.make_native_class("manyclass", bo.root_class(), 0, member_dispatch, &s);
    CHECK(cl != 0);
    const u32 before = r.exec.free_bytes();
    const u32 model = bo.new_object(bo.model_class(), 0, 0);
    CHECK(model != 0);
    s.model = model;
    constexpr u32 kMembers = 1100;
    u32 first = 0;
    u32 last = 0;
    for (u32 i = 0; i < kMembers; ++i) {
        const u32 member = bo.new_object(cl, 0, 0);
        CHECK(member != 0);
        if (i == 0) {
            first = member;
        }
        last = member;
        const u32 add[] = {OM_ADDMEMBER, member};
        bo.send(bo.class_of(model), model, add, 2);
    }
    // Every one of the members past the old cap of 1024 hears the update.
    const u32 update[] = {OM_UPDATE, r.tags(kTagList, {{GA_ID, 1}, {TAG_DONE, 0}}), 0, 0};
    bo.send(bo.class_of(model), model, update, 4);
    CHECK_EQ(s.updated.size(), kMembers);
    CHECK_EQ(s.updated.front(), first);
    CHECK_EQ(s.updated.back(), last);

    bo.dispose_object(model);
    CHECK_EQ(r.get32(cl + cl_ObjectCount), 0u);
    CHECK_EQ(r.get32(bo.model_class() + cl_ObjectCount), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void a_looped_member_list_still_ends() {
    GfxRig r;
    g_machine = &r.machine;
    Boopsi& bo = r.intuition.boopsi();
    Member s;
    s.boopsi = &bo;
    const u32 cl = bo.make_native_class("loopclass", bo.root_class(), 0, member_dispatch, &s);
    CHECK(cl != 0);
    const u32 before = r.exec.free_bytes();
    const u32 model = bo.new_object(bo.model_class(), 0, 0);
    CHECK(model != 0);
    s.model = model;
    u32 m[3];
    for (u32& member : m) {
        member = bo.new_object(cl, 0, 0);
        CHECK(member != 0);
        const u32 add[] = {OM_ADDMEMBER, member};
        bo.send(bo.class_of(model), model, add, 2);
    }
    // The last node now points back at the first.
    r.put32(m[2] - Object_SIZEOF, m[0] - Object_SIZEOF);
    const u32 update[] = {OM_UPDATE, r.tags(kTagList, {{GA_ID, 1}, {TAG_DONE, 0}}), 0, 0};
    bo.send(bo.class_of(model), model, update, 4);
    CHECK(s.updated == (std::vector<u32>{m[0], m[1], m[2]}));

    bo.dispose_object(model);
    CHECK_EQ(r.get32(cl + cl_ObjectCount), 0u);
    CHECK_EQ(r.get32(bo.model_class() + cl_ObjectCount), 0u);
    CHECK_EQ(r.exec.free_bytes(), before);
}

void icspecial_code_sets_the_code_of_the_update() {
    GfxRig r;
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, IDCMP_IDCMPUPDATE);
    const u32 info = r.intuition.make_gadget_info(window);
    const u32 source = GA_Dummy + 0x300;
    const u32 map = r.tags(kTagList, {{source, ICSPECIAL_CODE}, {TAG_DONE, 0}});
    const u32 port = r.get32(window + wd_UserPort);
    for (const u32 cl : {bo.ic_class(), bo.gadget_class()}) {
        const u32 object = bo.new_object(
            cl, 0, r.tags(kTagList + 0x40,
                          {{ICA_TARGET, ICTARGET_IDCMP}, {ICA_MAP, map}, {TAG_DONE, 0}}));
        send_notify(r, object, r.tags(kTagList + 0x80, {{source, 0x51234}, {TAG_DONE, 0}}), info);
        const u32 msg = get_msg(r, port);
        CHECK(msg != 0);
        CHECK_EQ(r.get32(msg + im_Class), IDCMP_IDCMPUPDATE);
        CHECK_EQ(r.get16(msg + im_Code), 0x1234u);
        reply_msg(r, msg);
        bo.dispose_object(object);
    }
    r.intuition.free_gadget_info(info);
}

// A tick and a move that come while the gadget is in GM_HANDLEINPUT, as
// when its method waits: the tick is skipped, the move waits for the
// method to end, and nothing of the running call is freed under it.
struct Reenter {
    GfxRig* rig = nullptr;
    Boopsi* boopsi = nullptr;
    u32 depth = 0;
    u32 max_depth = 0;
    u32 calls = 0;
    u32 timers = 0;
    u32 outer_info = 0;
    bool info_freed = false;
    bool remove_self = false;
    u32 window = 0;
};

u32 reenter_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Reenter& s = *static_cast<Reenter*>(ctx);
    native::Bus b(*g_machine);
    switch (b.r32(msg)) {
    case GM_GOACTIVE:
        return GMR_MEACTIVE;
    case GM_HANDLEINPUT: {
        ++s.depth;
        ++s.calls;
        s.max_depth = std::max(s.max_depth, s.depth);
        if (b.r8(b.r32(msg + 8) + 4) == 6) {
            ++s.timers;
        }
        if (s.depth == 1 && s.calls == 1) {
            s.outer_info = b.r32(msg + 4);
            g_now_us += 100000;
            s.rig->intuition.intui_ticks();
            s.rig->intuition.pointer_event(80, 76, 1, 0, 0, true);
            if (s.remove_self) {
                s.rig->cpu().a[0] = s.window;
                s.rig->cpu().a[1] = object;
                s.rig->cpu().d[0] = 1;
                s.rig->call(Base::Intuition, intuition_lvo::RemoveGList);
            }
            const u32 again = s.rig->exec.raw_alloc(GadgetInfo_SIZEOF + 2, MEMF_PUBLIC);
            s.info_freed = again == s.outer_info;
            s.rig->exec.raw_free(again, GadgetInfo_SIZEOF + 2);
        }
        --s.depth;
        return GMR_MEACTIVE;
    }
    default:
        return s.boopsi->call_super(cl, object, msg);
    }
}

void input_that_comes_during_a_gadget_method_waits_for_it() {
    for (const bool remove_self : {false, true}) {
        GfxRig r;
        g_machine = &r.machine;
        g_now_us = 1000000;
        r.intuition.set_clock(fake_clock);
        Boopsi& bo = r.intuition.boopsi();
        Reenter s;
        s.rig = &r;
        s.boopsi = &bo;
        s.remove_self = remove_self;
        const u32 cl = bo.make_native_class("reentergclass", bo.gadget_class(), 0, reenter_dispatch,
                                            &s);
        const u32 window = open_window(r, 0);
        s.window = window;
        const u32 g = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 20},
                                                            {GA_Width, 30}, {GA_Height, 12},
                                                            {TAG_DONE, 0}}));
        add_gadget(r, window, g);
        const u32 before = r.exec.free_bytes();
        r.intuition.pointer_event(75, 75, 1, 1, 0, true);
        r.intuition.pointer_event(76, 75, 1, 0, 0, true);
        CHECK_EQ(s.max_depth, 1u);
        CHECK_EQ(s.timers, 0u);
        CHECK(!s.info_freed);
        // The moves came after, unless the gadget had gone.
        CHECK_EQ(s.calls, remove_self ? 1u : 3u);
        if (remove_self) {
            // Its GadgetInfo and InputEvent are given back once it returned.
            CHECK_EQ(r.exec.free_bytes(), before);
        }
        r.intuition.pointer_event(80, 76, 0, 0, 1, false);
    }
}

void a_horizontal_prop_follows_the_knob_and_clamps_its_top() {
    GfxRig r;
    g_now_us = 1000000;
    r.intuition.set_clock(fake_clock);
    Boopsi& bo = r.intuition.boopsi();
    const u32 window = open_window(r, IDCMP_IDCMPUPDATE);
    const u32 prop = bo.new_object(
        bo.find_class_named("propgclass"), 0,
        r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 20}, {GA_Width, 100}, {GA_Height, 12},
                          {PGA_Freedom, FREEHORIZ}, {PGA_Total, 1000}, {PGA_Visible, 100},
                          {PGA_Top, 450}, {ICA_TARGET, ICTARGET_IDCMP}, {TAG_DONE, 0}}));
    CHECK(prop != 0);
    const u32 pi = r.get32(prop + gg_SpecialInfo);
    CHECK_EQ(r.get16(pi + pi_HorizBody), 100u * 0xFFFF / 1000);
    CHECK_EQ(r.get16(pi + pi_HorizPot), 450u * 0xFFFF / 900);
    CHECK_EQ(r.get16(pi + pi_VertPot), 0u);
    bo.set_attrs(prop, r.tags(kTagList, {{PGA_Top, static_cast<u32>(-3)}, {TAG_DONE, 0}}), 0);
    CHECK_EQ(get(r, PGA_Top, prop), 0u);
    CHECK_EQ(r.get16(pi + pi_HorizPot), 0u);
    bo.set_attrs(prop, r.tags(kTagList, {{PGA_Top, 450}, {TAG_DONE, 0}}), 0);
    add_gadget(r, window, prop);

    // Inside columns 21..118 the knob is 9 wide with 89 of travel, at 450
    // of 900 from column 21 + 44.
    const i32 knob_left = 50 + 21 + 44;
    r.intuition.pointer_event(knob_left + 4, 50 + 26, 1, 1, 0, true);
    CHECK_EQ(r.get16(pi + pi_Flags) & KNOBHIT, KNOBHIT);
    r.intuition.pointer_event(knob_left + 4 + 30, 50 + 26, 1, 0, 0, true);
    const u32 moved = get(r, PGA_Top, prop);
    CHECK(moved > 450u);
    Heard heard = hear(r, window);
    CHECK_EQ(heard.updates.size(), 1u);
    CHECK_EQ(heard.tags[0], PGA_Top);
    CHECK_EQ(heard.updates[0], moved);
    // A move along the other axis moves no knob and says nothing.
    r.intuition.pointer_event(knob_left + 4 + 30, 50 + 28, 1, 0, 0, true);
    CHECK(hear(r, window).updates.empty());
    r.intuition.pointer_event(knob_left + 4 + 30, 50 + 28, 0, 0, 1, false);
    heard = hear(r, window);
    CHECK_EQ(heard.updates.size(), 1u);
    CHECK_EQ(heard.updates[0], moved);

    // A press left of the knob pages a hundred lines left.
    r.intuition.pointer_event(50 + 22, 50 + 26, 1, 1, 0, true);
    CHECK_EQ(get(r, PGA_Top, prop), moved - 100);
    r.intuition.pointer_event(50 + 22, 50 + 26, 0, 0, 1, false);
}

// With an input task, events wait in the queue for it, in order, a move
// taking the place of the move before it and a tick waiting only once.
bool fake_create(void*, u32) { return true; }
void fake_destroy(void*, u32) {}

void with_an_input_task_events_wait_for_it_in_order() {
    GfxRig r;
    g_machine = &r.machine;
    g_now_us = 1000000;
    r.intuition.set_clock(fake_clock);
    r.exec.set_task_host(hombre::TaskHost{fake_create, nullptr, fake_destroy, nullptr, nullptr,
                                          nullptr, nullptr, nullptr});
    Boopsi& bo = r.intuition.boopsi();
    Seen seen;
    seen.boopsi = &bo;
    const u32 cl = bo.make_native_class("queuegclass", bo.gadget_class(), 0, seen_dispatch, &seen);
    const u32 window = open_window(r, IDCMP_MOUSEBUTTONS);
    const u32 g = bo.new_object(cl, 0, r.tags(kTagList, {{GA_Left, 20}, {GA_Top, 20},
                                                        {GA_Width, 30}, {GA_Height, 12},
                                                        {TAG_DONE, 0}}));
    add_gadget(r, window, g);
    CHECK(r.intuition.start_input_task());
    const u32 task = r.intuition.input_task();
    CHECK(task != 0);
    CHECK(r.intuition.start_input_task());
    CHECK_EQ(r.intuition.input_task(), task);

    seen.methods.clear();
    r.intuition.pointer_event(75, 75, 1, 1, 0, true);
    r.intuition.pointer_event(76, 75, 1, 0, 0, true);
    r.intuition.pointer_event(77, 75, 1, 0, 0, true);
    g_now_us += 100000;
    r.intuition.intui_ticks();
    g_now_us += 100000;
    r.intuition.intui_ticks();
    r.intuition.pointer_event(77, 75, 1, 0, 1, false);
    // Nothing ran; the task was told.
    CHECK(seen.methods.empty());
    CHECK(r.intuition.input_pending());
    CHECK((r.get32(task + TC_SIGRECVD) & (1u << 16)) != 0);

    r.intuition.run_input();
    CHECK(!r.intuition.input_pending());
    // Hit test and activation, the move at once, one move, one timer
    // event, the release and the end of the gadget's input.
    CHECK(seen.methods == (std::vector<u32>{GM_HITTEST, GM_GOACTIVE, GM_HANDLEINPUT,
                                             GM_HANDLEINPUT, GM_HANDLEINPUT, GM_HANDLEINPUT,
                                             GM_GOINACTIVE}));
    CHECK(seen.inputs == (std::vector<u32>{2, 2, 6, 2}));
}

}

int main() {
    a_native_class_dispatches_without_68000_code();
    native_methods_stop_before_the_host_stack_ends();
    icclass_passes_updates_on_to_its_target();
    the_loop_counter_stops_a_notification_that_comes_round();
    modelclass_broadcasts_to_its_members();
    pointerclass_keeps_its_attributes();
    fillrectclass_paints_its_pattern_in_the_mode_and_pens();
    fillrectclass_draws_a_frame_at_the_size_it_is_given();
    fillrectclass_defaults_to_an_eighty_by_forty_box();
    fillrectclass_has_no_frame_box();
    itexticlass_prints_its_itext_chain();
    itexticlass_has_an_eighty_by_forty_box_and_draws_only_with_data();
    itexticlass_draws_a_frame_like_a_draw();
    frameiclass_sizes_and_draws_each_frame_type();
    frbuttonclass_sizes_its_frame_from_the_label();
    frbuttonclass_moves_and_recentres_its_label();
    frbuttonclass_draws_labels_in_drawinfo_pens();
    frbuttonclass_disabled_frames_do_not_ghost();
    frbuttonclass_hit_tests_the_frame();
    frbuttonclass_measures_labels_in_drawinfo_or_default_font();
    groupgclass_manages_members_sizes_and_positions();
    groupgclass_moves_nested_groups_with_it();
    groupgclass_forwards_render_and_mouse_input();
    groupgclass_nested_input_reports_the_outer_group();
    groupgclass_uses_only_its_own_activation_flags();
    groupgclass_untrusted_lists_end();
    groupgclass_nests_as_deep_as_the_stack_allows();
    groupgclass_disposes_each_member_once();
    gm_layout_goes_to_gadgets_with_a_relative_box();
    the_active_custom_gadget_gets_timer_events();
    buttongclass_repeats_while_held();
    propgclass_counts_lines_and_follows_the_knob();
    strgclass_keeps_its_string_info_and_attributes();
    strgclass_owns_only_the_buffers_it_makes();
    a_strgclass_subclass_reaches_the_same_string_info();
    strgclass_edits_its_text_with_keys();
    an_integer_strgclass_ends_with_its_number();
    strgclass_counts_the_text_its_buffer_holds();
    strgclass_tab_cycles_and_esc_and_clicks_end_it();
    string_gadgets_edit_raw_keys_as_31_does();
    gadgets_passing_the_input_round_each_get_it_once();
    a_gadget_made_active_during_a_hit_test_keeps_the_input();
    activate_gadget_moves_the_input_from_the_active_gadget();
    a_gadget_is_laid_out_before_it_is_drawn_and_once_per_resize();
    a_68000_model_subclass_sees_the_loop_during_a_broadcast();
    a_native_class_over_a_68000_superclass();
    a_native_class_passes_a_method_on_to_68000_code_without_nesting();
    a_native_class_passes_a_method_on_to_a_native_superclass();
    an_ended_run_calls_no_superclass();
    members_may_leave_or_go_during_a_broadcast();
    modelclass_has_no_member_limit();
    a_looped_member_list_still_ends();
    icspecial_code_sets_the_code_of_the_update();
    input_that_comes_during_a_gadget_method_waits_for_it();
    a_horizontal_prop_follows_the_knob_and_clamps_its_top();
    with_an_input_task_events_wait_for_it_in_order();
    return check::finish("test_boopsi_classes");
}
