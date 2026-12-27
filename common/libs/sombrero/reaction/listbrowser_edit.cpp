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

#include "../../intuition/intuition.hpp"
#include "input.hpp"
#include "library_use.hpp"
#include "listbrowser.hpp"

#include <algorithm>
#include <initializer_list>
#include <utility>

// The field in which listbrowser.gadget lets the user change a text of its
// rows: a string.gadget that lies over the cell and is in no window. The
// browser sends it the input and has it drawn after the rows.

namespace hombre::reaction {

using namespace ndk;
using native::Bus;
using sombrero::Frame;
using sombrero::kNoRow;

namespace {

constexpr const char* kStringGadget = "gadgets/string.gadget";
constexpr i32 kLeastWidth = 48;
constexpr i32 kAbove = 1;  // the text's distance from the frame
constexpr u32 kRelative = GFLG_RELRIGHT | GFLG_RELBOTTOM | GFLG_RELWIDTH | GFLG_RELHEIGHT;

// The message with the pointer as the field sees it.
u32 pointer_in(Bus& b, u32 msg, const Rect& from, const Rect& field, bool inside) {
    i32 x = from.x0 + word(b, msg + gpi_MouseX) - field.x0;
    i32 y = from.y0 + word(b, msg + gpi_MouseY) - field.y0;
    if (inside) {
        x = std::clamp(x, 0, std::max(0, width_of(field) - 1));
        y = std::clamp(y, 0, std::max(0, height_of(field) - 1));
    }
    return static_cast<u32>(x) << 16 | (static_cast<u32>(y) & 0xFFFF);
}

// One tag list in guest memory out of several, a later one having the last
// word. To be freed with free_vec; 0 when there is no memory.
u32 join_tags(Exec& exec, std::initializer_list<u32> lists) {
    Bus b(*exec.machine());
    struct Item {
        u32 tag;
        u32 data;
    };
    NothrowArray<Item> items;
    for (const u32 list : lists) {
        for (Tags t(b, list); list != 0 && t.next();) {
            if (!items.push_back(Item{t.tag, t.data})) {
                return 0;
            }
        }
    }
    const u32 at = b.ok() ? exec.alloc_vec((items.size() + 1) * tags::kItemBytes, MEMF_PUBLIC) : 0;
    if (at != 0) {
        u32 to = at;
        for (const auto& [tag, data] : items) {
            b.w32(to, tag);
            b.w32(to + 4, data);
            to += tags::kItemBytes;
        }
        b.w32(to, tags::kTagDone);
        b.w32(to + 4, 0);
    }
    return at;
}

}

// --- where it is ----------------------------------------------------------------

Rect ListBrowser::editor_box(Record& r) const {
    const Rect none{0, 0, -1, -1};
    // The node may have moved.
    if (r.editor.row >= r.rows.size() || r.rows[r.editor.row].node != r.editor.node) {
        r.editor.row = row_of_node(r, r.editor.node);
    }
    const u32 row = r.editor.row;
    const Rect all = r.view.rows_box();
    const Rect cell = r.view.cell_box(row, r.editor.column);
    if (row == kNoRow || width_of(cell) <= 0 || height_of(cell) <= 0) {
        return none;
    }
    Rect at = cell;
    if (r.editor.column == 0) {
        const i32 content = r.view.column_left(0) + lead_of(r, store_.node(r.editor.node)).content;
        at.x0 = std::clamp(content, cell.x0, cell.x1);
    }
    // A narrow column's field is wider than the column is.
    at.x1 = std::max(at.x1, std::min(all.x1, at.x0 + kLeastWidth - 1));
    at.x0 = std::min(at.x0, std::max(all.x0, at.x1 - kLeastWidth + 1));
    // Rows may be lower than a field, and higher.
    const sombrero::Edges edges = frame_edges(Frame::Field);
    const i32 height = r.font.height + edges.top + edges.bottom + 2 * kAbove;
    at.y0 = cell.y0 + (height_of(cell) - height) / 2;
    at.y0 = std::max(all.y0, std::min(at.y0, all.y1 - height + 1));
    at.y1 = std::min(all.y1, at.y0 + height - 1);
    return at;
}

void ListBrowser::place_editor(Bus& b, Record& r) const {
    const u32 field = r.editor.object;
    const Rect at = editor_box(r);
    b.w16(field + gg_Flags, b.r16(field + gg_Flags) & ~kRelative);
    b.w16(field + gg_LeftEdge, static_cast<u32>(at.x0) & 0xFFFF);
    b.w16(field + gg_TopEdge, static_cast<u32>(at.y0) & 0xFFFF);
    b.w16(field + gg_Width, static_cast<u32>(std::max(0, width_of(at))));
    b.w16(field + gg_Height, static_cast<u32>(std::max(0, height_of(at))));
}

void ListBrowser::draw_editor(Bus& b, u32 object, u32 info, u32 rp) {
    Record* r = records_.find(object);
    if (r == nullptr || r->editor.object == 0 || r->list == 0 || info == 0) {
        return;
    }
    place_editor(b, *r);
    const u32 field = r->editor.object;
    const u32 msg[] = {GM_RENDER, info, rp, GREDRAW_REDRAW};
    if (b.ok()) {
        boopsi().send(boopsi().class_of(field), field, msg, 4);
    }
}

// --- opening and closing ----------------------------------------------------------

bool ListBrowser::open_editor(Bus& b, u32 object, u32 msg, u32 row, u32 column) {
    const Input in(b, msg);
    drop_editor(object);
    Record* r = records_.find(object);
    if (r == nullptr || r->list == 0 || r->common.read_only || row >= r->rows.size() || !b.ok()) {
        return false;
    }
    const u32 node = r->rows[row].node;
    if (const lb::Node n = store_.node(node); n.fixed() || !store_.cell(n, column).editable) {
        return false;
    }
    lay(b, *r, object, in.info);
    if (column >= r->view.column_count()) {
        return false;
    }
    if (in.event == 0) {
        // The program may have chosen what is not to be seen.
        const sombrero::Column& c = r->view.column(column);
        const i32 left = r->view.left();
        bool moves = r->view.show_row(row);
        if (c.x0 < left || c.x1 >= left + width_of(r->view.box())) {
            moves |= r->view.set_left(c.x0);
        }
        if (moves) {
            scrolled(b, object, in.info, false);
        }
    }

    LibraryUse library(*exec_, kStringGadget);
    const u32 cl = library.call(kGetClassLvo, {});
    r = records_.find(object);
    const lb::NodeCell cell = store_.cell(store_.node(node), column);
    if (cl == 0 || r == nullptr || !cell.editable) {
        return false;
    }
    const u32 own_font = r->common.font;
    const u32 edit_tags = r->edit_tags;
    const GuestTags tags(*machine_, *exec_,
                         {{STRINGA_MaxChars, std::min(cell.most + 1, 0xFFFFu)},
                          {STRINGA_TextVal, cell.text},
                          {own_font != 0 ? STRINGA_Font : tags::kTagIgnore, own_font},
                          {STRINGA_Justification, cell.justify == LCJ_RIGHT    ? GACT_STRINGRIGHT
                                                  : cell.justify == LCJ_CENTER ? GACT_STRINGCENTER
                                                                               : 0}});
    const u32 all = tags.list() != 0
                        ? join_tags(*exec_, {tags.list(), edit_tags, cell.edit_tags})
                        : 0;
    if (all == 0) {
        return false;
    }
    Editor editor;
    editor.object = boopsi().new_object(cl, 0, all);
    exec_->free_vec(all);
    if (editor.object == 0) {
        return false;
    }
    editor.library = library.release();
    editor.node = node;
    editor.row = row;
    editor.column = column;
    const bool read = read_text(b, attr_of(editor.object, STRINGA_TextVal), editor.text);
    r = records_.find(object);
    if (!read || r == nullptr || r->list == 0 || r->editor.object != 0) {
        put_away(editor);
        return false;
    }
    const u32 field = editor.object;
    r->editor = std::move(editor);
    r->edits = true;
    r->held = Held::None;
    r->clicked = 0;
    fresh(*r);
    place_editor(b, *r);
    const u32 longs[] = {GM_GOACTIVE, in.info, in.event, b.r32(msg + gpi_Termination),
                         pointer_in(b, msg, gadget_box(b, object, in.info),
                                    gadget_box(b, field, in.info), true),
                         0};
    const u32 result =
        b.ok() ? boopsi().send(boopsi().class_of(field), field, longs, 6) : GMR_NOREUSE;
    r = records_.find(object);
    if (r == nullptr) {
        return false;
    }
    if (result != GMR_MEACTIVE || r->editor.object != field) {
        // The program's tags made it one that is not to be edited, or its
        // hook changed the list.
        if (r->editor.object == field) {
            drop_editor(object);
        }
        clean_up(b, object, in.info);
        return false;
    }
    draw_editor(b, object, in.info, in.info != 0 ? b.r32(in.info + gi_RastPort) : 0);
    r = records_.find(object);
    return r != nullptr && r->editor.object == field;
}

void ListBrowser::put_away(const Editor& editor) {
    if (editor.object != 0) {
        boopsi().dispose_object(editor.object);
    }
    if (editor.library != 0) {
        exec_->close_library(editor.library);
    }
}

void ListBrowser::drop_editor(u32 object) {
    if (Record* r = records_.find(object); r != nullptr && r->editor.object != 0) {
        put_away(std::exchange(r->editor, {}));
    }
}

// The field is no longer active, and goes. What it covered is drawn again.
void ListBrowser::stop_editor(Bus& b, u32 object, u32 info) {
    const Record* r = records_.find(object);
    const u32 field = r != nullptr ? r->editor.object : 0;
    if (field != 0) {
        const u32 msg[] = {GM_GOINACTIVE, info, 0};
        boopsi().send(boopsi().class_of(field), field, msg, 3);
    }
    if (r = records_.find(object); r == nullptr || r->editor.object != field) {
        return;
    }
    drop_editor(object);
    clean_up(b, object, info);
}

// Draws the rows where a field has been.
void ListBrowser::clean_up(Bus& b, u32 object, u32 info) {
    if (Record* r = records_.find(object); r != nullptr && r->list != 0) {
        r->first = kNone;
        update(b, object, info, GREDRAW_UPDATE);
    }
}

// --- its input --------------------------------------------------------------------

u32 ListBrowser::edit_input(Bus& b, u32 object, u32 msg) {
    const Input in(b, msg);
    Record* r = records_.find(object);
    const u32 field = r->editor.object;
    place_editor(b, *r);
    const u32 longs[] = {GM_HANDLEINPUT, in.info, in.event, b.r32(msg + gpi_Termination),
                         pointer_in(b, msg, gadget_box(b, object, in.info),
                                    gadget_box(b, field, in.info), false),
                         0};
    const u32 result =
        b.ok() ? boopsi().send(boopsi().class_of(field), field, longs, 6) : GMR_NOREUSE;
    r = records_.find(object);
    if (r == nullptr) {
        return GMR_NOREUSE;
    }
    if (r->editor.object != field) {
        // A program's hook changed the list.
        clean_up(b, object, in.info);
        r = records_.find(object);
        return r != nullptr && (r->focus || r->editor.object != 0) ? GMR_MEACTIVE : GMR_NOREUSE;
    }
    if (result == GMR_MEACTIVE) {
        return GMR_MEACTIVE;
    }

    // A click elsewhere is another gadget's, or for another row.
    const bool away = (result & GMR_VERIFY) == 0 && in.pointer();
    const u32 node = r->editor.node;
    const u32 column = r->editor.column;
    sombrero::Chars text;
    bool takes = (away || (result & GMR_VERIFY) != 0) &&
                 read_text(b, attr_of(field, STRINGA_TextVal), text);
    r = records_.find(object);
    const bool changed = takes && r != nullptr && r->editor.object == field &&
                         !(text == r->editor.text);
    takes &= changed || !away;
    stop_editor(b, object, in.info);
    r = records_.find(object);
    if (r != nullptr) {
        fresh(*r);
        takes = takes && holds(*r, node) && (!changed || store_.change_text(node, column, text));
        r = records_.find(object);
    }
    if (r == nullptr) {
        return GMR_NOREUSE;
    }
    r->edits = false;
    const u32 passes = result & (GMR_NEXTACTIVE | GMR_PREVACTIVE);
    if (takes) {
        const u32 index = index_of_node(*r, node);
        if (index != kNone) {
            choose_index(*r, static_cast<i32>(index));
        }
        r->event = LBRE_EDIT;
        r->event_column = static_cast<i32>(column);
        r->fit |= r->auto_fit;
        r->first = kNone;
        update(b, object, in.info, GREDRAW_UPDATE);
        if (finish(b, object, msg) == GMR_NOREUSE) {
            return GMR_NOREUSE;
        }
        if (r = records_.find(object); r == nullptr) {
            return GMR_NOREUSE;
        }
    }
    if (r->focus && passes == 0) {
        // The keys stay the browser's, and the click may be too.
        return away ? input(b, object, msg) : GMR_MEACTIVE;
    }
    return (away ? GMR_REUSE : GMR_NOREUSE | passes) | (takes ? GMR_VERIFY : 0);
}

}
