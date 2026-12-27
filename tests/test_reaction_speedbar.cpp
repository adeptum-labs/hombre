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

// speedbar.gadget: its nodes, where the buttons are, what the pointer and the
// wheel do with them, whom it tells, and what stays safe when the program's
// code takes the bar or the nodes away.

#include "failing_memory.hpp"
#include "reaction_rig.hpp"

using namespace reaction_test;

namespace {

constexpr u32 kIdcmp = IDCMP_GADGETUP | IDCMP_IDCMPUPDATE | IDCMP_RAWKEY;
constexpr u32 kNowhere = 0xFFFFFF00;
constexpr u32 kDetached = 0xFFFFFFFF;
constexpr u32 kNone = 0xDEADBEEF;

u64 g_now = 1000000;

struct BarRig : ReactionRig {
    u32 base = 0;
    u32 bar = 0;
    u32 root = 0;
    u32 nodes = 0;  // the list
    std::vector<u32> made;

    explicit BarRig(u32 depth = 8) : ReactionRig(depth) {
        base = r.exec.open_library("gadgets/speedbar.gadget", 0);
        CHECK(base != 0);
        r.intuition.set_clock([] { return g_now; });
        nodes = new_list();
    }
    u32 new_list() {
        const u32 at = guest(14);
        r.put32(at + LH_HEAD, at + LH_TAIL);
        r.put32(at + LH_TAILPRED, at);
        return at;
    }
    u32 node(u32 number, const TagList& tags) {
        const u32 at = classes.speedbar.AllocSpeedButtonNodeA(number, list(tags));
        CHECK(at != 0);
        const u32 last = r.get32(nodes + LH_TAILPRED);
        r.put32(at, nodes + LH_TAIL);
        r.put32(at + LN_PRED, last);
        r.put32(last, at);
        r.put32(nodes + LH_TAILPRED, at);
        made.push_back(at);
        return at;
    }
    void free_all() {
        r.put32(nodes + LH_HEAD, nodes + LH_TAIL);
        r.put32(nodes + LH_TAILPRED, nodes);
        for (const u32 node : made) {
            classes.speedbar.FreeSpeedButtonNode(node);
        }
        made.clear();
    }
    u32 value(u32 node, u32 attr) {
        const u32 storage = guest(4);
        r.put32(storage, kNone);
        classes.speedbar.GetSpeedButtonNodeAttrsA(node, list({{attr, storage}}));
        return r.get32(storage);
    }
    void change(u32 node, const TagList& tags) {
        classes.speedbar.SetSpeedButtonNodeAttrsA(node, list(tags));
    }
    u32 bitmap(u32 pen, i32 width, i32 height) {
        const u32 bitmap = r.graphics.alloc_bitmap(static_cast<u32>(width),
                                                   static_cast<u32>(height), 8, BMF_CLEAR, 0);
        const u32 rp = guest(100);
        r.graphics.init_rastport(rp);
        r.put32(rp + rp_BitMap, bitmap);
        r.graphics.set_pens(rp, pen, 0, 0);
        r.graphics.rect_fill(rp, 0, 0, width - 1, height - 1);
        return bitmap;
    }
    // An image of one pen, and of another where it is disabled.
    u32 image(u32 pen, i32 width, i32 height, u32 disabled = 0) {
        if (r.exec.open_library("images/bitmap.image", 0) == 0) {
            CHECK(false);
        }
        const u32 w = static_cast<u32>(width);
        const u32 h = static_cast<u32>(height);
        return make(classes.bitmap.BITMAP_GetClass(),
                    {{BITMAP_BitMap, bitmap(pen, width, height)},
                     {BITMAP_Width, w},
                     {BITMAP_Height, h},
                     {BITMAP_DisabledBitMap, disabled != 0 ? bitmap(disabled, width, height) : 0},
                     {BITMAP_DisabledWidth, w},
                     {BITMAP_DisabledHeight, h}});
    }
    u32 speedbar(TagList tags) {
        tags.insert(tags.begin(), {{GA_ID, 7},
                                   {GA_RelVerify, 1},
                                   {ICA_TARGET, ICTARGET_IDCMP},
                                   {SPEEDBAR_Buttons, nodes}});
        return make(classes.speedbar.SPEEDBAR_GetClass(), tags);
    }
    // The bar over a field, in a window so wide.
    void show(const TagList& tags, i32 width = 300) {
        open_window(width, 160, kIdcmp);
        bar = speedbar(tags);
        root = column({{LAYOUT_AddChild, bar},
                       {LAYOUT_AddChild, space({{SPACE_BevelStyle, BVS_FIELD}})}});
        attach(root);
        drain();
    }
    void texts(u32 count) {
        for (u32 i = 0; i < count; ++i) {
            node(i + 1, {{SBNA_Text, str(("Button " + std::to_string(i + 1)).c_str())}});
        }
    }
    void drain() {
        while (next().cls != 0) {
        }
    }
    void place(u32 node, i32& x, i32& y) {
        x = left(bar) + static_cast<i32>(value(node, SBNA_Left) + value(node, SBNA_Width) / 2);
        y = top(bar) + static_cast<i32>(value(node, SBNA_Top) + value(node, SBNA_Height) / 2);
    }
    void click_node(u32 node) {
        i32 x = 0;
        i32 y = 0;
        place(node, x, y);
        press(x, y);
        release(x, y);
    }
    Message update() {
        Message m;
        for (Message n = next(); n.cls != 0; n = next()) {
            m = n.cls == IDCMP_IDCMPUPDATE ? n : m;
        }
        return m;
    }
    void with_info(const TagList& tags) {
        const u32 info = r.intuition.make_gadget_info(window);
        set(bar, tags, info);
        r.intuition.free_gadget_info(info);
    }
    void tick(u32 count) {
        for (u32 i = 0; i < count; ++i) {
            g_now += 100000;
            r.intuition.intui_ticks();
        }
    }
    void wheel(i32 x, i32 y, i32 steps) {
        pointer(x, y, false, false, false);
        r.intuition.wheel_event(steps);
    }
};

void nodes_keep_their_attributes() {
    BarRig s;
    const u32 node = s.node(5, {{SBNA_UserData, 0x12345678}, {SBNA_Spacing, 0u - 3}});
    CHECK_EQ(s.r.get8(node + LN_PRI), 5u);
    CHECK_EQ(s.value(node, SBNA_UserData), 0x12345678u);
    CHECK_EQ(s.value(node, SBNA_Spacing), 0u - 3);
    CHECK_EQ(s.value(node, SBNA_Enabled), 1u);
    CHECK_EQ(s.value(node, SBNA_Toggle), 0u);
    CHECK_EQ(s.value(node, SBNA_MXGroup), 0xFFFFFFFFu);
    s.change(node, {{SBNA_MXGroup, 0}, {SBNA_ButtonID, 700}, {SBNA_Disabled, 1}});
    CHECK_EQ(s.value(node, SBNA_Toggle), 1u);
    CHECK_EQ(s.value(node, SBNA_ButtonID), 700u);
    CHECK_EQ(s.value(node, SBNA_Disabled), 1u);
    CHECK_EQ(s.value(node, 0x80012345), kNone);
    // What is no node of the library's is let be.
    s.change(s.nodes, {{SBNA_UserData, 1}});
    s.classes.speedbar.FreeSpeedButtonNode(s.nodes);
    s.classes.speedbar.FreeSpeedButtonNode(kNowhere);
    s.classes.speedbar.FreeSpeedButtonNode(0);
    s.classes.speedbar.FreeSpeedButtonNode(node);
    s.classes.speedbar.FreeSpeedButtonNode(node);
}

void a_program_calls_the_functions() {
    BarRig s;
    const auto call = [&](u32 lvo) {
        CHECK_EQ(s.r.call_at(s.base, lvo), ExitReason::Halt);
        return s.r.cpu().d[0];
    };
    CHECK_EQ(call(30), s.classes.speedbar.class_ptr());
    s.r.cpu().d[0] = 9;
    s.r.cpu().a[0] = s.list({{SBNA_UserData, 42}});
    const u32 node = call(36);
    CHECK_EQ(s.r.get8(node + LN_PRI), 9u);
    s.r.cpu().a[0] = node;
    s.r.cpu().a[1] = s.list({{SBNA_Spacing, 4}});
    call(48);
    const u32 storage = s.guest(8);
    s.r.cpu().a[0] = node;
    s.r.cpu().a[1] = s.list({{SBNA_Spacing, storage}, {SBNA_UserData, storage + 4}});
    call(54);
    CHECK_EQ(s.r.get32(storage), 4u);
    CHECK_EQ(s.r.get32(storage + 4), 42u);
    s.r.cpu().a[0] = node;
    call(42);
    CHECK(s.r.get32(node + 16) == 0);
}

void a_button_is_pressed() {
    BarRig s;
    const u32 blue = s.image(3, 16, 16);
    s.node(1, {{SBNA_Image, blue}, {SBNA_SelImage, s.image(9, 16, 16)},
               {SBNA_Highlight, SBH_IMAGE}});
    const u32 text = s.node(2, {{SBNA_Text, s.str("Text")}, {SBNA_Image, blue}});
    const u32 off = s.node(3, {{SBNA_Image, blue}, {SBNA_Disabled, 1}});
    s.show({});
    i32 x = 0;
    i32 y = 0;
    s.place(s.made[0], x, y);
    CHECK_EQ(s.pixel(x, y), 3u);
    s.press(x, y);
    CHECK_EQ(s.pixel(x, y), 9u);
    // Beside it, it comes up again, and is not chosen there.
    s.pointer(x, 120, true, false, false);
    CHECK_EQ(s.pixel(x, y), 3u);
    s.pointer(x, y, true, false, false);
    CHECK_EQ(s.pixel(x, y), 9u);
    s.pointer(x, 120, true, false, false);
    s.release(x, 120);
    CHECK_EQ(s.next().cls, 0u);
    s.press(x, y);
    s.release(x, y);
    CHECK_EQ(s.pixel(x, y), 3u);
    ReactionRig::Message m = s.next();
    CHECK_EQ(m.cls, IDCMP_IDCMPUPDATE);
    CHECK_EQ(m.tag(GA_ID), 7u);
    CHECK_EQ(m.tag(SPEEDBAR_Selected), 1u);
    CHECK_EQ(m.tag(SPEEDBAR_SelectedNode), s.made[0]);
    m = s.next();
    CHECK_EQ(m.cls, IDCMP_GADGETUP);
    CHECK_EQ(m.code, 1u);
    s.click_node(text);
    CHECK_EQ(s.update().tag(SPEEDBAR_Selected), 2u);
    CHECK_EQ(s.get(s.bar, SPEEDBAR_SelectedNode), text);
    s.click_node(off);
    CHECK_EQ(s.next().cls, 0u);
    // The right button gives it up.
    s.press(x, y);
    s.r.intuition.pointer_event(20 + x, 20 + y, 3, 2, 0, true);
    CHECK_EQ(s.pixel(x, y), 3u);
    s.release(x, y);
    CHECK_EQ(s.update().cls, 0u);
}

void a_disabled_picture_is_not_dotted_over() {
    for (const u32 depth : {2u, 8u}) {
        BarRig s(depth);
        const u32 node = s.node(1, {{SBNA_Image, s.image(1, 16, 16, 2)}, {SBNA_Disabled, 1}});
        s.show({});
        i32 x = 0;
        i32 y = 0;
        s.place(node, x, y);
        for (i32 i = 0; i < 16; ++i) {
            CHECK_EQ(s.pixel(x - 4 + i % 4, y - 4 + i / 4), 2u);
        }
    }
}

void toggles_and_groups_keep_their_state() {
    BarRig s;
    const u32 toggle = s.node(1, {{SBNA_Text, s.str("Bold")}, {SBNA_Toggle, 1}});
    for (u32 i = 2; i < 5; ++i) {
        s.node(i, {{SBNA_Text, s.str("Left")}, {SBNA_MXGroup, 0}, {SBNA_Selected, i == 2}});
    }
    s.show({});
    const auto state = [&s](u32 i) { return s.value(s.made[i], SBNA_Selected); };
    s.click_node(toggle);
    CHECK_EQ(state(0), 1u);
    s.click_node(s.made[3]);
    CHECK_EQ(state(0), 1u);
    CHECK_EQ(state(1), 0u);
    CHECK_EQ(state(3), 1u);
    s.click_node(s.made[3]);
    CHECK_EQ(state(3), 1u);
    s.click_node(toggle);
    CHECK_EQ(state(0), 0u);
    // What was drawn button by button is what a whole drawing gives.
    const std::vector<u8> before = s.picture();
    s.r.intuition.refresh_glist(s.root, s.window, 1);
    CHECK(s.picture() == before);
}

void too_many_buttons_scroll() {
    BarRig s;
    s.texts(20);
    s.show({}, 260);
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Total), 20u);
    const u32 shown = s.get(s.bar, SPEEDBAR_Visible);
    CHECK(shown >= 2 && shown < 6);
    const i32 y = s.top(s.bar) + s.height(s.bar) / 2;
    const i32 right = s.left(s.bar) + s.width(s.bar) - 6;
    s.press(right, y);
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Top), 1u);
    CHECK_EQ(s.next().tag(SPEEDBAR_Top), 1u);
    s.tick(10);
    s.release(right, y);
    const u32 far = s.get(s.bar, SPEEDBAR_Top);
    CHECK(far > 4);
    // The buttons are where they are drawn.
    s.drain();
    s.click_node(s.made[far + 1]);
    CHECK_EQ(s.update().tag(SPEEDBAR_Selected), far + 2);
    s.with_info({{SPEEDBAR_Top, 100}});
    const u32 last = s.get(s.bar, SPEEDBAR_Top);
    CHECK(last >= 20 - shown - 1 && last < 20);
    CHECK_EQ(last + s.get(s.bar, SPEEDBAR_Visible), 20u);
    s.save("speedbar_end");
    s.press(s.left(s.bar) + 6, y);
    s.release(s.left(s.bar) + 6, y);
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Top), last - 1);
    s.with_info({{SPEEDBAR_ScrollLeft, 1}});
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Top), last - 2);
    s.with_info({{SPEEDBAR_ScrollRight, 1}});
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Top), last - 1);
    s.wheel(right - 30, y, 1);
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Top), last - 2);
    // Dragged with a shift key, they follow the pointer.
    s.with_info({{SPEEDBAR_Top, 0}});
    s.r.intuition.set_qualifier(1);
    s.press(right - 30, y);
    s.pointer(20, y, true, false, false);
    CHECK(s.get(s.bar, SPEEDBAR_Top) >= 2);
    s.pointer(right - 30, y, true, false, false);
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Top), 0u);
    s.release(right - 30, y);
    s.r.intuition.set_qualifier(0);
    s.with_info({{SPEEDBAR_TopNode, s.made[4]}});
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Top), 4u);
    CHECK_EQ(s.get(s.bar, SPEEDBAR_TopNode), s.made[4]);
    // Hidden ones leave no gap and are not counted.
    s.with_info({{SPEEDBAR_Top, 0}, {SPEEDBAR_OffButton, 1}, {SPEEDBAR_OffButton, 3}});
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Total), 18u);
    CHECK_EQ(s.get(s.bar, SPEEDBAR_TopNode), s.made[1]);
    s.with_info({{SPEEDBAR_OnButton, 1}});
    CHECK_EQ(s.get(s.bar, SPEEDBAR_TopNode), s.made[0]);
    // The wheel goes to the program where nothing scrolls.
    BarRig few;
    few.texts(2);
    few.show({});
    few.wheel(20, few.top(few.bar) + 5, -1);
    CHECK_EQ(few.next().cls, IDCMP_RAWKEY);
}

