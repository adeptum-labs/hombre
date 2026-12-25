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

#include "types.hpp"

#include <vector>

// The screen of a console window as console.device's CMD_WRITE documents
// it: a grid of character cells with a cursor, written with text and the
// ANSI control characters and sequences. It keeps what each cell shows, so
// a resized or uncovered window can be drawn again, and tells a canvas what
// to draw as it changes. What a program reads back, such as the cursor
// position report, the window bounds report and the input event reports,
// queues as replies.
//
// The cursor wraps the way a VT100's does: a character written in the last
// column leaves the cursor there, and only the next one moves on to the
// next line. A line of exactly the window's width followed by a line feed
// so takes one row, not two.

namespace hombre {

// The rendition of a cell. soft holds the Amiga font styles: bit 0
// underlined, bit 1 bold, bit 2 italic.
struct TerminalStyle {
    u8 fg = 1;
    u8 bg = 0;
    u8 soft = 0;
    bool inverse = false;
    bool concealed = false;

    bool operator==(const TerminalStyle&) const = default;
};

// Where a terminal draws. Rows and columns count cells from the top left.
class TerminalCanvas {
public:
    // Draws count characters from row, column on.
    virtual void draw(u32 row, u32 column, const u8* text, u32 count,
                      const TerminalStyle& style) = 0;
    // Fills a block of cells, and with whole set the whole window area,
    // the part beyond the last cell included.
    virtual void fill(u32 row, u32 column, u32 columns, u32 rows, u8 pen, bool whole) = 0;
    // Moves the rows from top up to bottom up by count rows, down for a
    // negative count, and fills the rows uncovered with pen.
    virtual void scroll(u32 top, u32 bottom, i32 count, u8 pen) = 0;
    virtual void beep() = 0;

protected:
    ~TerminalCanvas() = default;
};

// An input event as its report gives it.
struct TerminalEvent {
    u32 event_class = 0;
    u32 code = 0;
    u32 qualifier = 0;
    u32 x = 0;
    u32 y = 0;
    u32 seconds = 0;
    u32 micros = 0;
};

class ConsoleTerminal {
public:
    static constexpr u32 kMaxColumns = 1024;
    static constexpr u32 kMaxRows = 1024;
    // The queue for the reader grows as needed up to this, which keeps a
    // program that asks for reports and never reads from taking all memory.
    static constexpr u32 kMaxReplies = 64 * 1024;
    static constexpr u8 kCsi = 0x9B;

    // The input event classes a program can have reported, as
    // devices/inputevent.h numbers them.
    static constexpr u32 kEventRawKey = 1;
    static constexpr u32 kEventCloseWindow = 11;
    static constexpr u32 kEventSizeWindow = 12;

    // An empty screen of columns by rows cells, every mode at its default
    // and the cursor at the top left.
    void reset(u32 columns, u32 rows);

    // A new window size: the cells that still fit keep their text, the
    // cursor stays within the window, and the whole screen is drawn
    // again.
    void resize(u32 columns, u32 rows, TerminalCanvas& canvas);

    // Interprets the bytes and draws what they change. A sequence cut off
    // at the end continues with the next write.
    void write(const u8* data, u32 count, TerminalCanvas& canvas);

    // Draws every cell, and the cursor, again.
    void redraw(TerminalCanvas& canvas);

    // Takes the cursor off the screen, as before the window is drawn over.
    void hide_cursor(TerminalCanvas& canvas);
    void show_cursor(TerminalCanvas& canvas);

    // Queues bytes for the reader, as the reports are queued. False when
    // there is no room for all of them; none are queued then.
    bool queue_reply(const u8* bytes, u32 count);
    // Moves up to max queued bytes to out; how many it moved.
    u32 take_replies(u8* out, u32 max);
    u32 replies() const { return static_cast<u32>(replies_.size()); }
    void clear_replies() { replies_.clear(); }

    // Queues the input event report of an event of class: CSI class;
    // subclass;code;qualifier;x;y;seconds;microseconds |. Nothing when
    // the program has not asked for the class.
    void report_event(const TerminalEvent& event);
    void report_event(u32 event_class, u32 code, u32 qualifier) {
        report_event({.event_class = event_class, .code = code, .qualifier = qualifier});
    }

    bool reports(u32 event_class) const {
        return event_class < 32 && (raw_events_ & (1u << event_class)) != 0;
    }

