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

#include "../../dos_date.hpp"
#include "../../format.hpp"
#include "../../types.hpp"

// The rules of a drawer window's toolbar and list view: the button boxes,
// the view modes a DrawerData keeps, the order of list rows and the text of
// their columns. None of it touches guest memory.

namespace hombre::workbench_list {

// dd_ViewModes of struct DrawerData.
inline constexpr u8 kViewDefault = 0;  // the view of the window it was opened from
inline constexpr u8 kViewIcon = 1;
inline constexpr u8 kViewName = 2;
inline constexpr u8 kViewDate = 3;
inline constexpr u8 kViewSize = 4;
inline constexpr u8 kViewType = 5;

// A stored view mode, or fallback for 0 and for a value no Workbench knows.
constexpr u8 view_or(u32 stored, u8 fallback) {
    return stored >= kViewIcon && stored <= kViewType ? static_cast<u8>(stored) : fallback;
}
constexpr bool is_list(u8 view) { return view >= kViewName && view <= kViewType; }
// The word the log uses for a view: icon, name, date, size or type.
constexpr const char* view_word(u8 view) {
    return view == kViewName ? "name"
           : view == kViewDate ? "date"
           : view == kViewSize ? "size"
           : view == kViewType ? "type"
                               : "icon";
}

// do_Type of struct DiskObject.
inline constexpr u8 kTypeDisk = 1;
inline constexpr u8 kTypeDrawer = 2;
inline constexpr u8 kTypeTool = 3;
inline constexpr u8 kTypeProject = 4;
inline constexpr u8 kTypeGarbage = 5;
// A disk, drawer or trashcan: an icon that opens a window of files.
constexpr bool holds_files(u8 type) {
    return type == kTypeDisk || type == kTypeDrawer || type == kTypeGarbage;
}

// --- the toolbar of a drawer window ---
// The buttons in their order along the strip, which is also their order in
// the gadget list and in the skins' icon sets.
inline constexpr u32 kParent = 0;
inline constexpr u32 kViewIcons = 1;
inline constexpr u32 kViewList = 2;
inline constexpr u32 kNewDrawer = 3;
inline constexpr u32 kInformation = 4;
inline constexpr u32 kDelete = 5;
inline constexpr u32 kButtons = 6;
inline constexpr u32 kNoButton = 0xFF;
inline constexpr const char* kButtonNames[kButtons] = {
    "parent", "view_icons", "view_list", "new_drawer", "information", "delete"};
inline constexpr i32 kButtonSide = 20;
inline constexpr i32 kIconSide = 16;
inline constexpr i32 kIconInset = (kButtonSide - kIconSide) / 2;
// Left edges: 2 pixels apart inside a group, 8 between the groups
// (parent | the views | new drawer, information, delete).
inline constexpr i32 kButtonLeft[kButtons] = {4, 32, 54, 82, 104, 126};
// After the scroll gadgets' ids 1 to 6.
inline constexpr u16 kFirstButtonId = 7;
// The right border a drawer's size gadget makes: chrome::kSizeBorderRight.
inline constexpr i32 kSizeBorderRight = 14;
// The buttons' top edge: two rows below the line under the title bar.
constexpr i32 toolbar_top(i32 bar_height) { return bar_height + 3; }
// The top border Intuition gives a window with the buttons: two rows of frame
// below them.
constexpr i32 toolbar_border_top(i32 bar_height) {
    return toolbar_top(bar_height) + kButtonSide + 2;
}
// The rows the strip adds to the top border, whatever the bar's height.
inline constexpr i32 kToolbarRows = toolbar_border_top(0) - 1;
// The narrowest drawer window: every button, a margin and the right border.
inline constexpr i32 kToolbarMinWidth =
    kButtonLeft[kButtons - 1] + kButtonSide + 4 + kSizeBorderRight;
static_assert(kToolbarRows == 24 && kToolbarMinWidth == 164 && kIconInset == 2);

// --- the rows of a list ---
inline constexpr i32 kListMarginX = 4;  // the rows' left edge in the drawer
inline constexpr i32 kListMarginY = 4;  // the first row's top
inline constexpr i32 kRowPadX = 2;      // between a row's box and its first and last text
inline constexpr i32 kRowGapY = 2;      // a row is the font's height and this
inline constexpr i32 kColumnGap = 16;

// What a list row shows of the file an icon stands for, read with Examine.
struct RowFacts {
    bool known = false;     // the facts were read
    bool has_file = false;  // the file or drawer the icon stands for is there
    u32 size = 0;           // bytes, for a file
    u32 protection = 0;     // fib_Protection
    u32 days = 0;           // the DateStamp
    u32 minutes = 0;
    u32 ticks = 0;
};

// The parts of a row the order looks at.
struct RowKey {
    const char* name;
    u8 type;
    const RowFacts* facts;
};

// The widths of a list's columns, the widest text of each.
struct Columns {
    i32 name = 0;
    i32 size = 0;
    i32 protection = 0;
    i32 date = 0;
    i32 time = 0;
};

// Where each column starts in a row, from the row's left edge; size_end is
// one past the right-aligned size column, width the row's whole width.
struct ColumnPlaces {
    i32 name = 0;
    i32 size_end = 0;
    i32 protection = 0;
    i32 date = 0;
    i32 time = 0;
    i32 width = 0;
};

constexpr ColumnPlaces place_columns(const Columns& c) {
    ColumnPlaces p;
    p.name = kRowPadX;
    p.size_end = p.name + c.name + kColumnGap + c.size;
    p.protection = p.size_end + kColumnGap;
    p.date = p.protection + c.protection + kColumnGap;
    p.time = p.date + c.date + kColumnGap;
    p.width = p.time + c.time + kRowPadX;
    return p;
}

inline char fold_ascii(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

inline bool name_less(const char* a, const char* b) {
    for (u32 i = 0;; ++i) {
        const char ca = fold_ascii(a[i]);
        const char cb = fold_ascii(b[i]);
        if (ca != cb) {
            return ca < cb;
        }
        if (ca == '\0') {
            return false;
        }
    }
}

constexpr u8 type_rank(u8 type) {
    return holds_files(type) ? 0 : type == kTypeTool ? 1 : type == kTypeProject ? 2 : 3;
}

inline bool row_before(u8 view, const RowKey& a, const RowKey& b) {
    if (view == kViewDate && a.facts->has_file != b.facts->has_file) {
        return a.facts->has_file;
    }
    if (view == kViewDate && a.facts->has_file) {
        if (a.facts->days != b.facts->days) {
            return a.facts->days > b.facts->days;
        }
        if (a.facts->minutes != b.facts->minutes) {
            return a.facts->minutes > b.facts->minutes;
        }
        if (a.facts->ticks != b.facts->ticks) {
            return a.facts->ticks > b.facts->ticks;
        }
    }
    if (view == kViewSize) {
        const bool a_files = holds_files(a.type);
        if (a_files != holds_files(b.type)) {
            return a_files;
        }
        if (!a_files) {
            const u32 a_size = a.facts->has_file ? a.facts->size : 0;
            const u32 b_size = b.facts->has_file ? b.facts->size : 0;
            if (a_size != b_size) {
                return a_size < b_size;
            }
        }
    }
    if (view == kViewType && type_rank(a.type) != type_rank(b.type)) {
        return type_rank(a.type) < type_rank(b.type);
    }
    return name_less(a.name, b.name);
}

inline void format_size(u8 type, const RowFacts& facts, char (&out)[16]) {
    const char* word = type == kTypeDrawer ? "Drawer"
                       : type == kTypeDisk ? "Disk"
                       : type == kTypeGarbage ? "Trashcan"
                                              : nullptr;
    if (word == nullptr && !facts.has_file) {
        word = "-";
    }
    if (word != nullptr) {
        u32 i = 0;
        for (; word[i] != '\0'; ++i) {
            out[i] = word[i];
        }
        out[i] = '\0';
        return;
    }
    format_u64(out, sizeof out, facts.size, 10);
}

inline void format_protection(u32 protection, char (&out)[9]) {
    constexpr char kLetters[8] = {'h', 's', 'p', 'a', 'r', 'w', 'e', 'd'};
    for (u32 i = 0; i < 8; ++i) {
        const u32 bit = 7 - i;
        const bool set = (protection & (1u << bit)) != 0;
        // The four high bits grant a right, the four low bits deny it.
        const bool granted = bit >= 4 ? set : !set;
        out[i] = granted ? kLetters[i] : '-';
    }
    out[8] = '\0';
}

inline void format_stamp(const RowFacts& facts, char (&date)[16], char (&time)[16]) {
    if (!facts.has_file) {
        date[0] = '\0';
        time[0] = '\0';
        return;
    }
    dos_format_date(DosStamp{facts.days, facts.minutes, facts.ticks}, FORMAT_DOS, 0, 0, date,
                    sizeof date, nullptr, 0, time, sizeof time);
}

}
