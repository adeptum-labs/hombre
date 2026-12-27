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

#include "gfx_rig.hpp"
#include "libs/chrome/sysimage.hpp"
#include "libs/sombrero/reaction/clicktab.hpp"
#include "libs/input_device/input_device.hpp"
#include "libs/tags.hpp"
#include "libs/utility/utility.hpp"
#include "libs/version.hpp"

#include <cstring>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using gfx_test::Base;
using gfx_test::GfxRig;
using gfx_test::kData;

namespace {

constexpr u32 kNewScreen = kData;
constexpr u32 kNewWindow = kData + 0x100;
constexpr u32 kList = kData + 0x200;
constexpr u32 kTags = kData + 0x300;
constexpr u32 kTextArea = kData + 0x500;
constexpr u32 kTextArray = kData + 0x900;
constexpr u32 kMsg = kData + 0xA00;
constexpr u32 kEvent = kData + 0xB00;
constexpr u32 kOut = kData + 0xB80;
constexpr u32 kTermination = kData + 0xB90;

constexpr u32 kGmDomain = 7;
constexpr u32 kGmKeyTest = 8;
constexpr u32 kGmKeyGoActive = 9;
constexpr u32 kPageCurrent = 0x80000000u + 0x5000000u + 0x7000u + 0x200u + 3;

constexpr u16 kPens3_1[sysimage::kPenCount] = {0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1};

constexpr const char* kLabels[4] = {"One", "T_wo", "Three", "Four"};

u32 mask_pen(u32 pen, u32 depth) {
    return depth >= 8 ? pen : pen & ((1u << depth) - 1);
}

u32 skin_pen(u32 logical, u32 depth) {
    return chrome::physical_pen(static_cast<u8>(logical), depth);
}

void new_list(GfxRig& r, u32 list) {
    r.put32(list + LH_HEAD, list + LH_TAIL);
    r.put32(list + LH_TAIL, 0);
    r.put32(list + LH_TAILPRED, list + LH_HEAD);
    r.put8(list + LH_TYPE, 0);
}

void add_tail(GfxRig& r, u32 list, u32 node) {
    const u32 last = r.get32(list + LH_TAILPRED);
    r.put32(node + LN_SUCC, list + LH_TAIL);
    r.put32(node + LN_PRED, last);
    r.put32(last, node);
    r.put32(list + LH_TAILPRED, node);
}

struct Rig {
    GfxRig r;
    ClickTab clicktab;
    u32 base = 0;
    u32 cl = 0;

