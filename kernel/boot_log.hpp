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

#include "../common/types.hpp"
#include "framebuffer.hpp"

namespace hombre {

// The last 256 KiB of the serial log, kept without allocation. A writer
// reserves its byte with an atomic count and stores it; several CPUs may
// write at once, and no writer ever waits, so an exception or a panic can
// add to it from a stopped machine.
class BootLogRing {
public:
    static constexpr u32 kBytes = 256 * 1024;
    static constexpr u32 kMask = kBytes - 1;

    void put(char c) {
        const u32 at = __atomic_fetch_add(&written_, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&data_[at & kMask], c, __ATOMIC_RELAXED);
    }

    // The number of characters ever put, and the first one the ring still
    // holds. Both are absolute indices into the stream.
    u32 written() const { return __atomic_load_n(&written_, __ATOMIC_ACQUIRE); }
    u32 begin() const {
        const u32 end = written();
        return end > kBytes ? end - kBytes : 0;
    }
    u32 size() const {
        const u32 end = written();
        return end > kBytes ? kBytes : end;
    }

    char at(u32 index) const { return __atomic_load_n(&data_[index & kMask], __ATOMIC_RELAXED); }

    // Copies up to `capacity` characters from absolute index `cursor` on
    // and advances it. Characters the ring no longer holds are skipped:
    // `lost` then says how many, and nothing is copied, so a reader can
    // report the loss before the bytes that follow it.
    u32 read_from(u32& cursor, char* out, u32 capacity, u32& lost) const {
        const u32 end = written();
        const u32 first = end > kBytes ? end - kBytes : 0;
        lost = 0;
        if (cursor < first) {
            lost = first - cursor;
            cursor = first;
            return 0;
        }
        if (cursor >= end) {
            return 0;
        }
        const u32 most = end - cursor < capacity ? end - cursor : capacity;
        for (u32 i = 0; i < most; ++i) {
            out[i] = at(cursor + i);
        }
        cursor += most;
        return most;
    }

    struct Lines {
        u32 start;
        u32 length;
    };

    // The last `count` lines: the characters after the `count`-th newline
    // before the end, with a final newline left off so a line that has ended
    // is not replayed as an empty one. When the ring holds fewer lines, all
    // of it is returned, the oldest line perhaps cut short. count 0 gives an
    // empty span.
    Lines last_lines(u32 count) const {
        const u32 end = written();
        const u32 first = end > kBytes ? end - kBytes : 0;
        if (count == 0 || first == end) {
            return Lines{end, 0};
        }
        u32 last = end;
        if (at(last - 1) == '\n') {
            --last;
        }
        u32 start = last;
        u32 seen = 0;
        while (start > first) {
            --start;
            if (at(start) != '\n') {
                continue;
            }
            if (++seen == count) {
                ++start;
                break;
            }
        }
        return Lines{start, last - start};
    }

private:
    // Mutable so a const reader can load a byte atomically.
    mutable char data_[kBytes]{};
    mutable u32 written_ = 0;
};

// The scale of a text console over the whole screen: the largest of 2 to 4
// that still gives it at least 64 columns and 20 rows, and 1 when no larger
// one does.
constexpr u32 boot_log_scale(u32 width, u32 height) {
    for (u32 scale = 4; scale > 1; --scale) {
        if (width / (8 * scale) >= 64 && height / (8 * scale) >= 20) {
            return scale;
        }
    }
    return 1;
}

// The rows the ring's lines take on a console `columns` wide that wraps a
// line once its last column is written and takes a tab to the next column
// that is a multiple of 8, as TextConsole does: each line ends on a row of
// its own, an empty one when its text filled the row before.
class BootLogRows {
public:
    constexpr BootLogRows(const BootLogRing& ring, u32 columns)
        : ring_(ring), columns_(columns) {}

    // How many rows the whole ring takes.
    u32 count() const {
        u32 total = 0;
        for_each_line([&](u32 start, u32 end) {
            total += rows_of(start, end);
            return true;
        });
        return total;
    }

    // The text of the `rows` rows that end `back` rows before the newest,
    // from the start of a row: a line that does not fit whole is cut at the
    // top. Fewer rows when the ring holds fewer, and none past the oldest.
    BootLogRing::Lines window(u32 rows, u32 back) const {
        const u32 written = ring_.written();
        BootLogRing::Lines out{written, 0};
        if (rows == 0 || columns_ == 0) {
            return out;
        }
        // Rows counted from the newest, 0 being the newest line's last.
        const u32 top = back + rows - 1;
        u32 below = 0;
        bool end_found = false;
        u32 end = written;
        u32 start = written;
        for_each_line([&](u32 line_start, u32 line_end) {
            const u32 count = rows_of(line_start, line_end);
            const u32 highest = below + count - 1;
            if (!end_found && back <= highest) {
                const u32 row = highest - back;
                end = row + 1 == count ? line_end : row_start(line_start, line_end, row + 1);
                end_found = true;
            }
            start = line_start;
            if (end_found && top <= highest) {
                start = row_start(line_start, line_end, highest - top);
                return false;
            }
            below += count;
            return true;
        });
        if (end_found) {
            out = BootLogRing::Lines{start, end - start};
        }
        return out;
    }

private:
    // Calls each(start, end) for each line from the newest back, end being
    // where its newline is or the text ends, until each answers false.
    template <typename Each>
    void for_each_line(Each each) const {
        const u32 written = ring_.written();
        const u32 first = ring_.begin();
        if (first == written) {
            return;
        }
        u32 end = ring_.at(written - 1) == '\n' ? written - 1 : written;
        for (;;) {
            u32 start = end;
            while (start > first && ring_.at(start - 1) != '\n') {
                --start;
            }
            if (!each(start, end) || start == first) {
                return;
            }
            end = start - 1;
        }
    }