void the_list_is_changed_while_it_is_off() {
    BarRig s;
    s.texts(3);
    s.show({});
    const std::vector<u8> before = s.picture();
    s.with_info({{SPEEDBAR_Buttons, kDetached}});
    CHECK(s.picture() == before);
    s.free_all();
    s.texts(2);
    s.with_info({{SPEEDBAR_Buttons, s.nodes}});
    CHECK(s.picture() != before);
    s.drain();
    s.click_node(s.made[1]);
    CHECK_EQ(s.update().tag(SPEEDBAR_SelectedNode), s.made[1]);
    s.with_info({{SPEEDBAR_Buttons, 0}});
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Total), 0u);
    s.click_node(s.made[1]);
    CHECK_EQ(s.next().cls, 0u);
}

void the_help_is_in_the_title() {
    BarRig s;
    const u32 help = s.str("Goes back");
    s.node(1, {{SBNA_Text, s.str("Back")}, {SBNA_Help, help}});
    s.show({});
    const u32 title = s.str("My window");
    s.r.intuition.set_window_titles(s.window, title, 0xFFFFFFFF, false);
    s.set(s.bar, {{SPEEDBAR_Window, s.window}});
    i32 x = 0;
    i32 y = 0;
    s.place(s.made[0], x, y);
    s.press(x, y);
    CHECK_EQ(s.r.get32(s.window + wd_Title), help);
    CHECK_EQ(s.get(s.bar, SPEEDBAR_Help), help);
    s.release(x, y);
    CHECK_EQ(s.r.get32(s.window + wd_Title), title);
    s.press(x, y);
    s.boopsi().dispose_object(s.bar);
    CHECK_EQ(s.r.get32(s.window + wd_Title), title);
}