    Rig() {
        CHECK(clicktab.init(r.machine, r.exec, r.intuition, r.graphics));
        base = r.exec.open_library("gadgets/clicktab.gadget", 0);
        CHECK(base != 0);
        cl = clicktab.CLICKTAB_GetClass();
        CHECK(cl != 0);
    }

};

u32 call_clicktab(Rig& rig, u32 lvo, u32 a0 = 0, u32 a1 = 0) {
    rig.r.cpu().a[0] = a0;
    rig.r.cpu().a[1] = a1;
    rig.r.call_at(rig.base, lvo);
    return rig.r.cpu().d[0];
}

u32 make_node(Rig& rig, const char* text, u32 number, bool disabled, u32 image = 0,
              u32 sel_image = 0) {
    const u32 text_at = rig.r.str(kTextArea + number * 0x20, text);
    rig.r.tags(kTags, {{ClickTab::kTnaText, text_at},
                       {ClickTab::kTnaNumber, number},
                       {ClickTab::kTnaDisabled, disabled ? 1u : 0u},
                       {ClickTab::kTnaImage, image},
                       {ClickTab::kTnaSelImage, sel_image},
                       {TAG_DONE, 0}});
    return call_clicktab(rig, 36, kTags);
}

void make_labels(Rig& rig, u32 list, bool disable_last = true, u32* nodes = nullptr) {
    new_list(rig.r, list);
    for (u32 i = 0; i < 4; ++i) {
        const u32 node = make_node(rig, kLabels[i], i, disable_last && i == 3);
        CHECK(node != 0);
        if (nodes != nullptr) {
            nodes[i] = node;
        }
        add_tail(rig.r, list, node);
    }
}

u32 make_object(Rig& rig, u32 labels, u32 current = 0, u32 page = 0, bool border = true,
                i32 left = 0, i32 top = 0, i32 width = 198, i32 height = 60,
                bool disabled = false) {
    rig.r.tags(kTags, {{ClickTab::kLabels, labels},
                       {ClickTab::kCurrent, current},
                       {ClickTab::kPageGroup, page},
                       {ClickTab::kPageGroupBorder, border ? 1u : 0u},
                       {GA_Left, static_cast<u32>(left)},
                       {GA_Top, static_cast<u32>(top)},
                       {GA_Width, static_cast<u32>(width)},
                       {GA_Height, static_cast<u32>(height)},
                       {GA_Disabled, disabled ? 1u : 0u},
                       {TAG_DONE, 0}});
    const u32 object = rig.r.intuition.boopsi().new_object(rig.cl, 0, kTags);
    CHECK(object != 0);
    return object;
}

u32 list_node(Rig& rig, u32 list, u32 index) {
    u32 node = rig.r.get32(list + LH_HEAD);
    for (u32 i = 0; i < index; ++i) {
        node = rig.r.get32(node);
    }
    return node;
}

void add_gadget(Rig& rig, u32 window, u32 gadget) {
    rig.r.cpu().a[0] = window;
    rig.r.cpu().a[1] = gadget;
    rig.r.cpu().a[2] = 0;
    rig.r.cpu().d[0] = 0xFFFF;
    rig.r.cpu().d[1] = 1;
    CHECK(rig.r.result(Base::Intuition, intuition_lvo::AddGList) != 0xFFFFFFFF);
    rig.r.cpu().a[0] = gadget;
    rig.r.cpu().a[1] = window;
    rig.r.cpu().a[2] = 0;
    rig.r.cpu().d[0] = 1;
    CHECK_EQ(rig.r.call(Base::Intuition, intuition_lvo::RefreshGList), ExitReason::Halt);
}

void render_object(Rig& rig, u32 object, u32 info, u32 rp) {
    rig.r.put32(kMsg, GM_RENDER);
    rig.r.put32(kMsg + 4, info);
    rig.r.put32(kMsg + 8, rp);
    rig.r.put32(kMsg + 12, GREDRAW_REDRAW);
    rig.r.intuition.boopsi().coerce_method(rig.cl, object, kMsg);
}

void set_attrs(Rig& rig, u32 object, std::initializer_list<std::pair<u32, u32>> items) {
    rig.r.tags(kTags, items);
    rig.r.put32(kTags + 8 * static_cast<u32>(items.size()), TAG_DONE);
    rig.r.intuition.boopsi().set_attrs(object, kTags, 0);
}

u32 get_attr(Rig& rig, u32 object, u32 attr) {
    rig.r.intuition.boopsi().get_attr(attr, object, kOut);
    return rig.r.get32(kOut);
}


u32 hit(Rig& rig, u32 object, i32 x, i32 y) {
    rig.r.put32(kMsg, GM_HITTEST);
    rig.r.put32(kMsg + 4, 0);
    rig.r.put16(kMsg + 8, static_cast<u32>(x));
    rig.r.put16(kMsg + 10, static_cast<u32>(y));
    return rig.r.intuition.boopsi().coerce_method(rig.cl, object, kMsg);
}

u32 go_active(Rig& rig, u32 object, i32 x, i32 y) {
    rig.r.put8(kEvent + ie_Class, IECLASS_RAWMOUSE);
    rig.r.put16(kEvent + ie_Code, IECODE_LBUTTON);
    rig.r.put16(kEvent + ie_Qualifier, IEQUALIFIER_LEFTBUTTON);
    rig.r.put32(kMsg, GM_GOACTIVE);
    rig.r.put32(kMsg + 4, 0);
    rig.r.put32(kMsg + 8, kEvent);
    rig.r.put32(kMsg + 12, kTermination);
    rig.r.put16(kMsg + 16, static_cast<u32>(x));
    rig.r.put16(kMsg + 18, static_cast<u32>(y));
    return rig.r.intuition.boopsi().coerce_method(rig.cl, object, kMsg);
}

u32 handle_input(Rig& rig, u32 object, u8 event_class, u16 code, i32 x, i32 y) {
    rig.r.put8(kEvent + ie_Class, event_class);
    rig.r.put16(kEvent + ie_Code, code);
    rig.r.put16(kEvent + ie_Qualifier, IEQUALIFIER_LEFTBUTTON);
    rig.r.put32(kMsg, GM_HANDLEINPUT);
    rig.r.put32(kMsg + 4, 0);
    rig.r.put32(kMsg + 8, kEvent);
    rig.r.put32(kMsg + 12, kTermination);
    rig.r.put16(kMsg + 16, static_cast<u32>(x));
    rig.r.put16(kMsg + 18, static_cast<u32>(y));
    return rig.r.intuition.boopsi().coerce_method(rig.cl, object, kMsg);
}

struct Domain {
    i32 width = 0;
    i32 height = 0;
    u32 answer = 0;
};

Domain domain(Rig& rig, u32 object, u32 labels = 0, u32 which = 0) {
    for (u32 i = 0; i < 32; ++i) {
        rig.r.put8(kMsg + i, 0);
    }
    rig.r.put32(kMsg, kGmDomain);
    rig.r.put32(kMsg + 4, 0);
    rig.r.put32(kMsg + 8, 0);
    rig.r.put32(kMsg + 12, which);
    rig.r.put32(kMsg + 24, 0);
    Domain out;
    if (object != 0) {
        out.answer = rig.r.intuition.boopsi().coerce_method(rig.cl, object, kMsg);
    } else {
        rig.r.tags(kTags, {{ClickTab::kLabels, labels}, {TAG_DONE, 0}});
        rig.r.put32(kMsg + 24, kTags);
        out.answer = rig.r.intuition.boopsi().coerce_method(rig.cl, 0, kMsg);
    }
    out.width = static_cast<i16>(rig.r.get16(kMsg + 20));
    out.height = static_cast<i16>(rig.r.get16(kMsg + 22));
    return out;
}

u32 open_screen(GfxRig& r, u32 depth) {
    r.put16(kNewScreen + ns_LeftEdge, 0);
    r.put16(kNewScreen + ns_TopEdge, 0);
    r.put16(kNewScreen + ns_Width, 640);
    r.put16(kNewScreen + ns_Height, 400);
    r.put16(kNewScreen + ns_Depth, depth);
    r.put8(kNewScreen + ns_DetailPen, 0);
    r.put8(kNewScreen + ns_BlockPen, 1);
    r.put16(kNewScreen + ns_ViewModes, 0);
    r.put16(kNewScreen + ns_Type, CUSTOMSCREEN);
    r.put32(kNewScreen + ns_Font, 0);
    r.put32(kNewScreen + ns_DefaultTitle, 0);
    r.put32(kNewScreen + ns_CustomBitMap, 0);
    r.cpu().a[0] = kNewScreen;
    const u32 screen = r.result(Base::Intuition, intuition_lvo::OpenScreen);
    CHECK(screen != 0);
    r.intuition.set_default_screen(screen);
    return screen;
}

u32 open_window(GfxRig& r, u32 idcmp = IDCMP_GADGETUP) {
    r.put16(kNewWindow + nw_LeftEdge, 20);
    r.put16(kNewWindow + nw_TopEdge, 20);
    r.put16(kNewWindow + nw_Width, 320);
    r.put16(kNewWindow + nw_Height, 120);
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
    return window;
}

u32 window_pixel(GfxRig& r, u32 rp, i32 x, i32 y) {
    r.cpu().a[1] = rp;
    r.cpu().d[0] = static_cast<u32>(x);
    r.cpu().d[1] = static_cast<u32>(y);
    return r.result(Base::Graphics, graphics_lvo::ReadPixel);
}

struct PageSeen {
    Boopsi* boopsi = nullptr;
    m68k::Machine* machine = nullptr;
    u32 current = 0;
    bool told = false;
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;
};

u32 page_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    PageSeen& seen = *static_cast<PageSeen*>(ctx);
    native::Bus b(*seen.machine);
    const u32 method = b.r32(msg);
    if (method == OM_SET) {
        u32 budget = tags::kMaxTagItems;
        u32 at = b.r32(msg + 4);
        for (;;) {
            const u32 item = tags::next(b, at, budget);
            if (item == 0) {
                break;
            }
            const u32 tag = b.r32(item);
            const u32 value = b.r32(item + 4);
            if (tag == kPageCurrent) {
                seen.current = value;
                seen.told = true;
            } else if (tag == GA_Left) {
                seen.left = static_cast<i32>(value);
            } else if (tag == GA_Top) {
                seen.top = static_cast<i32>(value);
            } else if (tag == GA_Width) {
                seen.width = static_cast<i32>(value);
            } else if (tag == GA_Height) {
                seen.height = static_cast<i32>(value);
            }
        }
        return seen.boopsi->call_super(cl, object, msg);
    }
    return seen.boopsi->call_super(cl, object, msg);
}

