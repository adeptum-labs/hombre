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

#include "check.hpp"
#include "console_terminal.hpp"

#include <cstring>
#include <string>
#include <vector>

using namespace hombre;

namespace {

// A canvas that keeps the characters it was told to draw, so a test can
// see that what the terminal drew matches what it keeps.
struct GridCanvas final : TerminalCanvas {
    u32 columns;
    u32 rows;
    std::vector<std::string> lines;
    std::vector<std::vector<TerminalStyle>> styles;
    u32 beeps = 0;
    u32 scrolls = 0;
    u32 whole_fills = 0;
    TerminalStyle last_style{};
    u32 last_row = 0;
    u32 last_column = 0;

    GridCanvas(u32 c, u32 r)
        : columns(c), rows(r), lines(r, std::string(c, ' ')),
          styles(r, std::vector<TerminalStyle>(c)) {}

    void draw(u32 row, u32 column, const u8* text, u32 count,
              const TerminalStyle& style) override {
        CHECK(row < rows);
        CHECK(column + count <= columns);
        for (u32 i = 0; i < count; ++i) {
            lines[row][column + i] = static_cast<char>(text[i]);
            styles[row][column + i] = style;
        }
        last_style = style;
        last_row = row;
        last_column = column;
    }
    void fill(u32 row, u32 column, u32 width, u32 height, u8 pen, bool whole) override {
        whole_fills += whole ? 1 : 0;
        for (u32 r = row; r < row + height && r < rows; ++r) {
            for (u32 c = column; c < column + width && c < columns; ++c) {
                lines[r][c] = ' ';
                styles[r][c] = TerminalStyle{};
                styles[r][c].bg = pen;
            }
        }
    }
    void scroll(u32 top, u32 bottom, i32 count, u8) override {
        ++scrolls;
        if (count > 0) {
            for (u32 r = top; r < bottom; ++r) {
                lines[r] = r + count < bottom ? lines[r + count] : std::string(columns, ' ');
            }
        } else {
            const u32 n = static_cast<u32>(-count);
            for (u32 r = bottom; r-- > top;) {
                lines[r] = r >= top + n ? lines[r - n] : std::string(columns, ' ');
            }
        }
    }
    void beep() override { ++beeps; }

