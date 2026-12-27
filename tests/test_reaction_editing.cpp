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

// Editing a cell of listbrowser.gadget where it stands: what begins and what
// ends it, what the program is told, how the field looks, and what stays
// safe when a program's code changes the list or takes the browser away.

#include "form_rig.hpp"

using namespace reaction_test;

namespace {

constexpr u32 kDetached = 0xFFFFFFFF;
constexpr u32 kDoubleClick = 0;  // LISTBROWSER_EditTrigger
constexpr u32 kDelayedSecond = 1;
constexpr u32 kReturn = 0x44;
constexpr u32 kEscape = 0x45;
constexpr u32 kBackspace = 0x41;
constexpr u32 kDown = 0x4D;
constexpr u32 kEnd = 0x71;

struct EditRig : FormRig {
    ListBrowser& lb = classes.listbrowser;
    u32 nodes = 0;
    u32 browser = 0;
    u32 root = 0;
    u32 other = 0;  // a field below it
    std::vector<u32> made;

    explicit EditRig(u32 depth = 8) : FormRig(depth) {
        CHECK(r.exec.open_library("gadgets/listbrowser.gadget", 0) != 0);
        nodes = guest(14);
        r.put32(nodes + LH_HEAD, nodes + LH_TAIL);
        r.put32(nodes + LH_TAILPRED, nodes);
    }
    // Two columns: a name that stays, and a text to edit.
    u32 row(const char* name, const char* text, TagList more = {}, TagList node = {}) {
        TagList tags{{LBNCA_Text, str(name)}, {LBNA_Column, 1},     {LBNCA_CopyText, 1},
                     {LBNCA_Editable, 1},     {LBNCA_MaxChars, 10}, {LBNCA_Text, str(text)}};
        tags.insert(tags.begin(), node.begin(), node.end());
        tags.insert(tags.end(), more.begin(), more.end());
        const u32 at = lb.AllocListBrowserNodeA(2, list(tags));
        CHECK(at != 0);
        const u32 last = r.get32(nodes + LH_TAILPRED);
        r.put32(at, nodes + LH_TAIL);
        r.put32(at + LN_PRED, last);
        r.put32(last, at);
        r.put32(nodes + LH_TAILPRED, at);
        made.push_back(at);
        return at;
    }
    void rows(u32 count) {
        for (u32 i = 0; i < count; ++i) {
            row(("Name " + std::to_string(i)).c_str(), ("Text " + std::to_string(i)).c_str());
        }
    }
    void create(TagList tags = {}, u32 cl = 0) {
        const u32 columns = guest(3 * ColumnInfo_SIZEOF);
        r.put16(columns + ci_Width, 40);
        r.put16(columns + ColumnInfo_SIZEOF + ci_Width, 60);
        r.put16(columns + 2 * ColumnInfo_SIZEOF + ci_Width, 0xFFFF);
        r.put32(columns + 2 * ColumnInfo_SIZEOF + ci_Title, 0xFFFFFFFF);
        tags.insert(tags.begin(), {{GA_ID, 7},
                                   {GA_RelVerify, 1},
                                   {ICA_TARGET, ICTARGET_IDCMP},
                                   {LISTBROWSER_ColumnInfo, columns},
                                   {LISTBROWSER_Editable, 1},
                                   {LISTBROWSER_Labels, nodes}});
        open_window(300, 140, kIdcmp);
        browser = make(cl != 0 ? cl : lb.LISTBROWSER_GetClass(), tags);
        other = make(classes.string.STRING_GetClass(), {});
        root = column({{LAYOUT_AddChild, browser}, {LAYOUT_AddChild, other}});
        attach(root);
        (void)all();
    }
    i32 cell_x(i32 x = 6) { return width(browser) * 2 / 5 + x; }
    static i32 row_y(u32 place) { return 2 + static_cast<i32>(place) * 8 + 4; }
    // Clicks the text of a row, soon after the last click or long after it.
    void click_cell(u32 place, bool soon = false, i32 x = -1) {
        if (!soon) {
            time += 5000000;
        }
        x = left(browser) + (x >= 0 ? x : cell_x());
        press(x, top(browser) + row_y(place));
        release(x, top(browser) + row_y(place));
    }
    void double_click(u32 place, i32 x = -1) {
        click_cell(place, false, x);
        (void)all();
        click_cell(place, true, x);
    }
    void clear_field() {
        tap(kEnd);
        tap(kBackspace, kShift);
    }
    std::string cell(u32 i, u32 column = 1) {
        const u32 storage = guest(4);
        lb.GetListBrowserNodeAttrsA(made[i], list({{LBNA_Column, column}, {LBNCA_Text, storage}}));
        return text_at(r.get32(storage));
    }
    u32 with_info(const TagList& tags) {
        const u32 info = r.intuition.make_gadget_info(window);
        const u32 count = set(browser, tags, info);
        r.intuition.free_gadget_info(info);
        return count;
    }
    u32 method(std::vector<u32> longs) {
        const u32 info = r.intuition.make_gadget_info(window);
        longs[1] = info;
        const u32 result = boopsi().send(boopsi().class_of(browser), browser, longs.data(),
                                         static_cast<u32>(longs.size()));
        r.intuition.free_gadget_info(info);
        return result;
    }
    bool activate() {
        return classes.layout.ActivateLayoutGadget(root, window, 0, browser) != 0;
    }
    // What was drawn piece by piece is what a whole drawing gives.
    void drawn_well() {
        const std::vector<u8> before = picture();
        r.intuition.refresh_glist(root, window, 1);
        CHECK(picture() == before);
    }
    // Whether an edit was told of, and of which row and column.
    void told(u32 row, u32 column) {
        const std::vector<Message> found = all();
        Message up;
        Message update;
        CHECK_EQ(count(found, IDCMP_GADGETUP, &up), 1u);
        CHECK_EQ(up.id, 7u);
        CHECK_EQ(up.code, row);
        CHECK(count(found, IDCMP_IDCMPUPDATE, &update) >= 1);
        CHECK_EQ(update.tag(LISTBROWSER_RelEvent), LBRE_EDIT);
        CHECK_EQ(update.tag(LISTBROWSER_RelColumn), column);
        CHECK_EQ(update.tag(LISTBROWSER_Selected), row);
        CHECK_EQ(update.tag(LISTBROWSER_SelectedNode), made[row]);
        CHECK_EQ(get(browser, LISTBROWSER_RelEvent), LBRE_EDIT);
        CHECK_EQ(get(browser, LISTBROWSER_RelColumn), column);
    }
    void not_told() {
        for (const Message& m : all()) {
            CHECK(m.cls != IDCMP_IDCMPUPDATE || m.tag(LISTBROWSER_RelEvent) != LBRE_EDIT);
        }
        CHECK(get(browser, LISTBROWSER_RelEvent) != LBRE_EDIT);
    }
};

void a_double_click_edits_a_text() {
    EditRig s;
    s.rows(6);
    s.create();
    const std::vector<u8> before = s.picture();
    s.click_cell(2);
    (void)s.all();
    const std::vector<u8> chosen = s.picture();
    s.click_cell(2, true);
    CHECK(s.picture() != chosen);
    s.drawn_well();
    CHECK(s.all().empty());  // the click opened the field and ended nothing
    s.clear_field();
    s.type("new");
    s.drawn_well();
    CHECK(s.cell(2) == "Text 2");
    s.tap(kReturn);
    CHECK(s.cell(2) == "new");
    CHECK(s.cell(2, 0) == "Name 2");
    s.told(2, 1);
    s.drawn_well();
    // The field is gone, and what is typed goes nowhere.
    s.type("more");
    CHECK(s.cell(2) == "new");
    // The other rows look as they did.
    const std::vector<u8> after = s.picture();
    const i32 from = s.top(s.browser) + EditRig::row_y(3) - 4;
    const i32 wide = static_cast<i32>(s.r.get16(s.window + wd_Width));
    CHECK(std::equal(after.begin() + from * wide, after.end(),
                     before.begin() + from * wide));
    // Text drawn where the pointer is gets the cursor there.
    s.double_click(2, s.cell_x(1));
    s.type("a");
    s.tap(kReturn);
    CHECK(s.cell(2) == "anew");
    s.told(2, 1);
}

void a_text_stays_as_short_as_it_is_to_be() {
    EditRig s;
    s.rows(2);
    s.row("Long", "Longer than ten characters");
    s.create();
    s.double_click(1);
    s.clear_field();
    s.type("abcdefghijklm");
    s.tap(kReturn);
    CHECK(s.cell(1) == "abcdefghij");
    s.told(1, 1);
    // Returned as it was, a text that was too long is not cut.
    s.double_click(2);
    s.tap(kReturn);
    CHECK(s.cell(2) == "Longer than ten characters");
    s.double_click(2);
    s.tap(kBackspace);
    s.tap(kReturn);
    CHECK_EQ(s.cell(2).size(), usize{9});
    // The room may be given after the text.
    s.lb.SetListBrowserNodeAttrsA(s.made[1], s.list({{LBNA_Column, 1}, {LBNCA_MaxChars, 0xFFFF}}));
    s.double_click(1);
    s.clear_field();
    for (u32 i = 0; i < 25; ++i) {
        s.type("abcdefghij");
    }
    s.tap(kReturn);
    CHECK_EQ(s.cell(1).size(), usize{250});
}

void it_ends_without_a_change() {
    EditRig s;
    s.rows(4);
    s.create();
    s.double_click(1);
    s.clear_field();
    s.type("gone");
    (void)s.all();
    s.tap(kEscape);
    CHECK(s.cell(1) == "Text 1");
    s.not_told();
    s.drawn_well();
    // Another gadget is made active.
    s.double_click(1);
    s.clear_field();
    s.type("gone");
    (void)s.all();
    CHECK(s.classes.layout.ActivateLayoutGadget(s.root, s.window, 0, s.other));
    CHECK(s.cell(1) == "Text 1");
    s.not_told();
    s.drawn_well();
    s.type("line");
    CHECK(s.text(s.other) == "line");
}

void a_click_elsewhere_takes_the_text() {
    for (const bool stays : {false, true}) {
        EditRig s;
        s.rows(6);
        s.create({{LISTBROWSER_StayActive, stays}});
        s.double_click(1);
        s.clear_field();
        s.type("one");
        (void)s.all();
        s.click_cell(4);
        CHECK(s.cell(1) == "one");
        const std::vector<EditRig::Message> found = s.all();
        u32 edits = 0;
        EditRig::Message last;
        for (const EditRig::Message& m : found) {
            edits += m.cls == IDCMP_IDCMPUPDATE && m.tag(LISTBROWSER_RelEvent) == LBRE_EDIT;
        }
        CHECK_EQ(edits, 1u);
        CHECK(s.count(found, IDCMP_IDCMPUPDATE, &last) >= 2);
        CHECK_EQ(last.tag(LISTBROWSER_RelEvent), LBRE_NORMAL);
        CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 4u);
        s.drawn_well();
        // Nothing was changed: there is nothing to tell.
        s.double_click(2);
        (void)s.all();
        s.click_cell(4);
        for (const EditRig::Message& m : s.all()) {
            CHECK(m.tag(LISTBROWSER_RelEvent) != LBRE_EDIT);
        }
        // With StayActive the keys go on after a field was closed.
        s.double_click(2);
        s.type("x");
        s.tap(kReturn);
        CHECK(s.cell(2) != "Text 2");
        s.tap(kDown);
        CHECK_EQ(s.get(s.browser, LISTBROWSER_CursorSelect), stays ? 3u : 2u);
        s.drawn_well();
    }
}

