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

#include "../../../slot_list.hpp"
#include "paint.hpp"
#include "shared.hpp"

// The editing of one line of text, for a string or a number: the characters,
// the cursor, what is marked and what can be undone. It knows no keys and no
// clipboard: its owner turns input into calls and carries what is copied.

namespace hombre::sombrero {

class TextEdit {
public:
    // Whether the text may become this, asked before every change by the
    // user; null allows all. A number's field allows digits and a sign.
    using Accept = bool (*)(void* ctx, const u8* chars, u32 length);

    // Replaces the text, as the program does: it is not asked for, and
    // cannot be undone. False when there is no memory for it, with the text
    // as it was.
    bool set_text(const u8* chars, u32 length);
    // The most characters there may be, 0 for no limit.
    void set_most(u32 characters);
    void set_accept(Accept accept, void* ctx);
    void set_replacing(bool on) { replacing_ = on; }  // typing over what is there

    const u8* text() const { return text_.data(); }
    u32 length() const { return text_.size(); }
    u32 cursor() const { return cursor_; }
    bool replacing() const { return replacing_; }

    // What is marked, from first up to but not with last; equal for nothing.
    u32 mark_first() const { return cursor_ < anchor_ ? cursor_ : anchor_; }
    u32 mark_last() const { return cursor_ < anchor_ ? anchor_ : cursor_; }
    bool marked() const { return cursor_ != anchor_; }
    void mark_all();
    void drop_mark() { anchor_ = cursor_; }

    enum class Move : u8 { Left, Right, WordLeft, WordRight, Start, End };
    // Moves the cursor; with mark, what it passes is marked too.
    void move(Move, bool mark = false);
    void set_cursor(u32 at, bool mark = false);
    // Marks the word at a place, as a double click does.
    void mark_word(u32 at);

    // Each returns whether the text changed, which it does not either where
    // memory is short. The marked part goes first.
    bool insert(const u8* chars, u32 length);
    bool insert(u8 character) { return insert(&character, 1); }
    bool erase_left();   // the character before the cursor
    bool erase_right();  // the one at it
    bool erase_to(Move); // from the cursor to where a move would take it
    bool erase_marked();
    bool clear();

    bool undo();
    bool redo();
    // Forgets what can be undone, as when editing begins.
    void begin();
    // The text as it was at begin.
    bool restore();

    // The first character shown in room pixels: scrolled only as far as
    // the cursor needs.
    u32 first_shown(const Canvas&, const Font&, i32 room);
    // The character place nearest to x pixels from the first one shown.
    u32 place_at(const Canvas&, const Font&, i32 x) const;
    // The text inside the box, with what is marked and, with active, the
    // cursor. The box is cleared.
    void paint(const Canvas&, const Font&, const Rect&, Align, bool active, bool disabled);

private:
    struct Saved {
        Chars text;
        u32 cursor = 0;
    };

    u32 target(Move) const;
    bool replace(u32 first, u32 last, const u8* chars, u32 length, bool typed);
    void take(Saved&&);
    void keep_to_most(Chars&) const;
    static bool save(SlotList<Saved>&, const Chars& text, u32 cursor);

    // What can be undone goes back so many characters, but one change at
    // least: every change keeps the whole text.
    static constexpr u32 kMostSaved = 1u << 18;

    Chars text_;
    u32 cursor_ = 0;
    u32 anchor_ = 0;
    u32 shown_ = 0;
    u32 most_ = 0;
    bool replacing_ = false;
    bool typing_ = false;  // the last change was typing, which is undone as one
    u32 typed_at_ = 0;
    Accept accept_ = nullptr;
    void* accept_ctx_ = nullptr;
    SlotList<Saved> undo_;
    SlotList<Saved> redo_;
    Chars begun_;
};

}