    std::string row(u32 r) const { return lines[r]; }
};

void write(ConsoleTerminal& t, GridCanvas& canvas, const char* text) {
    t.write(reinterpret_cast<const u8*>(text), static_cast<u32>(std::strlen(text)), canvas);
}

std::string kept_row(const ConsoleTerminal& t, u32 r) {
    std::string s;
    for (u32 c = 0; c < t.columns(); ++c) {
        s += static_cast<char>(t.char_at(r, c));
    }
    return s;
}

// What the canvas shows matches what the terminal keeps, but for the
// cell under the cursor whose rendition is inverted.
void same_as_kept(const ConsoleTerminal& t, const GridCanvas& canvas) {
    for (u32 r = 0; r < t.rows(); ++r) {
        CHECK(kept_row(t, r) == canvas.row(r));
    }
}

std::string replies(ConsoleTerminal& t) {
    u8 out[ConsoleTerminal::kMaxReplies];
    const u32 n = t.take_replies(out, sizeof out);
    return std::string(reinterpret_cast<const char*>(out), n);
}

void text_and_the_control_characters() {
    ConsoleTerminal t;
    GridCanvas canvas(10, 4);
    t.reset(10, 4);
    write(t, canvas, "ab\ncd");
    CHECK(canvas.row(0) == "ab        ");
    CHECK(canvas.row(1) == "  cd      ");
    write(t, canvas, "\rX\tY");
    CHECK(canvas.row(1) == "X cd    Y ");
    write(t, canvas, "\x08\x08Z");
    CHECK_EQ(t.cursor_column(), 8u);
    CHECK(canvas.row(1) == "X cd   ZY ");
    write(t, canvas, "\x0b" "Q");
    CHECK(canvas.row(0) == "ab      Q ");
    write(t, canvas, "\x07");
    CHECK_EQ(canvas.beeps, 1u);
    same_as_kept(t, canvas);
}

void linefeed_newline_mode() {
    ConsoleTerminal t;
    GridCanvas canvas(10, 4);
    t.reset(10, 4);
    write(t, canvas, "\x9b" "20h" "ab\ncd");
    CHECK(t.linefeed_newline());
    CHECK(canvas.row(1) == "cd        ");
    write(t, canvas, "\x1b[20l\nef");
    CHECK(canvas.row(2) == "  ef      ");
}

void a_full_line_wraps_only_when_more_follows() {
    ConsoleTerminal t;
    GridCanvas canvas(4, 3);
    t.reset(4, 3);
    write(t, canvas, "\x1b[20h" "abcd\nef");
    CHECK(canvas.row(0) == "abcd");
    CHECK(canvas.row(1) == "ef  ");
    write(t, canvas, "ghij");
    CHECK(canvas.row(1) == "efgh");
    CHECK(canvas.row(2) == "ij  ");
    write(t, canvas, "\x1b[?7l" "klmnop");
    CHECK(canvas.row(2) == "ijkp");
    same_as_kept(t, canvas);
}

void the_bottom_line_scrolls() {
    ConsoleTerminal t;
    GridCanvas canvas(5, 3);
    t.reset(5, 3);
    write(t, canvas, "\x1b[20h" "1\n2\n3\n4");
    CHECK_EQ(canvas.scrolls, 1u);
    CHECK(canvas.row(0) == "2    ");
    CHECK(canvas.row(2) == "4    ");
    write(t, canvas, "\x1b[>1l\n5");
    CHECK_EQ(canvas.scrolls, 1u);
    CHECK(canvas.row(2) == "5    ");
    same_as_kept(t, canvas);
}

void cursor_moves_stay_inside() {
    ConsoleTerminal t;
    GridCanvas canvas(10, 5);
    t.reset(10, 5);
    write(t, canvas, "\x9b" "3;4H");
    CHECK_EQ(t.cursor_row(), 2u);
    CHECK_EQ(t.cursor_column(), 3u);
    write(t, canvas, "\x9b" "A");
    CHECK_EQ(t.cursor_row(), 1u);
    write(t, canvas, "\x9b" "99B");
    CHECK_EQ(t.cursor_row(), 4u);
    write(t, canvas, "\x9b" "99D");
    CHECK_EQ(t.cursor_column(), 0u);
    write(t, canvas, "\x9b" "2C");
    CHECK_EQ(t.cursor_column(), 2u);
    write(t, canvas, "\x9b" "99C");
    CHECK_EQ(t.cursor_column(), 9u);
    write(t, canvas, "\x9b" "F");
    CHECK_EQ(t.cursor_row(), 3u);
    CHECK_EQ(t.cursor_column(), 0u);
    write(t, canvas, "\x9b" "E");
    CHECK_EQ(t.cursor_row(), 4u);
    // More's own way to its prompt line: row 5, column 0.
    write(t, canvas, "\x1b[1;1H\x1b[5;0H");
    CHECK_EQ(t.cursor_row(), 4u);
    CHECK_EQ(t.cursor_column(), 0u);
    write(t, canvas, "\x1b[099B\x1b[099D");
    CHECK_EQ(t.cursor_row(), 4u);
    write(t, canvas, "\x9b" "f");
    CHECK_EQ(t.cursor_row(), 0u);
    CHECK_EQ(t.cursor_column(), 0u);
}

void a_sequence_may_be_split() {
    ConsoleTerminal t;
    GridCanvas canvas(10, 5);
    t.reset(10, 5);
    write(t, canvas, "\x1b");
    write(t, canvas, "[2");
    write(t, canvas, ";3");
    write(t, canvas, "Hx");
    CHECK(canvas.row(1) == "  x       ");
}

void erasing() {
    ConsoleTerminal t;
    GridCanvas canvas(6, 3);
    t.reset(6, 3);
    write(t, canvas, "\x1b[20h" "abcdef" "ghijkl" "mnopqr");
    write(t, canvas, "\x1b[1;3H\x1b[K");
    CHECK(canvas.row(0) == "ab    ");
    CHECK(canvas.row(1) == "ghijkl");
    write(t, canvas, "\x1b[2;5H\x1b[J");
    CHECK(canvas.row(1) == "ghij  ");
    CHECK(canvas.row(2) == "      ");
    write(t, canvas, "\x0c");
    CHECK(canvas.row(0) == "      ");
    CHECK_EQ(t.cursor_row(), 0u);
    same_as_kept(t, canvas);
}

void lines_and_characters_move() {
    ConsoleTerminal t;
    GridCanvas canvas(6, 4);
    t.reset(6, 4);
    write(t, canvas, "\x1b[20h" "1\n2\n3\n4");
    write(t, canvas, "\x1b[2;1H\x1b[L");
    CHECK(canvas.row(1) == "      ");
    CHECK(canvas.row(2) == "2     ");
    CHECK(canvas.row(3) == "3     ");
    write(t, canvas, "\x1b[M\x1b[M");
    CHECK(canvas.row(1) == "3     ");
    CHECK(canvas.row(2) == "      ");
    write(t, canvas, "\x1b[1;1Habcdef\x1b[1;2H\x1b[2@");
    CHECK(canvas.row(0) == "a  bcd");
    write(t, canvas, "\x1b[3P");
    CHECK(canvas.row(0) == "acd   ");
    write(t, canvas, "\x1b[S");
    CHECK(canvas.row(0) == "3     ");
    write(t, canvas, "\x1b[2T");
    CHECK(canvas.row(2) == "3     ");
    same_as_kept(t, canvas);
}

void graphic_rendition() {
    ConsoleTerminal t;
    GridCanvas canvas(10, 2);
    t.reset(10, 2);
    write(t, canvas, "\x1b[1;3;4;7;32;45mA");
    TerminalStyle s = t.style_at(0, 0);
    CHECK_EQ(s.soft, 7u);
    CHECK(s.inverse);
    CHECK_EQ(s.fg, 2u);
    CHECK_EQ(s.bg, 5u);
    CHECK(canvas.styles[0][0] == s);
    write(t, canvas, "\x1b[22;23;24;27;39;49mB");
    s = t.style_at(0, 1);
    CHECK_EQ(s.soft, 0u);
    CHECK(!s.inverse);
    CHECK_EQ(s.fg, 1u);
    CHECK_EQ(s.bg, 0u);
    write(t, canvas, "\x1b[8mC\x1b[28;33mD\x1b[0mE");
    CHECK(t.style_at(0, 2).concealed);
    CHECK(!t.style_at(0, 3).concealed);
    CHECK_EQ(t.style_at(0, 3).fg, 3u);
    CHECK(t.style_at(0, 4) == TerminalStyle{});
    write(t, canvas, "\x1b[>3m");
    CHECK_EQ(t.background(), 3u);
    CHECK_EQ(t.style().bg, 3u);
    write(t, canvas, "\x1b[K");
    CHECK_EQ(canvas.styles[0][6].bg, 3u);
    write(t, canvas, "\x1b[34;41m\x1b[ s\x1b[0m");
    CHECK_EQ(t.style().fg, 4u);
    CHECK_EQ(t.style().bg, 1u);
}

void the_cursor_shows_inverted() {
    ConsoleTerminal t;
    GridCanvas canvas(10, 2);
    t.reset(10, 2);
    write(t, canvas, "ab");
    CHECK(canvas.last_style.inverse);
    CHECK_EQ(canvas.last_column, 2u);
    write(t, canvas, "\x1b[0 p");
    CHECK(!t.cursor_on());
    CHECK(!canvas.styles[0][2].inverse);
    write(t, canvas, "c");
    CHECK(!canvas.last_style.inverse);
    write(t, canvas, "\x1b[ p");
    CHECK(t.cursor_on());
    CHECK(canvas.styles[0][3].inverse);
}

void reports_queue_for_the_reader() {
    ConsoleTerminal t;
    GridCanvas canvas(80, 24);
    t.reset(80, 24);
    write(t, canvas, "\x1b[5;7H\x1b[6n");
    CHECK(replies(t) == "\x9b" "5;7R");
    write(t, canvas, "\x1b[0 q");
    CHECK(replies(t) == "\x9b" "1;1;24;80 r");
    t.report_event(ConsoleTerminal::kEventSizeWindow, 0, 0);
    CHECK_EQ(t.replies(), 0u);
    write(t, canvas, "\x1b[11;12{");
    CHECK(t.reports(ConsoleTerminal::kEventCloseWindow));
    t.report_event(ConsoleTerminal::kEventSizeWindow, 0, 0);
    CHECK(replies(t) == "\x9b" "12;0;0;0;0;0;0;0|");
    write(t, canvas, "\x1b[12}");
    CHECK(!t.reports(ConsoleTerminal::kEventSizeWindow));
    CHECK(t.reports(ConsoleTerminal::kEventCloseWindow));
}

void page_size_and_tabs() {
    ConsoleTerminal t;
    GridCanvas canvas(20, 10);
    t.reset(20, 10);
    write(t, canvas, "\x1b[5t\x1b[12u\x1b[0 q");
    CHECK(replies(t) == "\x9b" "1;1;5;12 r");
    write(t, canvas, "\x1b[99;99H");
    CHECK_EQ(t.cursor_row(), 4u);
    CHECK_EQ(t.cursor_column(), 11u);
    write(t, canvas, "\x1b[t\x1b[u\x1b[1;1H\t");
    CHECK_EQ(t.cursor_column(), 8u);
    write(t, canvas, "\x1b[1;4H\x1b[W\x1b[1;1H\t");
    CHECK_EQ(t.cursor_column(), 3u);
    write(t, canvas, "\x1b[2I");
    CHECK_EQ(t.cursor_column(), 16u);
    write(t, canvas, "\x1b[Z");
    CHECK_EQ(t.cursor_column(), 8u);
    write(t, canvas, "\x1b[3g\x1b[1;1H\t");
    CHECK_EQ(t.cursor_column(), 19u);
}

void resizing_keeps_the_text() {
    ConsoleTerminal t;
    GridCanvas big(8, 6);
    t.reset(8, 6);
    write(t, big, "\x1b[20h" "one\ntwo\nthree\nfour\nfive");
    GridCanvas small(4, 3);
    t.resize(4, 3, small);
    CHECK_EQ(t.columns(), 4u);
    CHECK_EQ(t.rows(), 3u);
    CHECK_EQ(t.cursor_row(), 2u);
    CHECK(small.row(0) == "thre");
    CHECK(small.row(2) == "five");
    CHECK_EQ(small.whole_fills, 1u);
    same_as_kept(t, small);
    write(t, small, "\x1b[0 q");
    CHECK(replies(t) == "\x9b" "1;1;3;4 r");
}

void reset_to_initial_state() {
    ConsoleTerminal t;
    GridCanvas canvas(10, 3);
    t.reset(10, 3);
    write(t, canvas, "\x1b[20h\x1b[31mabc\x1b[6n\x1b" "c");
    CHECK(!t.linefeed_newline());
    CHECK(t.style() == TerminalStyle{});
    CHECK(canvas.row(0) == "          ");
    CHECK(replies(t) == "\x9b" "1;4R");
}

void reply_room_is_limited() {
    ConsoleTerminal t;
    t.reset(10, 3);
    u8 filler[ConsoleTerminal::kMaxReplies]{};
    CHECK(t.queue_reply(filler, sizeof filler));
    CHECK(!t.queue_reply(filler, 1));
    u8 out[8];
    CHECK_EQ(t.take_replies(out, 8), 8u);
    CHECK(t.queue_reply(filler, 8));
    CHECK_EQ(t.replies(), ConsoleTerminal::kMaxReplies);
}

}

int main() {
    text_and_the_control_characters();
    linefeed_newline_mode();
    a_full_line_wraps_only_when_more_follows();
    the_bottom_line_scrolls();
    cursor_moves_stay_inside();
    a_sequence_may_be_split();
    erasing();
    lines_and_characters_move();
    graphic_rendition();
    the_cursor_shows_inverted();
    reports_queue_for_the_reader();
    page_size_and_tabs();
    resizing_keeps_the_text();
    reset_to_initial_state();
    reply_room_is_limited();
    return check::finish("test_console_terminal");
}
