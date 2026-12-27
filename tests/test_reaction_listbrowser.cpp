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

// listbrowser.gadget: its nodes and columns, what the rows look like, what
// the mouse, the keys and the wheel do with them, sorting and trees, lists of
// tens of thousands of nodes, and what stays safe when a program's code takes
// the browser or the nodes away.

#include "failing_memory.hpp"
#include "reaction_rig.hpp"

#include <chrono>

using namespace reaction_test;

namespace {

constexpr u32 kIdcmp = IDCMP_GADGETUP | IDCMP_IDCMPUPDATE | IDCMP_RAWKEY;
constexpr u32 kDetached = 0xFFFFFFFF;
constexpr u32 kNone = 0xDEADBEEF;
constexpr u32 kMinusOne = 0xFFFFFFFF;

u64 g_now = 1000000;

struct ListRig : ReactionRig {
    ListBrowser& lb = classes.listbrowser;
    u32 base = 0;
    u32 browser = 0;
    u32 root = 0;
    u32 nodes = 0;  // the list
    std::vector<u32> made;
    i32 row_height = 8;
    bool titled = false;

    explicit ListRig(u32 depth = 8) : ReactionRig(depth) {
        base = r.exec.open_library("gadgets/listbrowser.gadget", 0);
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
    void append(u32 at) {
        const u32 last = r.get32(nodes + LH_TAILPRED);
        r.put32(at, nodes + LH_TAIL);
        r.put32(at + LN_PRED, last);
        r.put32(last, at);
        r.put32(nodes + LH_TAILPRED, at);
        made.push_back(at);
    }
    u32 node(u32 columns, const TagList& tags) {
        const u32 at = lb.AllocListBrowserNodeA(columns, list(tags));
        CHECK(at != 0);
        append(at);
        return at;
    }
    u32 text(const char* chars, TagList tags = {}) {
        tags.push_back({LBNCA_Text, str(chars)});
        return node(1, tags);
    }
    void texts(u32 count, const char* before = "Row ") {
        for (u32 i = 0; i < count; ++i) {
            text((before + std::to_string(i)).c_str());
        }
    }
    u32 value(u32 node, u32 attr, u32 column = 0) {
        const u32 storage = guest(4);
        r.put32(storage, kNone);
        lb.GetListBrowserNodeAttrsA(node, list({{LBNA_Column, column}, {attr, storage}}));
        return r.get32(storage);
    }
    bool chosen(u32 i) { return value(made[i], LBNA_Selected) == 1; }
    std::string choice() {
        std::string out;
        for (u32 i = 0; i < made.size(); ++i) {
            out += chosen(i) ? 'X' : '.';
        }
        return out;
    }
    void change(u32 node, const TagList& tags) {
        lb.SetListBrowserNodeAttrsA(node, list(tags));
    }
    u32 info_value(u32 info, u32 attr, u32 column = 0) {
        const u32 storage = guest(4);
        r.put32(storage, kNone);
        lb.GetLBColumnInfoAttrsA(info, list({{LBCIA_Column, column}, {attr, storage}}));
        return r.get32(storage);
    }
    // The first cells of the list as it is linked, and that it is linked
    // the same backwards.
    std::string order() {
        std::string out;
        u32 before = nodes;
        for (u32 at = r.get32(nodes); at != nodes + LH_TAIL; at = r.get32(at)) {
            CHECK_EQ(r.get32(at + LN_PRED), before);
            before = at;
            const u32 chars = value(at, LBNCA_Text);
            for (u32 i = 0; r.get8(chars + i) != 0; ++i) {
                out += static_cast<char>(r.get8(chars + i));
            }
            out += ' ';
        }
        CHECK_EQ(r.get32(nodes + LH_TAILPRED), before);
        return out;
    }
    // An image of one pen.
    u32 image(u32 pen, i32 width, i32 height) {
        const u32 bitmap = r.graphics.alloc_bitmap(static_cast<u32>(width),
                                                   static_cast<u32>(height), 8, BMF_CLEAR, 0);
        const u32 rp = guest(100);
        r.graphics.init_rastport(rp);
        r.put32(rp + rp_BitMap, bitmap);
        r.graphics.set_pens(rp, pen, 0, 0);
        r.graphics.rect_fill(rp, 0, 0, width - 1, height - 1);
        CHECK(r.exec.open_library("images/bitmap.image", 0) != 0);
        return make(classes.bitmap.BITMAP_GetClass(), {{BITMAP_BitMap, bitmap},
                                                       {BITMAP_Width, static_cast<u32>(width)},
                                                       {BITMAP_Height, static_cast<u32>(height)}});
    }
    u32 create(TagList tags) {
        tags.insert(tags.begin(), {{GA_ID, 7},
                                   {GA_RelVerify, 1},
                                   {ICA_TARGET, ICTARGET_IDCMP},
                                   {LISTBROWSER_Labels, nodes}});
        return make(lb.LISTBROWSER_GetClass(), tags);
    }
    void show(const TagList& tags, i32 width = 300, i32 height = 160) {
        for (const Tag& t : tags) {
            titled = t.tag == LISTBROWSER_ColumnTitles ? t.data != 0 : titled;
        }
        open_window(width, height, kIdcmp);
        browser = create(tags);
        root = column({{LAYOUT_AddChild, browser}});
        attach(root);
        drain();
    }
    void drain() {
        while (next().cls != 0) {
        }
    }
    // The middle of a place in the box counted from the top, and of a title.
    i32 row_y(u32 place) {
        const i32 edge = sombrero::frame_edges(sombrero::Frame::Field).top;
        return top(browser) + edge + (titled ? 12 : 0) + static_cast<i32>(place) * row_height +
               row_height / 2;
    }
    i32 title_y() { return top(browser) + 6; }
    i32 column_x(i32 x) { return left(browser) + 3 + x; }
    void click_row(u32 place, i32 x = 60) {
        press(column_x(x), row_y(place));
        release(column_x(x), row_y(place));
    }
    void shifted(bool on) { r.intuition.set_qualifier(on ? 1 : 0); }
    // The last IDCMP_IDCMPUPDATE that tells of a choice.
    Message update() {
        Message m;
        for (Message n = next(); n.cls != 0; n = next()) {
            m = n.cls == IDCMP_IDCMPUPDATE && n.tag(LISTBROWSER_RelEvent) != kNone ? n : m;
        }
        return m;
    }
    Message gadget_up() {
        Message m;
        for (Message n = next(); n.cls != 0; n = next()) {
            m = n.cls == IDCMP_GADGETUP ? n : m;
        }
        return m;
    }
    u32 with_info(const TagList& tags) {
        const u32 info = r.intuition.make_gadget_info(window);
        const u32 count = set(browser, tags, info);
        r.intuition.free_gadget_info(info);
        return count;
    }
    u32 method(std::initializer_list<u32> longs) {
        const u32 info = r.intuition.make_gadget_info(window);
        std::vector<u32> all(longs);
        all[1] = info;
        const u32 result = boopsi().send(boopsi().class_of(browser), browser, all.data(),
                                         static_cast<u32>(all.size()));
        r.intuition.free_gadget_info(info);
        return result;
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
    // What was drawn piece by piece is what a whole drawing gives.
    void drawn_well() {
        const std::vector<u8> before = picture();
        r.intuition.refresh_glist(root, window, 1);
        CHECK(picture() == before);
    }
};

void nodes_keep_their_attributes() {
    ListRig s;
    const u32 number = s.guest(4);
    s.r.put32(number, 0u - 1234);
    const u32 text = s.str("A text");
    const u32 node = s.node(3, {{LBNA_UserData, 0x12345678},
                                {LBNA_Priority, 5},
                                {LBNA_Flags, LBFLG_READONLY | LBFLG_CUSTOMPENS},
                                {LBNCA_Text, text},
                                {LBNA_Column, 1},
                                {LBNCA_Integer, number},
                                {LBNCA_HorizJustify, LCJ_RIGHT},
                                {LBNCA_FGPen, 3},
                                {LBNA_Column, 2},
                                {LBNCA_CopyText, 1},
                                {LBNCA_SoftStyle, FSF_BOLD},
                                {LBNCA_Text, text}});
    CHECK_EQ(s.r.get8(node + LN_PRI), 5u);
    CHECK_EQ(s.value(node, LBNA_UserData), 0x12345678u);
    CHECK_EQ(s.value(node, LBNA_NumColumns), 3u);
    CHECK_EQ(s.value(node, LBNA_Flags), LBFLG_READONLY | LBFLG_CUSTOMPENS);
    CHECK_EQ(s.value(node, LBNA_Generation), 1u);
    CHECK_EQ(s.value(node, LBNCA_Text, 0), text);
    CHECK_EQ(s.value(node, LBNCA_Integer, 1), number);
    CHECK_EQ(s.value(node, LBNCA_HorizJustify, 1), LCJ_RIGHT);
    CHECK_EQ(s.value(node, LBNCA_VertJustify, 1), LRJ_CENTER);
    CHECK_EQ(s.value(node, LBNCA_FGPen, 1), 3u);
    CHECK_EQ(s.value(node, LBNCA_SoftStyle, 2), u32{FSF_BOLD});
    // A copy is another string of the same letters, and may be set to itself.
    const u32 copy = s.value(node, LBNCA_Text, 2);
    CHECK(copy != text && copy != 0);
    CHECK_EQ(s.r.get8(copy + 5), u32{'t'});
    s.change(node, {{LBNA_Column, 2}, {LBNCA_Text, copy + 2}});
    CHECK_EQ(s.r.get8(s.value(node, LBNCA_Text, 2)), u32{'t'});
    // A cell shows one thing.
    s.change(node, {{LBNCA_Integer, number}});
    CHECK_EQ(s.value(node, LBNCA_Text), 0u);
    s.change(node, {{LBNCA_CopyInteger, 1}, {LBNCA_Integer, number}});
    CHECK(s.value(node, LBNCA_Integer) != number);
    CHECK_EQ(s.r.get32(s.value(node, LBNCA_Integer)), 0u - 1234);
    s.change(node, {{LBNA_CheckBox, 1}, {LBNA_Checked, 1}, {LBNA_Selected, 1}});
    CHECK_EQ(s.value(node, LBNA_Checked), 1u);
    CHECK_EQ(s.value(node, LBNA_Selected), 1u);
    // Columns there are none of are let be, as are other addresses.
    s.change(node, {{LBNA_Column, 3}, {LBNCA_Text, 1}});
    CHECK_EQ(s.value(node, LBNCA_Text, 3), kNone);
    CHECK_EQ(s.value(node, 0x80012345), kNone);
    for (const u32 wild : {0u, 1u, 2u, s.nodes, 0xFFFFFF00u}) {
        s.change(wild, {{LBNA_UserData, 1}});
        CHECK_EQ(s.value(wild, LBNA_UserData), kNone);
        s.lb.FreeListBrowserNode(wild);
        s.lb.FreeListBrowserList(wild == s.nodes ? 0 : wild);
        s.lb.ShowListBrowserNodeChildren(wild, 1);
        s.lb.HideListBrowserNodeChildren(wild);
        s.lb.ShowAllListBrowserChildren(wild);
        s.lb.HideAllListBrowserChildren(wild);
        s.lb.ListBrowserSelectAll(wild);
        s.lb.ListBrowserClearAll(wild);
    }
    s.lb.FreeListBrowserList(s.nodes);
    CHECK_EQ(s.r.get32(s.nodes), s.nodes + LH_TAIL);
    CHECK_EQ(s.r.get32(s.nodes + LH_TAILPRED), s.nodes);
    s.lb.FreeListBrowserNode(node);
}

void nodes_can_be_large_and_from_a_pool() {
    ListRig s;
    const u32 pool = s.r.exec.create_pool(MEMF_PUBLIC, 4096, 2048);
    CHECK(pool != 0);
    const u32 node = s.node(1, {{LBNA_MemPool, pool},
                                {LBNA_NodeSize, 40},
                                {LBNA_NumColumns, 4},
                                {LBNA_Column, 3},
                                {LBNCA_CopyText, 1},
                                {LBNCA_MaxChars, 30},
                                {LBNCA_Text, s.str("Pool")}});
    CHECK_EQ(s.value(node, LBNA_NumColumns), 4u);
    for (u32 i = 14; i < 40; ++i) {
        CHECK_EQ(s.r.get8(node + i), 0u);
    }
    s.lb.FreeListBrowserNode(node);
    CHECK_EQ(s.value(node, LBNA_NumColumns), kNone);
    s.r.exec.delete_pool(pool);
    CHECK_EQ(s.lb.AllocListBrowserNodeA(1, s.list({{LBNA_NodeSize, 0x7FFFFFFF}})), 0u);
    CHECK_EQ(s.lb.AllocListBrowserNodeA(0xFFFF, s.list({{LBNA_NodeSize, 0xFFFFFF}})), 0u);
}

void columns_keep_their_attributes() {
    ListRig s;
    const u32 title = s.str("Address");
    const u32 info = s.lb.AllocLBColumnInfoA(
        2, s.list({{LBCIA_Title, title},
                   {LBCIA_Weight, 30},
                   {LBCIA_DraggableSeparator, 1},
                   {LBCIA_Column, 1},
                   {LBCIA_CopyTitle, 1},
                   {LBCIA_Title, title},
                   {LBCIA_Width, 55},
                   {LBCIA_Separator, 0},
                   {LBCIA_AutoSort, 1},
                   {LBCIA_SortDirection, LBMSORT_REVERSE},
                   {LBCIA_HorizJustify, LCJ_RIGHT},
                   {LBCIA_UserData, 77}}));
    CHECK(info != 0);
    CHECK_EQ(s.info_value(info, LBCIA_Title), title);
    CHECK_EQ(s.info_value(info, LBCIA_Weight), 30u);
    CHECK_EQ(s.info_value(info, LBCIA_Width), 0u);
    CHECK_EQ(s.info_value(info, LBCIA_Separator), 1u);
    CHECK_EQ(s.info_value(info, LBCIA_DraggableSeparator), 1u);
    CHECK_EQ(s.info_value(info, LBCIA_Sortable), 0u);
    CHECK(s.info_value(info, LBCIA_Title, 1) != title);
    CHECK_EQ(s.info_value(info, LBCIA_Width, 1), 55u);
    CHECK_EQ(s.info_value(info, LBCIA_Separator, 1), 0u);
    CHECK_EQ(s.info_value(info, LBCIA_Sortable, 1), 1u);
    CHECK_EQ(s.info_value(info, LBCIA_AutoSort, 1), 1u);
    CHECK_EQ(s.info_value(info, LBCIA_SortDirection, 1), LBMSORT_REVERSE);
    CHECK_EQ(s.info_value(info, LBCIA_HorizJustify, 1), LCJ_RIGHT);
    CHECK_EQ(s.info_value(info, LBCIA_UserData, 1), 77u);
    CHECK_EQ(s.info_value(info, LBCIA_Title, 2), kNone);
    const u32 store = s.guest(8);
    CHECK_EQ(s.lb.GetLBColumnInfoAttrsA(info, s.list({{LBCIA_Title, store},
                                                      {0x80001234, store},
                                                      {LBCIA_Flags, store + 4}})),
             2u);
    CHECK_EQ(s.lb.SetLBColumnInfoAttrsA(info, s.list({{LBCIA_Weight, 40}})), 1u);
    CHECK_EQ(s.lb.SetLBColumnInfoAttrsA(info, s.list({{LBCIA_Column, 9}})), 0u);
    CHECK_EQ(s.lb.SetLBColumnInfoAttrsA(0, 0), 0u);
    CHECK_EQ(s.lb.GetLBColumnInfoAttrsA(0, 0), 0u);
    s.lb.FreeLBColumnInfo(0);
    s.lb.FreeLBColumnInfo(info);
    s.lb.FreeLBColumnInfo(info);
    CHECK_EQ(s.info_value(info, LBCIA_Title), kNone);
    CHECK_EQ(s.lb.AllocLBColumnInfoA(0, 0), 0u);
}

void a_program_calls_the_functions() {
    ListRig s;
    const auto call = [&](u32 lvo, u32 d0, u32 a0, u32 a1) {
        s.r.cpu().d[0] = d0;
        s.r.cpu().a[0] = a0;
        s.r.cpu().a[1] = a1;
        CHECK_EQ(s.r.call_at(s.base, lvo), ExitReason::Halt);
        return s.r.cpu().d[0];
    };
    CHECK_EQ(call(30, 0, 0, 0), s.lb.class_ptr());
    const u32 node = call(36, 2, s.list({{LBNA_UserData, 42}, {LBNA_Generation, 1},
                                         {LBNA_Flags, LBFLG_HASCHILDREN}}), 0);
    s.append(node);
    const u32 child = call(36, 2, s.list({{LBNA_Generation, 2}, {LBNA_Flags, LBFLG_HIDDEN}}), 0);
    s.append(child);
    call(48, 0, node, s.list({{LBNA_UserData, 43}}));
    const u32 storage = s.guest(4);
    call(54, 0, node, s.list({{LBNA_UserData, storage}}));
    CHECK_EQ(s.r.get32(storage), 43u);
    call(60, 0, s.nodes, 0);
    CHECK(s.choice() == "XX");
    call(120, 0, s.nodes, 0);
    CHECK(s.choice() == "..");
    call(66, 1, node, 0);
    CHECK_EQ(s.value(child, LBNA_Flags), 0u);
    CHECK_EQ(s.value(node, LBNA_Flags), LBFLG_HASCHILDREN | LBFLG_SHOWCHILDREN);
    call(72, 0, node, 0);
    CHECK_EQ(s.value(child, LBNA_Flags), LBFLG_HIDDEN);
    call(78, 0, s.nodes, 0);
    CHECK_EQ(s.value(child, LBNA_Flags), 0u);
    call(84, 0, s.nodes, 0);
    CHECK_EQ(s.value(node, LBNA_Flags), LBFLG_HASCHILDREN);
    const u32 info = call(96, 1, s.list({{LBCIA_Weight, 12}}), 0);
    CHECK_EQ(call(102, 0, s.list({{LBCIA_UserData, 5}}), info), 1u);
    CHECK_EQ(call(108, 0, s.list({{LBCIA_UserData, storage}}), info), 1u);
    CHECK_EQ(s.r.get32(storage), 5u);
    call(114, 0, info, 0);
    CHECK_EQ(s.info_value(info, LBCIA_Weight), kNone);
    call(42, 0, node, 0);
    CHECK_EQ(s.value(node, LBNA_UserData), kNone);
    s.r.put32(s.nodes, child);
    s.r.put32(child + LN_PRED, s.nodes);
    call(90, 0, s.nodes, 0);
    CHECK_EQ(s.value(child, LBNA_UserData), kNone);
}

// Four columns as a browser's history has them.
u32 four_columns(ListRig& s, const TagList& more = {}) {
    TagList tags = {{LBCIA_Column, 0}, {LBCIA_Title, s.str("Title")}, {LBCIA_Weight, 40},
                    {LBCIA_DraggableSeparator, 1}, {LBCIA_Separator, 1}, {LBCIA_SortArrow, 1},
                    {LBCIA_Sortable, 1},
                    {LBCIA_Column, 1}, {LBCIA_Title, s.str("Size")}, {LBCIA_Weight, 20},
                    {LBCIA_DraggableSeparator, 1}, {LBCIA_HorizJustify, LCJ_RIGHT},
                    {LBCIA_Column, 2}, {LBCIA_Title, s.str("Kind")}, {LBCIA_Weight, 20},
                    {LBCIA_Column, 3}, {LBCIA_Title, s.str("Note")}, {LBCIA_Weight, 20}};
    tags.insert(tags.end(), more.begin(), more.end());
    const u32 info = s.lb.AllocLBColumnInfoA(4, s.list(tags));
    CHECK(info != 0);
    return info;
}

void fill_all_kinds(ListRig& s) {
    const u32 number = s.guest(4);
    s.r.put32(number, 48213);
    const u32 icon = s.image(6, 9, 7);
    s.node(4, {{LBNCA_Text, s.str("Plain")}, {LBNA_Column, 1}, {LBNCA_Integer, number},
               {LBNCA_HorizJustify, LCJ_RIGHT}, {LBNA_Column, 2}, {LBNCA_Image, icon},
               {LBNA_Column, 3}, {LBNCA_Text, s.str("Right")}, {LBNCA_HorizJustify, LCJ_RIGHT}});
    s.node(4, {{LBNCA_Text, s.str("Chosen row")}, {LBNA_Selected, 1}, {LBNA_Column, 1},
               {LBNCA_Integer, number}, {LBNA_Column, 2}, {LBNCA_Image, icon},
               {LBNCA_HorizJustify, LCJ_CENTER}});
    s.node(4, {{LBNCA_Text, s.str("Bold one")}, {LBNCA_SoftStyle, FSF_BOLD}, {LBNA_Column, 2},
               {LBNCA_Text, s.str("Italic")}, {LBNCA_SoftStyle, FSF_ITALIC}, {LBNA_Column, 3},
               {LBNCA_Text, s.str("Line")}, {LBNCA_SoftStyle, FSF_UNDERLINED}});
    s.node(4, {{LBNA_Flags, LBFLG_CUSTOMPENS | LBFLG_READONLY}, {LBNCA_Text, s.str("Coloured")},
               {LBNCA_FGPen, 2}, {LBNCA_BGPen, 3}});
    s.node(4, {{LBNCA_Text, s.str("Checked")}, {LBNA_CheckBox, 1}, {LBNA_Checked, 1}});
    s.node(4, {{LBNCA_Text, s.str("Unchecked and rather long")}, {LBNA_CheckBox, 1}});
    s.node(4, {{LBNCA_Text, s.str("Words that wrap in their column")}, {LBNCA_WordWrap, 1}});
    s.node(4, {{LBNCA_Text, s.str("Large")}, {LBNA_Column, 1}, {LBNCA_Image, s.image(4, 20, 18)}});
    for (u32 i = 0; i < 12; ++i) {
        s.node(4, {{LBNCA_Text, s.str(("Row " + std::to_string(i)).c_str())}});
    }
}

const char* const kThemes[] = {"workbench", "hombre", "os4", "elementary"};
constexpr chrome::Theme kThemeIds[] = {chrome::Theme::Workbench31, chrome::Theme::Hombre,
                                       chrome::Theme::OS4, chrome::Theme::Elementary};

void every_theme_draws_the_rows() {
    for (const u32 depth : {2u, 8u}) {
        for (u32 theme = 0; theme < 4; ++theme) {
            chrome::set_theme(kThemeIds[theme]);
            ListRig s(depth);
            fill_all_kinds(s);
            s.show({{LISTBROWSER_ColumnInfo, four_columns(s)},
                    {LISTBROWSER_ColumnTitles, 1},
                    {LISTBROWSER_HorizontalProp, 1},
                    {LISTBROWSER_WrapText, 1},
                    {LISTBROWSER_Selected, 1},
                    {LISTBROWSER_SortColumn, 0}},
                   360, 200);
            const std::string name = std::string("list_") + kThemes[theme] + "_" +
                                     std::to_string(1u << depth);
            s.save(name.c_str());
            s.drawn_well();
            const std::vector<u8> first = s.picture();
            s.with_info({{LISTBROWSER_Striping, LBS_ROWS}, {LISTBROWSER_HorizSeparators, 1}});
            CHECK(s.picture() != first);
            s.with_info({{GA_Disabled, 1}});
            s.save((name + "_off").c_str());
            s.drawn_well();
        }
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

void a_tree_opens_and_closes() {
    ListRig s;
    const auto add = [&](const char* text, u32 generation, u32 flags) {
        s.text(text, {{LBNA_Generation, generation}, {LBNA_Flags, flags}});
    };
    add("One", 1, LBFLG_HASCHILDREN | LBFLG_SHOWCHILDREN);
    add("Two", 2, LBFLG_HASCHILDREN);
    add("Three", 3, 0);
    add("Four", 2, 0);
    add("Five", 1, LBFLG_HASCHILDREN | LBFLG_READONLY);
    add("Six", 2, LBFLG_HIDDEN);
    s.show({{LISTBROWSER_Hierarchical, 1}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalNodes), 6u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalVisibleNodes), 4u);
    s.save("list_tree");
    // The arrow of the second row, one generation further in.
    s.press(s.column_x(2 + 12 + 5), s.row_y(1));
    s.release(s.column_x(2 + 12 + 5), s.row_y(1));
    ReactionRig::Message m = s.update();
    CHECK_EQ(m.tag(LISTBROWSER_RelEvent), LBRE_SHOWCHILDREN);
    CHECK_EQ(m.tag(LISTBROWSER_CursorNode), s.made[1]);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalVisibleNodes), 5u);
    s.drawn_well();
    // A choice counts the hidden ones too.
    s.click_row(4);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), kMinusOne);
    s.click_row(4, 7);
    CHECK_EQ(s.gadget_up().id, 7u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_RelEvent), LBRE_SHOWCHILDREN);
    s.click_row(5);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 5u);
    // Closing one hides all below it, and opens as it was.
    s.click_row(0, 7);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_RelEvent), LBRE_HIDECHILDREN);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalVisibleNodes), 3u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 5u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_SelectedNode), s.made[5]);
    s.click_row(0, 7);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalVisibleNodes), 6u);
    CHECK_EQ(s.method({LBM_HIDECHILDREN, 0, 0, 0xFFFF0000}), 1u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalVisibleNodes), 2u);
    CHECK_EQ(s.method({LBM_SHOWCHILDREN, 0, 0, 0x00020000}), 1u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalVisibleNodes), 5u);
    CHECK_EQ(s.method({LBM_SHOWCHILDREN, 0, s.made[1], 0xFFFF0000}), 1u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalVisibleNodes), 6u);
    CHECK_EQ(s.method({LBM_SHOWCHILDREN, 0, s.nodes, 0}), 0u);
    s.drawn_well();
    // Nodes sort among those with the same parent.
    CHECK_EQ(s.method({LBM_SORT, 0, 0, LBMSORT_FORWARD, 0}), 1u);
    CHECK(s.order() == "Five Six One Four Two Three ");
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 1u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_SelectedNode), s.made[5]);
    s.drawn_well();
}