void each_button_has_its_hint() {
    BarRig s;
    const u32 first = s.str("http://one/");
    const u32 second = s.str("http://two/");
    s.node(1, {{SBNA_Text, s.str("One")}, {SBNA_HintInfo, first}});
    s.node(2, {{SBNA_Text, s.str("Two")}, {GA_GadgetHelpText, second}});
    s.open_window(300, 160, kIdcmp | IDCMP_GADGETHELP);
    s.bar = s.speedbar({});
    s.root = s.column({{LAYOUT_AddChild, s.bar}, {GA_GadgetHelp, 1}});
    s.attach(s.root);
    s.r.intuition.help_control(s.window, HC_GADGETHELP);
    s.drain();
    i32 x = 0;
    i32 y = 0;
    s.place(s.made[0], x, y);
    s.pointer(x, y, false, false, false);
    s.tick(1);
    CHECK_EQ(s.get(s.root, GA_GadgetHelpText), first);
    ReactionRig::Message m = s.next();
    CHECK_EQ(m.cls, IDCMP_GADGETHELP);
    CHECK_EQ(m.code, 7u);
    s.pointer(x + 1, y, false, false, false);
    s.tick(1);
    CHECK_EQ(s.next().cls, 0u);
    s.place(s.made[1], x, y);
    s.pointer(x, y, false, false, false);
    s.tick(1);
    CHECK_EQ(s.next().cls, IDCMP_GADGETHELP);
    CHECK_EQ(s.get(s.root, GA_GadgetHelpText), second);
}