void a_program_begins_it() {
    EditRig s;
    s.rows(40);
    s.create({{LISTBROWSER_ShowSelected, 0}});
    // Only once the gadget is made active.
    CHECK_EQ(s.with_info({{LISTBROWSER_EditNode, 30}, {LISTBROWSER_EditColumn, 1}}), 2u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 30u);
    CHECK(s.activate());
    const u32 first = s.get(s.browser, LISTBROWSER_Top);
    CHECK(first <= 30 && first + s.get(s.browser, LISTBROWSER_VPropVisible) > 30);
    s.drawn_well();
    s.clear_field();
    s.type("thirty");
    (void)s.all();
    s.tap(kReturn);
    CHECK(s.cell(30) == "thirty");
    s.told(30, 1);
    // It is done once: the next time the gadget has the keys itself.
    CHECK(s.activate());
    s.type("x");
    s.tap(kReturn);
    CHECK(s.cell(30) == "thirty");
    s.tap(kEscape);
    // The column holds until another is given.
    s.with_info({{LISTBROWSER_EditNode, 0}});
    CHECK(s.activate());
    s.clear_field();
    s.type("zero");
    s.tap(kReturn);
    CHECK(s.cell(0) == "zero");
    // A node may have more columns than the browser shows.
    s.lb.SetListBrowserNodeAttrsA(s.made[1], s.list({{LBNA_Column, 1}, {LBNCA_Editable, 0}}));
    const u32 wide = s.lb.AllocListBrowserNodeA(
        5, s.list({{LBNA_Column, 4}, {LBNCA_CopyText, 1}, {LBNCA_Editable, 1},
                   {LBNCA_MaxChars, 10}, {LBNCA_Text, s.str("Far")}}));
    s.with_info({{LISTBROWSER_Labels, kDetached}});
    const u32 after = s.r.get32(s.nodes);
    s.r.put32(wide, after);
    s.r.put32(wide + LN_PRED, s.nodes);
    s.r.put32(after + LN_PRED, wide);
    s.r.put32(s.nodes, wide);
    s.with_info({{LISTBROWSER_Labels, s.nodes}, {LISTBROWSER_EditNode, 0},
                 {LISTBROWSER_EditColumn, 4}});
    CHECK(s.activate());
    s.type("x");
    s.tap(kEscape);
    s.drawn_well();
    CHECK_EQ(s.method({LBM_REMNODE, 0, wide, 0}), 1u);
    // Nodes and columns there are none of, and cells that are not to be
    // edited, open nothing.
    for (const auto& [node, column] : {std::pair<u32, u32>{0, 0}, {0, 2}, {0, 0xFFFF}, {40, 1},
                                       {0xFFFFFFFE, 1}, {0x7FFFFFFF, 0x7FFF}}) {
        s.with_info({{LISTBROWSER_EditNode, node}, {LISTBROWSER_EditColumn, column}});
        CHECK(s.activate());
        s.type("y");
        s.tap(kEscape);
        CHECK(s.cell(0) == "zero");
        s.drawn_well();
    }
}