void a_row_is_chosen() {
    ListRig s;
    s.texts(5);
    s.change(s.made[3], {{LBNA_Flags, LBFLG_READONLY}});
    s.show({});
    s.click_row(1);
    ReactionRig::Message m = s.next();
    CHECK_EQ(m.cls, IDCMP_IDCMPUPDATE);
    CHECK_EQ(m.tag(GA_ID), 7u);
    CHECK_EQ(m.tag(LISTBROWSER_Selected), 1u);
    CHECK_EQ(m.tag(LISTBROWSER_SelectedNode), s.made[1]);
    CHECK_EQ(m.tag(LISTBROWSER_RelEvent), LBRE_NORMAL);
    m = s.next();
    CHECK_EQ(m.cls, IDCMP_GADGETUP);
    CHECK_EQ(m.code, 1u);
    CHECK(s.choice() == ".X...");
    s.drawn_well();
    // Another row takes the choice over, one that is fixed or none at all
    // leaves it as it is.
    s.click_row(2);
    CHECK(s.choice() == "..X..");
    s.drain();
    s.click_row(3);
    s.click_row(8);
    CHECK_EQ(s.next().cls, 0u);
    CHECK(s.choice() == "..X..");
    // Twice on the same one, soon enough.
    s.click_row(4);
    CHECK_EQ(s.gadget_up().code, 4u);
    s.click_row(4);
    CHECK_EQ(s.update().tag(LISTBROWSER_RelEvent), LBRE_DOUBLECLICK);
    s.click_row(4);
    CHECK_EQ(s.update().tag(LISTBROWSER_RelEvent), LBRE_NORMAL);
    g_now += 5000000;
    s.click_row(4);
    CHECK_EQ(s.update().tag(LISTBROWSER_RelEvent), LBRE_NORMAL);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_MouseY),
             static_cast<u32>(s.row_y(4) - s.top(s.browser)));
    // A program chooses.
    s.with_info({{LISTBROWSER_Selected, 0}});
    CHECK(s.choice() == "X....");
    s.with_info({{LISTBROWSER_SelectedNode, s.made[2]}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 2u);
    s.with_info({{LISTBROWSER_Selected, kMinusOne}});
    CHECK(s.choice() == ".....");
    CHECK_EQ(s.get(s.browser, LISTBROWSER_SelectedNode), 0u);
    const std::vector<u8> none = s.picture();
    s.with_info({{LISTBROWSER_Selected, 1}, {LISTBROWSER_ShowSelected, 0}});
    CHECK(s.picture() == none);
    // The right button gives a press up.
    s.drain();
    s.press(s.column_x(60), s.row_y(1));
    s.r.intuition.pointer_event(80, 20 + s.row_y(1), 3, 2, 0, true);
    s.release(s.column_x(60), s.row_y(1));
    CHECK_EQ(s.gadget_up().cls, 0u);
    // Read-only or disabled there is nothing to choose.
    s.with_info({{GA_ReadOnly, 1}});
    s.click_row(0);
    s.with_info({{GA_ReadOnly, 0}, {GA_Disabled, 1}});
    s.click_row(0);
    CHECK_EQ(s.gadget_up().cls, 0u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 1u);
}