void the_library_opens_and_hands_out_nodes() {
    Rig rig;
    CHECK_EQ(rig.r.get16(rig.base + LIB_VERSION), kHombreLibVersion);
    CHECK_EQ(call_clicktab(rig, 30), rig.cl);
    CHECK_EQ(rig.r.exec.open_library("clicktab.gadget", 0), rig.base);

    const u32 node = make_node(rig, "First", 3, false);
    CHECK(node != 0);
    const u32 text_at = kTextArea + 3 * 0x20;
    rig.r.tags(kTags + 0x80, {{ClickTab::kTnaText, kOut},
                              {ClickTab::kTnaNumber, kOut + 4},
                              {ClickTab::kTnaDisabled, kOut + 8},
                              {ClickTab::kTnaUserData, kOut + 12},
                              {ClickTab::kTnaImage, kOut + 16},
                              {ClickTab::kTnaSelImage, kOut + 20},
                              {ClickTab::kTnaTextPen, kOut + 24},
                              {TAG_DONE, 0}});
    call_clicktab(rig, 54, node, kTags + 0x80);
    CHECK_EQ(rig.r.get32(kOut), text_at);
    CHECK_EQ(rig.r.get32(kOut + 4), 3u);
    CHECK_EQ(rig.r.get32(kOut + 8), 0u);
    CHECK_EQ(rig.r.get32(kOut + 12), 0u);
    CHECK_EQ(rig.r.get32(kOut + 16), 0u);
    CHECK_EQ(rig.r.get32(kOut + 20), 0u);
    CHECK_EQ(rig.r.get32(kOut + 24), 0u);

    const u32 second = rig.r.str(kTextArea + 0x80, "Second");
    rig.r.tags(kTags + 0x80, {{ClickTab::kTnaText, second},
                              {ClickTab::kTnaNumber, 9},
                              {ClickTab::kTnaDisabled, 1},
                              {ClickTab::kTnaUserData, 0x12345678},
                              {ClickTab::kTnaImage, 0x1111},
                              {ClickTab::kTnaSelImage, 0x2222},
                              {ClickTab::kTnaTextPen, 5},
                              {TAG_DONE, 0}});
    call_clicktab(rig, 48, node, kTags + 0x80);
    rig.r.tags(kTags + 0x80, {{ClickTab::kTnaText, kOut},
                              {ClickTab::kTnaNumber, kOut + 4},
                              {ClickTab::kTnaDisabled, kOut + 8},
                              {ClickTab::kTnaUserData, kOut + 12},
                              {ClickTab::kTnaImage, kOut + 16},
                              {ClickTab::kTnaSelImage, kOut + 20},
                              {ClickTab::kTnaTextPen, kOut + 24},
                              {TAG_DONE, 0}});
    call_clicktab(rig, 54, node, kTags + 0x80);
    CHECK_EQ(rig.r.get32(kOut), second);
    CHECK_EQ(rig.r.get32(kOut + 4), 9u);
    CHECK_EQ(rig.r.get32(kOut + 8), 1u);
    CHECK_EQ(rig.r.get32(kOut + 12), 0x12345678u);
    CHECK_EQ(rig.r.get32(kOut + 16), 0x1111u);
    CHECK_EQ(rig.r.get32(kOut + 20), 0x2222u);
    CHECK_EQ(rig.r.get32(kOut + 24), 5u);

    call_clicktab(rig, 42, node);
    CHECK_EQ(rig.r.get32(node + 40), 0u);
    CHECK(call_clicktab(rig, 36, 0) != 0);
}

void the_domain_and_hit_areas_are_the_same_everywhere() {
    struct Case {
        chrome::Theme theme;
        u32 depth;
    };
    const Case cases[] = {
        {chrome::Theme::Hombre, 1}, {chrome::Theme::Hombre, 2},
        {chrome::Theme::Hombre, 4}, {chrome::Theme::Hombre, 5},
        {chrome::Theme::Hombre, 8}, {chrome::Theme::Workbench31, 5},
        {chrome::Theme::Workbench31, 8}, {chrome::Theme::OS4, 5},
        {chrome::Theme::OS4, 8}, {chrome::Theme::Elementary, 5},
        {chrome::Theme::Elementary, 8},
    };
    for (const Case& c : cases) {
        chrome::set_theme(c.theme);
        Rig rig;
        make_labels(rig, kList);
        const u32 object = make_object(rig, kList);
        Domain by_object = domain(rig, object);
        CHECK_EQ(by_object.answer, 1u);
        CHECK_EQ(by_object.width, 198);
        CHECK_EQ(by_object.height, 16);
        const Domain nominal = domain(rig, object, 0, 1);
        CHECK_EQ(nominal.answer, 1u);
        CHECK_EQ(nominal.width, 198);
        CHECK_EQ(nominal.height, 16);
        const Domain most = domain(rig, object, 0, 2);
        CHECK_EQ(most.answer, 1u);
        CHECK_EQ(most.width, 0x7FFF);
        CHECK_EQ(most.height, 16);
        Domain by_attrs = domain(rig, 0, kList);
        CHECK_EQ(by_attrs.width, by_object.width);
        CHECK_EQ(by_attrs.height, by_object.height);
        CHECK_EQ(hit(rig, object, 23, 8), GMR_GADGETHIT);
        CHECK_EQ(hit(rig, object, 65, 8), GMR_GADGETHIT);
        CHECK_EQ(hit(rig, object, 115, 8), GMR_GADGETHIT);
        CHECK_EQ(hit(rig, object, 169, 8), 0u);
        CHECK_EQ(hit(rig, object, 23, 0), GMR_GADGETHIT);
        CHECK_EQ(hit(rig, object, 23, 15), GMR_GADGETHIT);
        CHECK_EQ(hit(rig, object, 23, 16), 0u);
        CHECK_EQ(hit(rig, object, 2, 8), 0u);
        CHECK_EQ(hit(rig, object, 44, 8), 0u);
        CHECK_EQ(hit(rig, object, 45, 8), 0u);
        CHECK_EQ(hit(rig, object, 200, 8), 0u);
        rig.r.intuition.boopsi().dispose_object(object);
        (void)c.depth;
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

void a_press_strums_and_selects_on_release() {
    Rig rig;
    u32 nodes[4]{};
    make_labels(rig, kList, true, nodes);
    const u32 object = make_object(rig, kList);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 0u);

    CHECK_EQ(go_active(rig, object, 65, 8), GMR_MEACTIVE);
    // A timer tick and a pointer position change nothing.
    CHECK_EQ(handle_input(rig, object, 0x06, IECODE_NOBUTTON, 300, 8), GMR_MEACTIVE);
    CHECK_EQ(handle_input(rig, object, 0x04, IECODE_NOBUTTON, 300, 8), GMR_MEACTIVE);
    CHECK_EQ(handle_input(rig, object, IECLASS_RAWMOUSE, IECODE_LBUTTON, 115, 8),
             GMR_MEACTIVE);
    rig.r.put32(kTermination, 0xFFFFFFFFu);
    const u32 selected =
        handle_input(rig, object, IECLASS_RAWMOUSE,
                     IECODE_LBUTTON | IECODE_UP_PREFIX, 115, 8);
    CHECK((selected & GMR_NOREUSE) != 0);
    CHECK((selected & GMR_VERIFY) != 0);
    CHECK_EQ(rig.r.get32(kTermination), 2u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 2u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrentNode), nodes[2]);

    CHECK_EQ(go_active(rig, object, 65, 8), GMR_MEACTIVE);
    const u32 outside =
        handle_input(rig, object, IECLASS_RAWMOUSE,
                     IECODE_LBUTTON | IECODE_UP_PREFIX, 300, 8);
    CHECK((outside & GMR_VERIFY) == 0);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 2u);

    CHECK_EQ(go_active(rig, object, 65, 8), GMR_MEACTIVE);
    CHECK_EQ(handle_input(rig, object, IECLASS_RAWMOUSE, IECODE_RBUTTON, 65, 8),
             GMR_REUSE);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 2u);

    CHECK_EQ(go_active(rig, object, 169, 8), GMR_NOREUSE);
    CHECK_EQ(go_active(rig, object, 23, 20), GMR_NOREUSE);

    // The current tab, pressed and let go, changes nothing and says so.
    rig.r.put32(kTermination, 0xFFFFFFFFu);
    CHECK_EQ(go_active(rig, object, 115, 8), GMR_MEACTIVE);
    const u32 again = handle_input(rig, object, IECLASS_RAWMOUSE,
                                   IECODE_LBUTTON | IECODE_UP_PREFIX, 115, 8);
    CHECK((again & GMR_NOREUSE) != 0);
    CHECK((again & GMR_VERIFY) == 0);
    CHECK_EQ(rig.r.get32(kTermination), 0xFFFFFFFFu);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 2u);

    set_attrs(rig, object, {{GA_Disabled, 1}});
    CHECK_EQ(hit(rig, object, 23, 8), 0u);
    CHECK_EQ(go_active(rig, object, 23, 8), GMR_NOREUSE);
    set_attrs(rig, object, {{GA_Disabled, 0}});
    rig.r.intuition.boopsi().dispose_object(object);
}