void a_later_click_edits() {
    EditRig s;
    s.rows(4);
    s.create({{LISTBROWSER_EditTrigger, kDelayedSecond}});
    // A double click is one.
    s.double_click(1);
    EditRig::Message update;
    CHECK(s.count(s.all(), IDCMP_IDCMPUPDATE, &update) != 0);
    CHECK_EQ(update.tag(LISTBROWSER_RelEvent), LBRE_DOUBLECLICK);
    s.type("x");
    s.tap(kReturn);
    CHECK(s.cell(1) == "Text 1");
    (void)s.all();
    // The same text clicked again after a while.
    s.click_cell(2);
    s.click_cell(2);
    s.clear_field();
    s.type("two");
    (void)s.all();
    s.tap(kReturn);
    CHECK(s.cell(2) == "two");
    s.told(2, 1);
    // After it, a click is the first again.
    s.click_cell(2);
    s.type("x");
    s.tap(kReturn);
    CHECK(s.cell(2) == "two");
    // Another row, or another column of the row, is no second click.
    s.click_cell(3);
    s.click_cell(3, false, 10);
    s.type("x");
    s.tap(kReturn);
    CHECK(s.cell(3) == "Text 3");
    CHECK_EQ(s.with_info({{LISTBROWSER_EditTrigger, kDoubleClick}}), 1u);
    s.double_click(3);
    s.type("x");
    s.tap(kReturn);
    CHECK(s.cell(3) != "Text 3");
}