void many_rows_are_chosen() {
    ListRig s;
    s.texts(6);
    s.change(s.made[4], {{LBNA_Flags, LBFLG_READONLY}});
    s.show({{LISTBROWSER_MultiSelect, 1}});
    s.click_row(0);
    s.click_row(2);
    CHECK(s.choice() == "..X...");
    s.shifted(true);
    s.click_row(0);
    CHECK(s.choice() == "X.X...");
    s.click_row(2);
    CHECK(s.choice() == "X.....");
    CHECK_EQ(s.get(s.browser, LISTBROWSER_NumSelected), 1u);
    s.shifted(false);
    s.drawn_well();
    // A drag chooses all it passes, but not what cannot be chosen.
    s.press(s.column_x(60), s.row_y(1));
    s.pointer(s.column_x(60), s.row_y(5), true, false, false);
    CHECK(s.choice() == ".XXX.X");
    s.pointer(s.column_x(60), s.row_y(2), true, false, false);
    CHECK(s.choice() == ".XX...");
    s.release(s.column_x(60), s.row_y(2));
    CHECK_EQ(s.get(s.browser, LISTBROWSER_NumSelected), 2u);
    s.drawn_well();
    // Without a shift key when the choice persists; the drag does what the
    // press did.
    s.with_info({{LISTBROWSER_PersistSelect, 1}});
    g_now += 5000000;
    s.press(s.column_x(60), s.row_y(1));
    s.pointer(s.column_x(60), s.row_y(3), true, false, false);
    s.release(s.column_x(60), s.row_y(3));
    CHECK(s.choice() == "......");
    s.press(s.column_x(60), s.row_y(3));
    s.pointer(s.column_x(60), s.row_y(5), true, false, false);
    s.release(s.column_x(60), s.row_y(5));
    CHECK(s.choice() == "...X.X");
    s.drawn_well();
    s.lb.ListBrowserSelectAll(s.nodes);
    CHECK(s.choice() == "XXXX.X");
}