void sizes_follow_the_buttons() {
    BarRig s;
    const auto limit = [&s](u32 bar, u32 which, u32 at) {
        const u32 msg = s.guest(gpd_Bytes);
        s.r.put32(msg, GM_DOMAIN);
        s.r.put32(msg + gpd_Which, which);
        CHECK(s.boopsi().coerce_method(s.boopsi().class_of(bar), bar, msg) != 0);
        return s.r.get16(msg + gpd_Domain + at);
    };
    s.node(1, {{SBNA_Image, s.image(3, 30, 20)}});
    s.node(2, {{SBNA_Image, s.image(3, 10, 10)}, {SBNA_Spacing, 6}});
    const u32 level = s.speedbar({{SPEEDBAR_BevelStyle, BVS_NONE}});
    const u32 upright = s.speedbar({{SPEEDBAR_BevelStyle, BVS_NONE},
                                    {SPEEDBAR_Orientation, SBORIENT_VERT}});
    const u32 wide = limit(level, GDOMAIN_NOMINAL, 4);
    const u32 high = limit(level, GDOMAIN_NOMINAL, 6);
    CHECK(wide > 46 && wide < 80);
    CHECK(high > 20 && high < 40);
    CHECK_EQ(limit(level, GDOMAIN_MAXIMUM, 6), high);
    CHECK(limit(upright, GDOMAIN_NOMINAL, 6) > 36);
    CHECK_EQ(limit(upright, GDOMAIN_MAXIMUM, 4), limit(upright, GDOMAIN_NOMINAL, 4));
    s.set(level, {{SPEEDBAR_EvenSize, 1}});
    CHECK_EQ(limit(level, GDOMAIN_NOMINAL, 4), wide + 20);
    s.set(level, {{SPEEDBAR_EvenSize, 0}, {SPEEDBAR_HorizPadding, 5}});
    CHECK_EQ(limit(level, GDOMAIN_NOMINAL, 4), wide + 12);
    s.texts(30);
    CHECK(limit(level, GDOMAIN_MINIMUM, 4) < 120);
}