void intuition_posts_the_selected_tab_number() {
    Rig rig;
    open_screen(rig.r, 8);
    const u32 window = open_window(rig.r);
    make_labels(rig, kList);
    const u32 object = make_object(rig, kList, 0, 0, true, 10, 10);
    add_gadget(rig, window, object);
    const i32 left = static_cast<i16>(rig.r.get16(window + wd_LeftEdge));
    const i32 top = static_cast<i16>(rig.r.get16(window + wd_TopEdge));
    rig.r.intuition.pointer_event(left + 75, top + 18, 1, 1, 0, true);
    rig.r.intuition.pointer_event(left + 125, top + 18, 1, 0, 0, true);
    rig.r.intuition.pointer_event(left + 125, top + 18, 0, 0, 1, false);

    const u32 port = rig.r.get32(window + wd_UserPort);
    CHECK(port != 0);
    u32 code = 0xFFFFFFFFu;
    bool found = false;
    for (u32 i = 0; i < 8; ++i) {
        rig.r.cpu().a[0] = port;
        const u32 msg = rig.r.result(Base::Exec, exec_lvo::GetMsg);
        if (msg == 0) {
            break;
        }
        if (rig.r.get32(msg + im_Class) == IDCMP_GADGETUP &&
            rig.r.get32(msg + im_IAddress) == object) {
            code = rig.r.get16(msg + im_Code);
            found = true;
        }
        rig.r.cpu().a[1] = msg;
        rig.r.call(Base::Exec, exec_lvo::ReplyMsg);
        if (found) {
            break;
        }
    }
    CHECK(found);
    CHECK_EQ(code, 2u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 2u);
    rig.r.cpu().a[0] = window;
    rig.r.cpu().a[1] = object;
    rig.r.cpu().d[0] = 0;
    CHECK_EQ(rig.r.call(Base::Intuition, intuition_lvo::RemoveGList), ExitReason::Halt);
    rig.r.intuition.boopsi().dispose_object(object);
}

// The right button, pressed while the left holds a tab, takes the press
// back: letting go then picks nothing.
void the_right_button_takes_a_press_back() {
    Rig rig;
    open_screen(rig.r, 8);
    const u32 window = open_window(rig.r);
    make_labels(rig, kList);
    const u32 object = make_object(rig, kList, 0, 0, true, 10, 10);
    add_gadget(rig, window, object);
    const i32 left = static_cast<i16>(rig.r.get16(window + wd_LeftEdge));
    const i32 top = static_cast<i16>(rig.r.get16(window + wd_TopEdge));
    rig.r.intuition.pointer_event(left + 75, top + 18, 1, 1, 0, true);
    rig.r.intuition.pointer_event(left + 125, top + 18, 1, 0, 0, true);
    rig.r.intuition.pointer_event(left + 125, top + 18, 3, 2, 0, false);
    rig.r.intuition.pointer_event(left + 125, top + 18, 2, 0, 1, false);
    rig.r.intuition.pointer_event(left + 125, top + 18, 0, 0, 2, false);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 0u);
    const u32 port = rig.r.get32(window + wd_UserPort);
    for (u32 i = 0; i < 8; ++i) {
        rig.r.cpu().a[0] = port;
        const u32 msg = rig.r.result(Base::Exec, exec_lvo::GetMsg);
        if (msg == 0) {
            break;
        }
        CHECK(rig.r.get32(msg + im_Class) != IDCMP_GADGETUP);
        rig.r.cpu().a[1] = msg;
        rig.r.call(Base::Exec, exec_lvo::ReplyMsg);
    }
    rig.r.cpu().a[0] = window;
    rig.r.cpu().a[1] = object;
    rig.r.cpu().d[0] = 0;
    CHECK_EQ(rig.r.call(Base::Intuition, intuition_lvo::RemoveGList), ExitReason::Halt);
    rig.r.intuition.boopsi().dispose_object(object);
}

void a_hotkey_selects_without_pressing() {
    Rig rig;
    make_labels(rig, kList);
    const u32 object = make_object(rig, kList);
    rig.r.put32(kMsg, kGmKeyTest);
    rig.r.put32(kMsg + 4, 0);
    rig.r.put32(kMsg + 8, 0);
    rig.r.put32(kMsg + 12, 'w');
    CHECK_EQ(rig.r.intuition.boopsi().coerce_method(rig.cl, object, kMsg),
             GMR_GADGETHIT);

    rig.r.put32(kTermination, 0xFFFFFFFFu);
    rig.r.put32(kMsg, kGmKeyGoActive);
    rig.r.put32(kMsg + 4, 0);
    rig.r.put32(kMsg + 8, 0);
    rig.r.put32(kMsg + 12, kTermination);
    const u32 active = rig.r.intuition.boopsi().coerce_method(rig.cl, object, kMsg);
    CHECK((active & (1u << 4)) != 0);
    CHECK_EQ(rig.r.get32(kTermination), 1u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 1u);

    rig.r.put32(kMsg + 12, 'z');
    CHECK_EQ(rig.r.intuition.boopsi().coerce_method(rig.cl, object, kMsg), 0u);
    rig.r.put32(kMsg, kGmKeyGoActive);
    rig.r.put32(kMsg + 12, kTermination);
    CHECK_EQ(rig.r.intuition.boopsi().coerce_method(rig.cl, object, kMsg), 0u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 1u);

    const u32 second = list_node(rig, kList, 1);
    rig.r.tags(kTags, {{ClickTab::kTnaDisabled, 1}, {TAG_DONE, 0}});
    call_clicktab(rig, 48, second, kTags);
    rig.r.put32(kMsg, kGmKeyTest);
    rig.r.put32(kMsg + 12, 'w');
    CHECK_EQ(rig.r.intuition.boopsi().coerce_method(rig.cl, object, kMsg), 0u);
    rig.r.intuition.boopsi().dispose_object(object);
}

