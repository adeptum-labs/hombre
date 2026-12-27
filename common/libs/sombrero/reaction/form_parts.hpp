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

#include "class_library.hpp"
#include "fields_ndk.hpp"

// What the gadgets of a form share: the answer to GM_DOMAIN, a text with a
// program's arguments in it, and the rows a radiobutton or a chooser offers.

namespace hombre::reaction {

// The DrawInfo a GM_DOMAIN message leads to, 0 for none.
u32 domain_draw_info(native::Bus& b, u32 msg);
// Which ways a gadget has use for more room than it needs.
enum class Grows : u8 { Both, Across, Neither };

// Answers GM_DOMAIN with the size needed; the largest has no limit in the
// ways the gadget grows.
void put_domain(native::Bus& b, u32 msg, i64 width, i64 height, Grows = Grows::Both);

// The format filled in from the longs and words at args as RawDoFmt does it;
// the format itself without arguments or memory.
Chars formatted(native::Bus& b, Exec&, const Chars& format, u32 args);

// A gadget's label in the font and its width.
i32 width_in(Graphics&, const sombrero::Font&, const KeyText&);

// The private node a program makes for one row, which is what RBNA_ and CNA_
// attributes set. Both classes keep the same, each with its own mark, so that
// a node of neither is still taken by its ln_Name.
struct NodeAttr {
    u32 tag;
    u32 at;  // of the long that keeps it
};
struct NodeKind {
    u32 magic;
    const NodeAttr* attrs;
    u32 attr_count;
    u32 text;       // the attribute of the text
    u32 copy_text;  // the one that has it copied, 0 for none
};
extern const NodeKind kRadioNode;
extern const NodeKind kChooserNode;

u32 make_node(m68k::Machine&, Exec&, const NodeKind&, i32 priority, u32 tags);
void free_node(m68k::Machine&, Exec&, const NodeKind&, u32 node);
void set_node(m68k::Machine&, Exec&, const NodeKind&, u32 node, u32 tags);
void get_node(m68k::Machine&, const NodeKind&, u32 node, u32 tags);

// The rows as they were when the program set them. It may free its list
// after that, so nothing of it is read again but the images.
struct LabelRow {
    u32 node = 0;  // 0 for one of an array
    u32 first = 0;
    u32 length = 0;
    u32 image = 0;
    u32 selected_image = 0;
    i32 pen = -1;
    i32 ground = -1;
    bool separator = false;
    bool disabled = false;
    bool read_only = false;

    bool open() const { return !separator && !disabled && !read_only; }
};

class Labels {
public:
    // The nodes of a List, or the strings of an array that ends with 0 and
    // may have ~0 for a separator. 0 and ~0 for the list or the array leave
    // no rows. False, with the rows as they were, where there is no memory
    // or a text cannot be read.
    bool read_list(m68k::Machine&, u32 list);
    bool read_array(m68k::Machine&, u32 array);

    u32 count() const { return rows_ ? rows_->rows.size() : 0; }
    const LabelRow& row(u32 i) const { return rows_->rows[i]; }
    sombrero::Text text(u32 i) const {
        return {rows_->chars.begin() + row(i).first, row(i).length, -1};
    }

private:
    // Not changed once it is made: what draws it keeps a copy of the handle.
    struct Rows {
        NothrowArray<u8> chars;
        NothrowArray<LabelRow> rows;
    };
    static bool add(native::Bus& b, Rows&, LabelRow, u32 text);
    sombrero::Shared<Rows> rows_;
};

}
