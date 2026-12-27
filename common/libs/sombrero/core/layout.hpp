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

#include "../../../types.hpp"
#include "../../gfx.hpp"

// The layout solver of Sombrero: boxes with a least, a wanted and a largest
// size share the room of a row or a column. It draws nothing and asks
// nobody: whoever owns the objects fills in an Item for each, measures the
// group, which makes it an item of the group around it, and places the items
// in the box the group was given. It keeps no state, so a resize places the
// same items again.

namespace hombre::sombrero {

// A size without an upper limit: gadget boxes are words.
inline constexpr i32 kNoLimit = 0x7FFF;

// The size an item takes along one axis. With a weight of 0 it keeps its
// least size, otherwise it shares the room by its weight.
struct Span {
    i32 least = 0;
    i32 wanted = 0;
    i32 most = kNoLimit;
    u32 weight = 100;
};

enum class Axis : u8 { X, Y };
enum class Align : u8 { Start, End, Centre };

// How an item stands to its group's column of labels: Whole takes the full
// width, Column leaves the label its place, which may stay empty.
enum class LabelUse : u8 { Whole, Column };

struct Item {
    Span width{};
    Span height{};
    LabelUse label_use = LabelUse::Whole;
    i32 label_width = 0;
    i32 label_height = 0;
    // Set by arrange: the item's own box, and the one of its label, which is
    // empty when it has none.
    Rect place{0, 0, -1, -1};
    Rect label_place{0, 0, -1, -1};

    // arrange's own, so that it needs no memory: the spans with the label's
    // room, and the size found along the group's axis.
    struct Work {
        Span across{};
        Span down{};
        i32 size = 0;
        bool settled = false;
    } work{};
};

struct Group {
    Axis axis = Axis::X;
    i32 spacing = 0;  // between two items
    i32 left = 0;     // and round them all
    i32 top = 0;
    i32 right = 0;
    i32 bottom = 0;
    Align align_x = Align::Start;
    Align align_y = Align::Start;
    // Every item gets at least the least size of the largest one.
    bool even = false;
    // Room no item can take stays behind them instead of between them.
    bool shrink = false;
    // Takes no more than the least width, or height, of its items.
    bool least_width = false;
    bool least_height = false;
    // The labels' column: on the right of the items when labels_right, at
    // least label_column wide, label_gap from them.
    bool labels_right = false;
    i32 label_column = 0;
    i32 label_gap = 4;
};

// The size of a group from its items; the weights are for its owner to set.
struct Extent {
    Span width{};
    Span height{};
};

// The width of the labels' column, 0 for no labels.
i32 label_column(const Group&, const Item* items, usize count);
Extent measure(const Group&, const Item* items, usize count);
// Places the items inside box. A box smaller than the least size squeezes
// them all, so none is ever placed outside it.
void arrange(const Group&, Item* items, usize count, const Rect& box);

constexpr i32 width_of(const Rect& r) { return r.x1 - r.x0 + 1; }
constexpr i32 height_of(const Rect& r) { return r.y1 - r.y0 + 1; }

}
