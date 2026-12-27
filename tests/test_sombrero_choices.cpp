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

#include "failing_memory.hpp"
#include "libs/sombrero/core/choice.hpp"
#include "libs/sombrero/core/entry.hpp"
#include "libs/sombrero/core/gauge.hpp"
#include "libs/sombrero/core/popup.hpp"
#include "sombrero_picture.hpp"

#include <limits>

using namespace sombrero_test;

namespace {

constexpr i32 kLeast = std::numeric_limits<i32>::min();
constexpr i32 kMost = std::numeric_limits<i32>::max();

bool lets(Entry entry, const std::string& s) {
    return lets_in(entry, chars(s.c_str()), static_cast<u32>(s.size()));
}

i32 number(const std::string& s) {
    return number_of(chars(s.c_str()), static_cast<u32>(s.size()));
}

std::string digits(i32 n) {
    const Digits d = digits_of(n);
    return std::string(reinterpret_cast<const char*>(d.chars), d.length);
}

void test_entries() {
    for (const Entry entry : {Entry::Any, Entry::Number, Entry::Count, Entry::Real, Entry::Hex,
                              Entry::Address, Entry::Telephone}) {
        CHECK(lets(entry, ""));
        CHECK(lets(entry, "12"));
        CHECK_EQ(lets(entry, "12?"), entry == Entry::Any);
    }
    CHECK(lets(Entry::Number, "-"));
    CHECK(lets(Entry::Number, "-12"));
    CHECK(!lets(Entry::Number, "1-2"));
    CHECK(!lets(Entry::Count, "-1"));
    CHECK(lets(Entry::Real, "-1.5"));
    CHECK(lets(Entry::Real, "."));
    CHECK(!lets(Entry::Real, "1.5.2"));
    CHECK(lets(Entry::Hex, "00ffAB"));
    CHECK(!lets(Entry::Hex, "0g"));
    CHECK(lets(Entry::Address, "192.168.0."));
    CHECK(lets(Entry::Address, "255.255.255.255"));
    CHECK(!lets(Entry::Address, "256"));
    CHECK(!lets(Entry::Address, "1..2"));
    CHECK(!lets(Entry::Address, "1.2.3.4."));
    CHECK(!lets(Entry::Address, ".1"));
    CHECK(!lets(Entry::Address, "4294967297"));
    CHECK(lets(Entry::Telephone, "+46 (0)8-123/45"));
}

void test_numbers() {
    for (const i32 n : {0, 7, -7, 1000, kMost, kLeast}) {
        CHECK_EQ(number(digits(n)), n);
    }
    CHECK(digits(kLeast) == "-2147483648");
    CHECK_EQ(number(""), 0);
    CHECK_EQ(number("-"), 0);
    CHECK_EQ(number("  12a3"), 12);
    CHECK_EQ(number("99999999999999999999999"), kMost);
    CHECK_EQ(number("-99999999999999999999999"), kLeast);
    CHECK_EQ(stepped(5, 3, 0, 7), 7);
    CHECK_EQ(stepped(5, -30, 0, 7), 0);
    CHECK_EQ(stepped(kMost, kMost, kLeast, kMost), kMost);
    CHECK_EQ(stepped(kLeast, -i64{kMost}, kLeast, kMost), kLeast);
    // A range the wrong way round has its lower end.
    CHECK_EQ(stepped(5, 0, 9, 3), 9);
}

void test_rows() {
    const Rows rows{3, 10, 2};
    const Rect box{5, 20, 50, 60};
    CHECK_EQ(rows.height(), 34);
    CHECK_EQ(rows.row(box, 1).y0, 32);
    CHECK_EQ(rows.row(box, 1).y1, 41);
    CHECK_EQ(rows.row_at(box, 0), 0u);
    CHECK_EQ(rows.row_at(box, 31), 0u);
    CHECK_EQ(rows.row_at(box, 32), 1u);
    CHECK_EQ(rows.row_at(box, 500), 2u);
    CHECK_EQ((Rows{0, 10, 2}.row_at(box, 30)), kNoRow);
    CHECK_EQ((Rows{0, 10, 2}.height()), 0);
    CHECK_EQ((Rows{0xFFFFFFFF, 10, 2}.height()), kNoLimit);
    const Rect far = Rows{0xFFFFFFFF, 10, 2}.row(box, 0xFFFFFFF0);
    CHECK(far.y1 < far.y0);
    // Rows that lie over each other are still told apart by their step.
    CHECK_EQ((Rows{3, 10, -10}.row_at(box, 22)), 2u);
}

void test_marks_and_texts() {
    const Rect box{10, 0, 109, 19};
    const Size size = check_size(Font{});
    Marked m = place_marked(box, size, false);
    CHECK_EQ(m.mark.x0, 10);
    CHECK_EQ(width_of(m.mark), size.width);
    CHECK_EQ(m.text.x0, 10 + size.width + kMarkGap);
    CHECK_EQ(m.text.x1, 109);
    m = place_marked(box, size, true);
    CHECK_EQ(m.mark.x1, 109);
    CHECK_EQ(m.text.x0, 10);
    // A box too small for the mark squeezes it.
    m = place_marked(Rect{0, 0, 4, 4}, size, false);
    CHECK_EQ(m.mark.x1, 4);
    CHECK_EQ(m.mark.y1, 4);
    CHECK(m.text.x1 < m.text.x0);
    CHECK(radio_size(Font{0, 20, 15}).height >= 20);
}

void test_going_through_choices() {
    const auto odd = [](u32 row) { return row % 2 == 1; };
    CHECK_EQ(next_choice(1, 6, false, odd), 3u);
    CHECK_EQ(next_choice(5, 6, false, odd), 1u);
    CHECK_EQ(next_choice(1, 6, true, odd), 5u);
    CHECK_EQ(next_choice(kNoRow, 6, false, odd), 1u);
    CHECK_EQ(next_choice(kNoRow, 6, true, odd), 5u);
    CHECK_EQ(next_choice(1, 2, false, odd), 1u);
    CHECK_EQ(next_choice(0, 1, false, odd), kNoRow);
    CHECK_EQ(next_choice(0, 0, false, odd), kNoRow);
}

void test_gauges() {
    Gauge g;
    g.level = 50;
    CHECK_EQ(g.percent(), 50u);
    g.level = 500;
    CHECK_EQ(g.percent(), 100u);
    g.level = -5;
    CHECK_EQ(g.percent(), 0u);
    g = Gauge{};
    g.least = g.most = g.level = 3;
    CHECK_EQ(g.percent(), 0u);
    g.least = kLeast;
    g.most = kMost;
    g.level = 0;
    CHECK_EQ(g.percent(), 50u);

    for (const chrome::Skin skin : {chrome::Skin::Classic, chrome::Skin::Hombre,
                                    chrome::Skin::OS4, chrome::Skin::Elementary}) {
        Picture p(120, 30, 8, skin);
        const Canvas c = p.canvas();
        const Rect box{5, 3, 106, 22};  // a hundred pixels inside the frame
        g = Gauge{};
        g.level = 50;
        g.fill_pen = 40;
        g.empty_pen = 41;
        g.tick_pen = 42;
        g.ticks = 1;
        g.half_ticks = true;
        g.paint(c, Font{}, box, text_of("abcdefgh"), Align::Centre);
        CHECK(p.only_in(box));
        CHECK_EQ(p.at(6, 10), 40);
        CHECK_EQ(p.at(55, 10), 40);
        CHECK_EQ(p.at(105, 10), 41);
        // The mark in the middle is five high, those between are two.
        CHECK_EQ(p.count(Rect{6, 4, 105, 21}, 42), 5u + 2u * 2u);
        CHECK_EQ(p.at(56, 17), 42);
        CHECK_EQ(p.at(56, 16), 41);
        // The text changes its pen where the level ends.
        CHECK_EQ(p.drawn.size(), 2u);
        CHECK(p.drawn[0].text == "abcd");
        CHECK_EQ(p.drawn[0].pen, pen_of(c, Role::SelectedText));
        CHECK_EQ(p.drawn[1].x, p.drawn[0].x + 32);
        CHECK_EQ(p.drawn[1].pen, pen_of(c, Role::Text));

        Picture q(30, 120, 8, skin);
        g.upright = true;
        g.level = 25;
        g.paint(q.canvas(), Font{}, Rect{4, 4, 25, 105}, Text{}, Align::Start);
        CHECK(q.only_in(Rect{4, 4, 25, 105}));
        CHECK_EQ(q.at(6, 104), 40);
        CHECK_EQ(q.at(6, 80), 40);
        CHECK_EQ(q.at(6, 79), 41);
        // Too small for anything, and with more marks than there is room for.
        g.ticks = 0xFFFFFFFF;
        g.paint(q.canvas(), Font{}, Rect{4, 4, 5, 5}, text_of("x"), Align::End);
        g.paint(q.canvas(), Font{}, Rect{4, 4, 25, 105}, text_of("x"), Align::End);
        CHECK(q.only_in(Rect{4, 4, 25, 105}));
    }
}

void test_a_popup_of_a_given_width() {
    Picture p(300, 100);
    ListSource source;
    source.rows = [](void*) { return 3u; };
    source.cell = [](void*, u32, u32, Cell& cell) {
        cell.chars = chars("twenty characters it");
        cell.length = 20;
        return true;
    };
    Popup popup;
    Popup::Options options;
    options.screen = Rect{0, 0, 299, 99};
    CHECK(popup.open(p.canvas(), Font{}, source, Rect{10, 10, 59, 21}, options));
    CHECK(width_of(popup.box()) > 160);
    options.most_width = 1;
    CHECK(popup.open(p.canvas(), Font{}, source, Rect{10, 10, 59, 21}, options));
    CHECK_EQ(width_of(popup.box()), 50);
    options.least_width = 80;
    CHECK(popup.open(p.canvas(), Font{}, source, Rect{10, 10, 59, 21}, options));
    CHECK_EQ(width_of(popup.box()), 80);
    const Rect at = popup.box();
    popup.move_by(-at.x0, -at.y0);
    CHECK_EQ(popup.box().x0, 0);
    CHECK_EQ(popup.box().y0, 0);
    CHECK_EQ(popup.row_at(5, 5), 0u);
    CHECK(popup.paint(p.canvas()));
    CHECK(p.only_in(Rect{0, 0, at.x1 - at.x0, at.y1 - at.y0}));
}

}

int main() {
    test_entries();
    test_numbers();
    test_rows();
    test_marks_and_texts();
    test_going_through_choices();
    test_gauges();
    test_a_popup_of_a_given_width();
    return check::finish("test_sombrero_choices");
}
