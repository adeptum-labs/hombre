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

TextEdit& TextEdit::operator=(TextEdit&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    text_ = std::move(other.text_);
    begun_ = std::move(other.begun_);
    undo_ = std::move(other.undo_);
    redo_ = std::move(other.redo_);
    cursor_ = std::exchange(other.cursor_, 0);
    anchor_ = std::exchange(other.anchor_, 0);
    shown_ = std::exchange(other.shown_, 0);
    typing_ = std::exchange(other.typing_, false);
    typed_at_ = other.typed_at_;
    most_ = other.most_;
    replacing_ = other.replacing_;
    veil_ = other.veil_;
    accept_ = other.accept_;
    accept_ctx_ = other.accept_ctx_;
    return *this;
}

bool TextEdit::set_text(const u8* chars, u32 length) {
    const u32 kept = std::min(length, most_);
    if (!text_.copy(chars, kept)) {
        return false;
    }
    cursor_ = anchor_ = std::min(cursor_, kept);
    shown_ = 0;
    begin();
    return true;
}

void TextEdit::set_most(u32 characters) {
    most_ = characters;
    if (text_.size() > most_) {
        keep_to_most(text_);
        set_cursor(cursor_);
    }
    keep_to_most(begun_);
}

void TextEdit::keep_to_most(Chars& text) const {
    if (text.size() > most_) {
        text.cut(most_);
    }
}

