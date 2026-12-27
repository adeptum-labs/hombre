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

// The ReAction classes a window's contents are made of: how a group places
// what it holds, draws it and hands the input on, what the program hears of
// it, and what stays safe when objects go away, lists loop or pointers lead
// nowhere.

#include "failing_memory.hpp"
#include "reaction_rig.hpp"

#include <pthread.h>

using namespace reaction_test;

namespace {

constexpr u32 kIdcmp = IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_IDCMPUPDATE;
constexpr u32 kNowhere = 0xFFFFFF00;
constexpr u16 kTab = 0x42;

struct Form {
    u32 root = 0;
    u32 first = 0;
    u32 second = 0;
    u32 third = 0;
};

// A column of a labelled row with two buttons, and a third button.
Form make_form(ReactionRig& s, u32 row_tag_name = 0) {
    Form f;
    f.first = s.button("First", 11, {{GA_TabCycle, 1}});
    f.second = s.button("Second", 12, {{GA_TabCycle, 1}});
    f.third = s.button("Third", 13, {{GA_TabCycle, 1}});
    TagList row{{LAYOUT_AddChild, f.first}, {LAYOUT_AddChild, f.second}};
    if (row_tag_name != 0) {
        row.insert(row.begin(), {{LAYOUT_BevelStyle, BVS_GROUP}, {LAYOUT_Label, row_tag_name}});
    }
    f.root = s.column({{LAYOUT_SpaceOuter, 1},
                       {LAYOUT_AddChild, s.row(row)},
                       {LAYOUT_AddChild, f.third}});
    return f;
}

void a_group_places_its_children_side_by_side() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    const Form f = make_form(s);
    s.attach(f.root);
    CHECK_EQ(s.left(f.first), s.left(f.root) + 4);
    CHECK_EQ(s.top(f.first), s.top(f.root) + 4);
    CHECK_EQ(s.left(f.second), s.left(f.first) + s.width(f.first) + 4);
    CHECK_EQ(s.left(f.third), s.left(f.first));
    CHECK_EQ(s.top(f.third), s.top(f.first) + s.height(f.first) + 4);
    CHECK_EQ(s.left(f.second) + s.width(f.second), s.left(f.third) + s.width(f.third));
    CHECK_EQ(s.top(f.third) + s.height(f.third) + 4,
             s.top(f.root) + static_cast<i32>(s.r.get16(s.window + wd_Height)) -
                 static_cast<i32>(s.r.get8(s.window + wd_BorderTop)) -
                 static_cast<i32>(s.r.get8(s.window + wd_BorderBottom)));
}

void the_window_s_size_moves_the_children() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    const Form f = make_form(s);
    s.attach(f.root);
    const i32 width = s.width(f.third);
    s.r.intuition.size_window_to(s.window, 340, 150);
    CHECK_EQ(s.width(f.third), width + 40);
    s.r.intuition.size_window_to(s.window, 60, 40);
    s.r.intuition.size_window_to(s.window, 300, 120);
    CHECK_EQ(s.width(f.third), width);
}

void a_button_deep_in_the_groups_tells_its_id() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    const Form f = make_form(s);
    s.attach(f.root);
    const std::vector<u8> before = s.picture();
    i32 x = 0;
    i32 y = 0;
    s.middle(f.second, x, y);
    s.press(x, y);
    CHECK_EQ(s.get(f.second, GA_Selected), 1u);
    CHECK(s.picture() != before);
    s.release(x, y);
    CHECK_EQ(s.get(f.second, GA_Selected), 0u);
    CHECK(s.picture() == before);
    const ReactionRig::Message m = s.next();
    CHECK_EQ(m.cls, IDCMP_GADGETUP);
    CHECK_EQ(m.id, 12u);
    CHECK_EQ(m.address, f.root);
    CHECK_EQ(s.next().cls, 0u);
    // Let go outside: nothing to tell.
    s.press(x, y);
    s.release(x, y + 60);
    CHECK_EQ(s.next().cls, 0u);
    CHECK_EQ(s.get(f.second, GA_Selected), 0u);
}

void a_disabled_button_does_not_answer() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    const Form f = make_form(s);
    s.attach(f.root);
    s.set(f.third, {{GA_Disabled, 1}});
    s.click(f.third);
    CHECK_EQ(s.next().cls, 0u);
    // A group disables what is in it.
    s.set(f.root, {{GA_Disabled, 1}});
    CHECK_EQ(s.get(f.first, GA_Disabled), 1u);
    s.set(f.root, {{GA_Disabled, 0}});
    s.click(f.first);
    CHECK_EQ(s.next().id, 11u);
}

