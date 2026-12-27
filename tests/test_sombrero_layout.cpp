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

#include "libs/sombrero/core/layout.hpp"
#include "check.hpp"
#include "failing_memory.hpp"

#include <vector>

using namespace hombre;
using namespace hombre::sombrero;

namespace {

Item item(i32 least_w, i32 least_h, u32 weight_w = 100, u32 weight_h = 100) {
    Item it;
    it.width = Span{least_w, least_w, kNoLimit, weight_w};
    it.height = Span{least_h, least_h, kNoLimit, weight_h};
    return it;
}

void check_rect(const Rect& r, i32 x0, i32 y0, i32 x1, i32 y1) {
    CHECK_EQ(r.x0, x0);
    CHECK_EQ(r.y0, y0);
    CHECK_EQ(r.x1, x1);
    CHECK_EQ(r.y1, y1);
}

constexpr Rect box(i32 width, i32 height) { return Rect{0, 0, width - 1, height - 1}; }

void test_weights_share_the_room() {
    Item items[] = {item(10, 5), item(10, 5, 300), item(20, 5, 0)};
    Group g;
    g.spacing = 5;
    arrange(g, items, 3, box(230, 20));
    check_rect(items[0].place, 0, 0, 49, 19);
    check_rect(items[1].place, 55, 0, 204, 19);
    check_rect(items[2].place, 210, 0, 229, 19);
    // The same items again in another box, as a resize does.
    arrange(g, items, 3, Rect{100, 50, 189, 69});
    CHECK_EQ(items[0].place.x0, 100);
    CHECK_EQ(items[2].place.x1, 189);
    CHECK_EQ(width_of(items[0].place) + width_of(items[1].place), 60);
}

void test_limits_are_kept() {
    Item items[] = {item(10, 5), item(60, 5), item(10, 5)};
    items[0].width.most = 20;
    Group g;
    arrange(g, items, 3, box(120, 10));
    CHECK_EQ(width_of(items[0].place), 20);
    CHECK_EQ(width_of(items[1].place), 60);
    CHECK_EQ(width_of(items[2].place), 40);
}

void test_no_pixel_is_lost() {
    for (i32 width = 0; width < 200; ++width) {
        Item items[] = {item(3, 1), item(7, 1, 33), item(1, 1, 51), item(4, 1, 0)};
        Group g;
        g.spacing = 2;
        arrange(g, items, 4, box(width, 10));
        i32 next = 0;
        for (const Item& it : items) {
            CHECK(it.place.x0 >= next);
            CHECK(it.place.x1 <= width - 1);
            CHECK(width_of(it.place) >= 0);
            next = it.place.x1 + 1;
        }
        if (width >= 21) {
            CHECK_EQ(items[3].place.x1, width - 1);
            CHECK(width_of(items[1].place) >= 7);
        }
    }
}

void test_left_over_room() {
    Item items[] = {item(10, 5, 0), item(10, 5, 0), item(10, 5, 0)};
    Group g;
    g.spacing = 2;
    arrange(g, items, 3, box(100, 5));
    CHECK_EQ(items[0].place.x0, 0);
    CHECK_EQ(items[1].place.x0, 45);
    CHECK_EQ(items[2].place.x1, 99);
    g.shrink = true;
    arrange(g, items, 3, box(100, 5));
    CHECK_EQ(items[2].place.x1, 33);
    g.align_x = Align::End;
    arrange(g, items, 3, box(100, 5));
    CHECK_EQ(items[0].place.x0, 66);
    CHECK_EQ(items[2].place.x1, 99);
}

void test_the_other_axis() {
    Item items[] = {item(10, 6, 100, 0), item(10, 5)};
    items[1].height.most = 12;
    Group g;
    g.align_y = Align::Centre;
    g.top = 2;
    g.bottom = 4;
    arrange(g, items, 2, box(20, 26));
    CHECK_EQ(items[0].place.y0, 9);
    CHECK_EQ(height_of(items[0].place), 6);
    CHECK_EQ(items[1].place.y0, 6);
    CHECK_EQ(height_of(items[1].place), 12);
}

void test_measure() {
    Item items[] = {item(10, 6), item(20, 9)};
    items[0].width.wanted = 30;
    Group g;
    g.spacing = 3;
    g.left = g.right = g.top = g.bottom = 2;
    Extent e = measure(g, items, 2);
    CHECK_EQ(e.width.least, 37);
    CHECK_EQ(e.width.wanted, 57);
    CHECK_EQ(e.width.most, kNoLimit);
    CHECK_EQ(e.height.least, 13);
    g.even = true;
    e = measure(g, items, 2);
    CHECK_EQ(e.width.least, 47);
    g.even = false;
    g.shrink = true;
    items[0].width.most = 30;
    items[1].width.weight = 0;
    CHECK_EQ(measure(g, items, 2).width.most, 57);
    g.axis = Axis::Y;
    e = measure(g, items, 2);
    CHECK_EQ(e.width.least, 24);
    CHECK_EQ(e.height.least, 22);
    CHECK_EQ(measure(g, nullptr, 0).width.least, 4);
}

void test_labels() {
    Item items[] = {item(10, 10), item(10, 10), item(10, 10)};
    items[0].label_use = items[1].label_use = LabelUse::Column;
    items[0].label_width = 40;
    items[0].label_height = 8;
    Group g;
    g.axis = Axis::Y;
    CHECK_EQ(label_column(g, items, 3), 40);
    CHECK_EQ(measure(g, items, 3).width.least, 54);
    arrange(g, items, 3, box(100, 30));
    check_rect(items[0].place, 44, 0, 99, 9);
    check_rect(items[0].label_place, 0, 1, 39, 8);
    // One without a label of its own keeps the column empty, one outside
    // the column takes the whole width.
    CHECK_EQ(items[1].place.x0, 44);
    CHECK(items[1].label_place.x1 < items[1].label_place.x0);
    CHECK_EQ(items[2].place.x0, 0);
    // Shorter labels stand against the items; a column may be made wider.
    g.label_column = 50;
    arrange(g, items, 3, box(100, 30));
    CHECK_EQ(items[0].label_place.x0, 10);
    CHECK_EQ(items[0].place.x0, 54);
    g.labels_right = true;
    arrange(g, items, 3, box(100, 30));
    CHECK_EQ(items[0].place.x1, 45);
    CHECK_EQ(items[0].label_place.x0, 50);
}

void test_nested() {
    Item inner[] = {item(20, 10), item(30, 10)};
    Group row;
    row.spacing = 4;
    Item outer[] = {item(5, 5), item(0, 0)};
    const Extent e = measure(row, inner, 2);
    outer[1].width = e.width;
    outer[1].height = e.height;
    outer[1].height.weight = 0;
    Group column;
    column.axis = Axis::Y;
    column.spacing = 2;
    CHECK_EQ(measure(column, outer, 2).width.least, 54);
    arrange(column, outer, 2, box(104, 50));
    arrange(row, inner, 2, outer[1].place);
    check_rect(inner[0].place, 0, 40, 49, 49);
    check_rect(inner[1].place, 54, 40, 103, 49);
}

void test_too_little_room() {
    Item items[] = {item(40, 40), item(40, 40, 0)};
    Group g;
    g.spacing = 6;
    g.left = 5;
    for (i32 width = 0; width < 90; ++width) {
        arrange(g, items, 2, box(width, 3));
        for (const Item& it : items) {
            CHECK(it.place.x1 < (width > 5 ? width : 6));
            CHECK(it.place.y1 <= 2);
        }
    }
    items[0].width = Span{-5, 90000, -7, 0xFFFFFFFF};
    arrange(g, items, 2, box(100, 10));
    CHECK(items[0].place.x1 < 100);
    CHECK_EQ(measure(g, items, 2).width.least, 51);
}

// Items whose limits are met one after the other, more of them than there are
// patient rounds, and no memory for any of it.
void test_many_limits() {
    static Item items[400];
    i64 room = 0;
    for (u32 i = 0; i < 400; ++i) {
        items[i] = item(0, 5, 1 + i % 7);
        items[i].width.most = 2 + static_cast<i32>(i) * 3;
        items[i].width.wanted = 0;
        room += items[i].width.most;
    }
    const FailingMemory none(0);
    for (const i32 width : {500, 5000, 100000, 200000}) {
        arrange(Group{}, items, 400, box(width, 10));
        i32 last = -1;
        for (const Item& it : items) {
            CHECK_EQ(it.place.x0, last + 1);
            last = it.place.x1;
            CHECK(it.place.x1 - it.place.x0 + 1 <= it.width.most);
        }
        CHECK(last < width);
        CHECK_EQ(last, width - 1);
    }
    CHECK(room > 200000);
    CHECK_EQ(FailingMemory::refused(), 0u);
}

}

int main() {
    test_weights_share_the_room();
    test_limits_are_kept();
    test_no_pixel_is_lost();
    test_left_over_room();
    test_the_other_axis();
    test_measure();
    test_labels();
    test_nested();
    test_too_little_room();
    test_many_limits();
    return check::finish("test_sombrero_layout");
}