// --- classes made from it, and trouble ---------------------------------------

struct Sub {
    BarRig* rig = nullptr;
    u32 kill_on = 0;
};

u32 sub_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Sub& sub = *static_cast<Sub*>(ctx);
    if (const u32 method = sub.rig->r.get32(msg); method != 0 && method == sub.kill_on) {
        sub.kill_on = 0;
        sub.rig->boopsi().dispose_object(object);
        return 0;
    }
    return sub.rig->boopsi().call_super(cl, object, msg);
}

void it_goes_away_while_it_is_used() {
    for (const u32 method : {u32{0}, GM_RENDER, OM_NOTIFY, GM_GOINACTIVE, GM_LAYOUT}) {
        BarRig s;
        s.open_window(260, 160, kIdcmp);
        s.texts(12);
        Sub sub{&s};
        const u32 cl = s.boopsi().make_native_class(
            "myspeedbar", s.classes.speedbar.SPEEDBAR_GetClass(), 4, sub_dispatch, &sub);
        s.bar = s.make(cl, {{SPEEDBAR_Buttons, s.nodes}, {ICA_TARGET, ICTARGET_IDCMP}});
        s.root = s.row({{LAYOUT_AddChild, s.bar}});
        s.attach(s.root);
        i32 x = 0;
        i32 y = 0;
        s.place(s.made[1], x, y);
        sub.kill_on = method;
        s.press(x, y);
        s.pointer(x, 150, true, false, false);
        s.pointer(x, y, true, false, false);
        s.release(x, y);
        s.wheel(x, y, -1);
        s.classes.layout.RethinkLayout(s.root, s.window, 0, 1);
        CHECK_EQ(sub.kill_on, 0u);
        CHECK(s.r.intuition.remove_glist(s.window, s.root, 1) != 0xFFFFFFFF);
        s.boopsi().dispose_object(s.root);
    }
}