    // How many rows the line takes.
    u32 rows_of(u32 start, u32 end) const {
        u32 rows = 1;
        u32 column = 0;
        for (u32 at = start; at < end; ++at) {
            if (wraps(ring_.at(at), column)) {
                ++rows;
            }
        }
        return rows;
    }

    // Takes the column past the character; true when that ends the row.
    bool wraps(char c, u32& column) const {
        if (c == '\r') {
            return false;
        }
        const u32 next = c == '\t' ? (column / 8 + 1) * 8 : column + 1;
        if (next < columns_) {
            column = next;
            return false;
        }
        column = 0;
        return true;
    }

    // Where row `row` of the line starts.
    u32 row_start(u32 start, u32 end, u32 row) const {
        u32 found = start;
        u32 column = 0;
        for (u32 at = start, rows = 0; at < end && rows < row; ++at) {
            if (wraps(ring_.at(at), column)) {
                ++rows;
                found = at + 1;
            }
        }
        return found;
    }

    const BootLogRing& ring_;
    u32 columns_;
};

// How many rows back from the newest the log shows once `pages` screens of
// `rows` rows are turned, Page Up counting up and Page Down down, from
// `back`: never past the screen that starts at the oldest of the `total`
// rows, nor past the newest.
constexpr u32 boot_log_page_back(u32 back, i32 pages, u32 rows, u32 total) {
    const u64 furthest = total > rows ? total - rows : 0;
    const i64 wanted = static_cast<i64>(back) + static_cast<i64>(pages) * static_cast<i64>(rows);
    if (wanted <= 0) {
        return 0;
    }
    return static_cast<u64>(wanted) > furthest ? static_cast<u32>(furthest)
                                               : static_cast<u32>(wanted);
}

// The HID usages of Page Up and Page Down, which turn the pages of the log.
inline constexpr u8 kUsagePageUp = 0x4B;
inline constexpr u8 kUsagePageDown = 0x4E;

// Whether a HID boot keyboard report presses a key that the report before it
// did not hold. Shift, Ctrl and Alt alone do not count: one held since the
// loader would otherwise answer a question nobody has seen yet.
constexpr bool key_newly_down(const u8 (&before)[8], const u8 (&now)[8]) {
    for (u32 i = 2; i < 8; ++i) {
        if (now[i] <= 3) {  // no key, or a rollover or error code
            continue;
        }
        bool held = false;
        for (u32 j = 2; j < 8; ++j) {
            if (before[j] == now[i]) {
                held = true;
            }
        }
        if (!held) {
            return true;
        }
    }
    return false;
}

namespace boot_log {

// Starts recording every character the serial console writes. Call it at the
// start of kmain; the ring then records for the rest of the run.
void start();

// Copies the newest text of the ring, at most capacity characters, oldest
// first, starting at a whole line where the ring or capacity cut it, and
// returns how many it copied. Lines are written meanwhile on other CPUs, so
// the copy may end in the middle of one.
u32 copy_newest(char* out, u32 capacity);

// The ring the serial log goes into, for a reader that follows it.
const BootLogRing& log_ring();

// The framebuffer a show draws into. Without one the ring still records, and
// show draws nothing.
void set_screen(Framebuffer fb);

// Replays the ring's last lines into a text console over the whole screen and
// mirrors every later serial line into it until stop_drawing. It takes no
// lock and never waits for another CPU, so a trap, a panic or the CPU that
// stopped the others can call it.
void show();

// Draws the log again as far back as it shows, over what lies on it.
void redraw();

// Whether the log is on screen.
bool shown();

// The Amiga display takes the framebuffer: the ring keeps recording, but the
// log is no longer drawn and Shift no longer shows it.
void stop_drawing();

// Whether a keyboard report turns the log on: a Shift that goes down while
// the kernel boots. At a sad disk Shift turns it off again, and Page Up and
// Page Down ask for a screen further back or forward while it is on (see
// turn_pages). `report` is a HID boot keyboard report, as the USB and PS/2
// drivers hand it on.
void key_report(const u8 report[8]);

// Turns the pages Page Up and Page Down asked for since the last call, and
// draws the log as far back as they took it. New lines are not drawn while
// it shows older ones; at the newest they are again. Call only where the
// log is on screen and nothing else draws: the sad disk and the wait after
// the hardware report.
void turn_pages();

// For the sad disk: clears the screen the log was on once Shift has turned
// it off. False while the log is still on screen: the sad disk then leaves
// it alone.
bool make_way();

// Keeps the log on screen for good, as a panic leaves it: Shift no longer
// turns it off.
void hold();

// Serial lines go into the ring only, no longer onto the screen: for a
// failure that may have come from drawing them.
void quiet_mirror();

// Called after the hardware report and again before a program takes the
// machine, so a log that Shift showed can be photographed: waits for one
// more key press, then returns. Does nothing unless Shift showed the log,
// and nothing when no keyboard is ready.
void wait_after_hardware_report();

// Waits for a key other than Shift, Ctrl or Alt to go down, for good when
// timeout_us is 0. True when one did; false when the time ran out or no
// keyboard is ready, which never waits.
bool wait_key(u64 timeout_us);

// Lets Shift show the log again for a sad disk, which can follow the Amiga
// display, and turn it off again there.
void sad_disk_ready();

// The boot goes on from the sad disk: Shift only shows the log again.
void sad_disk_left();

// Pumps the keyboard queues while the boot waits with nothing else to do, so
// a Shift still reaches key_report.
void poll_input();

}

}