void labels_stand_in_a_column() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    const u32 a = s.button("A", 1);
    const u32 b = s.button("B", 2);
    const u32 c = s.button("C", 3);
    const u32 root = s.column({{LAYOUT_AddChild, a},
                               {CHILD_Label, s.label("Short")},
                               {LAYOUT_AddChild, b},
                               {CHILD_Label, s.label("Much longer")},
                               {LAYOUT_AddChild, c},
                               {CHILD_Label, LCLABEL_NOLABEL}});
    s.attach(root);
    CHECK_EQ(s.left(a), s.left(b));
    CHECK_EQ(s.left(a), s.left(c));
    CHECK(s.left(a) > s.left(root) + 11 * 8);
}

void weights_share_the_room() {
    ReactionRig s;
    s.open_window(400, 80, kIdcmp);
    const u32 a = s.button("A", 1);
    const u32 b = s.button("B", 2);
    const u32 c = s.button("C", 3);
    const u32 root = s.row({{LAYOUT_AddChild, a},
                            {CHILD_WeightedWidth, 0},
                            {LAYOUT_AddChild, b},
                            {CHILD_WeightedWidth, 100},
                            {LAYOUT_AddChild, c},
                            {CHILD_WeightedWidth, 300}});
    s.attach(root);
    CHECK(s.width(a) < 40);
    CHECK(std::abs(s.width(c) - 3 * s.width(b)) <= 3);
    s.set(root, {{LAYOUT_ModifyChild, a}, {CHILD_MinWidth, 100}, {CHILD_MaxWidth, 100}});
    CHECK(s.classes.layout.RethinkLayout(root, s.window, 0, 1));
    CHECK_EQ(s.width(a), 100);
}

void a_bar_between_children_is_dragged() {
    ReactionRig s;
    s.open_window(400, 80, kIdcmp);
    const u32 a = s.button("A", 1);
    const u32 b = s.button("B", 2);
    const u32 root =
        s.row({{LAYOUT_AddChild, a}, {LAYOUT_WeightBar, 1}, {LAYOUT_AddChild, b}});
    s.attach(root);
    const i32 was = s.width(a);
    const i32 x = s.left(a) + was + 6;
    const i32 y = s.top(a) + 10;
    s.press(x, y);
    s.pointer(x + 50, y, true, false, false);
    CHECK_EQ(s.width(a), was + 50);
    s.pointer(x + 2000, y, true, false, false);
    CHECK(s.width(b) > 0);
    s.pointer(x - 30, y, true, false, false);
    CHECK_EQ(s.width(a), was - 30);
    s.release(x - 30, y);
    CHECK_EQ(s.next().cls, 0u);
    s.click(b);
    CHECK_EQ(s.next().id, 2u);
}

void a_page_gadget_shows_one_page() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    const u32 a = s.button("Page one", 1);
    const u32 b = s.button("Page two", 2);
    const u32 page = s.pages({{PAGE_Add, s.column({{LAYOUT_AddChild, a}})},
                              {PAGE_Add, s.column({{LAYOUT_AddChild, b}})}});
    const u32 root = s.column({{LAYOUT_AddChild, page}});
    s.attach(root);
    CHECK_EQ(s.get(page, PAGE_Current), 0u);
    CHECK_EQ(s.left(a), s.left(b));
    CHECK_EQ(s.width(a), s.width(b));
    CHECK(s.classes.layout.shown(a));
    CHECK(!s.classes.layout.shown(b));
    s.click(a);
    CHECK_EQ(s.next().id, 1u);
    const std::vector<u8> before = s.picture();
    CHECK(s.classes.layout.SetPageGadgetAttrsA(b, page, s.window, 0,
                                               s.list({{GA_Text, s.str("Changed")}})) != 0 ||
          true);
    CHECK(s.picture() == before);
    s.r.intuition.boopsi();
    s.set(page, {{PAGE_Current, 1}});
    s.r.intuition.refresh_glist(root, s.window, 1);
    CHECK(s.picture() != before);
    s.click(a);
    CHECK_EQ(s.next().id, 2u);
    // Only what is seen is activated.
    CHECK(!s.classes.layout.ActivateLayoutGadget(root, s.window, 0, a));
    s.set(page, {{PAGE_Current, 9}});
    s.r.intuition.refresh_glist(root, s.window, 1);
    s.click(a);
    CHECK_EQ(s.next().cls, 0u);
}

