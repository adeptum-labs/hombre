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
#include "libs/sombrero/core/text_edit.hpp"
#include "sombrero_picture.hpp"

using namespace sombrero_test;

namespace {

using Move = TextEdit::Move;

std::string text(const TextEdit& e) {
    return std::string(reinterpret_cast<const char*>(e.text()), e.length());
}

void set(TextEdit& e, const std::string& s) {
    e.set_text(chars(s.c_str()), static_cast<u32>(s.size()));
}

void type(TextEdit& e, const std::string& s) {
    for (const char c : s) {
        e.insert(static_cast<u8>(c));
    }
}

void test_typing() {
    TextEdit e;
    type(e, "hello");
    CHECK(text(e) == "hello");
    e.move(Move::Left);
    e.move(Move::Left);
    type(e, "XY");
    CHECK(text(e) == "helXYlo");
    CHECK(e.erase_left());
    CHECK(e.erase_right());
    CHECK(text(e) == "helXo");
    e.move(Move::End);
    CHECK(!e.erase_right());
    e.move(Move::Start);
    CHECK(!e.erase_left());
    e.set_replacing(true);
    type(e, "J");
    CHECK(text(e) == "JelXo");
    CHECK(e.clear());
    CHECK_EQ(e.length(), 0u);
    CHECK(!e.clear());
}

void test_words_and_marks() {
    TextEdit e;
    set(e, "one two, three");
    e.move(Move::End);
    e.move(Move::WordLeft);
    CHECK_EQ(e.cursor(), 9u);
    e.move(Move::WordLeft, true);
    CHECK_EQ(e.mark_first(), 4u);
    CHECK_EQ(e.mark_last(), 9u);
    CHECK(e.insert(chars("2 "), 2));
    CHECK(text(e) == "one 2 three");
    e.move(Move::Start);
    e.move(Move::WordRight);
    CHECK_EQ(e.cursor(), 4u);
    CHECK(e.erase_to(Move::End));
    CHECK(text(e) == "one ");
    e.mark_word(1);
    CHECK_EQ(e.mark_first(), 0u);
    CHECK_EQ(e.mark_last(), 3u);
    e.move(Move::Right);
    CHECK_EQ(e.cursor(), 3u);
    CHECK(!e.marked());
    e.mark_all();
    CHECK(e.erase_left());
    CHECK_EQ(e.length(), 0u);
}

void test_undo() {
    TextEdit e;
    set(e, "ab");
    e.move(Move::End);
    type(e, "cde");
    e.erase_left();
    CHECK(text(e) == "abcd");
    CHECK(e.undo());
    CHECK(text(e) == "abcde");
    // What was typed in one go goes in one go.
    CHECK(e.undo());
    CHECK(text(e) == "ab");
    CHECK(!e.undo());
    CHECK(e.redo());
    CHECK(e.redo());
    CHECK(text(e) == "abcd");
    CHECK(!e.redo());
    CHECK(e.restore());
    CHECK(text(e) == "ab");
    CHECK(!e.restore());
    CHECK(e.undo());
    CHECK(text(e) == "abcd");
}

void test_limits() {
    TextEdit e;
    e.set_most(4);
    CHECK(e.insert(chars("abcdef"), 6));
    CHECK(text(e) == "abcd");
    CHECK(!e.insert('x'));
    e.mark_all();
    CHECK(e.insert(chars("123456"), 6));
    CHECK(text(e) == "1234");
    e.set_most(2);
    CHECK(text(e) == "12");
    CHECK_EQ(e.cursor(), 2u);
    e.set_accept(
        [](void*, const u8* c, u32 length) {
            for (u32 i = 0; i < length; ++i) {
                if (c[i] < '0' || c[i] > '9') {
                    return false;
                }
            }
            return true;
        },
        nullptr);
    e.set_most(0);
    CHECK(!e.insert('x'));
    CHECK(e.insert('3'));
    CHECK(text(e) == "123");
    // What undo, redo and restore bring back keeps to a limit set since.
    TextEdit cut;
    set(cut, "begun long");
    cut.clear();
    cut.insert(chars("another"), 7);
    cut.set_most(3);
    CHECK(cut.undo());
    CHECK(cut.undo());
    CHECK(text(cut) == "beg");
    CHECK(cut.cursor() <= 3u);
    CHECK(cut.redo());
    CHECK(cut.redo());
    CHECK(text(cut) == "ano");
    CHECK(cut.restore());
    CHECK(text(cut) == "beg");
    CHECK(!cut.restore());
    TextEdit none;
    none.set_text(nullptr, 0);
    CHECK(!none.undo());
    CHECK(!none.erase_marked());
}

void test_showing() {
    for (const chrome::Skin skin : kSkins) {
        Picture p(80, 20, 8, skin);
        const Canvas c = p.canvas();
        const Rect box{5, 3, 70, 16};
        TextEdit e;
        set(e, "abcdefghijkl");
        e.move(Move::End);
        e.paint(c, Font{}, box, Align::Start, true, false);
        CHECK(p.only_in(box));
        // Eight characters and the cursor fill 66 pixels.
        CHECK(p.drawn.back().text == "efghijkl");
        CHECK_EQ(p.at(69, 9), pen_of(c, Role::Selected));
        CHECK_EQ(e.place_at(c, Font{}, 17), 6u);
        CHECK_EQ(e.place_at(c, Font{}, 900), 12u);
        e.move(Move::Start);
        e.paint(c, Font{}, box, Align::Start, true, false);
        e.move(Move::Right, true);
        p.drawn.clear();
        e.paint(c, Font{}, box, Align::Start, true, false);
        CHECK(p.drawn[0].text == "a");
        CHECK_EQ(p.drawn[0].pen, pen_of(c, Role::SelectedText));
        CHECK(p.drawn[1].text == "bcdefgh");
        set(e, "ab");
        e.set_replacing(true);
        e.move(Move::Start);
        p.drawn.clear();
        e.paint(c, Font{}, box, Align::End, false, true);
        CHECK_EQ(p.drawn[0].x, 55);
        CHECK_EQ(p.drawn[0].pen, pen_of(c, Role::GhostText));
        e.paint(c, Font{}, box, Align::Centre, true, false);
        CHECK(p.only_in(box));
        e.paint(c, Font{}, Rect{5, 3, 5, 16}, Align::Centre, true, false);
        CHECK(p.only_in(box));
    }
}

void test_without_memory() {
    TextEdit e;
    set(e, "abc");
    e.move(Move::End);
    e.insert('d');
    {
        const FailingMemory none(0);
        CHECK(!e.set_text(chars("other"), 5));
        CHECK(!e.insert('e'));
        CHECK(!e.erase_left());
        CHECK(!e.clear());
        CHECK(text(e) == "abcd");
        // A shorter text needs none.
        e.set_most(2);
        CHECK(text(e) == "ab");
    }
    e.set_most(0);
    CHECK(e.insert('e'));
    CHECK(text(e) == "abe");
}

void test_undo_of_a_long_text_ends() {
    TextEdit e;
    set(e, std::string(60000, 'x'));
    for (u32 i = 0; i < 40; ++i) {
        e.move(i % 2 == 0 ? Move::Start : Move::End);
        CHECK(e.insert('y'));
    }
    u32 undone = 0;
    while (e.undo()) {
        ++undone;
    }
    CHECK(undone >= 2 && undone < 10);
    CHECK_EQ(e.length(), 60040u - undone);
    while (e.redo()) {
        --undone;
    }
    CHECK_EQ(undone, 0u);
    CHECK_EQ(e.length(), 60040u);
}

}

int main() {
    test_typing();
    test_words_and_marks();
    test_undo();
    test_limits();
    test_showing();
    test_without_memory();
    test_undo_of_a_long_text_ends();
    return check::finish("test_sombrero_text_edit");
}