bool TextEdit::save(SlotList<Saved>& list, const Chars& text, u32 cursor) {
    Saved* const saved = list.add();
    if (saved == nullptr) {
        return false;
    }
    *saved = Saved{text, cursor};
    usize characters = 0;
    for (usize i = list.size(); i-- > 0;) {
        characters += list[i].text.size();
        if (characters > kMostSaved && i + 1 < list.size()) {
            const Saved* const oldest_kept = &list[i + 1];
            bool before = true;
            list.remove_if([&](const Saved& s) {
                before = before && &s != oldest_kept;
                return before;
            });
            break;
        }
    }
    return true;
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
    last = std::min(last, this->length());
    first = std::min(first, last);
    if (first == last && length == 0) {
        return false;
    }
    const u32 kept = this->length() - (last - first);
    length = std::min(length, most_ > kept ? most_ - kept : 0);
    if (length == 0 && first == last) {
        return false;
    }
    Chars next;
    u8* to = nullptr;
    if (!next.start(kept + length, to)) {
        return false;
    }
    for (u32 i = 0; i < first; ++i) {
        *to++ = text_[i];
    }
    for (u32 i = 0; i < length; ++i) {
        *to++ = chars[i];
    }
    for (u32 i = last; i < this->length(); ++i) {
        *to++ = text_[i];
    }
    if (accept_ != nullptr && !accept_(accept_ctx_, next.data(), next.size())) {
        return false;
    }
    if ((!typed || !typing_ || typed_at_ != cursor_) && !save(undo_, text_, cursor_)) {
        return false;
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

bool TextEdit::become(const u8* chars, u32 length, u32 cursor) {
    Chars next;
    if (!next.copy(chars, length)) {
        return false;
    }
    keep_to_most(next);
    if (next == text_) {
        set_cursor(cursor);
        return false;
    }
    if (!save(undo_, text_, cursor_)) {
        return false;
    }
    redo_.clear();
    text_ = std::move(next);
    set_cursor(cursor);
    return true;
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
    if (!save(redo_, text_, cursor_)) {
        return false;
    }
    Saved* const last = &undo_[undo_.size() - 1];
    Saved saved = std::move(*last);
    undo_.remove(last);
    take(std::move(saved));
    return true;
}

bool TextEdit::redo() {
    if (redo_.empty()) {
        return false;
    }
    if (!save(undo_, text_, cursor_)) {
        return false;
    }
    Saved* const last = &redo_[redo_.size() - 1];
    Saved saved = std::move(*last);
    redo_.remove(last);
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
    if (!save(undo_, text_, cursor_)) {
        return false;
    }
    redo_.clear();
    text_ = begun_;
    set_cursor(length());
    return true;
}

TextLine TextEdit::line() const {
    TextLine line{text_, cursor_, anchor_, shown_, replacing_};
    if (veil_ != 0 && !text_.empty()) {
        Chars veiled;
        u8* to = nullptr;
        // Without the memory for it nothing is shown.
        if (veiled.start(text_.size(), to)) {
            std::fill_n(to, text_.size(), veil_);
        } else {
            line.cursor = line.anchor = line.shown = 0;
        }
        line.text = std::move(veiled);
    }
    return line;
}

u32 TextEdit::first_shown(const Canvas& c, const Font& font, i32 room) {
    shown_ = line().first_shown(c, font, room);
    return shown_;
}

u32 TextEdit::place_at(const Canvas& c, const Font& font, i32 x) const {
    return line().place_at(c, font, Rect{0, 0, -1, -1}, Align::Start, false, x);
}

void TextEdit::paint(const Canvas& c, const Font& font, const Rect& box, Align align, bool active,
                     bool disabled) {
    TextLine now = line();
    now.paint(c, font, box, align, active, disabled);
    shown_ = now.shown;
}

u32 TextLine::first_shown(const Canvas& c, const Font& font, i32 room) {
    // The first character from which on those up to to fit.
    const auto fitting = [&](u32 to) {
        i32 left = std::max(0, room - kCursorWidth);
        u32 from = to;
        while (from > 0) {
            left -= text_width(c, font, Text{text.data() + from - 1, 1, -1});
            if (left < 0) {
                break;
            }
            --from;
        }
        return from;
    };
    shown = std::max(std::min(shown, cursor), fitting(cursor));
    // Room that fell free on the right is filled from the left again.
    shown = std::min(shown, fitting(length()));
    return shown;
}

TextLine::Fit TextLine::fit(const Canvas& c, const Font& font, const Rect& box, Align align,
                            bool active) const {
    const i32 room = width_of(box);
    if (shown >= length() || room <= 0) {
        const i32 rest = std::max(0, room - (active ? kCursorWidth : 0));
        return {length(), box.x0 + (align == Align::Start ? 0
                                    : align == Align::End ? rest
                                                          : rest / 2)};
    }
    const u8* const from = text.data() + shown;
    const u32 count = c.surface.text_fit(c.surface.ctx, font.id, from, length() - shown, room);
    const i32 rest = std::max(0, room - text_width(c, font, Text{from, count, -1}) -
                                     (active ? kCursorWidth : 0));
    return {shown + count, box.x0 + (shown != 0 || align == Align::Start ? 0
                                     : align == Align::End              ? rest
                                                                        : rest / 2)};
}

u32 TextLine::place_at(const Canvas& c, const Font& font, const Rect& box, Align align,
                       bool active, i32 x) {
    shown = std::min(shown, length());
    x -= align == Align::Start ? box.x0 : fit(c, font, box, align, active).left;
    u32 at = shown;
    while (at < length()) {
        const i32 wide = text_width(c, font, Text{text.data() + at, 1, -1});
        if (x < (wide + 1) / 2) {
            break;
        }
        x -= wide;
        ++at;
    }
    return at;
}

void TextLine::paint(const Canvas& c, const Font& font, const Rect& box, Align align, bool active,
                     bool disabled) {
    paint_fill(c, box, ground >= 0 ? static_cast<u8>(ground) : pen_of(c, Role::Ground));
    const i32 room = width_of(box);
    if (room <= 0 || height_of(box) < font.height) {
        return;
    }
    const u32 from = first_shown(c, font, room);
    const Fit fitted = fit(c, font, box, align, active);
    const u32 fits = fitted.end;
    const i32 left = fitted.left;
    const auto width = [&](u32 to) {
        return text_width(c, font, Text{text.data() + from, to - from, -1});
    };
    const i32 top = box.y0 + (height_of(box) - font.height) / 2;
    const auto part = [&](u32 first, u32 last, u8 pen) {
        if (first < last) {
            c.surface.text(c.surface.ctx, font.id, left + width(first), top + font.baseline, pen,
                           text.data() + first, last - first);
        }
    };
    const u8 pen = disabled   ? pen_of(c, Role::GhostText)
                   : ink >= 0 ? static_cast<u8>(ink)
                              : pen_of(c, Role::Text);
    const u32 first = std::clamp(mark_first(), from, fits);
    const u32 last = std::clamp(mark_last(), first, fits);
    if (active && first < last) {
        const Rect lit{left + width(first), top, left + width(last) - 1, top + font.height - 1};
        paint_fill(c, lit, pen_of(c, Role::Selected));
        part(from, first, pen);
        part(first, last, pen_of(c, Role::SelectedText));
        part(last, fits, pen);
    } else {
        part(from, fits, pen);
    }
    if (active && cursor == anchor && cursor >= from && cursor <= fits) {
        // A bar before the character or, typing over it, a block under it.
        const i32 x = std::min(left + width(cursor), box.x1);
        const bool block = replacing && cursor < fits;
        const i32 x1 = block ? left + width(cursor + 1) - 1 : std::min(x + kCursorWidth - 1, box.x1);
        paint_fill(c, Rect{x, top, x1, top + font.height - 1}, pen_of(c, Role::Selected));
        if (block) {
            part(cursor, cursor + 1, pen_of(c, Role::SelectedText));
        }
    }
    if (disabled && !themed(c)) {
        paint_ghost(c, box);
    }
}

}