void labels_current_and_ga_text_follow_the_program() {
    Rig rig;
    u32 nodes[4]{};
    make_labels(rig, kList, true, nodes);
    const u32 object = make_object(rig, kList);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrentNode), nodes[0]);

    set_attrs(rig, object, {{ClickTab::kCurrent, 2}});
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 2u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrentNode), nodes[2]);
    set_attrs(rig, object, {{ClickTab::kCurrentNode, nodes[1]}});
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 1u);

    set_attrs(rig, object, {{ClickTab::kLabels, 0xFFFFFFFFu}});
    CHECK_EQ(get_attr(rig, object, ClickTab::kLabels), 0u);
    CHECK_EQ(domain(rig, object).width, 8);
    CHECK_EQ(hit(rig, object, 23, 8), 0u);

    set_attrs(rig, object, {{ClickTab::kLabels, kList}});
    CHECK_EQ(domain(rig, object).width, 198);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 1u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrentNode), nodes[1]);

    const u32 text[3] = {rig.r.str(kTextArea + 0x100, "One"),
                         rig.r.str(kTextArea + 0x120, "Two"),
                         rig.r.str(kTextArea + 0x140, "Three")};
    for (u32 i = 0; i < 3; ++i) {
        rig.r.put32(kTextArray + i * 4, text[i]);
    }
    rig.r.put32(kTextArray + 12, 0);
    rig.r.tags(kTags, {{GA_Text, kTextArray},
                       {ClickTab::kCurrent, 1},
                       {GA_Width, 198},
                       {GA_Height, 60},
                       {TAG_DONE, 0}});
    const u32 by_text = rig.r.intuition.boopsi().new_object(rig.cl, 0, kTags);
    CHECK(by_text != 0);
    CHECK_EQ(domain(rig, by_text).width, 148);
    CHECK_EQ(hit(rig, by_text, 23, 8), GMR_GADGETHIT);
    CHECK_EQ(hit(rig, by_text, 115, 8), GMR_GADGETHIT);
    CHECK_EQ(hit(rig, by_text, 150, 8), 0u);
    CHECK_EQ(get_attr(rig, by_text, ClickTab::kCurrent), 1u);
    rig.r.intuition.boopsi().dispose_object(by_text);

    const u32 font_name = rig.r.str(kTextArea + 0x240, "topaz.font");
    const u32 text_attr = kTextArea + 0x200;
    rig.r.put32(text_attr + ta_Name, font_name);
    rig.r.put16(text_attr + ta_YSize, 8);
    rig.r.put16(text_attr + ta_Style, 0);
    rig.r.put8(text_attr + ta_Flags, 0);
    rig.r.tags(kTags, {{GA_Text, kTextArray},
                       {GA_TextAttr, text_attr},
                       {ClickTab::kCurrent, 2},
                       {GA_Width, 198},
                       {GA_Height, 60},
                       {TAG_DONE, 0}});
    const u32 by_font = rig.r.intuition.boopsi().new_object(rig.cl, 0, kTags);
    CHECK(by_font != 0);
    CHECK_EQ(get_attr(rig, by_font, GA_TextAttr), text_attr);
    CHECK_EQ(get_attr(rig, by_font, ClickTab::kCurrent), 2u);
    CHECK_EQ(domain(rig, by_font).width, 148);
    rig.r.intuition.boopsi().dispose_object(by_font);
    rig.r.intuition.boopsi().dispose_object(object);
}

void the_page_group_is_told_the_current_page() {
    Rig rig;
    Boopsi& bo = rig.r.intuition.boopsi();
    PageSeen seen;
    seen.boopsi = &bo;
    seen.machine = &rig.r.machine;
    const u32 page_class =
        bo.make_native_class("pagegclass", bo.gadget_class(), 4, page_dispatch, &seen);
    CHECK(page_class != 0);
    rig.r.tags(kTags, {{GA_Width, 100}, {GA_Height, 50}, {TAG_DONE, 0}});
    const u32 page = bo.new_object(page_class, 0, kTags);
    CHECK(page != 0);

    u32 nodes[4]{};
    make_labels(rig, kList, false, nodes);
    const u32 object = make_object(rig, kList, 0, page);
    CHECK(seen.told);
    CHECK_EQ(seen.current, 0u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kPageGroup), page);
    CHECK_EQ(get_attr(rig, object, ClickTab::kPageGroupBorder), 1u);
    CHECK_EQ(domain(rig, object).height, 66);
    CHECK_EQ(domain(rig, object, 0, 2).height, 0x7FFF);

    CHECK_EQ(go_active(rig, object, 115, 8), GMR_MEACTIVE);
    CHECK((handle_input(rig, object, IECLASS_RAWMOUSE,
                        IECODE_LBUTTON | IECODE_UP_PREFIX, 115, 8) &
           GMR_VERIFY) != 0);
    CHECK_EQ(seen.current, 2u);
    seen.told = false;
    CHECK_EQ(go_active(rig, object, 115, 8), GMR_MEACTIVE);
    CHECK((handle_input(rig, object, IECLASS_RAWMOUSE,
                        IECODE_LBUTTON | IECODE_UP_PREFIX, 115, 8) &
           GMR_VERIFY) == 0);
    CHECK(!seen.told);
    set_attrs(rig, object, {{ClickTab::kCurrent, 3}});
    CHECK_EQ(seen.current, 3u);
    set_attrs(rig, object, {{ClickTab::kPageGroupBorder, 0}});
    CHECK_EQ(get_attr(rig, object, ClickTab::kPageGroupBorder), 0u);

    open_screen(rig.r, 8);
    const u32 window = open_window(rig.r);
    const u32 info = rig.r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    render_object(rig, object, info, rig.r.get32(window + wd_RPort));
    CHECK_EQ(seen.left, 0);
    CHECK_EQ(seen.top, 16);
    CHECK_EQ(seen.width, 198);
    CHECK_EQ(seen.height, 44);
    bo.dispose_object(object);
    bo.dispose_object(page);
}

