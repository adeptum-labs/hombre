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

#pragma once

#include "../core/listview.hpp"
#include "../core/scrollbar.hpp"
#include "listbrowser_nodes.hpp"

// gadgets/listbrowser.gadget: a program's list of nodes in columns, on core's
// ListView. The nodes and column descriptions are lb::Store's.
//
// Rows are numbered in two ways. LISTBROWSER_Selected, CursorSelect,
// MakeVisible and EditNode count all nodes of the list, LISTBROWSER_Top,
// Bottom and the VProp attributes those that are not hidden. While the
// browser is hierarchical a node is hidden by LBFLG_HIDDEN or by a node above
// it that has children and not LBFLG_SHOWCHILDREN.
//
// The list is read when it is attached; after that a program changes it with
// the LBM_ methods, or detaches it first. An allocated column description is
// read when LISTBROWSER_ColumnInfo is set. The widths the user dragged and
// the direction of an automatic sort are written back to it.
//
// A text the user may change is edited where it stands, in a string.gadget
// that the browser has for as long as that takes. The cell must have
// LBNCA_Editable, LBNCA_MaxChars and a text given after LBNCA_CopyText, the
// browser LISTBROWSER_Editable and, for the mouse, ShowSelected. It begins
// with the second click on the text, soon after the first or later as
// EditTrigger says, or when the gadget is made active by a program that set
// EditNode, which holds once, and EditColumn. The field gets the browser's
// EditTags and then the cell's. Return and a click elsewhere put the text into
// the cell and report LBRE_EDIT, with the column in RelColumn, though a click
// elsewhere does not when nothing was changed. Escape, another gadget made
// active, and a new list or the removal of the node leave the text as it was.
//
// Taken and ignored besides: ScrollRaster, FastRender, MinNodeSize, MemPool,
// AutoVirtualWidth, HintInfoHook, AllowNoSelection, LBCIA_SoftStyle and the
// striping of columns.

namespace hombre::reaction {

class ListBrowser : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "listbrowser.gadget";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 LISTBROWSER_GetClass();                             // gate: LISTBROWSER_GetClass
    u32 AllocListBrowserNodeA(u32 columns, u32 tags);       // gate: AllocListBrowserNodeA
    void FreeListBrowserNode(u32 node);                     // gate: FreeListBrowserNode
    void SetListBrowserNodeAttrsA(u32 node, u32 tags);      // gate: SetListBrowserNodeAttrsA
    void GetListBrowserNodeAttrsA(u32 node, u32 tags);      // gate: GetListBrowserNodeAttrsA
    void ListBrowserSelectAll(u32 list);                    // gate: ListBrowserSelectAll
    void ShowListBrowserNodeChildren(u32 node, u32 depth);  // gate: ShowListBrowserNodeChildren
    void HideListBrowserNodeChildren(u32 node);             // gate: HideListBrowserNodeChildren
    void ShowAllListBrowserChildren(u32 list);              // gate: ShowAllListBrowserChildren
    void HideAllListBrowserChildren(u32 list);              // gate: HideAllListBrowserChildren
    void FreeListBrowserList(u32 list);                     // gate: FreeListBrowserList
    u32 AllocLBColumnInfoA(u32 columns, u32 tags);          // gate: AllocLBColumnInfoA
    u32 SetLBColumnInfoAttrsA(u32 columns, u32 tags);       // gate: SetLBColumnInfoAttrsA
    u32 GetLBColumnInfoAttrsA(u32 columns, u32 tags);       // gate: GetLBColumnInfoAttrsA
    void FreeLBColumnInfo(u32 columns);                     // gate: FreeLBColumnInfo
    void ListBrowserClearAll(u32 list);                     // gate: ListBrowserClearAll

private:
    static constexpr u32 kNone = 0xFFFFFFFF;