    u32 columns() const { return columns_; }
    u32 rows() const { return rows_; }
    // The part of the window the text uses, as CSI t and CSI u set it.
    u32 page_columns() const;
    u32 page_rows() const;
    u32 cursor_column() const { return column_ < columns_ ? column_ : columns_ - 1; }
    u32 cursor_row() const { return row_; }
    bool cursor_on() const { return cursor_on_; }
    bool linefeed_newline() const { return lnm_; }
    bool auto_wrap() const { return awm_; }
    bool auto_scroll() const { return asm_; }
    const TerminalStyle& style() const { return style_; }
    u8 background() const { return background_; }
    // The character and rendition of a cell; a space outside the screen.
    u8 char_at(u32 row, u32 column) const;
    TerminalStyle style_at(u32 row, u32 column) const;
    bool tab_stop(u32 column) const { return column < columns_ && tabs_[column]; }

private:
    struct Cell {
        u8 ch = ' ';
        TerminalStyle style{};
    };

    // A parameter of a control sequence: its number, whether it was given,
    // and the '>' or '?' before it.
    struct Param {
        u32 value = 0;
        bool given = false;
        char prefix = 0;
    };
    static constexpr u32 kMaxParams = 16;

    enum class State : u8 { Text, Escape, Sequence };

    // A cell outside the grid, as a canvas that changes the terminal while
    // it draws can leave a loop holding, reads and writes a spare one.
    Cell& cell(u32 row, u32 column) {
        if (row < rows_ && column < columns_) {
            return cells_[static_cast<usize>(row) * columns_ + column];
        }
        spare_ = Cell{};
        return spare_;
    }
    const Cell& cell(u32 row, u32 column) const {
        static const Cell outside{};
        return row < rows_ && column < columns_
                   ? cells_[static_cast<usize>(row) * columns_ + column]
                   : outside;
    }
    Cell blank() const;
    u32 bottom() const { return page_rows() - 1; }
    u32 right() const { return page_columns() - 1; }

    void byte(u8 c, TerminalCanvas& canvas);
    void control(u8 c, TerminalCanvas& canvas);
    void escape(u8 c, TerminalCanvas& canvas);
    void sequence(u8 final, TerminalCanvas& canvas);
    void put(u8 c, TerminalCanvas& canvas);
    void flush(TerminalCanvas& canvas);

    void line_feed(TerminalCanvas& canvas);
    void reverse_index(TerminalCanvas& canvas);
    void scroll_up(u32 top, u32 count, TerminalCanvas& canvas);
    void scroll_down(u32 top, u32 count, TerminalCanvas& canvas);
    void erase(u32 row, u32 column, u32 count, TerminalCanvas& canvas);
    void erase_rows(u32 from, TerminalCanvas& canvas);
    void insert_chars(u32 count, TerminalCanvas& canvas);
    void delete_chars(u32 count, TerminalCanvas& canvas);
    void draw_row(u32 row, u32 from, TerminalCanvas& canvas);
    void draw_cursor(bool on, TerminalCanvas& canvas);
    void graphic_rendition();
    void set_modes(bool on);
    void move_to(u32 row, u32 column);
    void tab_forward(u32 count);
    void tab_backward(u32 count);
    void default_tabs();
    void clear_all(TerminalCanvas& canvas);
    void reply_number(u32 n, u8* out, u32& at) const;

    u32 param(u32 index, u32 fallback) const;

    u32 columns_ = 0;
    u32 rows_ = 0;
    u32 page_columns_ = 0;  // 0: the window's
    u32 page_rows_ = 0;
    u32 column_ = 0;
    u32 row_ = 0;
    std::vector<Cell> cells_;
    Cell spare_{};
    std::vector<bool> tabs_;
    TerminalStyle style_{};
    TerminalStyle default_style_{};
    u8 background_ = 0;
    bool lnm_ = false;
    bool awm_ = true;
    bool asm_ = true;
    bool cursor_on_ = true;
    bool cursor_drawn_ = false;
    bool shift_out_ = false;
    u32 raw_events_ = 0;

    State state_ = State::Text;
    Param params_[kMaxParams]{};
    u32 param_count_ = 0;
    u8 intermediate_ = 0;

    // The characters written but not yet drawn, all on one row in one
    // rendition.
    u8 run_[kMaxColumns]{};
    u32 run_count_ = 0;
    u32 run_row_ = 0;
    u32 run_column_ = 0;

    std::vector<u8> replies_;
};

}