// A long label list: every tab can be made current and hit, the last too.
void tabs_past_thirty_two_are_reached() {
    Rig rig;
    new_list(rig.r, kList);
    u32 nodes[40]{};
    for (u32 i = 0; i < 40; ++i) {
        nodes[i] = make_node(rig, "Ab", i, false);
        CHECK(nodes[i] != 0);
        add_tail(rig.r, kList, nodes[i]);
    }
    const u32 object = make_object(rig, kList, 0, 0, true, 0, 0, 2000, 60);
    set_attrs(rig, object, {{ClickTab::kCurrent, 35}});
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 35u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrentNode), nodes[35]);
    set_attrs(rig, object, {{ClickTab::kCurrentNode, nodes[39]}});
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 39u);
    // "Ab" is 16 columns of topaz: each tab is 32 wide, 2 apart, from 4.
    const i32 last = 4 + 39 * 34 + 16;
    CHECK_EQ(hit(rig, object, last, 8), GMR_GADGETHIT);
    CHECK_EQ(go_active(rig, object, 4 + 36 * 34 + 16, 8), GMR_MEACTIVE);
    CHECK((handle_input(rig, object, IECLASS_RAWMOUSE, IECODE_LBUTTON | IECODE_UP_PREFIX,
                        4 + 36 * 34 + 16, 8) &
           GMR_VERIFY) != 0);
    CHECK_EQ(rig.r.get32(kTermination), 36u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrentNode), nodes[36]);
    rig.r.intuition.boopsi().dispose_object(object);

    // A list whose last node leads back to its first ends somewhere, and
    // its width stays one a domain can hold.
    rig.r.put32(nodes[39] + LN_SUCC, nodes[0]);
    const u32 round = make_object(rig, kList, 0, 0, true, 0, 0, 2000, 60);
    const Domain wide = domain(rig, round);
    CHECK_EQ(wide.width, 0x7FFF);
    rig.r.intuition.boopsi().dispose_object(round);
}

std::vector<u32> tab_rows(Rig& rig, u32 rp, i32 gx, i32 gy) {
    std::vector<u32> pixels;
    for (i32 y = 0; y <= 12; ++y) {
        for (i32 x = 0; x < 198; ++x) {
            pixels.push_back(window_pixel(rig.r, rp, gx + x, gy + y));
        }
    }
    return pixels;
}

// A tab gadget whose page is another tab gadget keeps its own tabs.
void a_nested_tab_gadget_leaves_the_outer_tabs_alone() {
    Rig rig;
    open_screen(rig.r, 8);
    const u32 window = open_window(rig.r);
    const u32 info = rig.r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    const u32 rp = rig.r.get32(window + wd_RPort);
    Boopsi& bo = rig.r.intuition.boopsi();
    const u32 text[3] = {rig.r.str(kTextArea + 0x300, "A much wider label"),
                         rig.r.str(kTextArea + 0x340, "X"), 0};
    for (u32 i = 0; i < 3; ++i) {
        rig.r.put32(kTextArray + i * 4, text[i]);
    }
    rig.r.tags(kTags, {{GA_Text, kTextArray}, {ClickTab::kCurrent, 1}, {TAG_DONE, 0}});
    const u32 inner = bo.new_object(rig.cl, 0, kTags);
    CHECK(inner != 0);
    make_labels(rig, kList);
    const u32 outer = make_object(rig, kList, 2, 0, true, 10, 10);
    render_object(rig, outer, info, rp);
    const std::vector<u32> alone = tab_rows(rig, rp, 10, 10);
    set_attrs(rig, outer, {{ClickTab::kPageGroup, inner}});
    render_object(rig, outer, info, rp);
    CHECK(tab_rows(rig, rp, 10, 10) == alone);
    bo.dispose_object(outer);
    bo.dispose_object(inner);
}

// A page group that leads back to the gadget is not drawn inside it: not
// the gadget itself, not two tab gadgets that are each other's page.
void a_page_group_that_comes_round_is_left_out() {
    Rig rig;
    open_screen(rig.r, 8);
    const u32 window = open_window(rig.r);
    const u32 info = rig.r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    const u32 rp = rig.r.get32(window + wd_RPort);
    Boopsi& bo = rig.r.intuition.boopsi();
    make_labels(rig, kList);
    const u32 self_paged = make_object(rig, kList, 0, 0, true, 10, 10, 198, 3000);
    set_attrs(rig, self_paged, {{ClickTab::kPageGroup, self_paged}});
    render_object(rig, self_paged, info, rp);
    CHECK_EQ(rig.r.get16(self_paged + gg_Height), 3000u);
    CHECK_EQ(rig.r.get16(self_paged + gg_TopEdge), 10u);

    const u32 first = make_object(rig, kList, 0, 0, true, 10, 10, 198, 3000);
    const u32 second = make_object(rig, kList, 0, 0, true, 10, 10, 198, 3000);
    set_attrs(rig, first, {{ClickTab::kPageGroup, second}});
    set_attrs(rig, second, {{ClickTab::kPageGroup, first}});
    render_object(rig, first, info, rp);
    CHECK_EQ(rig.r.get16(first + gg_Height), 3000u);
    CHECK_EQ(rig.r.get16(first + gg_TopEdge), 10u);
    CHECK_EQ(rig.r.get16(second + gg_TopEdge), 26u);
    CHECK_EQ(rig.r.get16(second + gg_Height), 2984u);
    bo.dispose_object(first);
    bo.dispose_object(second);
    bo.dispose_object(self_paged);
}

// GM_RENDER draws into the RastPort it names, not the GadgetInfo's.
void a_render_draws_where_it_is_told() {
    Rig rig;
    open_screen(rig.r, 8);
    const u32 window = open_window(rig.r);
    const u32 info = rig.r.intuition.make_gadget_info(window);
    CHECK(info != 0);
    const u32 rp = rig.r.get32(window + wd_RPort);
    make_labels(rig, kList);
    const u32 object = make_object(rig, kList, 1, 0, true, 10, 10);
    render_object(rig, object, info, rp);
    const std::vector<u32> drawn = tab_rows(rig, rp, 10, 10);
    rig.r.put16(kNewWindow + nw_LeftEdge, 300);
    rig.r.put16(kNewWindow + nw_TopEdge, 250);
    rig.r.cpu().a[0] = kNewWindow;
    const u32 other = rig.r.result(Base::Intuition, intuition_lvo::OpenWindow);
    CHECK(other != 0);
    const u32 other_rp = rig.r.get32(other + wd_RPort);
    const std::vector<u32> before = tab_rows(rig, rp, 10, 10);
    const std::vector<u32> blank = tab_rows(rig, other_rp, 10, 10);
    CHECK(blank != drawn);
    render_object(rig, object, info, other_rp);
    CHECK(tab_rows(rig, other_rp, 10, 10) == drawn);
    CHECK(tab_rows(rig, rp, 10, 10) == before);
    rig.r.intuition.boopsi().dispose_object(object);
}