    // A node that is not hidden, and its place among all.
    struct Row {
        u32 node = 0;
        u32 index = 0;
    };
    struct ColumnMore {
        u32 flags = 0;
        u32 direction = LBMSORT_FORWARD;
        u32 hook = 0;
        bool auto_sort = false;
        bool arrow = false;
    };
    enum class Held : u8 { None, Bar, Title, Line, Rows };
    enum class Bar : u8 { Upright, Level };
    // The field a cell is edited in.
    struct Editor {
        u32 object = 0;  // 0 for none
        u32 library = 0;
        u32 node = 0;
        u32 row = 0;  // where the node was last
        u32 column = 0;
        sombrero::Chars text;  // as it was
    };
    struct Record {
        ListBrowser* owner = nullptr;
        GadgetCommon common;
        sombrero::ListView view;
        sombrero::Font font;

        u32 labels = 0;  // as the program gave it
        u32 list = 0;    // 0 while it is detached
        NothrowArray<Row> rows;
        u32 total = 0;
        bool stale = false;  // the rows are to be read again

        u32 column_info = 0;
        NothrowArray<sombrero::Column> columns;
        NothrowArray<ColumnMore> more;
        sombrero::Chars titles;  // of all columns, one after the other

        bool multi = false;
        bool persistent = false;
        bool show_selected = true;
        bool separators = true;
        bool lines = false;
        bool borderless = false;
        bool upright_bar = true;
        bool level_bar = false;
        bool show_titles = false;
        bool title_clicks = false;
        bool hierarchical = false;
        bool striped = false;
        bool wraps = false;
        bool wheels = true;
        bool stays = false;
        bool editable = false;
        bool fit = false;      // measure the columns when the list is there
        bool auto_fit = false;
        i32 virtual_width = 0;
        i32 spacing = 0;
        u32 least_rows = 0;
        u32 edit_tags = 0;
        u32 show_image = 0;
        u32 hide_image = 0;
        u32 leaf_image = 0;
        u32 check_image = 0;
        u32 uncheck_image = 0;

        // The last node chosen, by its place among all and its address.
        i32 selected = -1;
        u32 selected_node = 0;
        i32 sort_column = -1;
        // What waits until the gadget has a size and a list.
        u32 want_top = kNone;
        u32 want_visible = kNone;  // among all
        u32 want_cursor = kNone;
        i32 want_left = -1;

        u32 event = 0;  // LBRE_
        i32 event_column = 0;
        i32 mouse_x = 0;
        i32 mouse_y = 0;

        bool focus = false;  // the keys move the cursor
        Held held = Held::None;
        Bar bar = Bar::Upright;
        sombrero::ScrollBar::Part part = sombrero::ScrollBar::Part::None;
        i32 grab = 0;
        u32 ticks = 0;
        u32 column = 0;   // the title or line held
        bool on = false;  // what a drag over rows does to them
        bool extends = false;
        u32 clicked = 0;  // the node clicked last, and when
        u64 clicked_at = 0;
        u32 clicked_column = 0;
        u32 edit_trigger = LBET_DOUBLECLICK;
        i32 edit_node = -1;  // to be edited when the gadget is made active
        i32 edit_column = -1;
        Editor editor;
        bool edits = false;  // the input was the editor's
        // The rows whose picture alone changed, kNone for more than that.
        u32 first = kNone;
        u32 last = kNone;
        // What the targets were told of the bars.
        u32 told[6] = {};
    };
    struct Bars {
        sombrero::ScrollBar upright;
        sombrero::ScrollBar level;
    };
    // What stands before the contents of a row's first cell, from the cell's
    // beginning: an arrow, a check box.
    struct Lead {
        i32 mark = -1;
        i32 check = -1;
        i32 content = 0;
    };
    // An image or a hook to draw when core is done.
    struct Picture {
        u32 node = 0;
        u32 what = 0;
        bool hook = false;
        bool chosen = false;
        bool disabled = false;
        Rect place{0, 0, -1, -1};
        Rect room{0, 0, -1, -1};
    };
    // What a drawing's callbacks need. There may be one for each task.
    struct Drawing {
        u32 task = 0;
        u32 rp = 0;
        bool disabled = false;
        NothrowArray<Picture> pictures;
        Drawing* next = nullptr;
    };
    using View = sombrero::ListView;

