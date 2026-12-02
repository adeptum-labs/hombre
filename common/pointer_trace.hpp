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

#include "format.hpp"
#include "types.hpp"

// The pointer trace of a kernel built with -DHOMBRE_TRACE_POINTER: one line
// on the serial console for every kMovesPerLine pointer moves, giving the time
// the moves took to draw and the time between the polls of the mouse while it
// moved. A kernel without the flag holds none of it: the kernel calls the
// trace only where kPointerTrace keeps the call, while the compiler still
// checks it and test_pointer_trace runs it.
//
//   pointer: moves=200 draw_avg_us=310 draw_max_us=950 polls=198 poll_avg_us=4120 poll_max_us=9000
//
// poll_avg_us and poll_max_us count the time from one poll that moved the
// pointer to the next poll, so idle time between strokes does not enter.

namespace hombre {

#if defined(HOMBRE_TRACE_POINTER)
inline constexpr bool kPointerTrace = true;
#else
inline constexpr bool kPointerTrace = false;
#endif

class PointerTrace {
public:
    static constexpr u32 kMovesPerLine = 200;
    // Longest line: the label, six fields of at most 20 digits and the end.
    static constexpr usize kLineBytes = 160;

    // A poll of the mouse began at now_us. Whether the one before it moved the
    // pointer is what moved has told.
    void poll(u64 now_us) {
        if (poll_moved_) {
            add(poll_total_, poll_max_, polls_, now_us - previous_poll_us_);
        }
        previous_poll_us_ = now_us;
        poll_moved_ = false;
    }

    // A move of the pointer took draw_us to draw. True when a line is due.
    bool moved(u64 draw_us) {
        poll_moved_ = true;
        add(draw_total_, draw_max_, moves_, draw_us);
        return moves_ >= kMovesPerLine;
    }

    // Writes the line for the moves since the last one, with its end, to out,
    // and starts counting again. Returns the length without the terminator.
    usize take_line(char* out, usize capacity) {
        usize length = 0;
        length = text(out, capacity, length, "pointer: moves=");
        length = number(out, capacity, length, moves_);
        length = text(out, capacity, length, " draw_avg_us=");
        length = number(out, capacity, length, average(draw_total_, moves_));
        length = text(out, capacity, length, " draw_max_us=");
        length = number(out, capacity, length, draw_max_);
        length = text(out, capacity, length, " polls=");
        length = number(out, capacity, length, polls_);
        length = text(out, capacity, length, " poll_avg_us=");
        length = number(out, capacity, length, average(poll_total_, polls_));
        length = text(out, capacity, length, " poll_max_us=");
        length = number(out, capacity, length, poll_max_);
        length = text(out, capacity, length, "\n");
        out[length] = '\0';
        draw_total_ = draw_max_ = poll_total_ = poll_max_ = 0;
        moves_ = polls_ = 0;
        return length;
    }

private:
    static void add(u64& total, u64& maximum, u32& count, u64 value) {
        total += value;
        maximum = value > maximum ? value : maximum;
        ++count;
    }

    static u64 average(u64 total, u32 count) { return count == 0 ? 0 : total / count; }

    // The functions below append to out, which holds capacity bytes and
    // always keeps room for a terminator, and return the new length.
    static usize text(char* out, usize capacity, usize length, const char* value) {
        for (; *value != '\0' && length + 1 < capacity; ++value) {
            out[length++] = *value;
        }
        return length;
    }

    static usize number(char* out, usize capacity, usize length, u64 value) {
        char digits[21];
        if (format_u64(digits, sizeof(digits), value, 10) == 0) {
            return length;
        }
        return text(out, capacity, length, digits);
    }

    u64 draw_total_ = 0;
    u64 draw_max_ = 0;
    u32 moves_ = 0;
    u64 poll_total_ = 0;
    u64 poll_max_ = 0;
    u32 polls_ = 0;
    u64 previous_poll_us_ = 0;
    bool poll_moved_ = false;
};

}
