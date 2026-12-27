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

#include "text_edit.hpp"

#include <algorithm>
#include <utility>

namespace hombre::sombrero {

namespace {

// Letters and digits, and every character past ASCII, make words.
bool in_word(u8 c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           c == '_' || c >= 0xA1;
}

constexpr i32 kCursorWidth = 2;

}

void TextEdit::set_text(const u8* chars, u32 length) {
    const u32 kept = most_ != 0 ? std::min(length, most_) : length;
    text_ = kept == 0 ? std::vector<u8>{} : std::vector<u8>(chars, chars + kept);
    cursor_ = anchor_ = std::min(cursor_, kept);
    shown_ = 0;
    begin();
}

void TextEdit::set_most(u32 characters) {
    most_ = characters;
    if (most_ != 0 && text_.size() > most_) {
        keep_to_most(text_);
        set_cursor(cursor_);
    }
    keep_to_most(begun_);
}

void TextEdit::keep_to_most(std::vector<u8>& text) const {
    if (most_ != 0 && text.size() > most_) {
        text.resize(most_);
    }
}

void TextEdit::set_accept(Accept accept, void* ctx) {
    accept_ = accept;
    accept_ctx_ = ctx;
}

void TextEdit::mark_all() {
    anchor_ = 0;
    cursor_ = length();
}

u32 TextEdit::target(Move move) const {
    u32 at = cursor_;
    switch (move) {
    case Move::Left:
        return at == 0 ? 0 : at - 1;
    case Move::Right:
        return std::min(at + 1, length());
    case Move::WordLeft:
        while (at > 0 && !in_word(text_[at - 1])) {
            --at;
        }
        while (at > 0 && in_word(text_[at - 1])) {
            --at;
        }
        return at;
    case Move::WordRight:
        while (at < length() && in_word(text_[at])) {
            ++at;
        }
        while (at < length() && !in_word(text_[at])) {
            ++at;
        }
        return at;
    case Move::Start:
        return 0;
    case Move::End:
        return length();
    }
    return at;
}

void TextEdit::set_cursor(u32 at, bool mark) {
    cursor_ = std::min(at, length());
    if (!mark) {
        anchor_ = cursor_;
    }
    anchor_ = std::min(anchor_, length());
    typing_ = false;
}

void TextEdit::move(Move move, bool mark) {
    // Without marking, a step from what is marked goes to its end.
    if (!mark && marked() && (move == Move::Left || move == Move::Right)) {
        set_cursor(move == Move::Left ? mark_first() : mark_last());
        return;
    }
    set_cursor(target(move), mark);
}

void TextEdit::mark_word(u32 at) {
    u32 first = std::min(at, length());
    u32 last = first;
    while (first > 0 && in_word(text_[first - 1])) {
        --first;
    }
    while (last < length() && in_word(text_[last])) {
        ++last;
    }
    set_cursor(first);
    set_cursor(last, true);
}

bool TextEdit::replace(u32 first, u32 last, const u8* chars, u32 length, bool typed) {
    if (first == last && length == 0) {
        return false;
    }
    if (most_ != 0) {
        const u32 kept = this->length() - (last - first);
        length = std::min(length, most_ > kept ? most_ - kept : 0);
        if (length == 0 && first == last) {
            return false;
        }
    }
    std::vector<u8> next;
    next.reserve(text_.size() - (last - first) + length);
    next.insert(next.end(), text_.begin(), text_.begin() + first);
    if (length != 0) {
        next.insert(next.end(), chars, chars + length);
    }
    next.insert(next.end(), text_.begin() + last, text_.end());
    if (accept_ != nullptr &&
        !accept_(accept_ctx_, next.data(), static_cast<u32>(next.size()))) {
        return false;
    }
    if (!typed || !typing_ || typed_at_ != cursor_) {
        undo_.push_back(Saved{std::move(text_), cursor_});
    }
    redo_.clear();
    text_ = std::move(next);
    set_cursor(first + length);
    typing_ = typed;
    typed_at_ = cursor_;
    return true;
}

bool TextEdit::insert(const u8* chars, u32 length) {
    if (length == 0) {
        return false;
    }
    u32 last = mark_last();
    if (replacing_ && !marked()) {
        last = std::min(cursor_ + length, this->length());
    }
    return replace(mark_first(), last, chars, length, length == 1 && !marked());
}

bool TextEdit::erase_marked() {
    return marked() && replace(mark_first(), mark_last(), nullptr, 0, false);
}

bool TextEdit::erase_left() {
    return marked() ? erase_marked()
                    : cursor_ != 0 && replace(cursor_ - 1, cursor_, nullptr, 0, false);
}

bool TextEdit::erase_right() {
    return marked() ? erase_marked()
                    : cursor_ < length() && replace(cursor_, cursor_ + 1, nullptr, 0, false);
}

bool TextEdit::erase_to(Move move) {
    if (marked()) {
        return erase_marked();
    }
    const u32 to = target(move);
    return replace(std::min(to, cursor_), std::max(to, cursor_), nullptr, 0, false);
}

bool TextEdit::clear() { return replace(0, length(), nullptr, 0, false); }

void TextEdit::take(Saved&& saved) {
    text_ = std::move(saved.text);
    // It may be from before the limit.
    keep_to_most(text_);
    set_cursor(saved.cursor);
}

bool TextEdit::undo() {
    if (undo_.empty()) {
        return false;
    }
    Saved saved = std::move(undo_.back());
    undo_.pop_back();
    redo_.push_back(Saved{std::move(text_), cursor_});
    take(std::move(saved));
    return true;
}

bool TextEdit::redo() {
    if (redo_.empty()) {
        return false;
    }
    Saved saved = std::move(redo_.back());
    redo_.pop_back();
    undo_.push_back(Saved{std::move(text_), cursor_});
    take(std::move(saved));
    return true;
}

void TextEdit::begin() {
    undo_.clear();
    redo_.clear();
    begun_ = text_;
    typing_ = false;
}

bool TextEdit::restore() {
    if (text_ == begun_) {
        return false;
    }
    undo_.push_back(Saved{std::move(text_), cursor_});
    redo_.clear();
    text_ = begun_;
    set_cursor(length());
    return true;
}

u32 TextEdit::first_shown(const Canvas& c, const Font& font, i32 room) {
    const auto width = [&](u32 from, u32 to) {
        return text_width(c, font, Text{text_.data() + from, to - from, -1});
    };
    const i32 most = std::max(0, room - kCursorWidth);
    shown_ = std::min(shown_, cursor_);
    while (shown_ < cursor_ && width(shown_, cursor_) > most) {
        ++shown_;
    }
    // Room that fell free on the right is filled from the left again.
    while (shown_ > 0 && width(shown_ - 1, length()) <= most) {
        --shown_;
    }
    return shown_;
}

u32 TextEdit::place_at(const Canvas& c, const Font& font, i32 x) const {
    u32 at = std::min(shown_, length());
    while (at < length()) {
        const i32 wide = text_width(c, font, Text{text_.data() + at, 1, -1});
        if (x < (wide + 1) / 2) {
            break;
        }
        x -= wide;
        ++at;
    }
    return at;
}

void TextEdit::paint(const Canvas& c, const Font& font, const Rect& box, Align align, bool active,
                     bool disabled) {
    paint_fill(c, box, pen_of(c, Role::Ground));
    const i32 room = width_of(box);
    if (room <= 0 || height_of(box) < font.height) {
        return;
    }
    const u32 from = first_shown(c, font, room);
    const auto width = [&](u32 to) {
        return text_width(c, font, Text{text_.data() + from, to - from, -1});
    };
    const u32 fits =
        from + (length() == from ? 0
                                 : c.surface.text_fit(c.surface.ctx, font.id, text_.data() + from,
                                                      length() - from, room));
    const i32 rest = std::max(0, room - width(fits) - (active ? kCursorWidth : 0));
    const i32 left = box.x0 + (from != 0 || align == Align::Start ? 0
                               : align == Align::End              ? rest
                                                                  : rest / 2);
    const i32 top = box.y0 + (height_of(box) - font.height) / 2;
    const auto part = [&](u32 first, u32 last, u8 pen) {
        if (first < last) {
            c.surface.text(c.surface.ctx, font.id, left + width(first), top + font.baseline, pen,
                           text_.data() + first, last - first);
        }
    };
    const u8 ink = disabled ? pen_of(c, Role::GhostText) : pen_of(c, Role::Text);
    const u32 first = std::clamp(mark_first(), from, fits);
    const u32 last = std::clamp(mark_last(), first, fits);
    if (active && first < last) {
        const Rect lit{left + width(first), top, left + width(last) - 1, top + font.height - 1};
        paint_fill(c, lit, pen_of(c, Role::Selected));
        part(from, first, ink);
        part(first, last, pen_of(c, Role::SelectedText));
        part(last, fits, ink);
    } else {
        part(from, fits, ink);
    }
    if (active && !marked() && cursor_ >= from && cursor_ <= fits) {
        // A bar before the character or, typing over it, a block under it.
        const i32 x = std::min(left + width(cursor_), box.x1);
        const bool block = replacing_ && cursor_ < fits;
        const i32 x1 = block ? left + width(cursor_ + 1) - 1 : std::min(x + kCursorWidth - 1, box.x1);
        paint_fill(c, Rect{x, top, x1, top + font.height - 1}, pen_of(c, Role::Selected));
        if (block) {
            part(cursor_, cursor_ + 1, pen_of(c, Role::SelectedText));
        }
    }
    if (disabled && !themed(c)) {
        paint_ghost(c, box);
    }
}

}