    // listbrowser.cpp
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 make(native::Bus& b, u32 cl, u32 object, u32 msg);
    void dispose(u32 object);
    enum class Changed : u8 { Nothing, Rows, All };
    u32 set(native::Bus& b, u32 object, u32 list, u32 info, Changed&);
    bool get(native::Bus& b, u32 object, u32 attr, u32& value);
    void domain(native::Bus& b, u32 cl, u32 object, u32 msg);
    void attach(Record&, u32 labels);
    void read_rows(Record&);
    void fresh(Record& r) {
        if (r.stale) {
            read_rows(r);
        }
    }
    void read_columns(Record&, u32 info);
    void show_columns(Record&);
    void fit_columns(Record&);
    static u32 row_of_index(const Record&, u32 index);
    static u32 row_of_node(const Record&, u32 node);
    u32 node_of_index(const Record&, u32 index) const;
    u32 index_of_node(const Record&, u32 node) const;
    bool holds(const Record&, u32 node) const;
    void choose_index(Record&, i32 index);
    void move_to(Record&, u32 position);
    u32 count_selected(const Record&) const;
    // The methods for one node.
    u32 add_node(native::Bus& b, u32 object, u32 msg);
    u32 remove_node(native::Bus& b, u32 object, u32 msg);
    u32 edit_node(native::Bus& b, u32 object, u32 msg);
    u32 show_generations(native::Bus& b, u32 object, u32 msg, bool show);

    // listbrowser_sort.cpp
    struct Key {
        u32 node = 0;
        u32 parent = 0;  // by its place in the list, itself for none
        u32 text = 0;
        i32 number = 0;
        u64 begins = 0;  // the first letters of the text, all alike in case
    };
    struct Sorting {
        u32 object = 0;
        u32 list = 0;
        u32 column = 0;
        u32 direction = 0;
        u32 hook = 0;
        u32 message = 0;
        NothrowArray<Key> keys;
        bool alive = true;
    };
    bool sort(u32 object, u32 column, u32 direction, u32 hook);
    bool read_keys(const Record&, Sorting&) const;
    i32 compare(Sorting&, const Key& a, const Key& b);
    i32 ask_hook(Sorting&, const Key& a, const Key& b);
    bool merge(Sorting&, NothrowArray<u32>& order);
    bool relink(const Sorting&, const NothrowArray<u32>& order);

    // listbrowser_draw.cpp
    void bind(Record&);
    // Fits the view to the gadget's box, and says where the bars are.
    Bars lay(native::Bus& b, Record&, u32 object, u32 info);
    i32 row_height(const Record&, u32 row) const;
    i32 least_row_height(const Record&) const;
    Lead lead_of(const Record&, const lb::Node&) const;
    void render(native::Bus& b, u32 object, u32 msg);
    void paint_pictures(native::Bus& b, u32 object, u32 rp, u32 draw_info,
                        const NothrowArray<Picture>&);
    bool look_of_cell(const Record&, u32 row, u32 column, sombrero::Cell&) const;
    void paint_cell(const Record&, Drawing&, const sombrero::Canvas&, const Rect& room, u32 row,
                    u32 column, bool chosen);
    void paint_text(const Record&, u32 rp, const sombrero::Canvas&, const Rect& room,
                    const Rect& content, const lb::NodeCell&, u8 pen);
    bool text_of(const lb::NodeCell&, sombrero::Chars&) const;
    i32 width_of_cell(const Record&, const lb::NodeCell&) const;
    // Calls with(first, length) for each line of the text in so many pixels.
    template <typename F>
    void each_line(const Record&, const sombrero::Chars&, i32 width, F with) const;