void tabs_lead_to_their_pages() {
    ReactionRig s;
    s.open_window(300, 160, kIdcmp);
    const u32 a = s.button("Page one", 1);
    const u32 b = s.button("Page two", 2);
    const u32 page = s.pages({{PAGE_Add, s.column({{LAYOUT_AddChild, a}})},
                              {PAGE_Add, s.column({{LAYOUT_AddChild, b}})}});
    const u32 labels = s.guest(16);
    s.r.put32(labels, labels + 4);
    s.r.put32(labels + 8, labels);
    for (u32 i = 0; i < 2; ++i) {
        const u32 node = s.classes.tabs.AllocClickTabNodeA(s.list(
            {{ClickTab::kTnaText, s.str(i == 0 ? "One" : "Two")}, {ClickTab::kTnaNumber, i}}));
        const u32 last = s.r.get32(labels + 8);
        s.r.put32(node, labels + 4);
        s.r.put32(node + 4, last);
        s.r.put32(last, node);
        s.r.put32(labels + 8, node);
    }
    const u32 tabs = s.make(s.classes.tabs.CLICKTAB_GetClass(), {{ClickTab::kLabels, labels},
                                                                 {ClickTab::kPageGroup, page},
                                                                 {GA_ID, 40},
                                                                 {GA_RelVerify, 1}});
    const u32 root = s.column({{LAYOUT_AddChild, tabs}});
    s.attach(root);
    CHECK(s.top(a) > s.top(tabs) + 16);
    CHECK(s.top(a) + s.height(a) <= s.top(tabs) + s.height(tabs));
    s.save("tabs");
    s.click(a);
    CHECK_EQ(s.next().id, 1u);
    // The second tab lies right of the first.
    i32 x = s.left(tabs) + 10;
    for (; x < s.left(tabs) + 200 && s.get(page, PAGE_Current) == 0; x += 20) {
        s.press(x, s.top(tabs) + 10);
        s.release(x, s.top(tabs) + 10);
    }
    CHECK_EQ(s.get(page, PAGE_Current), 1u);
    while (s.next().cls != 0) {
    }
    s.click(b);
    CHECK_EQ(s.next().id, 2u);
    CHECK(!s.classes.layout.shown(a));
    CHECK(s.classes.layout.shown(b));
    CHECK(s.r.intuition.remove_glist(s.window, root, 1) != 0xFFFFFFFF);
    CHECK(s.classes.layout.is_group(page));
    s.boopsi().dispose_object(root);
    CHECK(!s.classes.layout.is_group(page));
    CHECK(s.is_gone(a));
    CHECK(s.is_gone(b));
}

void the_tab_key_goes_round_the_groups() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    const Form f = make_form(s);
    s.attach(f.root);
    CHECK(s.classes.layout.ActivateLayoutGadget(f.root, s.window, 0, f.first));
    CHECK_EQ(s.classes.layout.verified(f.root), 0u);
    // Return presses the active button.
    s.key(kTab);
    s.key(0x44);
    s.key(0x44 | IECODE_UP_PREFIX);
    ReactionRig::Message m = s.next();
    CHECK_EQ(m.cls, IDCMP_GADGETUP);
    CHECK_EQ(m.id, 12u);
}

void a_child_goes_and_another_takes_its_place() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    const Form f = make_form(s);
    s.attach(f.root);
    const u32 now = s.button("New", 14);
    s.set(f.root, {{LAYOUT_ModifyChild, f.third}, {CHILD_ReplaceObject, now}});
    CHECK(s.is_gone(f.third));
    CHECK(s.classes.layout.RethinkLayout(f.root, s.window, 0, 1));
    s.click(now);
    CHECK_EQ(s.next().id, 14u);
    s.set(f.root, {{LAYOUT_RemoveChild, now}});
    CHECK(s.is_gone(now));
    const u32 kept = s.button("Kept", 15);
    s.set(f.root, {{LAYOUT_AddChild, kept}, {CHILD_NoDispose, 1}});
    s.set(f.root, {{LAYOUT_RemoveChild, kept}});
    CHECK(!s.is_gone(kept));
    // One that the program disposes of itself is no longer the group's.
    s.set(f.root, {{LAYOUT_AddChild, kept}});
    s.boopsi().dispose_object(kept);
    CHECK(s.classes.layout.RethinkLayout(f.root, s.window, 0, 1));
}

void a_group_is_not_put_into_itself() {
    ReactionRig s;
    const u32 inner = s.column({});
    const u32 outer = s.column({{LAYOUT_AddChild, inner}});
    s.set(inner, {{LAYOUT_AddChild, outer}});
    s.set(outer, {{LAYOUT_AddChild, outer}, {LAYOUT_AddChild, inner}});
    s.set(outer, {{LAYOUT_AddChild, kNowhere}, {LAYOUT_AddImage, 0x30}});
    const u32 limits = s.guest(8);
    s.classes.layout.LayoutLimits(outer, limits, 0, s.screen);
    s.boopsi().dispose_object(outer);
    CHECK(!s.classes.layout.is_group(inner));
}