// CLICKTAB_Current given while no labels are there waits for them.
void a_current_tab_set_before_the_labels_stays() {
    Rig rig;
    u32 nodes[4]{};
    make_labels(rig, kList, false, nodes);
    rig.r.tags(kTags, {{ClickTab::kCurrent, 2}, {ClickTab::kLabels, kList}, {TAG_DONE, 0}});
    const u32 object = rig.r.intuition.boopsi().new_object(rig.cl, 0, kTags);
    CHECK(object != 0);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 2u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrentNode), nodes[2]);

    set_attrs(rig, object, {{ClickTab::kLabels, 0xFFFFFFFFu}});
    set_attrs(rig, object, {{ClickTab::kCurrent, 3}});
    set_attrs(rig, object, {{ClickTab::kLabels, kList}});
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 3u);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrentNode), nodes[3]);

    set_attrs(rig, object, {{ClickTab::kLabels, 0xFFFFFFFFu}});
    set_attrs(rig, object, {{ClickTab::kCurrent, 9}});
    set_attrs(rig, object, {{ClickTab::kLabels, kList}});
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 3u);
    rig.r.intuition.boopsi().dispose_object(object);
}

// An object whose tags cannot be read is not made, and leaves nothing.
void a_failed_new_object_leaves_no_memory_taken() {
    Rig rig;
    const u32 font_name = rig.r.str(kTextArea + 0x240, "topaz.font");
    const u32 text_attr = kTextArea + 0x200;
    rig.r.put32(text_attr + ta_Name, font_name);
    rig.r.put16(text_attr + ta_YSize, 8);
    rig.r.put16(text_attr + ta_Style, 0);
    rig.r.put8(text_attr + ta_Flags, 0);
    rig.r.tags(kTags, {{GA_TextAttr, text_attr}, {GA_Width, 198}, {TAG_DONE, 0}});
    const u32 good = rig.r.intuition.boopsi().new_object(rig.cl, 0, kTags);
    CHECK(good != 0);
    rig.r.intuition.boopsi().dispose_object(good);
    const u32 before = rig.r.exec.free_bytes();
    rig.r.tags(kTags, {{GA_TextAttr, text_attr},
                       {GA_Width, 198},
                       {ClickTab::kLabels, 0xFFFFFF00u},
                       {TAG_DONE, 0}});
    CHECK_EQ(rig.r.intuition.boopsi().new_object(rig.cl, 0, kTags), 0u);
    CHECK_EQ(rig.r.exec.free_bytes(), before);
}

// The next IDCMP_IDCMPUPDATE's CLICKTAB_Current, ~0 without one.
u32 updated_current(Rig& rig, u32 window) {
    const u32 port = rig.r.get32(window + wd_UserPort);
    u32 current = 0xFFFFFFFFu;
    for (u32 i = 0; i < 16 && current == 0xFFFFFFFFu; ++i) {
        rig.r.cpu().a[0] = port;
        const u32 msg = rig.r.result(Base::Exec, exec_lvo::GetMsg);
        if (msg == 0) {
            break;
        }
        if (rig.r.get32(msg + im_Class) == IDCMP_IDCMPUPDATE) {
            const u32 list = rig.r.get32(msg + im_IAddress);
            for (u32 at = list; rig.r.get32(at) != TAG_DONE; at += 8) {
                if (rig.r.get32(at) == ClickTab::kCurrent) {
                    current = rig.r.get32(at + 4);
                }
            }
        }
        rig.r.cpu().a[1] = msg;
        rig.r.call(Base::Exec, exec_lvo::ReplyMsg);
    }
    return current;
}

// A new current tab reaches ICA_TARGET, picked or set, and a set one is
// drawn at once.
void a_new_current_tab_is_told_and_drawn() {
    Rig rig;
    open_screen(rig.r, 8);
    const u32 window = open_window(rig.r, IDCMP_GADGETUP | IDCMP_IDCMPUPDATE);
    make_labels(rig, kList, false);
    const u32 object = make_object(rig, kList, 0, 0, true, 10, 10);
    set_attrs(rig, object, {{ICA_TARGET, ICTARGET_IDCMP}});
    add_gadget(rig, window, object);
    const u32 rp = rig.r.get32(window + wd_RPort);
    const i32 left = static_cast<i16>(rig.r.get16(window + wd_LeftEdge));
    const i32 top = static_cast<i16>(rig.r.get16(window + wd_TopEdge));
    rig.r.intuition.pointer_event(left + 125, top + 18, 1, 1, 0, true);
    rig.r.intuition.pointer_event(left + 125, top + 18, 0, 0, 1, false);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 2u);
    CHECK_EQ(updated_current(rig, window), 2u);

    const std::vector<u32> before = tab_rows(rig, rp, 10, 10);
    rig.r.tags(kTags, {{ClickTab::kCurrent, 3}, {TAG_DONE, 0}});
    rig.r.cpu().a[0] = object;
    rig.r.cpu().a[1] = window;
    rig.r.cpu().a[2] = 0;
    rig.r.cpu().a[3] = kTags;
    rig.r.call(Base::Intuition, intuition_lvo::SetGadgetAttrsA);
    CHECK_EQ(get_attr(rig, object, ClickTab::kCurrent), 3u);
    CHECK_EQ(updated_current(rig, window), 3u);
    const std::vector<u32> after = tab_rows(rig, rp, 10, 10);
    CHECK(after != before);
    const u32 info = rig.r.intuition.make_gadget_info(window);
    render_object(rig, object, info, rp);
    CHECK(tab_rows(rig, rp, 10, 10) == after);

    rig.r.cpu().a[0] = window;
    rig.r.cpu().a[1] = object;
    rig.r.cpu().d[0] = 0;
    CHECK_EQ(rig.r.call(Base::Intuition, intuition_lvo::RemoveGList), ExitReason::Halt);
    rig.r.intuition.boopsi().dispose_object(object);
}

u32 expected_pen(chrome::Skin skin, u32 classic_pen, u32 logical_pen, u32 depth) {
    return skin == chrome::Skin::Classic ? mask_pen(classic_pen, depth)
                                         : skin_pen(logical_pen, depth);
}