void a_drag_scrolls_past_the_edge() {
    ListRig s;
    s.texts(40);
    s.show({{LISTBROWSER_MultiSelect, 1}});
    const u32 shown = s.get(s.browser, LISTBROWSER_VPropVisible);
    CHECK(shown > 5 && shown < 25);
    const i32 below = s.top(s.browser) + s.height(s.browser) + 3;
    s.press(s.column_x(60), s.row_y(2));
    s.pointer(s.column_x(60), below, true, false, false);
    s.tick(4);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 5u);
    s.release(s.column_x(60), below);
    const u32 count = s.get(s.browser, LISTBROWSER_NumSelected);
    CHECK(count >= 5 + shown - 2);
    s.drawn_well();
}

void checks_are_turned() {
    ListRig s;
    s.row_height = 11;
    s.text("One", {{LBNA_CheckBox, 1}});
    s.text("Two", {{LBNA_CheckBox, 1}, {LBNA_Flags, LBFLG_READONLY}});
    s.show({});
    s.click_row(0, 8);
    CHECK_EQ(s.update().tag(LISTBROWSER_RelEvent), LBRE_CHECKED);
    CHECK_EQ(s.value(s.made[0], LBNA_Checked), 1u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), kMinusOne);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_CursorNode), s.made[0]);
    s.drawn_well();
    s.click_row(0, 8);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_RelEvent), LBRE_UNCHECKED);
    s.click_row(1, 8);
    CHECK_EQ(s.value(s.made[1], LBNA_Checked), 0u);
    s.click_row(0, 40);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 0u);
}