void only_what_may_be_edited_is() {
    struct Case {
        TagList browser;
        TagList cell;
        TagList node;
    };
    const Case cases[] = {
        {{{LISTBROWSER_Editable, 0}}, {}, {}},
        {{{LISTBROWSER_ShowSelected, 0}}, {}, {}},
        {{{GA_ReadOnly, 1}}, {}, {}},
        {{{GA_Disabled, 1}}, {}, {}},
        {{}, {{LBNCA_Editable, 0}}, {}},
        {{}, {{LBNCA_MaxChars, 0}}, {}},
        {{}, {}, {{LBNA_Flags, LBFLG_READONLY}}},
    };
    for (const Case& c : cases) {
        EditRig s;
        s.row("Name", "Text", c.cell, c.node);
        s.create(c.browser);
        s.double_click(0);
        s.type("x");
        s.tap(kReturn);
        CHECK(s.cell(0) == "Text");
        s.not_told();
    }
    // A text that was not copied is the program's, and a number is no text.
    EditRig s;
    s.rows(2);
    const u32 text = s.str("Mine");
    const u32 number = s.guest(4);
    s.r.put32(number, 12);
    s.lb.SetListBrowserNodeAttrsA(
        s.made[0], s.list({{LBNA_Column, 1}, {LBNCA_CopyText, 0}, {LBNCA_Text, text}}));
    s.lb.SetListBrowserNodeAttrsA(s.made[1],
                                  s.list({{LBNA_Column, 1}, {LBNCA_Integer, number}}));
    s.create();
    for (const u32 row : {0u, 1u}) {
        s.double_click(row);
        s.type("x");
        s.tap(kReturn);
        s.not_told();
    }
    CHECK(s.text_at(text) == "Mine");
    CHECK_EQ(s.r.get32(number), 12u);
}