    // listbrowser_edit.cpp
    // Opens a field in a cell and makes it active with the message, a
    // GM_GOACTIVE or the press of a button. False when none is open after it.
    bool open_editor(native::Bus& b, u32 object, u32 msg, u32 row, u32 column);
    Rect editor_box(Record&) const;
    // Puts the field where its cell is now.
    void place_editor(native::Bus& b, Record&) const;
    void draw_editor(native::Bus& b, u32 object, u32 info, u32 rp);
    // Takes the field away with what is in it.
    void drop_editor(u32 object);
    void put_away(const Editor&);
    void stop_editor(native::Bus& b, u32 object, u32 info);
    void clean_up(native::Bus& b, u32 object, u32 info);
    u32 edit_input(native::Bus& b, u32 object, u32 msg);

    // listbrowser_input.cpp
    u32 go_active(native::Bus& b, u32 object, u32 msg);
    u32 input(native::Bus& b, u32 object, u32 msg);
    u32 input_key(native::Bus& b, u32 object, u32 msg);
    u32 wheel(native::Bus& b, u32 object, u32 msg);
    u32 press(native::Bus& b, u32 object, u32 msg);
    u32 press_row(native::Bus& b, u32 object, u32 msg, const View::Hit&);
    void choose_row(native::Bus& b, u32 object, u32 info, u32 row, bool extend);
    void move_cursor(native::Bus& b, u32 object, u32 info, u32 row);
    void drag_rows(native::Bus& b, u32 object, u32 info, i32 x, i32 y);
    // Shows or hides the children of a row, or turns its check box about.
    void turn(native::Bus& b, u32 object, u32 info, u32 row, bool check);
    void click_title(native::Bus& b, u32 object, u32 info, u32 column);
    u32 release(native::Bus& b, u32 object, u32 msg);
    // The event has come to its end: tells of it, and lets go but for the
    // keyboard's sake.
    u32 finish(native::Bus& b, u32 object, u32 msg);
    u32 let_go(native::Bus& b, u32 object, u32 info, u32 result);
    void repeat(native::Bus& b, u32 object, u32 info, i32 x, i32 y);
    void show_change(native::Bus& b, u32 object, u32 info, const View::Change&);
    bool double_click(u64 before, u64 now);

    void update(native::Bus& b, u32 object, u32 info, u32 how);
    // Draws the rows after they were scrolled and tells the targets.
    void scrolled(native::Bus& b, u32 object, u32 info, bool interim);
    void tell_bars(native::Bus& b, u32 object, u32 info, bool interim);
    void tell_choice(native::Bus& b, u32 object, u32 info);

    static void get_class_vector(void* ctx, m68k::Machine& m);
    static void alloc_node_vector(void* ctx, m68k::Machine& m);
    static void free_node_vector(void* ctx, m68k::Machine& m);
    static void set_node_vector(void* ctx, m68k::Machine& m);
    static void get_node_vector(void* ctx, m68k::Machine& m);
    static void select_all_vector(void* ctx, m68k::Machine& m);
    static void show_children_vector(void* ctx, m68k::Machine& m);
    static void hide_children_vector(void* ctx, m68k::Machine& m);
    static void show_all_vector(void* ctx, m68k::Machine& m);
    static void hide_all_vector(void* ctx, m68k::Machine& m);
    static void free_list_vector(void* ctx, m68k::Machine& m);
    static void alloc_columns_vector(void* ctx, m68k::Machine& m);
    static void set_columns_vector(void* ctx, m68k::Machine& m);
    static void get_columns_vector(void* ctx, m68k::Machine& m);
    static void free_columns_vector(void* ctx, m68k::Machine& m);
    static void clear_all_vector(void* ctx, m68k::Machine& m);

    Records<Record> records_;
    lb::Store store_;
    Drawing* drawings_ = nullptr;
};

}