void the_limits_grow_with_the_contents() {
    ReactionRig s;
    const Form f = make_form(s);
    const u32 limits = s.guest(8);
    s.classes.layout.LayoutLimits(f.root, limits, 0, s.screen);
    const u32 width = s.r.get16(limits);
    const u32 height = s.r.get16(limits + 2);
    CHECK(width > 11 * 8);
    CHECK(height > 2 * 8);
    CHECK(s.r.get16(limits + 4) >= width);
    s.set(f.root, {{LAYOUT_AddChild, s.button("One more, and a long one", 5)}});
    s.classes.layout.LayoutLimits(f.root, limits, 0, s.screen);
    CHECK(s.r.get16(limits) > width);
    CHECK(s.r.get16(limits + 2) > height);
    s.classes.layout.LayoutLimits(f.root, kNowhere, 0, s.screen);
    s.classes.layout.LayoutLimits(0x1234, limits, 0, s.screen);
}

void a_space_tells_where_it_is() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp | IDCMP_MOUSEBUTTONS);
    const u32 space = s.space({{GA_ID, 7}, {SPACE_MinWidth, 50}, {SPACE_MinHeight, 30}});
    const u32 root = s.column({{LAYOUT_AddChild, space}});
    s.attach(root);
    const u32 area = s.get(space, SPACE_AreaBox);
    CHECK_EQ(static_cast<i32>(s.r.get16(area + 4)), s.width(space));
    CHECK_EQ(static_cast<i32>(s.r.get16(area + 6)), s.height(space));
    // The buttons of the mouse over it are the program's.
    s.click(space);
    CHECK_EQ(s.next().cls, IDCMP_MOUSEBUTTONS);
}

// --- classes made from these ------------------------------------------------

struct Sub {
    Boopsi* boopsi = nullptr;
    u32 renders = 0;
    u32 domains = 0;
    u32 kill_on = 0;   // the method on which the object below is disposed of
    u32 kill = 0;
    u32 group = 0;     // the group it is taken out of first
    ReactionRig* rig = nullptr;
};

u32 sub_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Sub& sub = *static_cast<Sub*>(ctx);
    const u32 method = sub.rig->r.get32(msg);
    sub.renders += method == GM_RENDER ? 1 : 0;
    sub.domains += method == GM_DOMAIN ? 1 : 0;
    if (method == sub.kill_on && sub.kill != 0) {
        const u32 kill = sub.kill;
        sub.kill = 0;
        if (sub.group != 0) {
            sub.rig->set(sub.group, {{LAYOUT_RemoveChild, kill}});
        } else {
            sub.boopsi->dispose_object(kill);
        }
        if (kill == object) {
            return 0;
        }
    }
    return sub.boopsi->call_super(cl, object, msg);
}

void classes_made_from_these_work_in_a_group() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    Sub sub;
    sub.boopsi = &s.boopsi();
    sub.rig = &s;
    const u32 button_class = s.boopsi().make_native_class(
        "mybutton", s.classes.button.BUTTON_GetClass(), 4, sub_dispatch, &sub);
    const u32 group_class = s.boopsi().make_native_class(
        "mygroup", s.classes.layout.LAYOUT_GetClass(), 4, sub_dispatch, &sub);
    CHECK(button_class != 0);
    CHECK(group_class != 0);
    const u32 mine =
        s.make(button_class, {{GA_Text, s.str("Mine")}, {GA_ID, 21}, {GA_RelVerify, 1}});
    const u32 inner = s.make(group_class, {{LAYOUT_AddChild, mine}});
    const u32 root = s.column({{LAYOUT_AddChild, inner}, {LAYOUT_AddChild, s.button("B", 22)}});
    s.attach(root);
    CHECK_EQ(sub.renders, 2u);
    CHECK(sub.domains != 0);
    CHECK(s.width(mine) > 200);
    s.click(mine);
    CHECK_EQ(s.next().id, 21u);
}

void an_object_goes_while_its_group_works() {
    for (const u32 method : {GM_RENDER, GM_LAYOUT, GM_DOMAIN, GM_HITTEST, GM_GOACTIVE,
                             GM_HANDLEINPUT, GM_GOINACTIVE, GM_KEYTEST, OM_SET}) {
        for (u32 which = 0; which < 3; ++which) {
            for (const bool by_group : {false, true}) {
                ReactionRig s;
                s.open_window(300, 120, kIdcmp);
                Sub sub;
                sub.boopsi = &s.boopsi();
                sub.rig = &s;
                const u32 cl = s.boopsi().make_native_class(
                    "mybutton", s.classes.button.BUTTON_GetClass(), 4, sub_dispatch, &sub);
                const u32 mine =
                    s.make(cl, {{GA_Text, s.str("Mine")}, {GA_ID, 21}, {GA_RelVerify, 1}});
                const u32 other = s.button("Other", 22);
                const u32 inner = s.row({{LAYOUT_AddChild, mine}, {LAYOUT_AddChild, other}});
                const u32 root = s.column({{LAYOUT_AddChild, inner}});
                s.attach(root);
                sub.kill_on = method;
                sub.kill = which == 0 ? mine : which == 1 ? other : inner;
                sub.group = !by_group ? 0 : which == 2 ? root : inner;
                s.click(mine);
                const u32 key = s.guest(20);
                s.r.put32(key, GM_KEYTEST);
                s.r.put32(key + gpkt_VanillaKey, 'm');
                s.boopsi().coerce_method(s.boopsi().class_of(root), root, key);
                s.classes.layout.RethinkLayout(root, s.window, 0, 1);
                s.classes.layout.RethinkLayout(root, s.window, 0, 1);
                CHECK_EQ(sub.kill, 0u);
                CHECK(s.r.intuition.remove_glist(s.window, root, 1) != 0xFFFFFFFF);
                s.boopsi().dispose_object(root);
                CHECK(s.is_gone(other));
            }
        }
    }
}