// An image whose drawing does what the test says.
struct Meddler {
    BarRig* rig = nullptr;
    std::function<void()> act;
    u32 drawn = 0;  // times it was drawn and did nothing else
};

u32 meddler_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Meddler& m = *static_cast<Meddler*>(ctx);
    if (m.rig->r.get32(msg) == IM_DRAW && m.act) {
        const std::function<void()> act = std::move(m.act);
        m.act = nullptr;
        act();
        m.drawn = 0;
        return 0;
    }
    m.drawn += m.rig->r.get32(msg) == IM_DRAW;
    return m.rig->boopsi().call_super(cl, object, msg);
}

void an_image_takes_the_buttons_away() {
    for (u32 what = 0; what < 3; ++what) {
        BarRig s;
        Meddler m{&s, {}};
        const u32 cl = s.boopsi().make_native_class(
            "meddler", s.boopsi().find_class_named("imageclass"), 0, meddler_dispatch, &m);
        const u32 image = s.make(cl, {{IA_Width, 20}, {IA_Height, 20}});
        for (u32 i = 0; i < 4; ++i) {
            s.node(i, {{SBNA_Image, image}});
        }
        s.show({});
        m.act = [&] {
            if (what == 0) {
                s.boopsi().dispose_object(s.bar);
            } else if (what == 1) {
                s.free_all();
            } else {
                s.set(s.bar, {{SPEEDBAR_Buttons, kDetached}});
            }
        };
        const std::function<void()> act = m.act;
        s.r.intuition.refresh_glist(s.root, s.window, 1);
        CHECK(!m.act);
        CHECK_EQ(m.drawn, 0u);
        s.r.intuition.refresh_glist(s.root, s.window, 1);
        if (what != 2) {
            continue;
        }
        // Gone as the button is drawn pressed again, it is not chosen.
        s.with_info({{SPEEDBAR_Buttons, s.nodes}});
        i32 x = 0;
        i32 y = 0;
        s.place(s.made[0], x, y);
        m.drawn = 0;
        s.press(x, y);
        CHECK_EQ(m.drawn, 1u);  // the other buttons are let be
        s.pointer(x, 150, true, false, false);
        s.drain();
        m.act = act;
        // In one event, with no move before it.
        s.r.intuition.pointer_event(20 + x, 20 + y, 0, 0, 1, false);
        CHECK(!m.act);
        CHECK_EQ(s.next().cls, 0u);
    }
}