void the_field_takes_the_programs_tags() {
    EditRig s;
    s.rows(2);
    s.row("Name", "own", {{LBNCA_EditTags, s.list({{STRINGA_HookType, 0}, {STRINGA_MaxChars, 5}})}});
    const u32 upper = s.list({{STRINGA_HookType, SHK_UPPERCASE}});
    s.create({{LISTBROWSER_EditTags, upper}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_EditTags), upper);
    s.double_click(1);
    s.clear_field();
    s.type("big");
    s.tap(kReturn);
    CHECK(s.cell(1) == "BIG");
    // A cell's own are the last word.
    s.double_click(2);
    s.clear_field();
    s.type("smaller");
    s.tap(kReturn);
    CHECK(s.cell(2) == "smal");
    // More room than the cell has does not make it longer, and a place of
    // the program's does not move the field.
    s.with_info({{LISTBROWSER_EditTags,
                  s.list({{STRINGA_MaxChars, 100}, {GA_Left, 0}, {GA_RelWidth, 0}})}});
    s.double_click(0);
    s.clear_field();
    s.type("abcdefghijklmnop");
    s.drawn_well();
    s.tap(kReturn);
    CHECK(s.cell(0) == "abcdefghij");
    s.drawn_well();
}

void the_list_changes_meanwhile() {
    // What ends it, and what it goes on through.
    for (u32 how = 0; how < 9; ++how) {
        EditRig s;
        s.rows(30);
        s.create();
        s.double_click(2);
        s.clear_field();
        s.type("two");
        (void)s.all();
        bool ends = false;
        switch (how) {
        case 0:
            s.with_info({{LISTBROWSER_Labels, kDetached}});
            s.with_info({{LISTBROWSER_Labels, s.nodes}});
            ends = true;
            break;
        case 1:
            CHECK_EQ(s.method({LBM_REMNODE, 0, s.made[2], 0}), 1u);
            break;
        case 2:
            CHECK_EQ(s.method({LBM_REMNODE, 0, s.made[1], 0}), 1u);
            break;
        case 3:
            CHECK(s.method({LBM_ADDNODE, 0, 0, s.list({{LBNCA_Text, s.str("New")}})}) != 0);
            break;
        case 4:
            CHECK_EQ(s.method({LBM_EDITNODE, 0, s.made[2],
                               s.list({{LBNA_Column, 1}, {LBNCA_Text, s.str("other")}})}),
                     1u);
            break;
        case 5:
            CHECK_EQ(s.method({LBM_SORT, 0, 0, LBMSORT_REVERSE, 0}), 1u);
            break;
        case 6:
            s.with_info({{LISTBROWSER_Top, 12}});
            break;
        case 7:
            s.pointer(s.left(s.browser) + 5, s.top(s.browser) + 30, false, false, false);
            s.r.intuition.wheel_event(1);
            break;
        default:
            s.r.intuition.size_window_to(s.window, 260, 150);
            break;
        }
        s.drawn_well();
        s.tap(kReturn);
        s.drawn_well();
        if (how != 1) {
            CHECK(s.cell(2) == (ends ? "Text 2" : "two"));
        }
        u32 edits = 0;
        for (const EditRig::Message& m : s.all()) {
            edits += m.cls == IDCMP_IDCMPUPDATE && m.tag(LISTBROWSER_RelEvent) == LBRE_EDIT;
        }
        CHECK_EQ(edits, ends || how == 1 ? 0u : 1u);
        // It can be done again.
        s.double_click(3);
        s.type("x");
        s.tap(kReturn);
        s.drawn_well();
    }
}

