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

// checkbox.gadget, radiobutton.gadget, chooser.gadget and fuelgauge.gadget:
// choosing with the pointer and the keys, the lists a chooser pops up, the
// nodes rows are made of, what the program hears, and what stays safe when
// objects and windows go away, lists loop or memory runs out.

#include "form_rig.hpp"

using namespace reaction_test;

namespace {

const TagList kTells{{GA_RelVerify, 1}, {GA_TabCycle, 1}, {ICA_TARGET, ICTARGET_IDCMP}};

TagList with(TagList tags) {
    tags.insert(tags.begin(), kTells.begin(), kTells.end());
    return tags;
}

u32 checkbox(FormRig& s, TagList tags) {
    return s.make(s.classes.checkbox.CHECKBOX_GetClass(), with(std::move(tags)));
}
u32 radio(FormRig& s, TagList tags) {
    return s.make(s.classes.radio.RADIOBUTTON_GetClass(), with(std::move(tags)));
}
u32 chooser(FormRig& s, TagList tags) {
    return s.make(s.classes.chooser.CHOOSER_GetClass(), with(std::move(tags)));
}
u32 gauge(FormRig& s, const TagList& tags) {
    return s.make(s.classes.fuelgauge.FUELGAUGE_GetClass(), tags);
}

// An array of strings; "-" makes a separator.
u32 array(FormRig& s, const std::vector<const char*>& texts) {
    const u32 at = s.guest(static_cast<u32>(texts.size() + 1) * 4);
    for (u32 i = 0; i < texts.size(); ++i) {
        s.r.put32(at + i * 4, std::strcmp(texts[i], "-") == 0 ? 0xFFFFFFFF : s.str(texts[i]));
    }
    return at;
}
u32 list_of(FormRig& s, const std::vector<u32>& nodes) {
    const u32 list = s.guest(16);
    s.r.put32(list, list + 4);
    s.r.put32(list + 8, list);
    for (const u32 node : nodes) {
        const u32 last = s.r.get32(list + 8);
        s.r.put32(node, list + 4);
        s.r.put32(node + 4, last);
        s.r.put32(last, node);
        s.r.put32(list + 8, node);
    }
    return list;
}

void activate(FormRig& s, u32 root, u32 object) {
    CHECK(s.classes.layout.ActivateLayoutGadget(root, s.window, 0, object));
}

// --- checkbox -----------------------------------------------------------------

void a_box_is_ticked() {
    FormRig s;
    const u32 c = checkbox(s, {{GA_ID, 5}, {GA_Text, s.str("_Tick me")}});
    const u32 d = checkbox(s, {{GA_ID, 6}, {GA_Text, s.str("Not me")}, {GA_Disabled, 1}});
    const u32 e = checkbox(s, {{GA_ID, 7}, {GA_ReadOnly, 1}, {GA_Selected, 1}});
    const u32 root = s.show({c, d, e});
    CHECK_EQ(s.get(c, GA_Selected), 0u);
    const std::vector<u8> before = s.picture();
    // The text belongs to it too.
    s.press_in(c, s.width(c) - 3, s.height(c) / 2);
    CHECK(s.picture() != before);
    s.pointer(s.left(c) - 20, s.top(c), true, false, false);
    CHECK(s.picture() == before);
    s.release(s.left(c) - 20, s.top(c));
    CHECK_EQ(s.all().size(), 0u);
    CHECK_EQ(s.get(c, GA_Selected), 0u);
    s.click(c);
    auto told = s.all();
    ReactionRig::Message m;
    CHECK_EQ(s.count(told, IDCMP_GADGETUP, &m), 1u);
    CHECK_EQ(m.id, 5u);
    CHECK_EQ(m.code, 1u);
    CHECK_EQ(s.count(told, IDCMP_IDCMPUPDATE, &m), 1u);
    CHECK_EQ(m.tag(GA_ID), 5u);
    CHECK_EQ(m.tag(GA_Selected), 1u);
    CHECK_EQ(s.get(c, GA_Selected), 1u);
    CHECK_EQ(s.get(c, CHECKBOX_Invert), 0u);
    s.click(d);
    s.click(e);
    CHECK_EQ(s.all().size(), 0u);
    CHECK_EQ(s.get(e, GA_Selected), 1u);
    activate(s, root, c);
    s.tap(kKeySpace);
    CHECK_EQ(s.get(c, GA_Selected), 0u);
    CHECK_EQ(s.count(s.all(), IDCMP_GADGETUP, &m), 1u);
    CHECK_EQ(m.code, 0u);
    CHECK(s.picture() == before);
    // Its mark the other way round.
    s.set(c, {{CHECKBOX_Invert, 1}});
    s.r.intuition.refresh_glist(root, s.window, 1);
    CHECK(s.picture() != before);
    CHECK_EQ(s.get(c, GA_Selected), 0u);
}

// --- radiobutton ----------------------------------------------------------------

void one_row_is_chosen() {
    FormRig s;
    const u32 r = radio(s, {{GA_ID, 5}, {GA_Text, array(s, {"First", "Second", "Third"})}});
    const u32 b = s.button("Other", 9);
    const u32 root = s.show({r, b});
    CHECK_EQ(s.get(r, RADIOBUTTON_Selected), 0u);
    const i32 row = s.height(r) / 3;
    const std::vector<u8> before = s.picture();
    // Down to the third with the button held, then back to the second.
    s.press_in(r, 4, row / 2);
    CHECK(s.picture() == before);
    s.pointer(s.left(r) + 4, s.top(r) + 2 * row + row / 2, true, false, false);
    const std::vector<u8> third = s.picture();
    CHECK(third != before);
    s.pointer(s.left(r) + 4, s.top(r) + row + row / 2, true, false, false);
    CHECK(s.picture() != third);
    CHECK_EQ(s.get(r, RADIOBUTTON_Selected), 0u);
    s.release(s.left(r) + 4, s.top(r) + row + row / 2);
    auto told = s.all();
    ReactionRig::Message m;
    CHECK_EQ(s.count(told, IDCMP_GADGETUP, &m), 1u);
    CHECK_EQ(m.code, 1u);
    CHECK_EQ(s.count(told, IDCMP_IDCMPUPDATE, &m), 1u);
    CHECK_EQ(m.tag(RADIOBUTTON_Selected), 1u);
    CHECK_EQ(s.get(r, RADIOBUTTON_Selected), 1u);
    // Let go beside it: as it was.
    s.press_in(r, 4, row / 2);
    s.release(s.left(r) - 30, s.top(r));
    CHECK_EQ(s.get(r, RADIOBUTTON_Selected), 1u);
    CHECK_EQ(s.all().size(), 0u);
    activate(s, root, r);
    s.tap(kKeyDown);
    s.tap(kKeyDown);
    CHECK_EQ(s.get(r, RADIOBUTTON_Selected), 1u);
    s.tap(kKeyReturn);
    CHECK_EQ(s.get(r, RADIOBUTTON_Selected), 0u);
    CHECK_EQ(s.count(s.all(), IDCMP_GADGETUP), 1u);
    CHECK(s.picture() == before);
    activate(s, root, r);
    s.tap(kKeyDown);
    s.tap(kKeyEscape);
    CHECK_EQ(s.get(r, RADIOBUTTON_Selected), 0u);
    CHECK(s.picture() == before);
}

void radio_nodes_are_rows() {
    FormRig s;
    auto& lib = s.classes.radio;
    std::vector<u32> nodes;
    for (const char* text : {"One", "Two", "Three"}) {
        nodes.push_back(lib.AllocRadioButtonNodeA(0xFFFD, s.list({{RBNA_Label, s.str(text)},
                                                             {RBNA_UserData, 77}})));
        CHECK(nodes.back() != 0);
    }
    CHECK_EQ(s.r.get8(nodes[0] + LN_PRI), 0xFDu);
    lib.SetRadioButtonNodeAttrsA(nodes[1], s.list({{RBNA_Disabled, 1}}));
    const u32 out = s.guest(12);
    lib.GetRadioButtonNodeAttrsA(nodes[1], s.list({{RBNA_UserData, out}, {RBNA_Disabled, out + 4},
                                                  {RBNA_Label, out + 8}}));
    CHECK_EQ(s.r.get32(out), 77u);
    CHECK_EQ(s.r.get32(out + 4), 1u);
    CHECK(s.text_at(s.r.get32(out + 8)) == "Two");
    const u32 list = list_of(s, nodes);
    const u32 r = radio(s, {{GA_ID, 5}, {RADIOBUTTON_Labels, list}, {RADIOBUTTON_Spacing, 4}});
    CHECK_EQ(s.get(r, RADIOBUTTON_Labels), list);
    const u32 root = s.show({r});
    const i32 row = (s.height(r) + 4) / 3;
    s.click_in(r, 4, row + row / 2);
    CHECK_EQ(s.get(r, RADIOBUTTON_Selected), 0u);
    activate(s, root, r);
    s.tap(kKeyDown);
    s.tap(kKeyReturn);
    CHECK_EQ(s.get(r, RADIOBUTTON_Selected), 2u);
    // Detached, its nodes may go.
    const std::vector<u8> rows = s.picture();
    s.set(r, {{RADIOBUTTON_Labels, 0xFFFFFFFF}});
    for (const u32 node : nodes) {
        lib.FreeRadioButtonNode(node);
    }
    s.r.intuition.refresh_glist(root, s.window, 1);
    CHECK(s.picture() != rows);
    s.click(r);
    CHECK_EQ(s.get(r, RADIOBUTTON_Selected), 2u);
    lib.FreeRadioButtonNode(0);
    lib.FreeRadioButtonNode(kNowhere);
}

// --- chooser --------------------------------------------------------------------

struct List {
    FormRig& s;
    u32 object;
    u32 window() { return s.classes.chooser.list_window(object); }
    i32 field(u32 at) { return static_cast<__INT16_TYPE__>(s.r.get16(window() + at)); }
    // A row's middle in the coordinates of the form's window.
    void place(u32 row, u32 rows, i32& x, i32& y) {
        const i32 left = field(wd_LeftEdge) -
                         static_cast<__INT16_TYPE__>(s.r.get16(s.window + wd_LeftEdge));
        const i32 top = field(wd_TopEdge) -
                        static_cast<__INT16_TYPE__>(s.r.get16(s.window + wd_TopEdge));
        const i32 high = (field(wd_Height) - 4) / static_cast<i32>(rows);
        x = left + field(wd_Width) / 2;
        y = top + 2 + static_cast<i32>(row) * high + high / 2;
    }
};

void a_row_is_chosen_from_the_list() {
    FormRig s;
    const u32 c = chooser(s, {{GA_ID, 5}, {CHOOSER_PopUp, 1}, {CHOOSER_Selected, 1},
                              {CHOOSER_LabelArray, array(s, {"Red", "Green", "Blue", "White"})}});
    s.show({c});
    List list{s, c};
    CHECK_EQ(list.window(), 0u);
    const std::vector<u8> before = s.picture();
    i32 x = 0;
    i32 y = 0;
    s.middle(c, x, y);
    // Held, moved to a row and let go.
    s.press(x, y);
    CHECK(list.window() != 0);
    CHECK_EQ(list.field(wd_Width), s.width(c));
    s.time += 1000000;
    i32 to_x = 0;
    i32 to_y = 0;
    list.place(2, 4, to_x, to_y);
    s.pointer(to_x, to_y, true, false, false);
    CHECK_EQ(s.get(c, CHOOSER_Selected), 1u);
    s.release(to_x, to_y);
    CHECK_EQ(list.window(), 0u);
    CHECK_EQ(s.get(c, CHOOSER_Selected), 2u);
    auto told = s.all();
    ReactionRig::Message m;
    CHECK_EQ(s.count(told, IDCMP_GADGETUP, &m), 1u);
    CHECK_EQ(m.id, 5u);
    CHECK_EQ(m.code, 2u);
    CHECK_EQ(s.count(told, IDCMP_IDCMPUPDATE, &m), 1u);
    CHECK_EQ(m.tag(CHOOSER_Selected), 2u);
    CHECK(s.picture() != before);
    // A click leaves the list open, and a second one takes a row.
    s.click(c);
    CHECK(list.window() != 0);
    s.time += 3000000;
    list.place(1, 4, to_x, to_y);
    s.pointer(to_x, to_y, false, false, false);
    CHECK(list.window() != 0);
    s.press(to_x, to_y);
    s.release(to_x, to_y);
    CHECK_EQ(list.window(), 0u);
    CHECK_EQ(s.get(c, CHOOSER_Selected), 1u);
    CHECK(s.picture() == before);
    (void)s.all();
    // The same row again is no news, and a press elsewhere none either.
    s.click(c);
    list.place(1, 4, to_x, to_y);
    s.press(to_x, to_y);
    s.release(to_x, to_y);
    CHECK_EQ(list.window(), 0u);
    s.click(c);
    s.press(5, 100);
    s.release(5, 100);
    CHECK_EQ(list.window(), 0u);
    CHECK_EQ(s.all().size(), 0u);
}

void what_cannot_be_chosen_is_passed_over() {
    FormRig s;
    auto& lib = s.classes.chooser;
    const u32 copied = s.str("Copied");
    const std::vector<u32> nodes{
        lib.AllocChooserNodeA(s.list({{CNA_Text, copied}, {CNA_CopyText, 1}, {CNA_UserData, 9}})),
        lib.AllocChooserNodeA(s.list({{CNA_Separator, 1}})),
        lib.AllocChooserNodeA(s.list({{CNA_Text, s.str("Ghost")}, {CNA_Disabled, 1}})),
        lib.AllocChooserNodeA(s.list({{CNA_Text, s.str("Heading")}, {CNA_ReadOnly, 1}})),
        lib.AllocChooserNodeA(s.list({{CNA_Text, s.str("Last")}}))};
    s.r.str(copied, "Gone");
    const u32 out = s.guest(8);
    lib.GetChooserNodeAttrsA(nodes[0], s.list({{CNA_Text, out}, {CNA_UserData, out + 4}}));
    CHECK(s.text_at(s.r.get32(out)) == "Copied");
    CHECK_EQ(s.r.get32(out + 4), 9u);
    const u32 c = chooser(s, {{GA_ID, 5}, {CHOOSER_PopUp, 1}, {CHOOSER_Labels, list_of(s, nodes)}});
    const u32 root = s.show({c});
    List list{s, c};
    for (const u32 row : {1u, 2u, 3u}) {
        i32 x = 0;
        i32 y = 0;
        s.time += 5000000;
        s.click(c);
        list.place(row, 5, x, y);
        s.press(x, y);
        s.release(x, y);
        CHECK(list.window() != 0);
        s.tap(kKeyEscape);
        CHECK_EQ(list.window(), 0u);
    }
    CHECK_EQ(s.get(c, CHOOSER_Selected), 0u);
    CHECK_EQ(s.get(c, CHOOSER_SelectedNode), nodes[0]);
    activate(s, root, c);
    CHECK_EQ(list.window(), 0u);
    s.tap(kKeySpace);
    CHECK(list.window() != 0);
    s.tap(kKeyDown);
    s.tap(kKeyReturn);
    CHECK_EQ(s.get(c, CHOOSER_Selected), 4u);
    CHECK_EQ(s.get(c, CHOOSER_SelectedNode), nodes[4]);
    // A letter finds its row.
    activate(s, root, c);
    s.tap(kKeySpace);
    s.type("c");
    s.tap(kKeySpace);
    CHECK_EQ(s.get(c, CHOOSER_Selected), 0u);
    s.set(c, {{CHOOSER_Labels, 0xFFFFFFFF}});
    for (const u32 node : nodes) {
        lib.FreeChooserNode(node);
    }
    s.click(c);
    CHECK_EQ(list.window(), 0u);
}

void a_title_s_list_acts_each_time() {
    FormRig s;
    const u32 c = chooser(s, {{GA_ID, 5}, {CHOOSER_DropDown, 1}, {CHOOSER_Title, s.str("Actions")},
                              {CHOOSER_Offset, 10}, {CHOOSER_AutoFit, 1},
                              {CHOOSER_LabelArray, array(s, {"Load", "Save"})}});
    const u32 root = s.show({c});
    List list{s, c};
    for (u32 time = 0; time < 2; ++time) {
        activate(s, root, c);
        s.tap(kKeyDown);
        CHECK(list.window() != 0);
        CHECK_EQ(list.field(wd_TopEdge),
                 s.top(c) + s.height(c) +
                     static_cast<__INT16_TYPE__>(s.r.get16(s.window + wd_TopEdge)));
        s.tap(kKeyReturn);
        const auto told = s.all();
        ReactionRig::Message m;
        CHECK_EQ(s.count(told, IDCMP_GADGETUP, &m), 1u);
        CHECK_EQ(m.code, 0u);
        CHECK_EQ(s.count(told, IDCMP_IDCMPUPDATE, &m), 1u);
        CHECK_EQ(m.tag(CHOOSER_Selected), 10u);
    }
}

void a_long_list_keeps_to_the_screen() {
    FormRig s;
    std::vector<const char*> many(200, "Row that is rather longer than its button");
    many.push_back("The last");
    const u32 c = chooser(s, {{CHOOSER_DropDown, 1}, {CHOOSER_Title, s.str("Many")},
                              {CHOOSER_AutoFit, 1}, {CHOOSER_MaxLabels, 1000},
                              {CHOOSER_LabelArray, array(s, many)}});
    const u32 root = s.row({{LAYOUT_AddChild, c}, {CHILD_WeightedWidth, 0}});
    s.open_window(120, 60, kIdcmp);
    s.attach(root);
    s.r.intuition.move_window_to(s.window, 480, 300);
    s.r.intuition.intui_ticks();
    List list{s, c};
    i32 x = 0;
    i32 y = 0;
    s.middle(c, x, y);
    s.press(x, y);
    CHECK(list.window() != 0);
    CHECK(list.field(wd_LeftEdge) >= 0);
    CHECK(list.field(wd_LeftEdge) + list.field(wd_Width) <= 640);
    CHECK(list.field(wd_TopEdge) + list.field(wd_Height) <= 400);
    CHECK(list.field(wd_Width) > 41 * 8);
    // It scrolls for as long as the pointer is held below it.
    s.time += 1000000;
    i32 to_x = 0;
    i32 to_y = 0;
    list.place(0, 1, to_x, to_y);
    s.pointer(to_x, 600, true, false, false);
    s.ticks(300);
    s.release(to_x, 600);
    CHECK_EQ(list.window(), 0u);
    activate(s, root, c);
    s.tap(kKeySpace);
    s.tap(kKeyEnd);
    s.tap(kKeyReturn);
    CHECK_EQ(s.get(c, CHOOSER_Selected), 200u);
}

void a_hidden_chooser_is_shown_by_the_program() {
    FormRig s;
    const u32 c = chooser(s, {{GA_ID, 5}, {CHOOSER_Hidden, 1}, {CHOOSER_DropDown, 1},
                              {CHOOSER_LabelArray, array(s, {"Cut", "Copy", "Paste"})}});
    const u32 b = s.button("Button", 6);
    const u32 root = s.show({b, c});
    List list{s, c};
    s.click(c);
    CHECK_EQ(list.window(), 0u);
    (void)s.all();
    CHECK(s.classes.chooser.ShowChooser(c, s.window, 100, 50));
    CHECK(list.window() != 0);
    CHECK_EQ(list.field(wd_LeftEdge), 120);
    CHECK_EQ(list.field(wd_TopEdge), 70);
    i32 x = 0;
    i32 y = 0;
    list.place(1, 3, x, y);
    s.press(x, y);
    s.release(x, y);
    CHECK_EQ(list.window(), 0u);
    ReactionRig::Message m;
    CHECK_EQ(s.count(s.all(), IDCMP_GADGETUP, &m), 1u);
    CHECK_EQ(m.code, 1u);
    CHECK(s.classes.chooser.ShowChooser(c, s.window, 100, 50));
    s.classes.chooser.HideChooser(c, s.window);
    CHECK_EQ(list.window(), 0u);
    s.pointer(3, 3, false, false, false);
    s.click(b);
    CHECK_EQ(s.next().id, 6u);
    CHECK(!s.classes.chooser.ShowChooser(c, kNowhere, 1, 1));
    CHECK(!s.classes.chooser.ShowChooser(b, s.window, 1, 1));
    s.classes.chooser.HideChooser(kNowhere, 0);
    (void)root;
}

void the_list_goes_with_its_owner() {
    for (u32 way = 0; way < 4; ++way) {
        FormRig s;
        const u32 c = chooser(s, {{CHOOSER_PopUp, 1}, {CHOOSER_LabelArray, array(s, {"A", "B"})}});
        const u32 root = s.show({c});
        s.click(c);
        const u32 list = s.classes.chooser.list_window(c);
        CHECK(list != 0);
        switch (way) {
        case 0:
            s.r.intuition.close_window(s.window);
            break;
        case 1:
            CHECK(s.r.intuition.remove_glist(s.window, root, 1) != 0xFFFFFFFF);
            break;
        case 2:
            s.boopsi().dispose_object(c);
            break;
        default:
            // The list itself is closed by someone else.
            s.r.intuition.close_window(list);
            s.tap(kKeyDown);
            s.tap(kKeyReturn);
            break;
        }
        CHECK(!s.r.intuition.window_open(list));
    }
}

void a_disabled_chooser_stays_shut() {
    FormRig s;
    const u32 rows = array(s, {"A", "B"});
    const u32 c = chooser(s, {{CHOOSER_PopUp, 1}, {CHOOSER_LabelArray, rows}, {GA_Disabled, 1}});
    const u32 d = chooser(s, {{CHOOSER_PopUp, 1}, {CHOOSER_LabelArray, rows}, {GA_ReadOnly, 1}});
    const u32 e = chooser(s, {{CHOOSER_PopUp, 1}});
    const u32 root = s.show({c, d, e});
    for (const u32 object : {c, d, e}) {
        s.click(object);
        (void)s.classes.layout.ActivateLayoutGadget(root, s.window, 0, object);
        s.tap(kKeySpace);
        CHECK_EQ(s.classes.chooser.list_window(object), 0u);
        s.tap(kKeyEscape);
    }
    CHECK_EQ(s.all().size(), 0u);
}

// --- fuelgauge -------------------------------------------------------------------

void a_gauge_shows_its_level() {
    FormRig s;
    const u32 args = s.guest(8);
    s.r.put32(args, 12);
    s.r.put32(args + 4, 400);
    const u32 g = gauge(s, {{FUELGAUGE_Max, 400}, {FUELGAUGE_Level, 12}, {FUELGAUGE_Percent, 0},
                            {GA_Text, s.str("%ld of %ld")}, {FUELGAUGE_VarArgs, args}});
    s.show({g});
    CHECK_EQ(s.get(g, FUELGAUGE_Level), 12u);
    CHECK_EQ(s.get(g, FUELGAUGE_Max), 400u);
    CHECK_EQ(s.get(g, FUELGAUGE_Ticks), 4u);
    CHECK_EQ(s.get(g, FUELGAUGE_TickSize), 5u);
    const std::vector<u8> before = s.picture();
    const u32 info = s.r.intuition.make_gadget_info(s.window);
    s.set(g, {{FUELGAUGE_Level, 200}}, info);
    const std::vector<u8> half = s.picture();
    CHECK(half != before);
    s.set(g, {{FUELGAUGE_Level, 200}, {FUELGAUGE_Percent, 1}}, info);
    CHECK(s.picture() != half);
    s.set(g, {{FUELGAUGE_Level, 0u - 5}}, info);
    s.set(g, {{FUELGAUGE_Level, 0x7FFFFFFF}, {FUELGAUGE_Min, 0x80000000},
              {FUELGAUGE_Ticks, 0x7FFF}, {FUELGAUGE_TickSize, 0x7FFF}}, info);
    s.r.intuition.free_gadget_info(info);
    s.click(g);
    CHECK_EQ(s.all().size(), 0u);
}

// --- in the windows of window.class ---------------------------------------------------

void a_window_object_tells_of_them() {
    FormRig s;
    const u32 rows = array(s, {"One", "Two", "Three"});
    const u32 text = s.make(s.classes.string.STRING_GetClass(), with({{GA_ID, 1}}));
    const u32 tick = checkbox(s, {{GA_ID, 2}, {GA_Text, s.str("_Tick")}});
    const u32 mark = radio(s, {{GA_ID, 3}, {GA_ActivateKey, s.str("r")},
                               {RADIOBUTTON_LabelArray, rows}});
    const u32 pick = chooser(s, {{GA_ID, 4}, {CHOOSER_PopUp, 1}, {CHOOSER_LabelArray, rows}});
    const u32 act = chooser(s, {{GA_ID, 5}, {CHOOSER_DropDown, 1}, {CHOOSER_LabelArray, rows},
                                {CHOOSER_Title, s.str("_Act")}});
    const u32 root = s.column({{LAYOUT_SpaceOuter, 1},
                               {LAYOUT_AddChild, text}, {CHILD_Label, s.label("_Name")},
                               {LAYOUT_AddChild, tick}, {LAYOUT_AddChild, mark},
                               {LAYOUT_AddChild, pick}, {CHILD_Label, s.label("_Mode")},
                               {LAYOUT_AddChild, act}});
    const u32 object = s.make(s.classes.window.WINDOW_GetClass(),
                              {{WA_Flags, WFLG_ACTIVATE}, {WA_IDCMP, IDCMP_GADGETUP},
                               {WINDOW_Layout, root}});
    s.window = s.send(object, {WM_OPEN});
    CHECK(s.window != 0);
    const u32 code = s.guest(4);
    const auto hears = [&](u32 id, u32 wanted) {
        const u32 event = s.send(object, {WM_HANDLEINPUT, code});
        CHECK_EQ(event, WMHI_GADGETUP | id);
        CHECK_EQ(s.r.get16(code), wanted);
        CHECK_EQ(s.send(object, {WM_HANDLEINPUT, code}), WMHI_LASTMSG);
    };
    const auto quiet = [&] { CHECK_EQ(s.send(object, {WM_HANDLEINPUT, code}), WMHI_LASTMSG); };
    s.click(tick);
    hears(2, 1);
    s.type("t");
    hears(2, 0);
    s.type("r");
    hears(3, 1);
    s.type("R");
    hears(3, 0);
    s.type("m");
    hears(4, 1);
    CHECK_EQ(s.get(pick, CHOOSER_Selected), 1u);
    // The other opens its list for its key.
    s.type("a");
    quiet();
    CHECK(s.classes.chooser.list_window(act) != 0);
    s.tap(kKeyDown);
    s.tap(kKeyReturn);
    hears(5, 1);
    s.type("n");
    quiet();
    s.type("text");
    quiet();
    s.tap(kKeyReturn);
    hears(1, 0);
    CHECK(s.text(text) == "text");
    // From one to the next with Tab, all the way round.
    CHECK(s.classes.layout.ActivateLayoutGadget(root, s.window, 0, text));
    for (u32 i = 0; i < 5; ++i) {
        s.tap(kKeyTab);
    }
    s.type("s");
    s.tap(kKeyReturn);
    CHECK_EQ(s.text(text).size(), 5u);
    // The window closes with a list open.
    s.click(pick);
    const u32 list = s.classes.chooser.list_window(pick);
    CHECK(list != 0);
    s.send(object, {WM_CLOSE});
    CHECK(!s.r.intuition.window_open(list));
    s.boopsi().dispose_object(object);
}

// --- all of them --------------------------------------------------------------------

std::vector<u32> classes_of(FormRig& s) {
    return {s.classes.checkbox.CHECKBOX_GetClass(), s.classes.radio.RADIOBUTTON_GetClass(),
            s.classes.chooser.CHOOSER_GetClass(), s.classes.fuelgauge.FUELGAUGE_GetClass()};
}

TagList any_tags(FormRig& s) {
    const u32 rows = array(s, {"One", "Two", "Three"});
    return with({{GA_ID, 3}, {RADIOBUTTON_LabelArray, rows}, {CHOOSER_LabelArray, rows},
                 {CHOOSER_PopUp, 1}, {FUELGAUGE_Level, 40}});
}

void an_object_goes_while_it_is_used() {
    for (u32 which = 0; which < 4; ++which) {
        FormRig s(1);
        Killer mine(s, classes_of(s)[which], "mine");
        for (const u32 method : {GM_RENDER, GM_LAYOUT, GM_DOMAIN, GM_HITTEST, GM_GOACTIVE,
                                 GM_HANDLEINPUT, GM_GOINACTIVE, OM_SET, OM_NOTIFY}) {
            for (const bool other : {false, true}) {
                const u32 f = s.make(mine.cl, any_tags(s));
                const u32 g = s.make(mine.cl, any_tags(s));
                const u32 root = s.show({f, g}, 200, 80);
                mine.method = method;
                mine.kill = other ? g : f;
                s.click(f);
                s.tap(kKeyDown);
                s.tap(kKeyReturn);
                s.press_in(f, 5, s.height(f) - 2);
                s.pointer(s.left(f) + 5, s.top(f) + s.height(f) + 9, true, false, false);
                s.release(s.left(f) + 5, s.top(f) + s.height(f) + 9);
                (void)s.classes.layout.ActivateLayoutGadget(root, s.window, 0, f);
                s.tap(kKeySpace);
                s.tap(kKeyTab);
                s.r.intuition.refresh_glist(root, s.window, 1);
                s.set(root, {{GA_Disabled, 1}});
                s.classes.layout.RethinkLayout(root, s.window, 0, 1);
                CHECK(s.r.intuition.remove_glist(s.window, root, 1) != 0xFFFFFFFF);
                s.boopsi().dispose_object(root);
                CHECK_EQ(s.classes.chooser.list_window(f), 0u);
                s.r.intuition.close_window(s.window);
            }
        }
    }
}

void bad_lists_and_pointers_do_no_harm() {
    FormRig s(1);
    const u32 text = s.str("A");
    // A list that loops, and one whose nodes are not the class's own.
    const u32 a = s.guest(14);
    const u32 b = s.guest(14);
    s.r.put32(a, b);
    s.r.put32(b, a);
    s.r.put32(a + LN_NAME, text);
    s.r.put32(b + LN_NAME, kNowhere);
    const u32 loop = s.guest(16);
    s.r.put32(loop, a);
    const u32 lost = s.guest(8);
    s.r.put32(lost, text);
    s.r.put32(lost + 4, kNowhere);
    for (const u32 cl : classes_of(s)) {
        const u32 f = s.make(cl, any_tags(s));
        const u32 root = s.show({f});
        for (const u32 tag : {GA_Text, GA_TextAttr, RADIOBUTTON_Labels, RADIOBUTTON_LabelArray,
                              CHOOSER_Labels, CHOOSER_LabelArray, CHOOSER_Title, CHOOSER_Selected,
                              CHOOSER_SelectedNode, CHOOSER_Width, CHOOSER_MaxLabels,
                              RADIOBUTTON_Selected, RADIOBUTTON_Spacing, FUELGAUGE_VarArgs}) {
            for (const u32 data : {kNowhere, loop, lost, 0u, 0x7FFFu, 0x8000u, 0x31u}) {
                s.set(f, {{tag, data}});
                s.r.intuition.refresh_glist(root, s.window, 1);
            }
            s.set(f, {{tag, tag == GA_Text ? 0 : loop}});
            s.classes.layout.RethinkLayout(root, s.window, 0, 1);
            s.click(f);
            s.tap(kKeyEnd);
            s.tap(kKeyEscape);
        }
        for (const u32 method : {GM_DOMAIN, GM_LAYOUT, GM_RENDER, GM_HITTEST, GM_GOACTIVE,
                                 GM_HANDLEINPUT, GM_GOINACTIVE, GM_KEYTEST, GM_KEYGOACTIVE,
                                 GM_KEYGOINACTIVE, OM_SET, OM_GET, OM_NOTIFY, OM_UPDATE}) {
            s.send(f, {method, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere, 0});
            s.send(f, {method, 0, 0, 0, 0, 0, 0});
        }
        s.r.intuition.close_window(s.window);
    }
}

void they_do_without_memory() {
    FormRig s(1);
    const TagList tags = any_tags(s);
    const u32 list = s.list(tags);
    std::vector<u32> all;
    for (const u32 cl : classes_of(s)) {
        all.push_back(s.make(cl, tags));
    }
    const u32 root = s.show(all);
    for (u32 allowed = 0; allowed < 40; ++allowed) {
        const FailingMemory some(allowed);
        for (u32 i = 0; i < all.size(); ++i) {
            if (const u32 made = s.boopsi().new_object(classes_of(s)[i], 0, list); made != 0) {
                s.boopsi().dispose_object(made);
            }
            s.boopsi().set_attrs(all[i], list, 0);
            s.click(all[i]);
            s.tap(kKeyDown);
            s.tap(kKeyReturn);
        }
        s.r.intuition.refresh_glist(root, s.window, 1);
    }
    s.set(all[2], {{CHOOSER_Selected, 0}});
    s.click(all[2]);
    s.tap(kKeyDown);
    s.tap(kKeyReturn);
    CHECK_EQ(s.get(all[2], CHOOSER_Selected), 1u);
}

// A great many rows take their time once, not once for each other.
void many_rows_are_no_trouble() {
    FormRig s;
    constexpr u32 kRows = 20000;
    const u32 text = s.str("x");
    const u32 rows = s.guest((kRows + 1) * 4);
    for (u32 i = 0; i < kRows; ++i) {
        s.r.put32(rows + i * 4, text);
    }
    const u32 c = chooser(s, {{CHOOSER_PopUp, 1}, {CHOOSER_LabelArray, rows}});
    const u32 r = radio(s, {{RADIOBUTTON_LabelArray, rows}});
    const u32 root = s.show({c});
    activate(s, root, c);
    s.tap(kKeySpace);
    s.tap(kKeyEnd);
    s.tap(kKeyReturn);
    CHECK_EQ(s.get(c, CHOOSER_Selected), kRows - 1);
    s.boopsi().dispose_object(r);
}

void every_theme_draws_them() {
    in_every_theme("choices", [](FormRig& s, const std::string& name) {
        const u32 rows = array(s, {"First", "Second"});
        const u32 args = s.guest(8);
        s.r.put32(args, 60);
        const u32 root = s.column({{LAYOUT_SpaceOuter, 1}});
        for (const u32 off : {0u, 1u}) {
            const u32 ticks = s.row({{LAYOUT_AddChild, checkbox(s, {{GA_Text, s.str("O_n")},
                                                                   {GA_Selected, 1},
                                                                   {GA_Disabled, off}})},
                                     {LAYOUT_AddChild, checkbox(s, {{GA_Text, s.str("Off")},
                                                                   {GA_Disabled, off}})},
                                     {LAYOUT_AddChild,
                                      radio(s, {{RADIOBUTTON_LabelArray, rows},
                                                {GA_Disabled, off}})}});
            const u32 lists = s.row({{LAYOUT_AddChild, chooser(s, {{CHOOSER_PopUp, 1},
                                                                  {CHOOSER_LabelArray, rows},
                                                                  {GA_Disabled, off}})},
                                     {LAYOUT_AddChild, chooser(s, {{CHOOSER_DropDown, 1},
                                                                  {CHOOSER_Title, s.str("Title")},
                                                                  {CHOOSER_LabelArray, rows},
                                                                  {GA_Disabled, off}})}});
            s.set(root, {{LAYOUT_AddChild, ticks}, {CHILD_WeightedHeight, 0},
                         {LAYOUT_AddChild, lists}, {CHILD_WeightedHeight, 0}});
        }
        for (const TagList& tags :
             {TagList{{FUELGAUGE_Level, 55}},
              TagList{{FUELGAUGE_Level, 60}, {FUELGAUGE_Percent, 0}, {FUELGAUGE_VarArgs, args},
                      {GA_Text, s.str("%ld files")}, {FUELGAUGE_Ticks, 11},
                      {FUELGAUGE_ShortTicks, 1}, {FUELGAUGE_Justification, FGJ_CENTER}}}) {
            s.set(root, {{LAYOUT_AddChild, gauge(s, tags)}, {CHILD_WeightedHeight, 0},
                         {CHILD_MinHeight, 18}});
        }
        s.open_window(300, 200, kIdcmp);
        s.attach(root);
        s.save(name.c_str());
    });
}

void every_theme_draws_the_list() {
    for (const u32 depth : {2u, 8u}) {
        for (const auto& [theme, theme_name] : kThemes) {
            chrome::set_theme(theme);
            FormRig s(depth);
            auto& lib = s.classes.chooser;
            const u32 image = s.guest(20);
            const u32 bits = s.r.exec.alloc_mem(32, MEMF_CHIP | MEMF_CLEAR);
            for (u32 i = 0; i < 9; ++i) {
                s.r.put16(bits + i * 2, i % 2 != 0 ? 0xAA80 : 0xFF80);
            }
            s.r.put16(image + ig_Width, 9);
            s.r.put16(image + ig_Height, 9);
            s.r.put16(image + 8, 1);
            s.r.put32(image + 10, bits);
            s.r.put8(image + 14, 1);
            const u32 c = chooser(
                s, {{CHOOSER_PopUp, 1}, {CHOOSER_Selected, 1},
                    {CHOOSER_Labels,
                     list_of(s, {lib.AllocChooserNodeA(s.list({{CNA_Text, s.str("Plain")}})),
                                 lib.AllocChooserNodeA(s.list({{CNA_Text, s.str("Chosen")},
                                                               {CNA_Image, image}})),
                                 lib.AllocChooserNodeA(s.list({{CNA_Separator, 1}})),
                                 lib.AllocChooserNodeA(s.list({{CNA_Text, s.str("Ghosted")},
                                                               {CNA_Image, image},
                                                               {CNA_Disabled, 1}})),
                                 lib.AllocChooserNodeA(s.list({{CNA_Text, s.str("Fixed")},
                                                               {CNA_ReadOnly, 1}}))})}});
            s.show({c}, 160, 100);
            s.click(c);
            const u32 form = std::exchange(s.window, lib.list_window(c));
            CHECK(s.window != 0);
            const std::vector<u8> open = s.picture();
            CHECK(std::count(open.begin(), open.end(), open[0]) <
                  static_cast<long>(open.size()));
            s.save((std::string("list_") + theme_name + (depth == 2 ? "_4" : "_256")).c_str());
            s.window = form;
            s.save((std::string("button_") + theme_name + (depth == 2 ? "_4" : "_256")).c_str());
        }
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

}

int main() {
    a_box_is_ticked();
    one_row_is_chosen();
    radio_nodes_are_rows();
    a_row_is_chosen_from_the_list();
    what_cannot_be_chosen_is_passed_over();
    a_title_s_list_acts_each_time();
    a_long_list_keeps_to_the_screen();
    a_hidden_chooser_is_shown_by_the_program();
    the_list_goes_with_its_owner();
    a_disabled_chooser_stays_shut();
    a_gauge_shows_its_level();
    a_window_object_tells_of_them();
    an_object_goes_while_it_is_used();
    bad_lists_and_pointers_do_no_harm();
    they_do_without_memory();
    many_rows_are_no_trouble();
    every_theme_draws_them();
    every_theme_draws_the_list();
    return check::finish("ReAction choices");
}