void bad_messages_and_no_memory_do_no_harm() {
    BarRig s;
    s.texts(3);
    s.show({});
    for (const u32 list : {kNowhere, 1u, 3u, s.guest(16)}) {
        s.with_info({{SPEEDBAR_Buttons, list}});
        CHECK_EQ(s.get(s.bar, SPEEDBAR_Total), 0u);
    }
    s.with_info({{SPEEDBAR_Buttons, s.nodes}});
    for (const u32 method : {GM_RENDER, GM_LAYOUT, GM_HITTEST, GM_HELPTEST, GM_GOACTIVE,
                             GM_HANDLEINPUT, GM_GOINACTIVE, GM_DOMAIN, GM_HANDLESCROLL,
                             SBM_SETNODEATTRS, OM_SET, OM_GET}) {
        s.send(s.bar, {method, 0, 0, 0, 0, 0, 0, 0});
        s.send(s.bar, {method, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere});
    }
    // A list that runs in a circle ends.
    const u32 last = s.made[2];
    s.r.put32(last, s.made[0]);
    CHECK(s.get(s.bar, SPEEDBAR_Total) >= 3u);
    s.r.intuition.refresh_glist(s.root, s.window, 1);
    s.with_info({{SPEEDBAR_OffButton, 77}, {SPEEDBAR_BevelStyle, 999}});
    s.r.put32(last, s.nodes + LH_TAIL);
    // Text and images from nowhere.
    s.change(s.made[0], {{SBNA_Text, kNowhere}, {SBNA_Image, kNowhere}});
    s.change(s.made[1], {{SBNA_SelImage, 3}, {SBNA_Spacing, 0x7FFF}});
    s.r.intuition.refresh_glist(s.root, s.window, 1);
    s.change(s.made[0], {{SBNA_Text, 0}, {SBNA_Image, 0}});
    {
        const FailingMemory none(0);
        s.r.intuition.refresh_glist(s.root, s.window, 1);
        i32 x = 0;
        i32 y = 0;
        s.middle(s.bar, x, y);
        s.press(x, y);
        s.release(x, y);
        s.wheel(x, y, -1);
        const u32 list = s.list({{SPEEDBAR_Buttons, s.nodes}});
        u32 made = 1;
        for (u32 i = 0; i < 80 && made != 0; ++i) {
            made = s.boopsi().new_object(s.classes.speedbar.SPEEDBAR_GetClass(), 0, list);
        }
        CHECK_EQ(made, 0u);
    }
}