void the_bars_scroll() {
    ListRig s;
    s.texts(100);
    s.show({{LISTBROWSER_HorizontalProp, 1}, {LISTBROWSER_VirtualWidth, 700}});
    const u32 shown = s.get(s.browser, LISTBROWSER_VPropVisible);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_VPropTotal), 100u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_HPropTotal), 700u);
    const i32 bar_x = s.left(s.browser) + s.width(s.browser) - 2 - 8;
    const i32 down = s.top(s.browser) + s.height(s.browser) - 2 - 16 - 6;
    s.press(bar_x, down);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 1u);
    ReactionRig::Message m = s.next();
    CHECK_EQ(m.tag(LISTBROWSER_Top), 1u);
    CHECK_EQ(m.tag(LISTBROWSER_VPropVisible), shown);
    s.tick(8);
    CHECK(s.get(s.browser, LISTBROWSER_Top) > 4);
    s.release(bar_x, down);
    CHECK_EQ(s.gadget_up().cls, 0u);
    s.drawn_well();
    // The knob follows the pointer, and so do the rows.
    s.with_info({{LISTBROWSER_Top, 0}});
    s.press(bar_x, s.top(s.browser) + 8);
    s.pointer(bar_x, down - 30, true, false, false);
    CHECK(s.get(s.browser, LISTBROWSER_Top) > 50);
    s.release(bar_x, down - 30);
    s.drawn_well();
    const i32 bar_y = s.top(s.browser) + s.height(s.browser) - 2 - 8;
    const i32 right = s.left(s.browser) + s.width(s.browser) - 2 - 16 - 6;
    s.press(right, bar_y);
    s.release(right, bar_y);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Left), 8u);
    s.drawn_well();
    // A program scrolls.
    s.with_info({{LISTBROWSER_Top, 1000}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 100 - shown);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Bottom), 99u);
    s.with_info({{LISTBROWSER_Position, LBP_LINEUP}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 99 - shown);
    s.with_info({{LISTBROWSER_Position, LBP_PAGEUP}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 99 - 2 * shown);
    s.with_info({{LISTBROWSER_MakeVisible, 3}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 3u);
    s.with_info({{LISTBROWSER_MakeNodeVisible, s.made[60]}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 61 - shown);
    s.with_info({{LISTBROWSER_Position, LBP_RIGHTEDGE}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Left) + s.get(s.browser, LISTBROWSER_HPropVisible),
             700u);
    s.drawn_well();
    s.with_info({{LISTBROWSER_Position, LBP_TOP}});
    s.drain();
    s.wheel(60, s.row_y(2), -1);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 3u);
    CHECK_EQ(s.next().tag(LISTBROWSER_Top), 3u);
    s.with_info({{LISTBROWSER_AutoWheel, 0}});
    s.drain();
    s.wheel(60, s.row_y(2), -1);
    CHECK_EQ(s.next().cls, IDCMP_RAWKEY);
    // Before there is a window to draw in.
    ListRig early;
    early.texts(30);
    early.show({{LISTBROWSER_Top, 12}, {LISTBROWSER_Selected, 14}});
    CHECK_EQ(early.get(early.browser, LISTBROWSER_Top), 12u);
    CHECK(early.chosen(14));
}

void titles_are_clicked_and_dragged() {
    ListRig s;
    for (const char* name : {"pear", "Apple", "fig", "Cherry", "apples"}) {
        s.text(name);
    }
    const u32 info = four_columns(s, {{LBCIA_Column, 0}, {LBCIA_AutoSort, 1}});
    s.show({{LISTBROWSER_ColumnInfo, info},
            {LISTBROWSER_ColumnTitles, 1},
            {LISTBROWSER_Selected, 2},
            {LISTBROWSER_SortColumn, 0}},
           360);
    CHECK(s.order() == "Apple apples Cherry fig pear ");
    CHECK_EQ(s.get(s.browser, LISTBROWSER_SelectedNode), s.made[2]);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 3u);
    const std::vector<u8> forward = s.picture();
    s.press(s.column_x(20), s.title_y());
    CHECK(s.picture() != forward);
    // Let go elsewhere it was no click.
    s.pointer(s.column_x(20), 100, true, false, false);
    s.release(s.column_x(20), 100);
    CHECK_EQ(s.gadget_up().cls, 0u);
    CHECK(s.picture() == forward);
    s.press(s.column_x(20), s.title_y());
    s.release(s.column_x(20), s.title_y());
    ReactionRig::Message m = s.update();
    CHECK_EQ(m.tag(LISTBROWSER_RelEvent), LBRE_TITLECLICK);
    CHECK_EQ(m.tag(LISTBROWSER_RelColumn), 0u);
    CHECK(s.order() == "pear fig Cherry apples Apple ");
    CHECK_EQ(s.info_value(info, LBCIA_SortDirection), LBMSORT_REVERSE);
    s.drawn_well();
    // One that sorts nothing is not pressed, unless all of them are to be.
    const i32 kind = s.width(s.browser) * 7 / 10;
    s.press(kind, s.title_y());
    s.release(kind, s.title_y());
    CHECK_EQ(s.next().cls, 0u);
    s.with_info({{LISTBROWSER_TitleClickable, 1}});
    s.press(kind, s.title_y());
    s.release(kind, s.title_y());
    m = s.gadget_up();
    CHECK_EQ(m.cls, IDCMP_GADGETUP);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_RelColumn), 2u);
    // The first separator.
    const i32 inner = s.width(s.browser) - 6 - 16;
    const i32 line = s.column_x(inner * 40 / 100 - 1);
    s.press(line, s.title_y());
    s.pointer(line - 50, s.title_y(), true, false, false);
    s.release(line - 50, s.title_y());
    CHECK_EQ(s.update().tag(LISTBROWSER_RelEvent), LBRE_COLUMNADJUST);
    const u32 width = s.info_value(info, LBCIA_Width);
    CHECK_EQ(width, static_cast<u32>(inner * 40 / 100 - 50));
    CHECK_EQ(s.info_value(info, LBCIA_Width, 1), 0u);
    s.drawn_well();
    s.save("list_dragged");
    // The same description given again keeps it.
    const std::vector<u8> dragged = s.picture();
    s.with_info({{LISTBROWSER_ColumnInfo, info}});
    CHECK(s.picture() == dragged);
    // Sorted by a column that says nothing of it, the program asks.
    CHECK_EQ(s.method({LBM_SORT, 0, 0, LBMSORT_FORWARD, 0}), 1u);
    CHECK(s.order() == "Apple apples Cherry fig pear ");
}

void an_old_description_works() {
    ListRig s;
    s.node(2, {{LBNCA_Text, s.str("One")}, {LBNA_Column, 1}, {LBNCA_Text, s.str("Two")}});
    const u32 info = s.guest(30);
    const auto put = [&](u32 i, u32 width, const char* title, u32 flags) {
        s.r.put16(info + i * 10, width);
        s.r.put32(info + i * 10 + 2, title != nullptr ? s.str(title) : 0);
        s.r.put32(info + i * 10 + 6, flags);
    };
    put(0, 60, "First", CIF_FIXED | CIF_DRAGGABLE);
    put(1, 100, "Second", 0);
    put(2, 0xFFFF, "\xFF", 0xFFFFFFFF);
    s.show({{LISTBROWSER_ColumnInfo, info}, {LISTBROWSER_ColumnTitles, 1}});
    s.save("list_old");
    const i32 line = s.column_x(59);
    s.press(line, s.title_y());
    s.pointer(line + 20, s.title_y(), true, false, false);
    s.release(line + 20, s.title_y());
    CHECK_EQ(s.r.get16(info), 80u);
    CHECK_EQ(s.r.get32(info + 6), CIF_FIXED | CIF_DRAGGABLE);
    s.drawn_well();
    // As wide as what is in them, when asked.
    s.with_info({{LISTBROWSER_AutoFit, 1}, {LISTBROWSER_ColumnInfo, info}});
    s.drawn_well();
    s.save("list_fit");
    s.with_info({{LISTBROWSER_ColumnInfo, 0}});
    s.drawn_well();
    s.with_info({{LISTBROWSER_ColumnInfo, 0xFFFFFFF0}});
    s.drawn_well();
}