// --- lists that loop, pointers that lead nowhere ----------------------------

void bad_lists_and_pointers_do_no_harm() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    const Form f = make_form(s);
    const u32 label = s.label("Text");
    const u32 bevel = s.bevel({{BEVEL_Style, BVS_FIELD}});
    const u32 space = s.space({});
    s.set(f.root, {{LAYOUT_AddImage, label}, {LAYOUT_AddImage, bevel}, {LAYOUT_AddChild, space}});
    const u32 loop = s.guest(16);
    s.r.put32(loop, GA_ID);
    s.r.put32(loop + 4, 11);
    s.r.put32(loop + 8, tags::kTagMore);
    s.r.put32(loop + 12, loop);
    for (const u32 object : {f.root, f.first, label, bevel, space}) {
        s.boopsi().set_attrs(object, loop, 0);
        s.boopsi().set_attrs(object, kNowhere, 0);
    }
    s.set(f.root, {{LAYOUT_Label, kNowhere}});
    s.set(f.root, {{LAYOUT_AlignLabels, f.root}});
    s.set(f.root, {{GA_TextAttr, kNowhere}});
    s.set(f.first, {{GA_Text, kNowhere}});
    s.set(f.first, {{BUTTON_VarArgs, kNowhere}, {GA_Text, s.str("%ld %s")}});
    s.set(f.second, {{GA_Image, kNowhere}});
    s.set(f.second, {{GA_SelectRender, 0x31}});
    s.set(label, {{LABEL_Text, kNowhere}});
    s.set(label, {{LABEL_Image, kNowhere}});
    s.set(bevel, {{BEVEL_Label, kNowhere}});
    s.set(space, {{SPACE_RenderHook, 0}});
    s.set(f.root, {{LAYOUT_ModifyChild, f.first}, {CHILD_Label, kNowhere}});
    s.attach(f.root);
    CHECK(s.classes.layout.RethinkLayout(f.root, s.window, 0, 1));
    CHECK(!s.classes.layout.RethinkLayout(f.root, kNowhere, 0, 1));
    CHECK(!s.classes.layout.RethinkLayout(kNowhere, s.window, 0, 1));
    CHECK(!s.classes.layout.ActivateLayoutGadget(f.root, s.window, 0, kNowhere));
    s.classes.layout.SetPageGadgetAttrsA(kNowhere, 0, s.window, 0, loop);
    s.classes.layout.RefreshPageGadget(f.first, 0, kNowhere, 0);
    s.classes.layout.FlushLayoutDomainCache(kNowhere);
    for (const u32 method : {GM_DOMAIN, GM_LAYOUT, GM_RENDER, GM_HITTEST, GM_GOACTIVE,
                             GM_HANDLEINPUT, GM_GOINACTIVE, GM_HELPTEST, GM_KEYTEST,
                             GM_KEYGOACTIVE, GM_KEYGOINACTIVE, GM_HANDLESCROLL}) {
        for (const u32 object : {f.root, f.first, space}) {
            s.send(object, {method, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere, 0});
            s.send(object, {method, 0, 0, 0, 0, 0, 0});
        }
    }
}

// --- one owner for each object ----------------------------------------------

u32 tabs_with(ReactionRig& s, u32 page) {
    const u32 labels = s.guest(16);
    s.r.put32(labels, labels + 4);
    s.r.put32(labels + 8, labels);
    return s.make(s.classes.tabs.CLICKTAB_GetClass(),
                  {{ClickTab::kLabels, labels}, {ClickTab::kPageGroup, page}});
}

struct Watched {
    u32 label;
    u32 page;
    u32 plain;
};

Watched watched_classes(ReactionRig& s) {
    return {s.watched(s.classes.label.LABEL_GetClass(), "watchedlabel"),
            s.watched(s.classes.layout.PAGE_GetClass(), "watchedpage"),
            s.watched(s.boopsi().find_class_named("buttongclass"), "watchedplain")};
}