void a_programs_code_runs_meanwhile() {
    for (u32 what = 0; what < 4; ++what) {
        for (u32 when = 1; when < 9; ++when) {
            EditRig s;
            s.rows(12);
            u32 calls = 0;
            bool done = false;
            TestHook hook(s, "edithook", [&](u32, u32) {
                if (++calls == when) {
                    done = true;
                    switch (what) {
                    case 0:
                        s.boopsi().dispose_object(s.browser);
                        break;
                    case 1:
                        s.set(s.browser, {{LISTBROWSER_Labels, kDetached}});
                        s.lb.FreeListBrowserList(s.nodes);
                        break;
                    case 2:
                        s.set(s.browser, {{LISTBROWSER_Labels, kDetached}});
                        s.set(s.browser, {{LISTBROWSER_Labels, s.nodes}});
                        break;
                    default:
                        CHECK_EQ(s.send(s.browser, {LBM_REMNODE, 0, s.made[2], 0}), 1u);
                        break;
                    }
                }
                return 0u;
            });
            s.create({{LISTBROWSER_EditTags, s.list({{STRINGA_EditHook, hook.at}})}});
            s.double_click(2);
            s.type("ab");
            s.click_cell(2);
            s.type("c");
            s.tap(kReturn);
            if (what >= 2) {
                s.drawn_well();
                s.double_click(1);
                s.type("x");
                s.tap(kReturn);
            }
            CHECK(done || calls < when);
        }
    }
}

// AllocMem as a program has replaced it, which gives so many blocks more.
struct NoAlloc {
    EditRig& s;
    u32& left;
    TestHook code;
    u32 before = 0;
    NoAlloc(EditRig& rig, u32& good)
        : s(rig), left(good), code(rig, "allocmem", [this](u32, u32) {
              const u32 bytes = s.r.cpu().d[0];
              const u32 flags = s.r.cpu().d[1];
              if (left == 0) {
                  return 0u;
              }
              --left;
              set(before);
              const u32 at = s.r.exec.alloc_mem(bytes, flags);
              set(s.r.get32(code.at + h_Entry));
              return at;
          }) {
        before = set(s.r.get32(code.at + h_Entry));
    }
    ~NoAlloc() { set(before); }
    u32 set(u32 entry) {
        Exec& exec = s.r.exec;
        u32 old = 0;
        CHECK(exec.call_library(exec.exec_base(), exec_lvo::SetFunction,
                                {.d = {entry}, .a = {0u - exec_lvo::AllocMem, exec.exec_base()}},
                                old));
        return old;
    }
};

struct Sub {
    EditRig* rig = nullptr;
    u32 kill_on = 0;
    u32 after = 0;
};

