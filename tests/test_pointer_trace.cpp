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

// The pointer trace's counting and its line, run on the host whether or not
// the kernel is built with HOMBRE_TRACE_POINTER.

#include "check.hpp"
#include "pointer_trace.hpp"

#include <cstring>
#include <string>

using namespace hombre;

namespace {

std::string line_of(PointerTrace& trace) {
    char out[PointerTrace::kLineBytes];
    const usize length = trace.take_line(out, sizeof(out));
    CHECK_EQ(length, std::strlen(out));
    return out;
}

// The line is due at the 200th move, not before, and gives the average and
// the largest draw time.
void a_line_is_due_every_200_moves_with_the_draw_times() {
    PointerTrace trace;
    for (u32 i = 1; i < PointerTrace::kMovesPerLine; ++i) {
        CHECK(!trace.moved(i % 2 == 0 ? 100 : 300));
    }
    CHECK(trace.moved(900));
    CHECK(line_of(trace) ==
             "pointer: moves=200 draw_avg_us=204 draw_max_us=900 polls=0 poll_avg_us=0 "
             "poll_max_us=0\n");
}

// Counting starts again after a line.
void the_counts_start_again_after_a_line() {
    PointerTrace trace;
    for (u32 i = 0; i < PointerTrace::kMovesPerLine; ++i) {
        trace.moved(1000);
    }
    line_of(trace);
    CHECK(!trace.moved(10));
    CHECK(line_of(trace) ==
             "pointer: moves=1 draw_avg_us=10 draw_max_us=10 polls=0 poll_avg_us=0 "
             "poll_max_us=0\n");
}

// Only the time from a poll that moved the pointer to the next poll counts,
// so the idle time between strokes does not.
void poll_intervals_count_only_after_a_poll_that_moved_the_pointer() {
    PointerTrace trace;
    trace.poll(1000);
    trace.poll(50000000);
    trace.poll(50004000);
    trace.moved(10);
    trace.poll(50012000);
    trace.moved(10);
    trace.poll(50014000);
    trace.poll(90000000);
    CHECK(line_of(trace) ==
             "pointer: moves=2 draw_avg_us=10 draw_max_us=10 polls=2 poll_avg_us=5000 "
             "poll_max_us=8000\n");
}

// The widest line fits, and a small buffer is cut short and terminated.
void the_line_fits_its_buffer_and_a_small_buffer_cuts_it() {
    PointerTrace trace;
    const u64 huge = ~u64{0};
    trace.poll(0);
    trace.moved(huge);
    trace.poll(huge);
    CHECK(line_of(trace).size() < PointerTrace::kLineBytes);

    char small[12];
    PointerTrace again;
    again.moved(5);
    CHECK_EQ(again.take_line(small, sizeof(small)), 11u);
    CHECK(std::string(small) == "pointer: mo");
}

}

int main() {
    a_line_is_due_every_200_moves_with_the_draw_times();
    the_counts_start_again_after_a_line();
    poll_intervals_count_only_after_a_poll_that_moved_the_pointer();
    the_line_fits_its_buffer_and_a_small_buffer_cuts_it();
    return check::finish("test_pointer_trace");
}