void the_list_is_changed_while_it_is_off() {
    ListRig s;
    s.texts(50);
    s.show({{LISTBROWSER_Top, 20}, {LISTBROWSER_ColumnInfo, four_columns(s)}});
    for (const u32 off : {kDetached, 0u}) {
        const std::vector<u8> before = s.picture();
        s.with_info({{LISTBROWSER_Labels, off}});
        CHECK(s.picture() == before);
        CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalNodes), 0u);
        s.texts(3, "New ");
        s.click_row(1);
        s.wheel(60, s.row_y(2), -1);
        s.with_info({{LISTBROWSER_Labels, s.nodes}});
        CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 20u);
        // The knob is smaller now.
        s.drawn_well();
    }
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalNodes), 56u);
    // With another list there is less to scroll.
    s.with_info({{LISTBROWSER_Labels, kDetached}});
    s.lb.FreeListBrowserList(s.nodes);
    s.made.clear();
    s.texts(2);
    s.with_info({{LISTBROWSER_Labels, s.nodes}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 0u);
    s.drawn_well();
    s.with_info({{LISTBROWSER_Labels, 0xFFFFFF00}});
    s.with_info({{LISTBROWSER_Labels, 1}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalNodes), 0u);
    // A list that runs in a circle ends.
    s.r.put32(s.made[1], s.made[0]);
    s.with_info({{LISTBROWSER_Labels, s.nodes}});
    CHECK(s.get(s.browser, LISTBROWSER_TotalNodes) < 10);
    s.with_info({{LISTBROWSER_Labels, kDetached}});
    s.lb.FreeListBrowserList(s.nodes);
}

void single_nodes_come_and_go() {
    ListRig s;
    s.texts(4);
    s.show({{LISTBROWSER_Selected, 2}});
    const auto add = [&](u32 after, const char* text) {
        return s.method({LBM_ADDNODE, 0, after, s.list({{LBNCA_Text, s.str(text)}})});
    };
    const u32 head = add(0, "Head");
    CHECK_EQ(s.r.get32(s.nodes), head);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 3u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_SelectedNode), s.made[2]);
    const u32 tail = add(s.made[3], "Tail");
    CHECK_EQ(s.r.get32(tail), s.nodes + LH_TAIL);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalNodes), 6u);
    s.drawn_well();
    s.click_row(5);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_SelectedNode), tail);
    CHECK_EQ(s.method({LBM_REMNODE, 0, s.made[0]}), 1u);
    CHECK_EQ(s.value(s.made[0], LBNA_NumColumns), kNone);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 4u);
    s.drawn_well();
    CHECK_EQ(s.method({LBM_EDITNODE, 0, s.made[1], s.list({{LBNCA_Text, s.str("Other")}})}), 1u);
    CHECK(s.order() == "Head Other Row 2 Row 3 Tail ");
    s.drawn_well();
    CHECK_EQ(s.method({LBM_REMNODE, 0, tail}), 1u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), kMinusOne);
    // Nodes of no list or of another one are let be.
    const u32 other = s.lb.AllocListBrowserNodeA(1, 0);
    for (const u32 wild : {0u, s.made[0], other, 0xFFFFFF00u}) {
        CHECK_EQ(s.method({LBM_REMNODE, 0, wild}), 0u);
        CHECK_EQ(s.method({LBM_EDITNODE, 0, wild, 0}), 0u);
    }
    CHECK_EQ(s.method({LBM_ADDNODE, 0, 0xFFFFFF00, 0}), 0u);
    s.with_info({{LISTBROWSER_Labels, kDetached}});
    CHECK_EQ(s.method({LBM_ADDNODE, 0, 0, 0}), 0u);
    CHECK_EQ(s.method({LBM_SORT, 0, 0, 0, 0}), 0u);
}

void the_keys_move_a_cursor() {
    ListRig s;
    s.texts(40);
    s.change(s.made[2], {{LBNA_CheckBox, 1}});
    s.show({});
    CHECK(s.classes.layout.ActivateLayoutGadget(s.root, s.window, 0, s.browser));
    s.drain();
    s.key(0x4D);
    s.key(0x4D);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_CursorSelect), 2u);
    CHECK_EQ(s.update().tag(LISTBROWSER_CursorNode), s.made[2]);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), kMinusOne);
    s.save("list_cursor");
    s.key(0x40);
    CHECK_EQ(s.update().tag(LISTBROWSER_RelEvent), LBRE_CHECKED);
    s.key(0x4C);
    s.key(0x40);
    ReactionRig::Message m = s.update();
    CHECK_EQ(m.tag(LISTBROWSER_RelEvent), LBRE_NORMAL);
    CHECK_EQ(m.tag(LISTBROWSER_Selected), 1u);
    s.key(0x44);
    CHECK_EQ(s.update().tag(LISTBROWSER_RelEvent), LBRE_DOUBLECLICK);
    s.key(0x71);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_CursorSelect), 39u);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Bottom), 39u);
    s.key(0x48);
    CHECK(s.get(s.browser, LISTBROWSER_CursorSelect) < 39);
    s.key(0x4C, 8);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Top), 0u);
    // The mouse chooses without taking the keys away.
    s.click_row(4);
    s.key(0x4D);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_CursorSelect), 5u);
    CHECK_EQ(s.gadget_up().cls, 0u);
    s.drawn_well();
    // Its frame goes where the pointer clicks, though the choice stays.
    s.click_row(4);
    s.drawn_well();
    s.key(0x4D);
    g_now += 5000000;
    s.click_row(4);
    s.drawn_well();
    s.key(0x45);
    s.key(0x4D);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_CursorSelect), 4u);
    s.drawn_well();
    // Among many the frame leaves a row whose choice stays.
    ListRig many;
    many.texts(8);
    many.show({{LISTBROWSER_MultiSelect, 1}, {LISTBROWSER_PersistSelect, 1}});
    CHECK(many.classes.layout.ActivateLayoutGadget(many.root, many.window, 0, many.browser));
    for (const u32 place : {5u, 2u, 6u}) {
        many.click_row(place);
        many.drawn_well();
    }
    CHECK(many.choice() == "..X..XX.");
    // One that stays active keeps them after a click.
    ListRig stays;
    stays.texts(5);
    stays.show({{LISTBROWSER_StayActive, 1}});
    stays.click_row(1);
    CHECK_EQ(stays.update().tag(LISTBROWSER_Selected), 1u);
    CHECK_EQ(stays.gadget_up().cls, 0u);
    stays.key(0x4D);
    stays.key(0x40);
    CHECK_EQ(stays.update().tag(LISTBROWSER_Selected), 2u);
    // In a tree they open and close.
    ListRig tree;
    tree.text("One", {{LBNA_Flags, LBFLG_HASCHILDREN}});
    tree.text("Two", {{LBNA_Generation, 2}});
    tree.show({{LISTBROWSER_Hierarchical, 1}, {LISTBROWSER_StayActive, 1}});
    tree.click_row(0);
    tree.key(0x4E);
    CHECK_EQ(tree.get(tree.browser, LISTBROWSER_TotalVisibleNodes), 2u);
    tree.key(0x4F);
    CHECK_EQ(tree.update().tag(LISTBROWSER_RelEvent), LBRE_HIDECHILDREN);
    // Read-only, they scroll.
    ListRig only;
    only.texts(40);
    only.show({{GA_ReadOnly, 1}});
    only.classes.layout.ActivateLayoutGadget(only.root, only.window, 0, only.browser);
    only.key(0x4D);
    only.key(0x4D);
    CHECK_EQ(only.get(only.browser, LISTBROWSER_Top), 2u);
    only.key(0x40);
    CHECK_EQ(only.get(only.browser, LISTBROWSER_NumSelected), 0u);
}

// A hook with 68000 code of its own.
u32 make_hook(ListRig& s, std::initializer_list<u16> code) {
    const u32 at = s.guest(20 + static_cast<u32>(code.size()) * 2 + 8);
    s.r.put32(at + 8, at + 20);
    u32 to = at + 20;
    for (const u16 word : code) {
        s.r.put16(to, word);
        to += 2;
    }
    return at;
}