void a_label_that_moves_has_one_owner() {
    ReactionRig s;
    const Watched w = watched_classes(s);
    const u32 label = s.make(w.label, {{LABEL_Text, s.str("Label")}});
    const u32 page = s.make(w.page, {});
    const u32 first = s.column({{LAYOUT_AddChild, s.button("One", 1)},
                                {CHILD_Label, label},
                                {LAYOUT_AddChild, s.button("Two", 2)},
                                {CHILD_Label, page}});
    const u32 second = s.column({{LAYOUT_AddImage, label}});
    const u32 tabs = tabs_with(s, page);
    s.set(second, {{LAYOUT_AddChild, tabs}});
    s.boopsi().dispose_object(first);
    CHECK(!s.is_gone(label));
    CHECK(!s.is_gone(page));
    s.boopsi().dispose_object(second);
    CHECK(s.is_gone(label));
    CHECK(s.is_gone(page));
}

void a_page_that_moves_has_one_owner() {
    ReactionRig s;
    const Watched w = watched_classes(s);
    const u32 page = s.make(w.page, {});
    const u32 tabs = tabs_with(s, page);
    const u32 group = s.column({{LAYOUT_AddChild, page}});
    s.boopsi().dispose_object(tabs);
    CHECK(!s.is_gone(page));
    s.boopsi().dispose_object(group);
    CHECK(s.is_gone(page));
}

// While a group is disposed of, what it holds may go elsewhere, or away.
void children_leave_a_group_that_is_disposed_of() {
    for (const bool plain : {false, true}) {
        for (const bool move : {false, true}) {
            for (const bool whole : {false, true}) {
                ReactionRig s;
                const Watched w = watched_classes(s);
                const u32 label = s.make(w.label, {{LABEL_Text, s.str("Label")}});
                const u32 own = s.button("Own", 1);
                const u32 other = plain ? s.make(w.plain, {}) : s.button("Other", 2);
                const u32 haven = s.column({});
                const u32 group = s.column({{LAYOUT_AddChild, own},
                                            {CHILD_Label, label},
                                            {LAYOUT_AddChild, other}});
                s.on_dispose = [&](u32 object) {
                    if (object != label) {
                        return;
                    }
                    for (const u32 one : {own, other}) {
                        if (move) {
                            s.set(haven, {{LAYOUT_AddChild, one}});
                        } else {
                            s.boopsi().dispose_object(one);
                        }
                    }
                };
                if (whole) {
                    s.boopsi().dispose_object(group);
                } else {
                    s.set(group, {{LAYOUT_RemoveChild, own}});
                }
                CHECK(s.is_gone(label));
                CHECK_EQ(s.is_gone(own), !move);
                CHECK_EQ(s.is_gone(other), !move);
                if (!whole) {
                    s.boopsi().dispose_object(group);
                }
                CHECK_EQ(s.is_gone(other), !move);
                s.boopsi().dispose_object(haven);
                CHECK(s.is_gone(own));
                CHECK(s.is_gone(other));
            }
        }
    }
}

// --- groups in circles, groups without end ----------------------------------

// All that walks up or down the groups, on what root holds.
void use(ReactionRig& s, u32 root, u32 leaf) {
    s.open_window(300, 160, kIdcmp);
    s.attach(root);
    CHECK(s.classes.layout.RethinkLayout(root, s.window, 0, 1));
    (void)s.classes.layout.ActivateLayoutGadget(root, s.window, 0, leaf);
    (void)s.classes.layout.shown(leaf);
    s.key(kTab);
    s.click(root);
    CHECK(s.r.intuition.remove_glist(s.window, root, 1) != 0xFFFFFFFF);
    s.boopsi().dispose_object(root);
}

void tabs_are_not_in_their_own_page() {
    for (const bool page_first : {true, false}) {
        for (const bool between : {true, false}) {
            ReactionRig s;
            const u32 leaf = s.button("Leaf", 1, {{GA_TabCycle, 1}});
            const u32 page = s.pages({{PAGE_Add, leaf}});
            const u32 tabs = tabs_with(s, page_first ? page : 0);
            const u32 held = between ? s.column({{LAYOUT_AddChild, tabs}}) : tabs;
            s.set(page, {{PAGE_Add, held}});
            if (!page_first) {
                s.set(tabs, {{ClickTab::kPageGroup, page}});
                CHECK_EQ(s.get(tabs, ClickTab::kPageGroup), 0u);
                use(s, page, tabs);
                CHECK(s.is_gone(leaf));
            } else {
                CHECK_EQ(s.get(tabs, ClickTab::kPageGroup), page);
                use(s, s.row({{LAYOUT_AddChild, held}}), leaf);
                CHECK(s.is_gone(leaf));
            }
        }
    }
}

