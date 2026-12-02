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

#include "console_terminal.hpp"

namespace hombre {

namespace {

constexpr u8 kEsc = 0x1B;
constexpr u32 kTabWidth = 8;
constexpr u32 kMaxParamValue = 9999;
constexpr u8 kUnderlined = 1;
constexpr u8 kBold = 2;
constexpr u8 kItalic = 4;

constexpr u32 clamp(u32 v, u32 lo, u32 hi) { return v < lo ? lo : v > hi ? hi : v; }
constexpr u32 min(u32 a, u32 b) { return a < b ? a : b; }

}

void ConsoleTerminal::reset(u32 columns, u32 rows) {
    columns_ = clamp(columns, 1, kMaxColumns);
    rows_ = clamp(rows, 1, kMaxRows);
    cells_.assign(static_cast<usize>(columns_) * rows_, Cell{});
    tabs_.assign(columns_, false);
    default_tabs();
    page_columns_ = 0;
    page_rows_ = 0;
    column_ = 0;
    row_ = 0;
    style_ = TerminalStyle{};
    default_style_ = TerminalStyle{};
    background_ = 0;
    lnm_ = false;
    awm_ = true;
    asm_ = true;
    cursor_on_ = true;
    cursor_drawn_ = false;
    shift_out_ = false;
    raw_events_ = 0;
    state_ = State::Text;
    param_count_ = 0;
    intermediate_ = 0;
    run_count_ = 0;
}

u32 ConsoleTerminal::page_columns() const {
    return page_columns_ != 0 && page_columns_ < columns_ ? page_columns_ : columns_;
}

u32 ConsoleTerminal::page_rows() const {
    return page_rows_ != 0 && page_rows_ < rows_ ? page_rows_ : rows_;
}

u8 ConsoleTerminal::char_at(u32 row, u32 column) const {
    return row < rows_ && column < columns_ ? cell(row, column).ch : ' ';
}

TerminalStyle ConsoleTerminal::style_at(u32 row, u32 column) const {
    return row < rows_ && column < columns_ ? cell(row, column).style : TerminalStyle{};
}

ConsoleTerminal::Cell ConsoleTerminal::blank() const {
    Cell c;
    c.style.fg = default_style_.fg;
    c.style.bg = background_;
    return c;
}

void ConsoleTerminal::resize(u32 columns, u32 rows, TerminalCanvas& canvas) {
    columns = clamp(columns, 1, kMaxColumns);
    rows = clamp(rows, 1, kMaxRows);
    // The rows above the cursor go first, so the line being written stays.
    const u32 shift = row_ >= rows ? row_ - rows + 1 : 0;
    std::vector<Cell> cells(static_cast<usize>(columns) * rows, blank());
    for (u32 r = 0; r + shift < rows_ && r < rows; ++r) {
        for (u32 c = 0; c < columns_ && c < columns; ++c) {
            cells[static_cast<usize>(r) * columns + c] = cell(r + shift, c);
        }
    }
    cells_.swap(cells);
    columns_ = columns;
    rows_ = rows;
    row_ -= shift;
    column_ = min(column_, columns_);
    tabs_.assign(columns_, false);
    default_tabs();
    run_count_ = 0;
    redraw(canvas);
}

void ConsoleTerminal::redraw(TerminalCanvas& canvas) {
    canvas.fill(0, 0, columns_, rows_, background_, true);
    const Cell empty = blank();
    for (u32 r = 0; r < rows_; ++r) {
        u32 c = 0;
        while (c < columns_) {
            const Cell& first = cell(r, c);
            if (first.ch == ' ' && first.style == empty.style) {
                ++c;
                continue;
            }
            u32 end = c + 1;
            while (end < columns_ && cell(r, end).style == first.style) {
                ++end;
            }
            u8 text[kMaxColumns];
            for (u32 i = c; i < end; ++i) {
                text[i - c] = cell(r, i).ch;
            }
            canvas.draw(r, c, text, end - c, first.style);
            c = end;
        }
    }
    cursor_drawn_ = false;
    show_cursor(canvas);
}

void ConsoleTerminal::write(const u8* data, u32 count, TerminalCanvas& canvas) {
    hide_cursor(canvas);
    for (u32 i = 0; i < count; ++i) {
        byte(data[i], canvas);
    }
    flush(canvas);
    show_cursor(canvas);
}

void ConsoleTerminal::hide_cursor(TerminalCanvas& canvas) {
    if (cursor_drawn_) {
        draw_cursor(false, canvas);
    }
}

void ConsoleTerminal::show_cursor(TerminalCanvas& canvas) {
    if (cursor_on_ && !cursor_drawn_) {
        draw_cursor(true, canvas);
    }
}

void ConsoleTerminal::draw_cursor(bool on, TerminalCanvas& canvas) {
    const u32 row = min(row_, rows_ - 1);
    const u32 column = cursor_column();
    TerminalStyle style = cell(row, column).style;
    style.inverse = on ? !style.inverse : style.inverse;
    canvas.draw(row, column, &cell(row, column).ch, 1, style);
    cursor_drawn_ = on;
}

bool ConsoleTerminal::queue_reply(const u8* bytes, u32 count) {
    if (count > kMaxReplies - reply_count_) {
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        replies_[(reply_head_ + reply_count_ + i) % kMaxReplies] = bytes[i];
    }
    reply_count_ += count;
    return true;
}

u32 ConsoleTerminal::take_replies(u8* out, u32 max) {
    const u32 n = min(max, reply_count_);
    for (u32 i = 0; i < n; ++i) {
        out[i] = replies_[(reply_head_ + i) % kMaxReplies];
    }
    reply_head_ = (reply_head_ + n) % kMaxReplies;
    reply_count_ -= n;
    return n;
}

void ConsoleTerminal::reply_number(u32 n, u8* out, u32& at) const {
    u8 digits[10];
    u32 count = 0;
    do {
        digits[count++] = static_cast<u8>('0' + n % 10);
        n /= 10;
    } while (n != 0);
    while (count != 0) {
        out[at++] = digits[--count];
    }
}

void ConsoleTerminal::report_event(u32 event_class, u32 code, u32 qualifier) {
    if (!reports(event_class)) {
        return;
    }
    const u32 fields[] = {event_class, 0, code, qualifier, 0, 0, 0, 0};
    u8 out[96];
    u32 at = 0;
    out[at++] = kCsi;
    for (u32 i = 0; i < 8; ++i) {
        if (i != 0) {
            out[at++] = ';';
        }
        reply_number(fields[i], out, at);
    }
    out[at++] = '|';
    queue_reply(out, at);
}

void ConsoleTerminal::byte(u8 c, TerminalCanvas& canvas) {
    switch (state_) {
    case State::Text:
        if (c == kEsc) {
            flush(canvas);
            state_ = State::Escape;
        } else if (c == kCsi) {
            flush(canvas);
            escape('[', canvas);
        } else if (c < 0x20 || (c >= 0x80 && c < 0xA0)) {
            flush(canvas);
            control(c, canvas);
        } else {
            put(c, canvas);
        }
        return;
    case State::Escape:
        state_ = State::Text;
        escape(c, canvas);
        return;
    case State::Sequence:
        break;
    }
    Param& p = params_[param_count_ - 1];
    if (c >= '0' && c <= '9') {
        p.value = min(p.value * 10 + (c - '0'), kMaxParamValue);
        p.given = true;
    } else if (c == ';') {
        if (param_count_ < kMaxParams) {
            params_[param_count_++] = Param{};
        }
    } else if (c == '>' || c == '?') {
        p.prefix = static_cast<char>(c);
    } else if (c >= 0x20 && c <= 0x2F) {
        intermediate_ = c;
    } else if (c >= 0x40 && c <= 0x7E) {
        state_ = State::Text;
        sequence(c, canvas);
    } else if (c == kEsc) {
        state_ = State::Escape;
    } else if (c == kCsi) {
        escape('[', canvas);
    } else if (c < 0x20) {
        control(c, canvas);
    } else {
        state_ = State::Text;
    }
}

void ConsoleTerminal::control(u8 c, TerminalCanvas& canvas) {
    switch (c) {
    case 0x07:
        canvas.beep();
        break;
    case 0x08:
        column_ = cursor_column();
        column_ -= column_ > 0 ? 1 : 0;
        break;
    case 0x09:
        tab_forward(1);
        break;
    case 0x0A:
        line_feed(canvas);
        break;
    case 0x0B:
        column_ = cursor_column();
        row_ -= row_ > 0 ? 1 : 0;
        break;
    case 0x0C:
        clear_all(canvas);
        break;
    case 0x0D:
        column_ = 0;
        break;
    case 0x0E:
        shift_out_ = true;
        break;
    case 0x0F:
        shift_out_ = false;
        break;
    case 0x84:
        escape('D', canvas);
        break;
    case 0x85:
        escape('E', canvas);
        break;
    case 0x88:
        escape('H', canvas);
        break;
    case 0x8D:
        escape('M', canvas);
        break;
    default:
        break;
    }
}

void ConsoleTerminal::escape(u8 c, TerminalCanvas& canvas) {
    switch (c) {
    case '[':
        state_ = State::Sequence;
        params_[0] = Param{};
        param_count_ = 1;
        intermediate_ = 0;
        break;
    case 'D': {
        const bool lnm = lnm_;
        lnm_ = false;
        line_feed(canvas);
        lnm_ = lnm;
        break;
    }
    case 'E':
        column_ = 0;
        escape('D', canvas);
        break;
    case 'H':
        tabs_[cursor_column()] = true;
        break;
    case 'M':
        reverse_index(canvas);
        break;
    case 'c': {
        const u32 replies = reply_count_;
        const u32 head = reply_head_;
        reset(columns_, rows_);
        reply_count_ = replies;
        reply_head_ = head;
        clear_all(canvas);
        break;
    }
    default:
        break;
    }
}

u32 ConsoleTerminal::param(u32 index, u32 fallback) const {
    return index < param_count_ && params_[index].given ? params_[index].value : fallback;
}

void ConsoleTerminal::sequence(u8 final, TerminalCanvas& canvas) {
    const u32 count = param(0, 1) == 0 ? 1 : param(0, 1);
    if (intermediate_ == ' ') {
        if (final == 'p') {
            cursor_on_ = param(0, 1) != 0;
        } else if (final == 'q') {
            u8 out[32];
            u32 at = 0;
            out[at++] = kCsi;
            out[at++] = '1';
            out[at++] = ';';
            out[at++] = '1';
            out[at++] = ';';
            reply_number(page_rows(), out, at);
            out[at++] = ';';
            reply_number(page_columns(), out, at);
            out[at++] = ' ';
            out[at++] = 'r';
            queue_reply(out, at);
        } else if (final == 's') {
            default_style_ = style_;
        }
        return;
    }
    switch (final) {
    case '@':
        insert_chars(count, canvas);
        break;
    case 'A':
        column_ = cursor_column();
        row_ = row_ > count ? row_ - count : 0;
        break;
    case 'B':
        column_ = cursor_column();
        row_ = min(row_ + count, bottom());
        break;
    case 'C':
        column_ = min(cursor_column() + count, right());
        break;
    case 'D':
        column_ = cursor_column();
        column_ = column_ > count ? column_ - count : 0;
        break;
    case 'E':
        column_ = 0;
        row_ = min(row_ + count, bottom());
        break;
    case 'F':
        column_ = 0;
        row_ = row_ > count ? row_ - count : 0;
        break;
    case 'H':
    case 'f': {
        const u32 row = param(0, 1);
        const u32 column = param(1, 1);
        move_to(row > 0 ? row - 1 : 0, column > 0 ? column - 1 : 0);
        break;
    }
    case 'I':
        tab_forward(count);
        break;
    case 'J':
        erase(row_, cursor_column(), page_columns() - cursor_column(), canvas);
        erase_rows(row_ + 1, canvas);
        break;
    case 'K':
        erase(row_, cursor_column(), page_columns() - cursor_column(), canvas);
        break;
    case 'L':
        scroll_down(row_, count, canvas);
        break;
    case 'M':
        scroll_up(row_, count, canvas);
        break;
    case 'P':
        delete_chars(count, canvas);
        break;
    case 'S':
        scroll_up(0, count, canvas);
        break;
    case 'T':
        scroll_down(0, count, canvas);
        break;
    case 'W':
        for (u32 i = 0; i < param_count_; ++i) {
            const u32 what = param(i, 0);
            if (what == 0) {
                tabs_[cursor_column()] = true;
            } else if (what == 2) {
                tabs_[cursor_column()] = false;
            } else if (what == 5) {
                tabs_.assign(columns_, false);
            }
        }
        break;
    case 'Z':
        tab_backward(count);
        break;
    case 'g':
        if (param(0, 0) == 3) {
            tabs_.assign(columns_, false);
        } else {
            tabs_[cursor_column()] = false;
        }
        break;
    case 'h':
        set_modes(true);
        break;
    case 'l':
        set_modes(false);
        break;
    case 'm':
        graphic_rendition();
        break;
    case 'n':
        if (param(0, 0) == 6) {
            u8 out[32];
            u32 at = 0;
            out[at++] = kCsi;
            reply_number(row_ + 1, out, at);
            out[at++] = ';';
            reply_number(cursor_column() + 1, out, at);
            out[at++] = 'R';
            queue_reply(out, at);
        }
        break;
    case 't':
        page_rows_ = param(0, 0) < rows_ ? param(0, 0) : 0;
        move_to(row_, cursor_column());
        break;
    case 'u':
        page_columns_ = param(0, 0) < columns_ ? param(0, 0) : 0;
        move_to(row_, cursor_column());
        break;
    case '{':
    case '}':
        for (u32 i = 0; i < param_count_; ++i) {
            const u32 event_class = param(i, 32);
            if (event_class < 32) {
                const u32 bit = 1u << event_class;
                raw_events_ = final == '{' ? raw_events_ | bit : raw_events_ & ~bit;
            }
        }
        break;
    default:
        break;
    }
}

void ConsoleTerminal::graphic_rendition() {
    for (u32 i = 0; i < param_count_; ++i) {
        const Param& p = params_[i];
        const u32 v = p.given ? p.value : 0;
        if (p.prefix == '>') {
            if (style_.bg == background_) {
                style_.bg = static_cast<u8>(v);
            }
            background_ = static_cast<u8>(v);
            continue;
        }
        if (v == 0) {
            style_ = default_style_;
        } else if (v == 1) {
            style_.soft |= kBold;
        } else if (v == 3) {
            style_.soft |= kItalic;
        } else if (v == 4) {
            style_.soft |= kUnderlined;
        } else if (v == 7) {
            style_.inverse = true;
        } else if (v == 8) {
            style_.concealed = true;
        } else if (v == 22) {
            style_.soft &= static_cast<u8>(~kBold);
        } else if (v == 23) {
            style_.soft &= static_cast<u8>(~kItalic);
        } else if (v == 24) {
            style_.soft &= static_cast<u8>(~kUnderlined);
        } else if (v == 27) {
            style_.inverse = false;
        } else if (v == 28) {
            style_.concealed = false;
        } else if (v >= 30 && v <= 37) {
            style_.fg = static_cast<u8>(v - 30);
        } else if (v == 39) {
            style_.fg = default_style_.fg;
        } else if (v >= 40 && v <= 47) {
            style_.bg = static_cast<u8>(v - 40);
        } else if (v == 49) {
            style_.bg = default_style_.bg;
        }
    }
}

void ConsoleTerminal::set_modes(bool on) {
    for (u32 i = 0; i < param_count_; ++i) {
        const Param& p = params_[i];
        if (p.prefix == 0 && p.value == 20) {
            lnm_ = on;
        } else if (p.prefix == '>' && p.value == 1) {
            asm_ = on;
        } else if (p.prefix == '?' && p.value == 7) {
            awm_ = on;
        }
    }
}

void ConsoleTerminal::move_to(u32 row, u32 column) {
    row_ = min(row, bottom());
    column_ = min(column, right());
}

void ConsoleTerminal::put(u8 c, TerminalCanvas& canvas) {
    if (shift_out_ && c < 0x80) {
        c |= 0x80;
    }
    if (column_ > right()) {
        if (awm_) {
            flush(canvas);
            column_ = 0;
            const bool lnm = lnm_;
            lnm_ = false;
            line_feed(canvas);
            lnm_ = lnm;
        } else {
            column_ = right();
        }
    }
    if (run_count_ != 0 && (run_row_ != row_ || run_column_ + run_count_ != column_ ||
                            run_count_ == kMaxColumns)) {
        flush(canvas);
    }
    if (run_count_ == 0) {
        run_row_ = row_;
        run_column_ = column_;
    }
    run_[run_count_++] = c;
    Cell& at = cell(row_, column_);
    at.ch = c;
    at.style = style_;
    ++column_;
}

void ConsoleTerminal::flush(TerminalCanvas& canvas) {
    if (run_count_ != 0) {
        canvas.draw(run_row_, run_column_, run_, run_count_, style_);
        run_count_ = 0;
    }
}

void ConsoleTerminal::line_feed(TerminalCanvas& canvas) {
    column_ = lnm_ ? 0 : cursor_column();
    if (row_ < bottom()) {
        ++row_;
    } else if (asm_) {
        scroll_up(0, 1, canvas);
    }
}

void ConsoleTerminal::reverse_index(TerminalCanvas& canvas) {
    column_ = cursor_column();
    if (row_ > 0) {
        --row_;
    } else if (asm_) {
        scroll_down(0, 1, canvas);
    }
}

void ConsoleTerminal::scroll_up(u32 top, u32 count, TerminalCanvas& canvas) {
    const u32 end = bottom() + 1;
    if (top >= end) {
        return;
    }
    count = min(count, end - top);
    for (u32 r = top; r + count < end; ++r) {
        for (u32 c = 0; c < columns_; ++c) {
            cell(r, c) = cell(r + count, c);
        }
    }
    for (u32 r = end - count; r < end; ++r) {
        for (u32 c = 0; c < columns_; ++c) {
            cell(r, c) = blank();
        }
    }
    canvas.scroll(top, end, static_cast<i32>(count), background_);
}

void ConsoleTerminal::scroll_down(u32 top, u32 count, TerminalCanvas& canvas) {
    const u32 end = bottom() + 1;
    if (top >= end) {
        return;
    }
    count = min(count, end - top);
    for (u32 r = end; r-- > top + count;) {
        for (u32 c = 0; c < columns_; ++c) {
            cell(r, c) = cell(r - count, c);
        }
    }
    for (u32 r = top; r < top + count; ++r) {
        for (u32 c = 0; c < columns_; ++c) {
            cell(r, c) = blank();
        }
    }
    canvas.scroll(top, end, -static_cast<i32>(count), background_);
}

void ConsoleTerminal::erase(u32 row, u32 column, u32 count, TerminalCanvas& canvas) {
    if (row >= rows_ || column >= columns_ || count == 0) {
        return;
    }
    count = min(count, columns_ - column);
    for (u32 c = column; c < column + count; ++c) {
        cell(row, c) = blank();
    }
    canvas.fill(row, column, count, 1, background_, false);
}

void ConsoleTerminal::erase_rows(u32 from, TerminalCanvas& canvas) {
    const u32 end = bottom() + 1;
    if (from >= end) {
        return;
    }
    for (u32 r = from; r < end; ++r) {
        for (u32 c = 0; c < columns_; ++c) {
            cell(r, c) = blank();
        }
    }
    canvas.fill(from, 0, columns_, end - from, background_, false);
}

void ConsoleTerminal::insert_chars(u32 count, TerminalCanvas& canvas) {
    const u32 from = cursor_column();
    const u32 end = right() + 1;
    count = min(count, end - from);
    for (u32 c = end; c-- > from + count;) {
        cell(row_, c) = cell(row_, c - count);
    }
    for (u32 c = from; c < from + count; ++c) {
        cell(row_, c) = blank();
    }
    draw_row(row_, from, canvas);
}

void ConsoleTerminal::delete_chars(u32 count, TerminalCanvas& canvas) {
    const u32 from = cursor_column();
    const u32 end = right() + 1;
    count = min(count, end - from);
    for (u32 c = from; c + count < end; ++c) {
        cell(row_, c) = cell(row_, c + count);
    }
    for (u32 c = end - count; c < end; ++c) {
        cell(row_, c) = blank();
    }
    draw_row(row_, from, canvas);
}

void ConsoleTerminal::draw_row(u32 row, u32 from, TerminalCanvas& canvas) {
    const u32 end = right() + 1;
    u32 c = from;
    while (c < end) {
        const TerminalStyle style = cell(row, c).style;
        u8 text[kMaxColumns];
        u32 n = 0;
        while (c + n < end && cell(row, c + n).style == style) {
            text[n] = cell(row, c + n).ch;
            ++n;
        }
        canvas.draw(row, c, text, n, style);
        c += n;
    }
}

void ConsoleTerminal::tab_forward(u32 count) {
    u32 column = cursor_column();
    while (count-- > 0 && column < right()) {
        ++column;
        while (column < right() && !tabs_[column]) {
            ++column;
        }
    }
    column_ = column;
}

void ConsoleTerminal::tab_backward(u32 count) {
    u32 column = cursor_column();
    while (count-- > 0 && column > 0) {
        --column;
        while (column > 0 && !tabs_[column]) {
            --column;
        }
    }
    column_ = column;
}

void ConsoleTerminal::default_tabs() {
    for (u32 c = 0; c < columns_; c += kTabWidth) {
        tabs_[c] = true;
    }
}

void ConsoleTerminal::clear_all(TerminalCanvas& canvas) {
    cells_.assign(cells_.size(), blank());
    canvas.fill(0, 0, columns_, rows_, background_, true);
    row_ = 0;
    column_ = 0;
}

}