void hooks_draw_and_compare() {
    ListRig s;
    // addq.l #1,16(a0); move.l 20(a1),12(a0); moveq #0,d0; rts
    const u32 draw = make_hook(s, {0x52A8, 16, 0x2169, 20, 12, 0x7000, 0x4E75});
    s.node(1, {{LBNCA_RenderHook, draw}, {LBNCA_HookHeight, 30}});
    s.texts(3);
    s.show({});
    CHECK_EQ(s.r.get32(draw + 16), 1u);
    CHECK_EQ(s.r.get32(draw + 12), LBR_NORMAL);
    s.press(s.column_x(60), s.top(s.browser) + 20);
    s.release(s.column_x(60), s.top(s.browser) + 20);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 0u);
    CHECK_EQ(s.r.get32(draw + 16), 2u);
    CHECK_EQ(s.r.get32(draw + 12), LBR_SELECTED);
    // The row is as high as the hook asks.
    s.press(s.column_x(60), s.top(s.browser) + 2 + 30 + 4);
    s.release(s.column_x(60), s.top(s.browser) + 2 + 30 + 4);
    CHECK_EQ(s.get(s.browser, LISTBROWSER_Selected), 1u);
    // By the first letter alone, and what is alike stays as it was.
    ListRig t;
    for (const char* name : {"b1", "c1", "a1", "b2", "a2"}) {
        t.text(name);
    }
    t.show({});
    // movea.l 4(a1),a0; moveq #0,d0; move.b (a0),d0; movea.l 16(a1),a0;
    // moveq #0,d1; move.b (a0),d1; sub.l d1,d0; rts
    const u32 compare = make_hook(
        t, {0x2069, 4, 0x7000, 0x1010, 0x2069, 16, 0x7200, 0x1210, 0x9081, 0x4E75});
    CHECK_EQ(t.method({LBM_SORT, 0, 0, LBMSORT_FORWARD, compare}), 1u);
    CHECK(t.order() == "a1 a2 b1 b2 c1 ");
    CHECK_EQ(t.method({LBM_SORT, 0, 0, LBMSORT_REVERSE, compare}), 1u);
    CHECK(t.order() == "c1 b1 b2 a1 a2 ");
    t.drawn_well();
}

void numbers_sort_as_numbers() {
    ListRig s;
    const u32 values[] = {30, 0u - 5, 200, 7};
    for (const u32 v : values) {
        const u32 at = s.guest(4);
        s.r.put32(at, v);
        s.node(2, {{LBNA_Column, 1}, {LBNCA_Integer, at}});
    }
    s.show({});
    CHECK_EQ(s.method({LBM_SORT, 0, 1, LBMSORT_FORWARD, 0}), 1u);
    u32 at = s.nodes;
    for (const u32 i : {1u, 3u, 0u, 2u}) {
        at = s.r.get32(at);
        CHECK_EQ(at, s.made[i]);
    }
}


// An image that runs something in place of being drawn.
struct Meddler {
    ListRig* rig = nullptr;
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

void an_image_takes_the_browser_away() {
    for (u32 what = 0; what < 4; ++what) {
        ListRig s;
        Meddler m{&s, {}};
        const u32 cl = s.boopsi().make_native_class(
            "meddler", s.boopsi().find_class_named("imageclass"), 0, meddler_dispatch, &m);
        const u32 image = s.make(cl, {{IA_Width, 20}, {IA_Height, 20}});
        for (u32 i = 0; i < 4; ++i) {
            s.node(1, {{LBNCA_Image, image}});
        }
        s.show({});
        m.act = [&] {
            if (what == 0) {
                s.boopsi().dispose_object(s.browser);
            } else if (what == 1) {
                s.lb.FreeListBrowserList(s.nodes);
            } else if (what == 2) {
                s.set(s.browser, {{LISTBROWSER_Labels, kDetached}});
            } else {
                s.send(s.browser, {LBM_REMNODE, 0, s.made[1]});
            }
        };
        s.r.intuition.refresh_glist(s.root, s.window, 1);
        CHECK(!m.act);
        // The rows gathered before are not those of the list any more.
        CHECK_EQ(m.drawn, 0u);
        s.r.intuition.refresh_glist(s.root, s.window, 1);
    }
}

void a_hook_changes_the_list_while_it_sorts() {
    const auto high = [](u32 v) { return static_cast<u16>(v >> 16); };
    const auto low = [](u32 v) { return static_cast<u16>(v & 0xFFFF); };
    ListRig s;
    s.texts(6);
    s.show({});
    // move.l #tail,head; moveq #1,d0; rts
    const u32 tail = s.nodes + LH_TAIL;
    const u32 cut = make_hook(
        s, {0x23FC, high(tail), low(tail), high(s.nodes), low(s.nodes), 0x7001, 0x4E75});
    CHECK_EQ(s.method({LBM_SORT, 0, 0, 0, cut}), 0u);
    CHECK_EQ(s.r.get32(s.nodes), tail);
    s.with_info({{LISTBROWSER_Labels, s.nodes}});
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalNodes), 0u);
    // One that does away with the browser: addq.l #1,calls; move.l a6,-(sp);
    // movea.l #intuition,a6; movea.l #browser,a0; jsr DisposeObject(a6);
    // movea.l (sp)+,a6; moveq #0,d0; rts
    ListRig t;
    t.texts(6);
    t.show({});
    const u32 base = t.r.intuition.intuition_base();
    const u32 calls = t.guest(4);
    const u32 kill = make_hook(
        t, {0x52B9, high(calls), low(calls), 0x2F0E, 0x2C7C, high(base), low(base), 0x207C,
            high(t.browser), low(t.browser), 0x4EAE, 0xFD7E, 0x2C5F, 0x7000, 0x4E75});
    CHECK_EQ(t.method({LBM_SORT, 0, 0, 0, kill}), 0u);
    CHECK_EQ(t.r.get32(calls), 1u);
    CHECK(t.order() == "Row 0 Row 1 Row 2 Row 3 Row 4 Row 5 ");
}

// A subclass of it is another class to the program.
struct Sub {
    ListRig* rig = nullptr;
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
        for (u32 how = 0; how < 7; ++how) {
            ListRig s;
            s.titled = true;
            s.open_window(260, 160, kIdcmp);
            for (u32 i = 0; i < 40; ++i) {
                s.text("Node", {{LBNA_Flags, i == 0 ? LBFLG_HASCHILDREN : 0},
                                {LBNA_Generation, i == 0 ? 1u : 2u}});
            }
            Sub sub{&s};
            const u32 cl = s.boopsi().make_native_class(
                "mylistbrowser", s.lb.LISTBROWSER_GetClass(), 4, sub_dispatch, &sub);
            s.browser = s.make(cl, {{LISTBROWSER_Labels, s.nodes},
                                    {LISTBROWSER_Hierarchical, how == 1},
                                    {LISTBROWSER_ColumnInfo, four_columns(s)},
                                    {LISTBROWSER_ColumnTitles, 1},
                                    {LISTBROWSER_TitleClickable, 1},
                                    {LISTBROWSER_StayActive, how == 5},
                                    {ICA_TARGET, ICTARGET_IDCMP}});
            s.root = s.row({{LAYOUT_AddChild, s.browser}});
            s.attach(s.root);
            const i32 bar = s.left(s.browser) + s.width(s.browser) - 10;
            const i32 y = s.row_y(1);
            const i32 x = how == 1   ? s.column_x(7)
                          : how == 2 ? bar
                          : how == 3 ? s.column_x((s.width(s.browser) - 22) * 40 / 100 - 1)
                                     : s.column_x(40);
            const i32 at = how == 1 ? s.row_y(0) : how == 3 || how == 4 ? s.title_y() : y;
            sub.kill_on = method;
            if (how == 6) {
                s.wheel(x, y, -1);
                continue;
            }
            s.press(x, at);
            s.pointer(x + 6, at + 10, true, false, false);
            s.tick(5);
            s.pointer(x, at, true, false, false);
            s.release(x, at);
            s.key(0x4D);
            s.key(0x40);
        }
    }
}

