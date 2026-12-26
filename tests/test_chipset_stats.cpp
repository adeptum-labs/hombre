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

#include "../common/chipset_stats.hpp"
#include "../common/monitor/monitor_hotkey.hpp"
#include "../common/monitor/monitor_ui.hpp"

#include <cstring>
#include <string>
#include <vector>

#include "check.hpp"

using namespace hombre;

namespace {

// Ten units of time to a microsecond.
u64 tenths(u64 time) {
    return time / 10;
}

void frames_count_once_however_many_rows_change() {
    ChipsetMeter meter;
    meter.frame_ready(false);
    meter.row_drawn(100);
    meter.row_drawn(100);
    meter.pixels_presented(150);
    meter.frame_drawn();
    // A frame in which nothing differs.
    meter.frame_ready(false);
    meter.frame_drawn();
    // One replaced before its last row.
    meter.frame_ready(false);
    meter.row_drawn(50);
    meter.frame_ready(true);
    const ChipsetFigures f = meter.take(1000000, 0, 0, tenths);
    CHECK_EQ(f.frames, 4u);
    CHECK_EQ(f.changed, 2u);
    CHECK_EQ(f.full, 2u);
    CHECK_EQ(f.replaced, 1u);
    CHECK_EQ(f.rows, 3u);
    CHECK_EQ(f.pixels, 400u);
}

void times_are_turned_into_microseconds_a_second() {
    ChipsetMeter meter;
    meter.draw_took(3000000);
    meter.tick_took(8000);
    meter.tick_took(5000);
    meter.interrupt_took(2500000);
    meter.copper_took(900);
    meter.copper_took(100);
    meter.blit_ran(300, 400);
    meter.beam_read();
    meter.beam_read();
    // Of the copper's time, its own blits took 200.
    const ChipsetFigures f = meter.take(2000000, 40, 200, tenths);
    CHECK_EQ(f.draw_us, 150000u);
    CHECK_EQ(f.longest_us, 800u);
    CHECK_EQ(f.irq_percent, 13u);
    CHECK_EQ(f.copper_us, 40u);
    CHECK_EQ(f.blit_words, 170u);
    CHECK_EQ(f.blit_us, 30u);
    CHECK_EQ(f.beam_reads, 1u);
}

void a_span_starts_from_nothing() {
    ChipsetMeter meter;
    meter.frame_ready(true);
    meter.row_drawn(10);
    meter.draw_took(100);
    meter.tick_took(100);
    meter.copper_took(100);
    meter.blit_ran(5, 5);
    (void)meter.take(1000000, 30, 20, tenths);
    // The copper's totals go on; only what they grew by counts.
    const ChipsetFigures f = meter.take(1000000, 35, 20, tenths);
    CHECK_EQ(f.frames, 0u);
    CHECK_EQ(f.rows, 0u);
    CHECK_EQ(f.draw_us, 0u);
    CHECK_EQ(f.longest_us, 0u);
    CHECK_EQ(f.copper_us, 0u);
    CHECK_EQ(f.blit_words, 5u);
    CHECK_EQ(f.blit_us, 0u);
    CHECK_EQ(meter.take(0, 35, 20, tenths).frames, 0u);
}

void late_wakes_are_counted_and_the_longest_kept() {
    ChipsetMeter meter;
    meter.wake_late(30);
    meter.wake_late(30);
    meter.wake_late(70);
    const ChipsetFigures f = meter.take(1000000, 0, 0, tenths);
    CHECK_EQ(f.late_wakes, 3u);
    CHECK_EQ(f.latest_wake_us, 70u);
    const ChipsetFigures next = meter.take(1000000, 0, 0, tenths);
    CHECK_EQ(next.late_wakes, 0u);
    CHECK_EQ(next.latest_wake_us, 0u);
}

void presents_are_summed_and_the_longest_kept() {
    ChipsetMeter meter;
    meter.present_took(30);
    meter.present_took(70);
    meter.present_took(40);
    const ChipsetFigures f = meter.take(1000000, 0, 0, tenths);
    CHECK_EQ(f.present_us, 14u);
    CHECK_EQ(f.present_longest_us, 7u);
    const ChipsetFigures next = meter.take(1000000, 0, 0, tenths);
    CHECK_EQ(next.present_us, 0u);
    CHECK_EQ(next.present_longest_us, 0u);
}

void the_meter_turns_cache_totals_into_figures() {
    ChipsetMeter meter;
    meter.cache_totals(10, 8, 400);
    const ChipsetFigures first = meter.take(2000000, 0, 0, tenths);
    CHECK_EQ(first.flushes, 5u);
    CHECK_EQ(first.cache_clears, 4u);
    CHECK_EQ(first.dropped, 200u);
    meter.cache_totals(14, 9, 1000);
    const ChipsetFigures second = meter.take(2000000, 0, 0, tenths);
    CHECK_EQ(second.flushes, 2u);
    CHECK_EQ(second.cache_clears, 1u);
    CHECK_EQ(second.dropped, 300u);
    const ChipsetFigures third = meter.take(2000000, 0, 0, tenths);
    CHECK_EQ(third.flushes, 0u);
    CHECK_EQ(third.cache_clears, 0u);
    CHECK_EQ(third.dropped, 0u);
}

ChipsetFigures large() {
    ChipsetFigures f;
    f.frames = 50;
    f.changed = 25;
    f.full = 49;
    f.replaced = 1;
    f.rows = 6400;
    f.pixels = 7200000;
    f.draw_us = 312456;
    f.present_us = 12345;
    f.present_longest_us = 1234;
    f.copper_us = 12345;
    f.longest_us = 2100;
    f.irq_percent = 34;
    f.halt_percent = 17;
    f.blit_words = 123456;
    f.blit_us = 4567;
    f.beam_reads = 98765;
    f.core = 1;
    f.width = 320;
    f.height = 256;
    f.flushes = 7;
    f.cache_clears = 5;
    f.dropped = 321;
    return f;
}

void the_line_names_every_figure() {
    char line[kChipsetLineBytes];
    format_chipset_line(large(), line, sizeof line);
    CHECK(std::strcmp(line, "chipset: frames 50 new 25 full 49 replaced 1 rows 6400 px 7200000"
                            " draw 312456us pres 12345us presmax 1234us copper 12345us"
                            " tick 2100us irq 34% halt 17% blit 123456w"
                            " 4567us vpos 98765 late 0 0us core 1 320x256 lores"
                            " flush 7 clear 5 drop 321") == 0);
    ChipsetFigures none;
    none.hires = true;
    format_chipset_line(none, line, sizeof line);
    CHECK(std::strstr(line, " core -1 0x0 hires") != nullptr);
}

void the_line_holds_the_largest_figures() {
    ChipsetFigures f = large();
    f.frames = f.changed = f.full = f.replaced = f.rows = 999999;
    f.draw_us = f.present_us = f.present_longest_us = f.copper_us = f.longest_us =
        f.blit_us = f.beam_reads = 9999999;
    f.pixels = f.blit_words = 9999999999;
    f.halt_percent = 100;
    f.flushes = f.cache_clears = f.dropped = 9999999;
    char line[kChipsetLineBytes];
    format_chipset_line(f, line, sizeof line);
    CHECK(std::strstr(line, "320x256 lores flush 9999999 clear 9999999 drop 9999999") != nullptr);
    char cut[8];
    format_chipset_line(f, cut, sizeof cut);
    CHECK(std::strcmp(cut, "chipset") == 0);
}

std::vector<std::string> note(const ChipsetFigures& f, u32 columns) {
    std::vector<std::string> lines;
    const u32 count = chipset_note_lines(f, columns, [&lines](u32 index, const char* text) {
        CHECK_EQ(index, lines.size());
        lines.emplace_back(text);
    });
    CHECK_EQ(count, lines.size());
    return lines;
}

void a_wide_border_names_each_value_on_its_line() {
    const std::vector<std::string> lines = note(large(), kChipsetNoteWide);
    CHECK_EQ(lines.size(), kChipsetNoteItems);
    CHECK(lines[0] == "new  25");
    CHECK(lines[5] == "px   7200000");
    CHECK(lines[7] == "pres 12345");
    CHECK(lines[8] == "presmax 1234");
    CHECK(lines[12] == "halt% 17");
    CHECK(lines[16] == "core 1");
    CHECK(lines[18] == "high 256");
    CHECK(lines[19] == "hres 0");
    CHECK(lines[20] == "flush 7");
    CHECK(lines[21] == "clear 5");
    for (const std::string& line : lines) {
        CHECK(line.size() <= kChipsetNoteWide);
    }
}

void a_narrow_border_puts_short_values_under_their_names() {
    ChipsetFigures f = large();
    f.core = -1;
    const std::vector<std::string> lines = note(f, kChipsetNoteNarrow);
    CHECK_EQ(lines.size(), kChipsetNoteItems * 2);
    CHECK(lines[0] == "new");
    CHECK(lines[1] == "25");
    CHECK(lines[11] == "7M");
    CHECK(lines[13] == "312k");
    CHECK(lines[14] == "pres");
    CHECK(lines[15] == "12k");
    CHECK(lines[16] == "pmax");
    CHECK(lines[17] == "1234");
    CHECK(lines[24] == "hlt%");
    CHECK(lines[25] == "17");
    CHECK(lines[33] == "-");
    CHECK(lines[40] == "fls");
    CHECK(lines[41] == "7");
    CHECK(lines[42] == "clr");
    CHECK(lines[43] == "5");
    for (const std::string& line : lines) {
        CHECK(line.size() <= kChipsetNoteNarrow);
    }
    CHECK(note(f, kChipsetNoteNarrow - 1).empty());
}

void the_two_lines_hold_every_figure() {
    char first[kChipsetDetailColumns + 1];
    char second[kChipsetDetailColumns + 1];
    format_chipset_detail(large(), first, second);
    CHECK(std::strcmp(first, "new 25/50 full 49 rep 1 rws 6400 px 7M irq 34% core 1 320x256"
                            " vpos 98k") == 0);
    CHECK(std::strcmp(second,
                      "us: draw 312k pres 12k presmax 1234 copper 12k tick 2100"
                      " blit 4567/123kw") == 0);
    ChipsetFigures f = large();
    f.frames = f.changed = f.full = f.replaced = 99;
    f.rows = 99999;
    f.irq_percent = 100;
    f.width = 384;
    f.height = 283;
    f.hires = true;
    f.draw_us = f.present_us = f.present_longest_us = f.copper_us = f.blit_us = 999999;
    f.longest_us = 99999;
    f.beam_reads = 999999;
    f.blit_words = 999999;
    format_chipset_detail(f, first, second);
    CHECK(std::strstr(first, "384x283H") != nullptr);
    CHECK(std::strstr(first, "vpos 999k") != nullptr);
    CHECK(std::strstr(second, "presmax 999k") != nullptr);
    CHECK(std::strstr(second, "blit 999k/999kw") != nullptr);
}

void the_summary_is_frames_and_milliseconds() {
    char text[48];
    format_chipset_summary(25, 312456, text, sizeof text);
    CHECK(std::strcmp(text, "chip set 25 fps, drawing 312 ms/s") == 0);
}

u32 parts_saying(const MonitorSnapshot& snapshot, const char* text) {
    static MonitorUi ui;
    static MonitorView view;
    ui.layout(snapshot, view);
    u32 found = 0;
    for (u32 i = 0; i < view.count; ++i) {
        found += std::strstr(view.parts[i].text, text) != nullptr ? 1 : 0;
    }
    return found;
}

void the_monitor_says_it_only_while_a_program_has_the_display() {
    static MonitorSnapshot snapshot;
    CHECK(snapshot.cpus.reserve(8));
    CHECK_EQ(parts_saying(snapshot, "chip set"), 0u);
    snapshot.chipset_shown = true;
    snapshot.chipset = large();
    snapshot.cpu_count = 2;
    CHECK_EQ(parts_saying(snapshot, "chip set 25 fps, drawing 312 ms/s"), 1u);
    CHECK_EQ(parts_saying(snapshot, "new 25/50 full 49"), 1u);
    CHECK_EQ(parts_saying(snapshot, "us: draw 312k pres 12k presmax 1234"), 1u);
    // More processors than a row holds need the room themselves.
    snapshot.cpu_count = 8;
    CHECK_EQ(parts_saying(snapshot, "chip set 25 fps"), 1u);
    CHECK_EQ(parts_saying(snapshot, "us: draw"), 0u);
}

void f11_is_a_key_of_its_own() {
    SystemKey key(kUsageF11);
    u8 report[8] = {0, 0, kUsageF11, MonitorHotkey::kUsageF12};
    CHECK(key.take(report));
    CHECK_EQ(report[2], 0);
    CHECK_EQ(report[3], MonitorHotkey::kUsageF12);
    u8 held[8] = {0, 0, kUsageF11};
    CHECK(!key.take(held));
}

}

int main() {
    frames_count_once_however_many_rows_change();
    times_are_turned_into_microseconds_a_second();
    a_span_starts_from_nothing();
    late_wakes_are_counted_and_the_longest_kept();
    presents_are_summed_and_the_longest_kept();
    the_meter_turns_cache_totals_into_figures();
    the_line_names_every_figure();
    the_line_holds_the_largest_figures();
    a_wide_border_names_each_value_on_its_line();
    a_narrow_border_puts_short_values_under_their_names();
    the_two_lines_hold_every_figure();
    the_summary_is_frames_and_milliseconds();
    the_monitor_says_it_only_while_a_program_has_the_display();
    f11_is_a_key_of_its_own();
    return check::finish("test_chipset_stats");
}
