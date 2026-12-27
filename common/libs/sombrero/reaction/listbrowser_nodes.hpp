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

#include "../../exec/exec.hpp"
#include "class_library.hpp"
#include "listbrowser_ndk.hpp"

// The nodes and the column descriptions of listbrowser.gadget, which live in
// guest memory. A program sees the public part of a node, a struct Node or as
// much as it asked for; before it are what the library keeps of the node and,
// before that, its cells. A column description that the library allocated is
// an array of struct ColumnInfo with the rest of the attributes round it, so
// the array a program made itself is read the same way.
//
// Every address may be anything: what is no node is let be, and reading one
// never makes the Bus of the caller fail.

namespace hombre::reaction::lb {

inline constexpr u32 kNoColumns = 0;

// What a node says of itself.
struct Node {
    u32 at = 0;  // 0 for no node
    u32 columns = 0;
    u32 flags = 0;  // LBFLG_
    u32 user = 0;
    i32 generation = 1;
    bool selected = false;
    bool check_box = false;
    bool checked = false;

    explicit operator bool() const { return at != 0; }
    bool fixed() const { return (flags & LBFLG_READONLY) != 0; }
};

// What one cell of a node shows. Of text, integer and image one is not 0.
struct NodeCell {
    u32 text = 0;
    u32 integer = 0;  // where it is
    u32 image = 0;
    u32 sel_image = 0;
    u32 hook = 0;
    i32 hook_height = 0;
    u32 justify = LCJ_LEFT;
    u32 vertical = LRJ_CENTER;
    u32 style = 0;
    bool wraps = false;
    // A text the library has copied that the user may change, to so many
    // characters, and the tags for the field it is edited in.
    bool editable = false;
    u32 most = 0;
    u32 edit_tags = 0;
    i32 text_pen = -1;
    i32 ground_pen = -1;
    i32 fill_pen = -1;
};

class Store {
public:
    void use(m68k::Machine& m, Exec& exec) {
        machine_ = &m;
        exec_ = &exec;
    }

    u32 make_node(u32 columns, u32 tags);
    void free_node(u32 node);
    void free_list(u32 list);
    void set_node(u32 node, u32 tags);
    void get_node(u32 node, u32 tags);

    Node node(u32 at) const;
    NodeCell cell(const Node&, u32 column) const;
    void set_selected(u32 node, bool on) const;
    void set_checked(u32 node, bool on) const;
    // Makes the text the copy that an editable cell has, as much of it as the
    // cell may hold. False when it stays as it was.
    bool change_text(u32 node, u32 column, const sombrero::Chars& text);
    // The number a cell shows as text, read now.
    i32 number(const NodeCell&) const;

    // The nodes of a list in its order; what is no node ends it, as does a
    // list that runs in a circle. with must not run a program's code.
    template <typename F>
    void each(u32 list, F with) const {
        native::Bus b(*machine_);
        const u32 end = list + ndk::LH_TAIL;
        ListLoop loop;
        for (u32 at = list != 0 ? b.r32(list + ndk::LH_HEAD) : 0; at != 0 && at != end && b.ok();) {
            const Node n = node(at);
            if (!n || loop.met(at) || !with(n)) {
                return;
            }
            at = b.r32(at);
        }
    }

    // LBFLG_HIDDEN and LBFLG_SHOWCHILDREN of what is below the node, or
    // with node 0 of the whole list, down to depth generations; -1 for all.
    void show_children(u32 node, i32 depth, u32 list = 0);
    void hide_children(u32 node, u32 list = 0);
    void select_all(u32 list, bool on);

    u32 make_columns(u32 count, u32 tags);
    void free_columns(u32 columns);
    bool set_columns(u32 columns, u32 tags);
    u32 get_columns(u32 columns, u32 tags);

    // One column, as a description has it.
    struct ColumnInfo {
        i32 width = 0;
        u32 title = 0;
        u32 flags = 0;
        u32 direction = LBMSORT_FORWARD;
        u32 hook = 0;
        bool auto_sort = false;
        bool arrow = false;
    };
    // Reads the description's column of that number; false past its end.
    bool column(u32 columns, u32 number, ColumnInfo&) const;
    // A description of the program's own ends in a width of -1.
    u32 count_columns(u32 columns) const;
    void note_width(u32 columns, u32 number, i32 pixels);
    void note_direction(u32 columns, u32 number, u32 direction);

private:
    bool set_cell(native::Bus& b, u32 node, u32 cell, u32 pool, u32 tag, u32 data);
    bool get_cell(native::Bus& b, u32 cell, u32 tag, u32 to);
    u32 take(u32 pool, u32 bytes);
    void give(u32 pool, u32 at, u32 bytes);
    // Copies the string into memory of its own; 0 when there is none.
    u32 copy_text(u32 pool, u32 from, u32 most, u32& bytes);
    void change_flags(u32 node, u32 on, u32 off) const;
    // The number of columns of a description of the library's, or kNoColumns.
    u32 own_columns(u32 columns) const;

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
};

}