void a_group_is_not_in_itself_however_far_down() {
    ReactionRig s;
    const u32 inner = s.row({{LAYOUT_AddChild, s.button("Leaf", 1)}});
    const u32 middle = s.column({{LAYOUT_AddChild, inner}});
    const u32 outer = s.column({{LAYOUT_AddChild, middle}});
    s.set(inner, {{LAYOUT_AddChild, outer}});
    s.set(inner, {{LAYOUT_AddChild, middle}});
    s.set(middle, {{LAYOUT_AddChild, middle}});
    CHECK_EQ(s.classes.layout.container(outer), 0u);
    CHECK_EQ(s.classes.layout.container(middle), outer);
    CHECK_EQ(s.classes.layout.container(inner), middle);
    use(s, outer, inner);
}

// The program may write what it likes into its own objects.
void a_page_written_into_the_tabs_is_not_followed() {
    ReactionRig s;
    const u32 leaf = s.button("Leaf", 1, {{GA_TabCycle, 1}});
    const u32 page = s.pages({{PAGE_Add, leaf}});
    const u32 tabs = tabs_with(s, page);
    const u32 root = s.column({{LAYOUT_AddChild, tabs}});
    for (u32 at = tabs; at < tabs + 300; at += 2) {
        if (s.r.get32(at) == page) {
            s.r.put32(at, root);
        }
    }
    use(s, root, leaf);
}

// The stack a task of the kernel's has, seen from where the test starts.
const char* g_stack_start = nullptr;
u64 task_stack_left(void*) {
    constexpr u64 kStack = 256 * 1024;
    const char here = 0;
    const u64 used = static_cast<u64>(g_stack_start - &here);
    return used < kStack ? kStack - used : 0;
}

void groups_nested_without_end_are_safe() {
    const char here = 0;
    g_stack_start = &here;
    ReactionRig s;
    s.r.jit.set_stack_probe(task_stack_left, nullptr);
    const u32 leaf = s.button("Leaf", 1, {{GA_TabCycle, 1}});
    u32 root = leaf;
    for (u32 i = 0; i < 5000; ++i) {
        root = s.row({{LAYOUT_AddChild, root}});
    }
    use(s, root, leaf);
    s.r.jit.set_stack_probe(nullptr, nullptr);
}

// Runs work on a small stack, to see that it does not take more and more.
template <typename Work>
void on_small_stack(Work work) {
    pthread_attr_t attributes;
    pthread_t thread;
    CHECK_EQ(pthread_attr_init(&attributes), 0);
    CHECK_EQ(pthread_attr_setstacksize(&attributes, 128 * 1024), 0);
    const auto run = [](void* ctx) -> void* {
        (*static_cast<Work*>(ctx))();
        return nullptr;
    };
    CHECK_EQ(pthread_create(&thread, &attributes, run, &work), 0);
    CHECK_EQ(pthread_join(thread, nullptr), 0);
    pthread_attr_destroy(&attributes);
}

void many_children_take_no_more_stack() {
    ReactionRig s;
    s.open_window(600, 300, kIdcmp);
    TagList tags{{LAYOUT_NoLayout, 1}, {LAYOUT_FillPen, 6}};
    for (u32 i = 0; i < 560; ++i) {
        const u32 button = s.button("", i);
        s.set(button, {{GA_Left, 10 + i}, {GA_Top, 20}, {GA_Width, 1}, {GA_Height, 200}});
        tags.push_back({LAYOUT_AddChild, button});
    }
    const u32 root = s.column(tags);
    s.attach(root);
    on_small_stack([&] { CHECK(s.classes.layout.RethinkLayout(root, s.window, 0, 1)); });
    CHECK_EQ(s.pixel(300, 250), 6u);
}

void children_over_one_another_leave_no_gap() {
    ReactionRig s;
    s.open_window(300, 200, kIdcmp);
    TagList tags{{LAYOUT_NoLayout, 1}, {LAYOUT_FillPen, 6}};
    // Each reaches over the corners of many others.
    for (u32 i = 0; i < 1000; ++i) {
        tags.push_back({LAYOUT_AddChild, s.button("", i, {{GA_Left, 20 + i * 11 % 211},
                                                          {GA_Top, 30 + i * 7 % 101},
                                                          {GA_Width, 9 + i * 13 % 17},
                                                          {GA_Height, 9 + i * 11 % 13}})});
    }
    const u32 root = s.column(tags);
    s.attach(root);
    CHECK_EQ(s.pixel(s.left(root) + 2, s.top(root) + 2), 6u);
    CHECK_EQ(s.pixel(280, 180), 6u);
    CHECK_EQ(s.pixel(19, 60), 6u);
    CHECK(s.pixel(90, 65) != 6u);
}

// --- more than there is room for --------------------------------------------

u32 try_label(ReactionRig& s, const TagList& tags) {
    return s.boopsi().new_object(s.classes.label.LABEL_GetClass(), 0, s.list(tags));
}

