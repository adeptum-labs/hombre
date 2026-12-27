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

#include "library_use.hpp"
#include "listbrowser_nodes.hpp"

#include <algorithm>

namespace hombre::reaction::lb {

using namespace ndk;
using native::Bus;

namespace {

// What is kept of a node, below its public part.
constexpr u32 kNodeHead = 48;
constexpr u32 kSelfAt = 0;
constexpr u32 kMagicAt = 4;
constexpr u32 kBytesAt = 8;
constexpr u32 kPoolAt = 12;
constexpr u32 kColumnsAt = 16;
constexpr u32 kFlagsAt = 20;
constexpr u32 kUserAt = 24;
constexpr u32 kStateAt = 28;
constexpr u32 kGenerationAt = 32;
constexpr u32 kNodeMagic = 0x4C424E31;

constexpr u32 kSelected = 1;
constexpr u32 kCheckBox = 2;
constexpr u32 kChecked = 4;

// A cell.
constexpr u32 kTextAt = 0;
constexpr u32 kCopyAt = 4;  // the text's copy, and how much memory it has
constexpr u32 kCopyBytesAt = 8;
constexpr u32 kIntegerAt = 12;
constexpr u32 kValueAt = 16;  // the integer's copy
constexpr u32 kImageAt = 20;
constexpr u32 kSelImageAt = 24;
constexpr u32 kEditTagsAt = 28;
constexpr u32 kHookAt = 32;
constexpr u32 kHookHeightAt = 36;
constexpr u32 kJustifyAt = 38;
constexpr u32 kVerticalAt = 40;
constexpr u32 kStyleAt = 42;
constexpr u32 kMostCharsAt = 44;
constexpr u32 kCellFlagsAt = 46;
constexpr u32 kTextPenAt = 48;
constexpr u32 kGroundPenAt = 50;
constexpr u32 kFillPenAt = 52;
constexpr u32 kCellBytes = 56;

constexpr u32 kCopiesText = 1;
constexpr u32 kEditable = 2;
constexpr u32 kCopiesInteger = 4;
constexpr u32 kWraps = 8;

constexpr u32 kNodeSize = 14;  // struct Node
constexpr u32 kMostNodeSize = 1u << 24;
constexpr u32 kMostColumns = 0x7FFF;

// Below the first struct ColumnInfo of a description of the library's.
constexpr u32 kColumnsHead = 20;
constexpr u32 kColumnsMagic = 0x4C424331;
// Behind the last one, for each column.
constexpr u32 kDirectionAt = 0;
constexpr u32 kCompareAt = 4;
constexpr u32 kColumnUserAt = 8;
constexpr u32 kTitleCopyAt = 12;
constexpr u32 kTitleBytesAt = 16;
constexpr u32 kColumnFlagsAt = 20;
constexpr u32 kColumnBytes = 24;
constexpr u32 kAutoSorts = 1;
constexpr u32 kHasArrow = 2;
constexpr u32 kCopiesTitle = 4;

i32 signed_word(Bus& b, u32 at) { return word(b, at); }

void put_bit(Bus& b, u32 at, u32 bit, bool on) {
    const u32 bits = b.r16(at);
    b.w16(at, on ? bits | bit : bits & ~bit);
}

// The long or the word a cell's attribute is kept in, 0xFFFF for none.
constexpr u32 kNowhere = 0xFFFF;
u32 long_at(u32 tag) {
    switch (tag) {
    case LBNCA_Text:
        return kTextAt;
    case LBNCA_Integer:
        return kIntegerAt;
    case LBNCA_Image:
        return kImageAt;
    case LBNCA_SelImage:
        return kSelImageAt;
    case LBNCA_EditTags:
        return kEditTagsAt;
    case LBNCA_RenderHook:
        return kHookAt;
    default:
        return kNowhere;
    }
}
u32 word_at(u32 tag) {
    switch (tag) {
    case LBNCA_HookHeight:
        return kHookHeightAt;
    case LBNCA_HorizJustify:
        return kJustifyAt;
    case LBNCA_VertJustify:
        return kVerticalAt;
    case LBNCA_SoftStyle:
        return kStyleAt;
    case LBNCA_MaxChars:
        return kMostCharsAt;
    case LBNCA_FGPen:
        return kTextPenAt;
    case LBNCA_BGPen:
        return kGroundPenAt;
    case LBNCA_FillPen:
        return kFillPenAt;
    default:
        return kNowhere;
    }
}
u32 cell_bit(u32 tag) {
    switch (tag) {
    case LBNCA_CopyText:
        return kCopiesText;
    case LBNCA_Editable:
        return kEditable;
    case LBNCA_CopyInteger:
        return kCopiesInteger;
    case LBNCA_WordWrap:
        return kWraps;
    default:
        return 0;
    }
}
u32 column_bit(u32 tag) {
    switch (tag) {
    case LBCIA_Sortable:
        return CIF_SORTABLE;
    case LBCIA_DraggableSeparator:
        return CIF_DRAGGABLE;
    default:
        return 0;
    }
}

}

u32 Store::take(u32 pool, u32 bytes) {
    const u32 at = pool != 0 ? exec_->alloc_pooled(pool, bytes)
                             : exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    // A pool need not have been made with MEMF_CLEAR.
    Bus b(*machine_);
    u8* const p = at != 0 && pool != 0 ? b.bytes_at(at, bytes) : nullptr;
    if (p != nullptr) {
        std::fill(p, p + bytes, u8{0});
    }
    return at;
}

void Store::give(u32 pool, u32 at, u32 bytes) {
    if (at == 0) {
        return;
    }
    if (pool != 0) {
        exec_->free_pooled(pool, at, bytes);
    } else {
        exec_->free_mem(at, bytes);
    }
}

u32 Store::copy_text(u32 pool, u32 from, u32 most, u32& bytes) {
    Bus b(*machine_);
    u32 length = 0;
    while (length < kMostText && b.r8(from + length) != 0 && b.ok()) {
        ++length;
    }
    if (!b.ok()) {
        return 0;
    }
    bytes = std::max(length, most) + 1;
    const u32 at = take(pool, bytes);
    for (u32 i = 0; at != 0 && i < length; ++i) {
        b.w8(at + i, b.r8(from + i));
    }
    return at;
}

// --- nodes ----------------------------------------------------------------------------

Node Store::node(u32 at) const {
    Node n;
    const u32 head = at - kNodeHead;
    if (at < kNodeHead || (at & 1) != 0) {
        return n;
    }
    Bus b(*machine_);
    if (b.r32(head + kSelfAt) != at || b.r32(head + kMagicAt) != kNodeMagic) {
        return n;
    }
    n.columns = b.r32(head + kColumnsAt);
    n.flags = b.r32(head + kFlagsAt);
    n.user = b.r32(head + kUserAt);
    n.generation = std::max(1, signed_word(b, head + kGenerationAt));
    const u32 state = b.r16(head + kStateAt);
    n.selected = (state & kSelected) != 0;
    n.check_box = (state & kCheckBox) != 0;
    n.checked = (state & kChecked) != 0;
    n.at = b.ok() ? at : 0;
    return n;
}

namespace {

u32 cell_of(u32 node, u32 columns, u32 column) {
    return column < columns ? node - kNodeHead - (columns - column) * kCellBytes : 0;
}

}

u32 Store::make_node(u32 columns, u32 list) {
    Bus b(*machine_);
    const u32 pool = tags::data(b, LBNA_MemPool, list, 0);
    const u32 size = std::max(tags::data(b, LBNA_NodeSize, list, kNodeSize), kNodeSize);
    columns = std::clamp(tags::data(b, LBNA_NumColumns, list, columns & 0xFFFF), 1u, kMostColumns);
    if (!b.ok() || size > kMostNodeSize) {
        return 0;
    }
    const u32 before = columns * kCellBytes + kNodeHead;
    const u32 bytes = before + size;
    const u32 room = take(pool, bytes);
    if (room == 0) {
        return 0;
    }
    const u32 node = room + before;
    const u32 head = node - kNodeHead;
    b.w32(head + kSelfAt, node);
    b.w32(head + kMagicAt, kNodeMagic);
    b.w32(head + kBytesAt, bytes);
    b.w32(head + kPoolAt, pool);
    b.w32(head + kColumnsAt, columns);
    b.w16(head + kGenerationAt, 1);
    for (u32 i = 0; i < columns; ++i) {
        const u32 cell = cell_of(node, columns, i);
        b.w16(cell + kVerticalAt, LRJ_CENTER);
        b.w16(cell + kTextPenAt, 0xFFFF);
        b.w16(cell + kGroundPenAt, 0xFFFF);
        b.w16(cell + kFillPenAt, 0xFFFF);
    }
    b.w8(node + LN_PRI, tags::data(b, LBNA_Priority, list, 0) & 0xFF);
    set_node(node, list);
    return node;
}

void Store::free_node(u32 at) {
    const Node n = node(at);
    if (!n) {
        return;
    }
    Bus b(*machine_);
    const u32 head = at - kNodeHead;
    const u32 pool = b.r32(head + kPoolAt);
    const u32 bytes = b.r32(head + kBytesAt);
    b.w32(head + kMagicAt, 0);
    b.w32(head + kSelfAt, 0);
    for (u32 i = 0; i < n.columns && b.ok(); ++i) {
        const u32 cell = cell_of(at, n.columns, i);
        give(pool, b.r32(cell + kCopyAt), b.r32(cell + kCopyBytesAt));
    }
    if (b.ok()) {
        give(pool, head - n.columns * kCellBytes, bytes);
    }
}

void Store::free_list(u32 list) {
    Bus b(*machine_);
    if (list == 0) {
        return;
    }
    // In the order of their addresses, which leaves exec one piece of free
    // memory to look through and not one for each node.
    NothrowArray<u32> nodes;
    u32 rest = 0;  // those there was no room for
    each(list, [&](const Node& n) {
        rest = nodes.push_back(n.at) ? 0 : n.at;
        return rest == 0;
    });
    std::sort(nodes.begin(), nodes.end());
    for (const u32 at : nodes) {
        free_node(at);
    }
    while (b.ok() && node(rest)) {
        const u32 next = b.r32(rest);
        free_node(rest);
        rest = next;
    }
    b.w32(list + LH_HEAD, list + LH_TAIL);
    b.w32(list + LH_TAILPRED, list);
}

bool Store::set_cell(Bus& b, u32, u32 cell, u32 pool, u32 tag, u32 data) {
    const u32 flags = b.r16(cell + kCellFlagsAt);
    if (tag == LBNCA_Text) {
        const u32 old = b.r32(cell + kCopyAt);
        const u32 old_bytes = b.r32(cell + kCopyBytesAt);
        u32 bytes = 0;
        const bool copies = data != 0 && (flags & kCopiesText) != 0;
        // The old copy may be what the new one is made from.
        const u32 copy =
            copies ? copy_text(pool, data, b.r16(cell + kMostCharsAt), bytes) : 0;
        b.w32(cell + kTextAt, copies ? copy : data);
        b.w32(cell + kCopyAt, copy);
        b.w32(cell + kCopyBytesAt, copy != 0 ? bytes : 0);
        give(pool, old, old_bytes);
    } else if (tag == LBNCA_Integer && data != 0 && (flags & kCopiesInteger) != 0) {
        Bus from(*machine_);
        b.w32(cell + kValueAt, from.r32(data));
        b.w32(cell + kIntegerAt, cell + kValueAt);
    } else if (const u32 at = long_at(tag); at != kNowhere) {
        b.w32(cell + at, data);
    } else if (const u32 at = word_at(tag); at != kNowhere) {
        b.w16(cell + at, data & 0xFFFF);
    } else if (const u32 bit = cell_bit(tag); bit != 0) {
        put_bit(b, cell + kCellFlagsAt, bit, data != 0);
    } else {
        return false;
    }
    // A cell shows one thing.
    if (data != 0 && (tag == LBNCA_Text || tag == LBNCA_Integer || tag == LBNCA_Image)) {
        for (const u32 other : {kTextAt, kIntegerAt, kImageAt}) {
            if (other != long_at(tag)) {
                b.w32(cell + other, 0);
            }
        }
    }
    return true;
}

void Store::set_node(u32 at, u32 list) {
    const Node n = node(at);
    if (!n) {
        return;
    }
    Bus b(*machine_);
    const u32 head = at - kNodeHead;
    const u32 pool = b.r32(head + kPoolAt);
    u32 cell = cell_of(at, n.columns, 0);
    for (Tags t(b, list); t.next();) {
        switch (t.tag) {
        case LBNA_Selected:
            put_bit(b, head + kStateAt, kSelected, t.data != 0);
            break;
        case LBNA_CheckBox:
            put_bit(b, head + kStateAt, kCheckBox, t.data != 0);
            break;
        case LBNA_Checked:
            put_bit(b, head + kStateAt, kChecked, t.data != 0);
            break;
        case LBNA_Flags:
            b.w32(head + kFlagsAt, t.data);
            break;
        case LBNA_UserData:
            b.w32(head + kUserAt, t.data);
            break;
        case LBNA_Generation:
            b.w16(head + kGenerationAt, t.data & 0xFFFF);
            break;
        case LBNA_Column:
            cell = cell_of(at, n.columns, t.data & 0xFFFF);
            break;
        default:
            if (cell != 0) {
                set_cell(b, at, cell, pool, t.tag, t.data);
            }
            break;
        }
    }
}

bool Store::get_cell(Bus& b, u32 cell, u32 tag, u32 to) {
    if (const u32 at = long_at(tag); at != kNowhere) {
        b.w32(to, b.r32(cell + at));
    } else if (const u32 at = word_at(tag); at != kNowhere) {
        b.w32(to, static_cast<u32>(signed_word(b, cell + at)));
    } else if (const u32 bit = cell_bit(tag); bit != 0) {
        b.w32(to, (b.r16(cell + kCellFlagsAt) & bit) != 0 ? 1 : 0);
    } else {
        return false;
    }
    return true;
}

void Store::get_node(u32 at, u32 list) {
    const Node n = node(at);
    if (!n) {
        return;
    }
    Bus b(*machine_);
    u32 cell = cell_of(at, n.columns, 0);
    for (Tags t(b, list); t.next();) {
        switch (t.tag) {
        case LBNA_Selected:
            b.w32(t.data, n.selected ? 1 : 0);
            break;
        case LBNA_CheckBox:
            b.w32(t.data, n.check_box ? 1 : 0);
            break;
        case LBNA_Checked:
            b.w32(t.data, n.checked ? 1 : 0);
            break;
        case LBNA_Flags:
            b.w32(t.data, n.flags);
            break;
        case LBNA_UserData:
            b.w32(t.data, n.user);
            break;
        case LBNA_Generation:
            b.w32(t.data, static_cast<u32>(n.generation));
            break;
        case LBNA_NumColumns:
            b.w32(t.data, n.columns);
            break;
        case LBNA_Column:
            cell = cell_of(at, n.columns, t.data & 0xFFFF);
            break;
        default:
            if (cell != 0) {
                get_cell(b, cell, t.tag, t.data);
            }
            break;
        }
    }
}

NodeCell Store::cell(const Node& n, u32 column) const {
    NodeCell out;
    const u32 at = n ? cell_of(n.at, n.columns, column) : 0;
    if (at == 0) {
        return out;
    }
    Bus b(*machine_);
    const u32 flags = b.r16(at + kCellFlagsAt);
    out.text = b.r32(at + kTextAt);
    out.integer = b.r32(at + kIntegerAt);
    out.image = b.r32(at + kImageAt);
    out.sel_image = b.r32(at + kSelImageAt);
    out.hook = b.r32(at + kHookAt);
    out.hook_height = std::max(0, signed_word(b, at + kHookHeightAt));
    out.justify = b.r16(at + kJustifyAt);
    out.vertical = b.r16(at + kVerticalAt);
    out.style = b.r16(at + kStyleAt);
    out.wraps = (flags & kWraps) != 0;
    out.most = b.r16(at + kMostCharsAt);
    out.editable = (flags & kEditable) != 0 && out.text != 0 && out.most != 0 &&
                   out.text == b.r32(at + kCopyAt);
    out.edit_tags = b.r32(at + kEditTagsAt);
    if ((n.flags & LBFLG_CUSTOMPENS) != 0) {
        out.text_pen = pen_value(b.r16(at + kTextPenAt));
        out.ground_pen = pen_value(b.r16(at + kGroundPenAt));
        out.fill_pen = pen_value(b.r16(at + kFillPenAt));
    }
    return b.ok() ? out : NodeCell{};
}

bool Store::change_text(u32 at, u32 column, const sombrero::Chars& text) {
    const NodeCell now = cell(node(at), column);
    if (!now.editable) {
        return false;
    }
    Bus b(*machine_);
    const Node n = node(at);
    const u32 cell = cell_of(at, n.columns, column);
    const u32 pool = b.r32(at - kNodeHead + kPoolAt);
    const u32 length = std::min(text.size(), now.most);
    if (b.r32(cell + kCopyBytesAt) <= length) {
        // It was copied before the cell was given room for more.
        const u32 bytes = now.most + 1;
        const u32 copy = take(pool, bytes);
        // A patch of exec's function may have changed the cell meanwhile.
        const NodeCell then = this->cell(node(at), column);
        if (copy == 0 || !then.editable || then.text != now.text) {
            give(pool, copy, bytes);
            return false;
        }
        const u32 old_bytes = b.r32(cell + kCopyBytesAt);
        b.w32(cell + kTextAt, copy);
        b.w32(cell + kCopyAt, copy);
        b.w32(cell + kCopyBytesAt, bytes);
        write_text(b, copy, text.data(), length);
        give(pool, now.text, old_bytes);
        return b.ok();
    }
    write_text(b, now.text, text.data(), length);
    return b.ok();
}

i32 Store::number(const NodeCell& cell) const {
    Bus b(*machine_);
    const u32 value = cell.integer != 0 ? b.r32(cell.integer) : 0;
    return b.ok() ? static_cast<i32>(value) : 0;
}

void Store::set_selected(u32 at, bool on) const {
    if (node(at)) {
        Bus b(*machine_);
        put_bit(b, at - kNodeHead + kStateAt, kSelected, on);
    }
}

void Store::set_checked(u32 at, bool on) const {
    if (node(at)) {
        Bus b(*machine_);
        put_bit(b, at - kNodeHead + kStateAt, kChecked, on);
    }
}

void Store::change_flags(u32 at, u32 on, u32 off) const {
    Bus b(*machine_);
    const u32 flags = at - kNodeHead + kFlagsAt;
    b.w32(flags, (b.r32(flags) & ~off) | on);
}

void Store::show_children(u32 at, i32 depth, u32 list) {
    const Node parent = node(at);
    if (at != 0 && !parent) {
        return;
    }
    const i32 from = parent ? parent.generation : 0;
    const auto shows = [&](const Node& n) {
        if (n.generation <= from) {
            return false;
        }
        const i64 below = i64{n.generation} - from;
        if (depth < 0 || below <= depth) {
            const bool opens = (depth < 0 || below < depth) && (n.flags & LBFLG_HASCHILDREN) != 0;
            change_flags(n.at, opens ? LBFLG_SHOWCHILDREN : 0, LBFLG_HIDDEN);
        }
        return true;
    };
    if (!parent) {
        each(list, shows);
        return;
    }
    change_flags(at, LBFLG_SHOWCHILDREN, 0);
    Bus b(*machine_);
    ListLoop loop;
    for (u32 next = b.r32(at); b.ok() && !loop.met(next); next = b.r32(next)) {
        const Node n = node(next);
        if (!n || !shows(n)) {
            return;
        }
    }
}

void Store::hide_children(u32 at, u32 list) {
    const Node parent = node(at);
    if (at != 0 && !parent) {
        return;
    }
    if (!parent) {
        each(list, [&](const Node& n) {
            change_flags(n.at, n.generation > 1 ? LBFLG_HIDDEN : 0, LBFLG_SHOWCHILDREN);
            return true;
        });
        return;
    }
    change_flags(at, 0, LBFLG_SHOWCHILDREN);
    Bus b(*machine_);
    ListLoop loop;
    for (u32 next = b.r32(at); b.ok() && !loop.met(next); next = b.r32(next)) {
        const Node n = node(next);
        if (!n || n.generation <= parent.generation) {
            return;
        }
        if (n.generation == parent.generation + 1) {
            change_flags(next, LBFLG_HIDDEN, 0);
        }
    }
}

void Store::select_all(u32 list, bool on) {
    each(list, [&](const Node& n) {
        set_selected(n.at, on && !n.fixed());
        return true;
    });
}

// --- columns --------------------------------------------------------------------------

u32 Store::own_columns(u32 at) const {
    if (at < kColumnsHead || (at & 1) != 0) {
        return kNoColumns;
    }
    Bus b(*machine_);
    const u32 head = at - kColumnsHead;
    const bool ours = b.r32(head) == at && b.r32(head + 4) == kColumnsMagic;
    const u32 count = ours ? b.r32(head + 8) : kNoColumns;
    return b.ok() ? count : kNoColumns;
}

u32 Store::make_columns(u32 count, u32 list) {
    Bus b(*machine_);
    count &= 0xFFFF;
    const u32 pool = tags::data(b, LBCIA_MemPool, list, 0);
    if (count == 0 || count > kMostColumns || !b.ok()) {
        return 0;
    }
    const u32 bytes = kColumnsHead + (count + 1) * ColumnInfo_SIZEOF + count * kColumnBytes;
    const u32 room = take(pool, bytes);
    if (room == 0) {
        return 0;
    }
    const u32 at = room + kColumnsHead;
    b.w32(room, at);
    b.w32(room + 4, kColumnsMagic);
    b.w32(room + 8, count);
    b.w32(room + 12, pool);
    b.w32(room + 16, bytes);
    b.w16(at + count * ColumnInfo_SIZEOF + ci_Width, 0xFFFF);
    set_columns(at, list);
    return at;
}

void Store::free_columns(u32 at) {
    const u32 count = own_columns(at);
    if (count == kNoColumns) {
        return;
    }
    Bus b(*machine_);
    const u32 head = at - kColumnsHead;
    const u32 pool = b.r32(head + 12);
    const u32 bytes = b.r32(head + 16);
    b.w32(head, 0);
    b.w32(head + 4, 0);
    const u32 more = at + (count + 1) * ColumnInfo_SIZEOF;
    for (u32 i = 0; i < count && b.ok(); ++i) {
        const u32 own = more + i * kColumnBytes;
        give(pool, b.r32(own + kTitleCopyAt), b.r32(own + kTitleBytesAt));
    }
    if (b.ok()) {
        give(pool, head, bytes);
    }
}

bool Store::set_columns(u32 at, u32 list) {
    const u32 count = own_columns(at);
    if (count == kNoColumns) {
        return false;
    }
    Bus b(*machine_);
    const u32 pool = b.r32(at - kColumnsHead + 12);
    const u32 more = at + (count + 1) * ColumnInfo_SIZEOF;
    u32 column = 0;
    bool good = true;
    for (Tags t(b, list); t.next();) {
        if (t.tag == LBCIA_Column) {
            column = t.data & 0xFFFF;
            good = good && column < count;
            continue;
        }
        if (column >= count) {
            continue;
        }
        const u32 info = at + column * ColumnInfo_SIZEOF;
        const u32 own = more + column * kColumnBytes;
        const u32 flags = b.r32(info + ci_Flags);
        const auto put = [&](u32 bits, bool on) {
            b.w32(info + ci_Flags, on ? flags | bits : flags & ~bits);
        };
        switch (t.tag) {
        case LBCIA_Title: {
            const u32 old = b.r32(own + kTitleCopyAt);
            const u32 old_bytes = b.r32(own + kTitleBytesAt);
            u32 bytes = 0;
            const bool copies = t.data != 0 && (b.r32(own + kColumnFlagsAt) & kCopiesTitle) != 0;
            const u32 copy = copies ? copy_text(pool, t.data, 0, bytes) : 0;
            good = good && (!copies || copy != 0);
            b.w32(info + ci_Title, copies ? copy : t.data);
            b.w32(own + kTitleCopyAt, copy);
            b.w32(own + kTitleBytesAt, copy != 0 ? bytes : 0);
            give(pool, old, old_bytes);
            break;
        }
        case LBCIA_Weight:
            b.w16(info + ci_Width, std::min(t.data, 0x7FFFu));
            put(CIF_FIXED, false);
            break;
        case LBCIA_Width:
            b.w16(info + ci_Width, std::min(t.data, 0x7FFFu));
            put(CIF_FIXED, true);
            break;
        case LBCIA_Flags:
            b.w32(info + ci_Flags, t.data);
            break;
        case LBCIA_Separator:
            put(CIF_NOSEPARATORS, t.data == 0);
            break;
        case LBCIA_HorizJustify:
            b.w32(info + ci_Flags, (flags & ~(CIF_CENTER | CIF_RIGHT)) |
                                       (t.data == LCJ_CENTER  ? CIF_CENTER
                                        : t.data == LCJ_RIGHT ? CIF_RIGHT
                                                              : 0));
            break;
        case LBCIA_AutoSort:
        case LBCIA_SortArrow:
        case LBCIA_CopyTitle: {
            const u32 bit = t.tag == LBCIA_AutoSort    ? kAutoSorts
                            : t.tag == LBCIA_SortArrow ? kHasArrow
                                                       : kCopiesTitle;
            const u32 bits = b.r32(own + kColumnFlagsAt);
            b.w32(own + kColumnFlagsAt, t.data != 0 ? bits | bit : bits & ~bit);
            if (t.tag == LBCIA_AutoSort && t.data != 0) {
                put(CIF_SORTABLE, true);
            }
            break;
        }
        case LBCIA_SortDirection:
            b.w32(own + kDirectionAt, t.data);
            break;
        case LBCIA_CompareHook:
            b.w32(own + kCompareAt, t.data);
            break;
        case LBCIA_UserData:
            b.w32(own + kColumnUserAt, t.data);
            break;
        default:
            if (const u32 bit = column_bit(t.tag); bit != 0) {
                put(bit, t.data != 0);
            }
            break;
        }
    }
    return good && b.ok();
}

u32 Store::get_columns(u32 at, u32 list) {
    const u32 count = own_columns(at);
    if (count == kNoColumns) {
        return 0;
    }
    Bus b(*machine_);
    u32 column = 0;
    u32 got = 0;
    for (Tags t(b, list); t.next();) {
        if (t.tag == LBCIA_Column) {
            column = t.data & 0xFFFF;
            continue;
        }
        if (column >= count) {
            continue;
        }
        const u32 info = at + column * ColumnInfo_SIZEOF;
        const u32 own = at + (count + 1) * ColumnInfo_SIZEOF + column * kColumnBytes;
        const u32 flags = b.r32(info + ci_Flags);
        const u32 more = b.r32(own + kColumnFlagsAt);
        const bool fixed = (flags & CIF_FIXED) != 0;
        const u32 width = static_cast<u32>(std::max(0, signed_word(b, info + ci_Width)));
        u32 value = 0;
        switch (t.tag) {
        case LBCIA_Title:
            value = b.r32(info + ci_Title);
            break;
        case LBCIA_Weight:
            value = fixed ? 0 : width;
            break;
        case LBCIA_Width:
            value = fixed ? width : 0;
            break;
        case LBCIA_Flags:
            value = flags;
            break;
        case LBCIA_Separator:
            value = (flags & CIF_NOSEPARATORS) == 0 ? 1 : 0;
            break;
        case LBCIA_HorizJustify:
            value = (flags & CIF_RIGHT) != 0    ? LCJ_RIGHT
                    : (flags & CIF_CENTER) != 0 ? LCJ_CENTER
                                                : LCJ_LEFT;
            break;
        case LBCIA_AutoSort:
            value = (more & kAutoSorts) != 0 ? 1 : 0;
            break;
        case LBCIA_SortArrow:
            value = (more & kHasArrow) != 0 ? 1 : 0;
            break;
        case LBCIA_SortDirection:
            value = b.r32(own + kDirectionAt);
            break;
        case LBCIA_CompareHook:
            value = b.r32(own + kCompareAt);
            break;
        case LBCIA_UserData:
            value = b.r32(own + kColumnUserAt);
            break;
        default:
            if (column_bit(t.tag) == 0) {
                continue;
            }
            value = (flags & column_bit(t.tag)) != 0 ? 1 : 0;
            break;
        }
        b.w32(t.data, value);
        got += b.ok() ? 1 : 0;
    }
    return got;
}

u32 Store::count_columns(u32 at) const {
    if (const u32 own = own_columns(at); own != kNoColumns || at == 0) {
        return own;
    }
    Bus b(*machine_);
    u32 count = 0;
    while (count < kMostColumns && word(b, at + count * ColumnInfo_SIZEOF + ci_Width) != -1 &&
           b.ok()) {
        ++count;
    }
    return b.ok() ? count : kNoColumns;
}

bool Store::column(u32 at, u32 number, ColumnInfo& out) const {
    const u32 own = own_columns(at);
    Bus b(*machine_);
    const u32 info = at + number * ColumnInfo_SIZEOF;
    out = {};
    out.width = signed_word(b, info + ci_Width);
    out.title = b.r32(info + ci_Title);
    out.flags = b.r32(info + ci_Flags);
    if (own != kNoColumns && number < own) {
        const u32 more = at + (own + 1) * ColumnInfo_SIZEOF + number * kColumnBytes;
        const u32 flags = b.r32(more + kColumnFlagsAt);
        out.direction = b.r32(more + kDirectionAt);
        out.hook = b.r32(more + kCompareAt);
        out.auto_sort = (flags & kAutoSorts) != 0;
        out.arrow = (flags & kHasArrow) != 0;
    }
    return at != 0 && b.ok() && out.width != -1;
}

void Store::note_width(u32 at, u32 number, i32 pixels) {
    ColumnInfo old;
    if (column(at, number, old)) {
        Bus b(*machine_);
        const u32 info = at + number * ColumnInfo_SIZEOF;
        b.w16(info + ci_Width, static_cast<u32>(std::min(pixels, 0x7FFF)));
        b.w32(info + ci_Flags, old.flags | CIF_FIXED);
    }
}

void Store::note_direction(u32 at, u32 number, u32 direction) {
    if (const u32 own = own_columns(at); own != kNoColumns && number < own) {
        Bus b(*machine_);
        b.w32(at + (own + 1) * ColumnInfo_SIZEOF + number * kColumnBytes + kDirectionAt, direction);
    }
}

}