void every_theme_draws_it() {
    using chrome::Theme;
    const std::pair<Theme, const char*> kThemes[] = {{Theme::Workbench31, "classic"},
                                                     {Theme::Hombre, "hombre"},
                                                     {Theme::OS4, "os4"},
                                                     {Theme::Elementary, "elementary"}};
    for (const u32 depth : {2u, 8u}) {
        for (const auto& [theme, name] : kThemes) {
            chrome::set_theme(theme);
            BarRig s(depth);
            const u32 mark = s.image(3, 16, 12);
            s.node(1, {{SBNA_Image, mark}, {SBNA_Text, s.str("Back")}});
            s.node(2, {{SBNA_Image, mark}, {SBNA_Text, s.str("Forward")}, {SBNA_Disabled, 1}});
            s.node(3, {{SBNA_Separator, 1}});
            s.node(4, {{SBNA_Text, s.str("Text")}, {SBNA_Toggle, 1}, {SBNA_Selected, 1}});
            s.node(5, {{SBNA_Text, s.str("Fill")}, {SBNA_Toggle, 1}, {SBNA_Selected, 1},
                       {SBNA_Highlight, SBH_BACKFILL}});
            s.node(6, {{SBNA_Spacer, 1}});
            s.texts(4);
            s.open_window(300, 160, kIdcmp);
            const auto bar = [&s](TagList tags) {
                tags.push_back({SPEEDBAR_Buttons, s.nodes});
                return s.make(s.classes.speedbar.SPEEDBAR_GetClass(), tags);
            };
            const u32 rows = s.column({{LAYOUT_AddChild, bar({})},
                                       {LAYOUT_AddChild, bar({{SPEEDBAR_BevelStyle, BVS_NONE},
                                                              {SPEEDBAR_ButtonBevelStyle,
                                                               BVS_NONE}})}});
            s.root = s.row({{LAYOUT_SpaceOuter, 1}, {LAYOUT_SpaceInner, 1},
                            {LAYOUT_AddChild, rows},
                            {LAYOUT_AddChild, bar({{SPEEDBAR_Orientation, SBORIENT_VERT}})}});
            s.attach(s.root);
            s.save((std::string("speedbar_") + name + (depth == 2 ? "_4" : "_256")).c_str());
            const std::vector<u8> once = s.picture();
            s.r.intuition.refresh_glist(s.root, s.window, 1);
            CHECK(s.picture() == once);
        }
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

}

int main() {
    nodes_keep_their_attributes();
    a_program_calls_the_functions();
    a_button_is_pressed();
    a_disabled_picture_is_not_dotted_over();
    toggles_and_groups_keep_their_state();
    too_many_buttons_scroll();
    the_list_is_changed_while_it_is_off();
    the_help_is_in_the_title();
    each_button_has_its_hint();
    sizes_follow_the_buttons();
    it_goes_away_while_it_is_used();
    an_image_takes_the_buttons_away();
    bad_messages_and_no_memory_do_no_harm();
    every_theme_draws_it();
    return check::finish("test_reaction_speedbar");
}