u32 sub_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Sub& sub = *static_cast<Sub*>(ctx);
    const u32 method = sub.rig->r.get32(msg);
    if (method != 0 && method == sub.kill_on && sub.after-- == 0) {
        sub.kill_on = 0;
        sub.rig->boopsi().dispose_object(object);
        return 0;
    }
    return sub.rig->boopsi().call_super(cl, object, msg);
}

void it_goes_away_while_it_edits() {
    for (const u32 method : {GM_RENDER, OM_NOTIFY, GM_GOINACTIVE}) {
        for (u32 after = 0; after < 8; ++after) {
            EditRig s;
            s.rows(12);
            Sub sub{&s};
            const u32 cl = s.boopsi().make_native_class(
                "mylistbrowser", s.lb.LISTBROWSER_GetClass(), 4, sub_dispatch, &sub);
            s.create({}, cl);
            const i32 x = s.left(s.browser) + s.cell_x();
            const i32 y = s.top(s.browser);
            sub.kill_on = method;
            sub.after = after;
            const auto click = [&](u32 row) {
                EditRig::time += 100000;
                s.press(x, y + EditRig::row_y(row));
                s.release(x, y + EditRig::row_y(row));
            };
            click(2);
            click(2);
            s.type("a");
            s.tap(kReturn);
            click(3);
            click(3);
            s.type("b");
            click(5);
        }
    }
}

void without_memory_nothing_is_lost() {
    for (u32 allowed = 0; allowed < 8; ++allowed) {
        for (const bool late : {false, true}) {
            EditRig s;
            s.rows(4);
            s.create();
            s.click_cell(1);
            if (late) {
                s.click_cell(1, true);
            }
            {
                const FailingMemory few(allowed);
                s.click_cell(1, true);
                s.tap(kEnd);
                s.type("x");
                s.tap(kReturn);
            }
            const std::string now = s.cell(1);
            CHECK(now == "Text 1" || now == "Text 1x");
            s.tap(kEscape);
            s.double_click(1);
            s.clear_field();
            s.type("y");
            s.tap(kReturn);
            CHECK(s.cell(1) == "y");
            s.drawn_well();
        }
    }
    // No guest memory for the field, or for the longer text.
    for (u32 good = 0; good < 8; ++good) {
        EditRig s;
        s.rows(4);
        s.create();
        s.lb.SetListBrowserNodeAttrsA(s.made[1], s.list({{LBNA_Column, 1}, {LBNCA_MaxChars, 30}}));
        s.click_cell(1);
        u32 left = good;
        const i32 x = s.left(s.browser) + s.cell_x();
        const i32 y = s.top(s.browser) + EditRig::row_y(1);
        {
            const NoAlloc few(s, left);
            s.press(x, y);
            s.release(x, y);
            s.tap(kEnd);
            s.type("abcdefghij");
            s.tap(kReturn);
        }
        const std::string now = s.cell(1);
        CHECK(now == "Text 1" || now == "Text 1abcdefghij");
    }
}

void every_theme_draws_the_field() {
    for (const u32 depth : {8u, 2u}) {
        for (const auto& [theme, name] : kThemes) {
            chrome::set_theme(theme);
            EditRig s(depth);
            s.rows(12);
            s.create();
            s.double_click(0);
            s.save((std::string("edit-first_") + name + (depth == 2 ? "_4" : "_256")).c_str());
            s.tap(kEscape);
            s.double_click(4);
            s.type("ab");
            s.save((std::string("edit_") + name + (depth == 2 ? "_4" : "_256")).c_str());
            s.drawn_well();
        }
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

}

int main() {
    a_double_click_edits_a_text();
    a_text_stays_as_short_as_it_is_to_be();
    it_ends_without_a_change();
    a_click_elsewhere_takes_the_text();
    a_program_begins_it();
    a_later_click_edits();
    only_what_may_be_edited_is();
    the_field_takes_the_programs_tags();
    the_list_changes_meanwhile();
    a_programs_code_runs_meanwhile();
    it_goes_away_while_it_edits();
    without_memory_nothing_is_lost();
    every_theme_draws_the_field();
    return check::finish("test_reaction_editing");
}