void tab_pixels_follow_the_skin() {
    struct Case {
        chrome::Theme theme;
        u32 depth;
        chrome::Skin skin;
    };
    const Case cases[] = {
        {chrome::Theme::Hombre, 1, chrome::Skin::Classic},
        {chrome::Theme::Hombre, 2, chrome::Skin::Classic},
        {chrome::Theme::Workbench31, 8, chrome::Skin::Classic},
        {chrome::Theme::Hombre, 5, chrome::Skin::Hombre},
        {chrome::Theme::Hombre, 8, chrome::Skin::Hombre},
        {chrome::Theme::OS4, 5, chrome::Skin::OS4},
        {chrome::Theme::OS4, 8, chrome::Skin::OS4},
        {chrome::Theme::Elementary, 5, chrome::Skin::Elementary},
        {chrome::Theme::Elementary, 8, chrome::Skin::Elementary},
    };
    constexpr i32 gx = 10;
    constexpr i32 gy = 10;
    for (const Case& c : cases) {
        chrome::set_theme(c.theme);
        Rig rig;
        open_screen(rig.r, c.depth);
        const u32 window = open_window(rig.r);
        const u32 info = rig.r.intuition.make_gadget_info(window);
        CHECK(info != 0);
        const u32 rp = rig.r.get32(window + wd_RPort);
        u32 nodes[4]{};
        make_labels(rig, kList, false, nodes);
        const u32 object = make_object(rig, kList, 0, 0, true, gx, gy);
        CHECK_EQ(go_active(rig, object, 65, 8), GMR_MEACTIVE);
        render_object(rig, object, info, rp);

        const chrome::Skin skin = c.skin;
        // One plane has no second colour, so its edges take the text pen.
        const u32 edge_pen = c.depth == 1 ? kPens3_1[sysimage::TextPen]
                                          : kPens3_1[sysimage::ShinePen];
        u32 current = 0;
        u32 other = 0;
        u32 pressed = 0;
        i32 current_y = 0;
        i32 other_y = 0;
        i32 pressed_y = 0;
        if (skin == chrome::Skin::Classic) {
            current = expected_pen(skin, edge_pen, 0, c.depth);
            current_y = gy;
            other = expected_pen(skin, kPens3_1[sysimage::BackgroundPen], 0, c.depth);
            other_y = gy + 4;
            pressed = expected_pen(skin, kPens3_1[sysimage::FillPen], 0, c.depth);
            pressed_y = gy + 4;
        } else if (skin == chrome::Skin::Hombre) {
            current = expected_pen(skin, 0, chrome::kActiveBar2, c.depth);
            current_y = gy + 1;
            other = expected_pen(skin, 0, chrome::kKnob0, c.depth);
            other_y = gy + 3;
            pressed = expected_pen(skin, 0, chrome::kActiveBar2, c.depth);
            pressed_y = gy + 3;
        } else if (skin == chrome::Skin::OS4) {
            current = expected_pen(skin, 0, chrome::kActiveBar0, c.depth);
            current_y = gy + 2;
            other = expected_pen(skin, 0, chrome::kInactiveBar2, c.depth);
            other_y = gy + 4;
            pressed = expected_pen(skin, 0, chrome::kInactiveBar5, c.depth);
            pressed_y = gy + 4;
        } else {
            current = expected_pen(skin, 0, chrome::kInactiveBar5, c.depth);
            current_y = gy + 2;
            other = expected_pen(skin, 0, chrome::kInactiveBar0, c.depth);
            other_y = gy + 3;
            pressed = expected_pen(skin, 0, chrome::kInactiveBar4, c.depth);
            pressed_y = gy + 3;
        }
        CHECK_EQ(window_pixel(rig.r, rp, gx + 23, current_y), current);
        CHECK_EQ(window_pixel(rig.r, rp, gx + 115, other_y), other);
        CHECK_EQ(window_pixel(rig.r, rp, gx + 65, pressed_y), pressed);

        const u32 strip_pen =
            skin == chrome::Skin::Elementary
                ? expected_pen(skin, kPens3_1[sysimage::BackgroundPen], 0,
                                                     c.depth)
            : skin == chrome::Skin::Classic
                ? expected_pen(skin, edge_pen, 0, c.depth)
            : skin == chrome::Skin::Hombre || skin == chrome::Skin::OS4
                ? expected_pen(skin, 0, chrome::kFrameDark, c.depth)
                : 0;
        CHECK_EQ(window_pixel(rig.r, rp, gx + 196, gy + 13), strip_pen);

        std::vector<u32> before;
        for (i32 y = 0; y <= 12; ++y) {
            for (i32 x = 146; x <= 193; ++x) {
                before.push_back(window_pixel(rig.r, rp, gx + x, gy + y));
            }
        }
        rig.r.tags(kTags, {{ClickTab::kTnaDisabled, 1}, {TAG_DONE, 0}});
        call_clicktab(rig, 48, nodes[3], kTags);
        render_object(rig, object, info, rp);
        u32 changed = 0;
        usize at = 0;
        for (i32 y = 0; y <= 12; ++y) {
            for (i32 x = 146; x <= 193; ++x) {
                changed += window_pixel(rig.r, rp, gx + x, gy + y) != before[at++];
            }
        }
        CHECK(changed != 0);
        CHECK_EQ(hit(rig, object, 169, 8), 0u);

        Boopsi& bo = rig.r.intuition.boopsi();
        const u32 page = bo.new_object(bo.root_class(), 0, 0);
        CHECK(page != 0);
        set_attrs(rig, object, {{ClickTab::kPageGroup, page},
                                {ClickTab::kPageGroupBorder, 1}});
        render_object(rig, object, info, rp);
        const u32 page_pen =
            skin == chrome::Skin::Classic
                ? expected_pen(skin, edge_pen, 0, c.depth)
            : skin == chrome::Skin::Elementary
                ? expected_pen(skin, 0, chrome::kTrack, c.depth)
                : expected_pen(skin, 0, chrome::kFrameDark, c.depth);
        CHECK_EQ(window_pixel(rig.r, rp, gx, gy + 40), page_pen);

        set_attrs(rig, object, {{GA_Disabled, 1}});
        render_object(rig, object, info, rp);
        CHECK_EQ(hit(rig, object, 23, 8), 0u);
        bo.dispose_object(object);
        bo.dispose_object(page);
    }
    chrome::set_theme(chrome::Theme::Hombre);
}

}

int main() {
    the_library_opens_and_hands_out_nodes();
    the_domain_and_hit_areas_are_the_same_everywhere();
    a_press_strums_and_selects_on_release();
    intuition_posts_the_selected_tab_number();
    the_right_button_takes_a_press_back();
    a_hotkey_selects_without_pressing();
    labels_current_and_ga_text_follow_the_program();
    the_page_group_is_told_the_current_page();
    tab_pixels_follow_the_skin();
    tabs_past_thirty_two_are_reached();
    a_nested_tab_gadget_leaves_the_outer_tabs_alone();
    a_page_group_that_comes_round_is_left_out();
    a_render_draws_where_it_is_told();
    a_current_tab_set_before_the_labels_stays();
    a_failed_new_object_leaves_no_memory_taken();
    a_new_current_tab_is_told_and_drawn();
    return check::finish("test_clicktab");
}
