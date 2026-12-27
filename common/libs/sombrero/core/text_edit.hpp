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

// The line as it is drawn. A copy shares the characters, so that its owner
// can draw it while the text it was taken from changes or goes away.
struct TextLine {
    Chars text;
    u32 cursor = 0;
    u32 anchor = 0;
    u32 shown = 0;  // the first character shown
    bool replacing = false;
    // The pens to use instead of the skin's, -1 for those.
    i32 ink = -1;
    i32 ground = -1;

    u32 length() const { return text.size(); }
    u32 mark_first() const { return cursor < anchor ? cursor : anchor; }
    u32 mark_last() const { return cursor < anchor ? anchor : cursor; }

    // The first character shown in room pixels: scrolled only as far as
    // the cursor needs.
    u32 first_shown(const Canvas&, const Font&, i32 room);
    // The character place nearest to x, in a line painted in the box.
    u32 place_at(const Canvas&, const Font&, const Rect& box, Align, bool active, i32 x);
    // The text inside the box, with what is marked and, with active, the
    // cursor. The box is cleared.
    void paint(const Canvas&, const Font&, const Rect&, Align, bool active, bool disabled);

private:
    // How far the characters from the first one shown fit, and where they
    // start.
    struct Fit {
        u32 end = 0;
        i32 left = 0;
    };
    Fit fit(const Canvas&, const Font&, const Rect&, Align, bool active) const;
};

class TextEdit {
public:
    // Whether the text may become this, asked before every change by the
    // user; null allows all. A number's field allows digits and a sign.
    using Accept = bool (*)(void* ctx, const u8* chars, u32 length);

    TextEdit() = default;
    // The editor moved from is left without text, and as it was set up.
    TextEdit(TextEdit&& other) noexcept { *this = std::move(other); }
    TextEdit& operator=(TextEdit&&) noexcept;

    // Replaces the text, as the program does: it is not asked for, and
    // cannot be undone. False when there is no memory for it, with the text
    // as it was.
    bool set_text(const u8* chars, u32 length);
    // The most characters there may be: any number with kNoMost.
    static constexpr u32 kNoMost = ~u32{0};
    void set_most(u32 characters);
    void set_accept(Accept accept, void* ctx);
    void set_replacing(bool on) { replacing_ = on; }  // typing over what is there
    // A character shown in place of each of the text's, 0 for none: for a
    // password.
    void set_veil(u8 character) { veil_ = character; }

    const u8* text() const { return text_.data(); }
    const Chars& characters() const { return text_; }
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
    // The text becomes this one, as one change by the user that is not
    // asked for: what an owner's own editing made of it.
    bool become(const u8* chars, u32 length, u32 cursor);

    bool undo();
    bool redo();
    // Forgets what can be undone, as when editing begins.
    void begin();
    // The text as it was at begin.
    bool restore();

    // The line to draw, and the place it was scrolled to by that.
    TextLine line() const;
    void set_shown(u32 first) { shown_ = first; }
    u32 first_shown(const Canvas&, const Font&, i32 room);
    // The character place nearest to x pixels from the first one shown.
    u32 place_at(const Canvas&, const Font&, i32 x) const;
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
    u32 most_ = kNoMost;
    bool replacing_ = false;
    u8 veil_ = 0;
    bool typing_ = false;  // the last change was typing, which is undone as one
    u32 typed_at_ = 0;
    Accept accept_ = nullptr;
    void* accept_ctx_ = nullptr;
    SlotList<Saved> undo_;
    SlotList<Saved> redo_;
    Chars begun_;
};

}