void bad_messages_and_no_memory_do_no_harm() {
    ListRig s;
    s.texts(3);
    s.show({});
    constexpr u32 kNowhere = 0xFFFFFF00;
    for (const u32 method :
         {GM_RENDER, GM_LAYOUT, GM_HITTEST, GM_HELPTEST, GM_GOACTIVE, GM_HANDLEINPUT,
          GM_GOINACTIVE, GM_DOMAIN, GM_HANDLESCROLL, LBM_ADDNODE, LBM_REMNODE, LBM_EDITNODE,
          LBM_SORT, LBM_SHOWCHILDREN, LBM_HIDECHILDREN, OM_SET, OM_GET}) {
        s.send(s.browser, {method, 0, 0, 0, 0, 0, 0, 0});
        s.send(s.browser, {method, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere});
    }
    s.lb.FreeListBrowserList(s.nodes);
    s.made.clear();
    s.with_info({{LISTBROWSER_Labels, s.nodes}});
    // What is shown lies nowhere, or is as large as can be.
    s.node(1, {{LBNCA_Text, kNowhere}});
    s.node(1, {{LBNCA_Integer, kNowhere}});
    s.node(1, {{LBNCA_Image, kNowhere}, {LBNA_CheckBox, 1}});
    s.node(1, {{LBNCA_RenderHook, kNowhere}, {LBNCA_HookHeight, 0x7FFF}});
    s.node(1, {{LBNA_Generation, 0x7FFF}, {LBNCA_Text, s.str("Deep")}});
    s.node(1, {{LBNA_Generation, 0x8000}, {LBNCA_WordWrap, 1}, {LBNCA_Text, s.str("Deep")}});
    s.with_info({{LISTBROWSER_Labels, s.nodes},
                 {LISTBROWSER_Hierarchical, 1},
                 {LISTBROWSER_WrapText, 1},
                 {LISTBROWSER_ShowImage, kNowhere},
                 {LISTBROWSER_CheckImage, kNowhere},
                 {LISTBROWSER_VirtualWidth, 0x7FFF},
                 {LISTBROWSER_Spacing, 0x7FFF}});
    for (const u32 position : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 10u, 11u, 12u, 13u, 14u, 15u, 999u}) {
        s.with_info({{LISTBROWSER_Position, position}, {LISTBROWSER_Selected, position}});
    }
    s.with_info({{LISTBROWSER_Spacing, 0}, {LISTBROWSER_AutoFit, 1}, {LISTBROWSER_ColumnInfo, 0}});
    CHECK_EQ(s.method({LBM_SORT, 0, 5000, 0, 0}), 1u);
    CHECK_EQ(s.method({LBM_SORT, 0, 0, 7, kNowhere}) & ~1u, 0u);
    s.r.intuition.refresh_glist(s.root, s.window, 1);
    // Nodes that are freed while they are shown, which no program should do.
    s.lb.FreeListBrowserList(s.nodes);
    s.r.intuition.refresh_glist(s.root, s.window, 1);
    s.click_row(1);
    s.wheel(60, 60, -1);

    ListRig t;
    t.texts(30);
    t.show({{LISTBROWSER_ColumnInfo, four_columns(t)}, {LISTBROWSER_ColumnTitles, 1}});
    const u32 info = four_columns(t);
    const u32 tags = t.list({{LISTBROWSER_ColumnInfo, info}, {LISTBROWSER_Labels, t.nodes}});
    {
        const FailingMemory none(0);
        t.r.intuition.refresh_glist(t.root, t.window, 1);
        t.click_row(1);
        t.wheel(60, 60, -1);
        t.method({LBM_SORT, 0, 0, LBMSORT_REVERSE, 0});
        t.method({LBM_ADDNODE, 0, 0, 0});
        t.boopsi().set_attrs(t.browser, tags, 0);
        t.r.intuition.refresh_glist(t.root, t.window, 1);
        u32 made = 1;
        for (u32 i = 0; i < 80 && made != 0; ++i) {
            made = t.boopsi().new_object(t.lb.LISTBROWSER_GetClass(), 0, tags);
        }
        CHECK_EQ(made, 0u);
    }
    t.with_info({{LISTBROWSER_ColumnInfo, info}, {LISTBROWSER_Labels, t.nodes}});
    CHECK_EQ(t.get(t.browser, LISTBROWSER_TotalNodes), 31u);
    t.drawn_well();
}

void sizes_follow_what_is_in_it() {
    ListRig s;
    const auto limit = [&s](u32 browser, u32 which, u32 at) {
        const u32 msg = s.guest(gpd_Bytes);
        s.r.put32(msg, GM_DOMAIN);
        s.r.put32(msg + gpd_Which, which);
        s.boopsi().coerce_method(s.boopsi().class_of(browser), browser, msg);
        return static_cast<i32>(s.r.get16(msg + gpd_Domain + at));
    };
    const u32 plain = s.create({});
    const u32 high = s.create({{LISTBROWSER_MinVisible, 20}, {LISTBROWSER_ColumnTitles, 1}});
    CHECK_EQ(limit(high, GDOMAIN_MINIMUM, 6), 20 * 8 + 12 + 4);
    CHECK(limit(plain, GDOMAIN_MINIMUM, 6) < 60);
    CHECK(limit(plain, GDOMAIN_NOMINAL, 6) > limit(plain, GDOMAIN_MINIMUM, 6));
    CHECK(limit(plain, GDOMAIN_MAXIMUM, 6) > 10000);
}

void tens_of_thousands_of_nodes() {
    constexpr u32 kCount = 40000;
    ListRig s;
    const auto clock = [] { return std::chrono::steady_clock::now(); };
    const auto time = [&](const char* what, const std::function<void()>& run) {
        const auto from = clock();
        run();
        const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(clock() - from).count();
        std::printf("  %-28s %lld ms\n", what, static_cast<long long>(ms));
        // Many times what it takes; a loop inside a loop takes minutes.
        CHECK(ms < 10000);
    };
    const u32 chars = s.guest(12);
    const u32 tags = s.list({{LBNA_Generation, 1}, {LBNA_Flags, 0}, {LBNCA_CopyText, 1},
                             {LBNCA_Text, chars}});
    s.made.reserve(kCount);
    time("make", [&] {
        for (u32 i = 0; i < kCount; ++i) {
            s.r.str(chars, std::to_string(i * 7919u % 100003u).c_str());
            const bool parent = i % 10 == 0;
            s.r.put32(tags + 4, parent ? 1 : 2);
            s.r.put32(tags + 12, parent ? LBFLG_HASCHILDREN | LBFLG_SHOWCHILDREN : 0);
            s.append(s.lb.AllocListBrowserNodeA(1, tags));
        }
    });
    time("attach and draw", [&] { s.show({{LISTBROWSER_MultiSelect, 1}}); });
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalNodes), kCount);
    time("choose twenty times", [&] {
        for (u32 i = 0; i < 20; ++i) {
            s.click_row(i % 10);
        }
    });
    time("scroll two hundred times", [&] {
        for (u32 i = 0; i < 200; ++i) {
            s.with_info({{LISTBROWSER_Top, i * 199}});
        }
    });
    time("sort", [&] { CHECK_EQ(s.method({LBM_SORT, 0, 0, LBMSORT_FORWARD, 0}), 1u); });
    time("sort a tree", [&] {
        s.with_info({{LISTBROWSER_Hierarchical, 1}});
        CHECK_EQ(s.method({LBM_SORT, 0, 0, LBMSORT_REVERSE, 0}), 1u);
    });
    time("close and open all", [&] {
        s.method({LBM_HIDECHILDREN, 0, 0, 0xFFFF0000});
        s.method({LBM_SHOWCHILDREN, 0, 0, 0xFFFF0000});
    });
    CHECK_EQ(s.get(s.browser, LISTBROWSER_TotalVisibleNodes), kCount);
    s.drawn_well();
    s.with_info({{LISTBROWSER_Hierarchical, 0}});
    time("add five hundred", [&] {
        for (u32 i = 0; i < 500; ++i) {
            CHECK(s.method({LBM_ADDNODE, 0, s.r.get32(s.nodes + LH_TAILPRED), tags}) != 0);
        }
    });
    s.with_info({{LISTBROWSER_Labels, kDetached}});
    time("free", [&] { s.lb.FreeListBrowserList(s.nodes); });
}

}

int main() {
    nodes_keep_their_attributes();
    nodes_can_be_large_and_from_a_pool();
    columns_keep_their_attributes();
    a_program_calls_the_functions();
    every_theme_draws_the_rows();
    a_tree_opens_and_closes();
    a_row_is_chosen();
    many_rows_are_chosen();
    a_drag_scrolls_past_the_edge();
    checks_are_turned();
    the_bars_scroll();
    titles_are_clicked_and_dragged();
    an_old_description_works();
    the_list_is_changed_while_it_is_off();
    single_nodes_come_and_go();
    the_keys_move_a_cursor();
    hooks_draw_and_compare();
    numbers_sort_as_numbers();
    an_image_takes_the_browser_away();
    a_hook_changes_the_list_while_it_sorts();
    it_goes_away_while_it_is_used();
    bad_messages_and_no_memory_do_no_harm();
    sizes_follow_what_is_in_it();
    tens_of_thousands_of_nodes();
    return check::finish("test_reaction_listbrowser");
}