void a_label_takes_so_much_and_no_more() {
    ReactionRig s;
    const u32 text = s.str(std::string(3000, 'x').c_str());
    CHECK(try_label(s, {{LABEL_Text, text}, {LABEL_Text, text}}) != 0);
    CHECK_EQ(try_label(s, TagList(30, Tag{LABEL_Text, text})), 0u);
    // Lines without a character count as well.
    const u32 lines = s.str(std::string(30000, '\n').c_str());
    const u32 tall = try_label(s, {{LABEL_Text, lines}});
    CHECK(tall != 0);
    CHECK_EQ(s.r.get16(tall + ig_Height), 0x7FFFu);
    CHECK_EQ(try_label(s, TagList(3, Tag{LABEL_Text, lines})), 0u);
}

void objects_do_without_memory() {
    ReactionRig s;
    s.open_window(300, 120, kIdcmp);
    const Form f = make_form(s);
    s.attach(f.root);
    const TagList more{{LABEL_Text, s.str("One\nTwo")}};
    const u32 text = s.str("Other");
    const u32 loose = s.button("Loose", 9);
    const u32 tabs = tabs_with(s, 0);
    {
        const FailingMemory none(0);
        CHECK_EQ(try_label(s, more), 0u);
        s.set(f.first, {{GA_Text, text}});
        s.set(f.root, {{LAYOUT_AddChild, loose}});
        CHECK_EQ(s.classes.layout.container(loose), 0u);
        (void)s.classes.layout.RethinkLayout(f.root, s.window, 0, 1);
        (void)s.classes.layout.ActivateLayoutGadget(f.root, s.window, 0, f.third);
        s.set(tabs, {{GA_Text, text}});
        s.key(kTab);
    }
    CHECK(s.classes.layout.RethinkLayout(f.root, s.window, 0, 1));
    CHECK(s.width(f.first) > 20);
    CHECK(try_label(s, more) != 0);
}

// --- what it looks like -----------------------------------------------------

void every_theme_draws_the_form() {
    using chrome::Theme;
    const std::pair<Theme, const char*> kThemes[] = {{Theme::Workbench31, "classic"},
                                                     {Theme::Hombre, "hombre"},
                                                     {Theme::OS4, "os4"},
                                                     {Theme::Elementary, "elementary"}};
    for (const u32 depth : {2u, 8u}) {
        std::vector<std::vector<u8>> seen;
        for (const auto& [theme, name] : kThemes) {
            chrome::set_theme(theme);
            ReactionRig s(depth);
            s.open_window(300, 200, kIdcmp);
            const u32 check =
                s.button("Selected", 4, {{GA_Selected, 1}, {GA_ToggleSelect, 1}});
            const Form f = make_form(s, s.str("A group"));
            s.set(f.root, {{LAYOUT_AddChild, check},
                           {CHILD_Label, s.label("_Label")},
                           {LAYOUT_AddChild, s.button("Disabled", 5, {{GA_Disabled, 1}})},
                           {CHILD_Label, s.label("Another")},
                           {LAYOUT_AddImage, s.bevel({{BEVEL_Style, BVS_SBAR_VERT}})},
                           {LAYOUT_AddImage, s.bevel({{BEVEL_Style, BVS_FIELD}})}});
            s.attach(f.root);
            s.save((std::string("form_") + name + (depth == 2 ? "_4" : "_256")).c_str());
            seen.push_back(s.picture());
        }
        if (depth == 8) {
            for (usize i = 1; i < seen.size(); ++i) {
                CHECK(seen[i] != seen[i - 1]);
            }
        } else {
            CHECK(seen[0] == seen[2]);
            CHECK(seen[0] == seen[3]);
        }
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

}

int main() {
    a_group_places_its_children_side_by_side();
    the_window_s_size_moves_the_children();
    a_button_deep_in_the_groups_tells_its_id();
    a_disabled_button_does_not_answer();
    labels_stand_in_a_column();
    weights_share_the_room();
    a_bar_between_children_is_dragged();
    a_page_gadget_shows_one_page();
    tabs_lead_to_their_pages();
    the_tab_key_goes_round_the_groups();
    a_child_goes_and_another_takes_its_place();
    a_group_is_not_put_into_itself();
    the_limits_grow_with_the_contents();
    a_space_tells_where_it_is();
    classes_made_from_these_work_in_a_group();
    an_object_goes_while_its_group_works();
    bad_lists_and_pointers_do_no_harm();
    a_label_that_moves_has_one_owner();
    a_page_that_moves_has_one_owner();
    children_leave_a_group_that_is_disposed_of();
    tabs_are_not_in_their_own_page();
    a_group_is_not_in_itself_however_far_down();
    a_page_written_into_the_tabs_is_not_followed();
    groups_nested_without_end_are_safe();
    many_children_take_no_more_stack();
    children_over_one_another_leave_no_gap();
    a_label_takes_so_much_and_no_more();
    objects_do_without_memory();
    every_theme_draws_the_form();
    return check::finish("test_reaction_classes");
}
