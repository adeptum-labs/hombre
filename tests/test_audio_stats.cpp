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

#include "../common/audio_stats.hpp"

#include <cstring>
#include <string>
#include <vector>

#include "check.hpp"

using namespace hombre;

namespace {

AudioFigures sample() {
    AudioFigures f;
    f.gap_max_us = 31200;
    f.late_16 = 2;
    f.late_21 = 1;
    f.late_42 = 0;
    f.fill_resets = 1;
    f.watch_stops = 0;
    f.watch_restarts = 0;
    f.lpib_stalls = 0;
    f.fifo_errors = 0;
    f.follow_restarts = 3;
    f.hold_expiries = 5;
    f.resyncs = 1;
    f.changes_dropped = 0;
    return f;
}

void the_first_span_counts_from_zero_and_copies_the_gap() {
    AudioMeter meter;
    HdaCounters hda;
    hda.late_16 = 2;
    hda.late_21 = 1;
    hda.late_42 = 4;
    hda.max_gap_us = 31200;
    hda.fill_resets = 1;
    hda.watch_stops = 2;
    hda.watch_restarts = 3;
    hda.lpib_stalls = 4;
    hda.fifo_errors = 5;
    PaulaCounters paula{};
    paula.follow_restarts = 3;
    paula.hold_expiries = 5;
    paula.resyncs = 1;
    paula.changes_dropped = 6;
    const AudioFigures f = meter.take(hda, paula);
    CHECK_EQ(f.gap_max_us, 31200u);
    CHECK_EQ(f.late_16, 2u);
    CHECK_EQ(f.late_21, 1u);
    CHECK_EQ(f.late_42, 4u);
    CHECK_EQ(f.fill_resets, 1u);
    CHECK_EQ(f.watch_stops, 2u);
    CHECK_EQ(f.watch_restarts, 3u);
    CHECK_EQ(f.lpib_stalls, 4u);
    CHECK_EQ(f.fifo_errors, 5u);
    CHECK_EQ(f.follow_restarts, 3u);
    CHECK_EQ(f.hold_expiries, 5u);
    CHECK_EQ(f.resyncs, 1u);
    CHECK_EQ(f.changes_dropped, 6u);
}

void the_next_span_counts_differences_and_both_sources_are_independent() {
    AudioMeter meter;
    HdaCounters hda;
    hda.late_16 = 2;
    hda.fill_resets = 1;
    PaulaCounters paula{};
    paula.follow_restarts = 3;
    paula.resyncs = 2;
    (void)meter.take(hda, paula);

    hda.late_16 = 5;
    hda.max_gap_us = 21000;
    const AudioFigures hda_only = meter.take(hda, paula);
    CHECK_EQ(hda_only.gap_max_us, 21000u);
    CHECK_EQ(hda_only.late_16, 3u);
    CHECK_EQ(hda_only.fill_resets, 0u);
    CHECK_EQ(hda_only.follow_restarts, 0u);
    CHECK_EQ(hda_only.resyncs, 0u);

    paula.follow_restarts = 10;
    paula.hold_expiries = 4;
    const AudioFigures paula_only = meter.take(hda, paula);
    CHECK_EQ(paula_only.gap_max_us, 21000u);
    CHECK_EQ(paula_only.late_16, 0u);
    CHECK_EQ(paula_only.fill_resets, 0u);
    CHECK_EQ(paula_only.follow_restarts, 7u);
    CHECK_EQ(paula_only.hold_expiries, 4u);
    CHECK_EQ(paula_only.resyncs, 0u);
}

void a_counter_that_wrapped_gives_its_true_growth() {
    AudioMeter meter;
    HdaCounters hda;
    hda.late_16 = 0xFFFFFFF0u;
    hda.fifo_errors = 0xFFFFFFFFu;
    PaulaCounters paula{};
    paula.resyncs = 0xFFFFFF00u;
    paula.changes_dropped = 0xFFFFFFFEu;
    (void)meter.take(hda, paula);
    hda.late_16 = 0x10u;
    hda.fifo_errors = 2;
    paula.resyncs = 0xFFFFFF80u;
    paula.changes_dropped = 1;
    const AudioFigures f = meter.take(hda, paula);
    CHECK_EQ(f.late_16, 0x20u);
    CHECK_EQ(f.fifo_errors, 3u);
    CHECK_EQ(f.resyncs, 0x80u);
    CHECK_EQ(f.changes_dropped, 3u);
    CHECK_EQ(f.late_21, 0u);
}

void paula_counters_add_field_by_field() {
    PaulaCounters a{};
    a.follow_restarts = 1;
    a.hold_expiries = 2;
    a.resyncs = 3;
    a.changes_dropped = 4;
    PaulaCounters b{};
    b.follow_restarts = 10;
    b.hold_expiries = 20;
    b.resyncs = 30;
    b.changes_dropped = 40;
    const PaulaCounters sum = a + b;
    CHECK_EQ(sum.follow_restarts, 11u);
    CHECK_EQ(sum.hold_expiries, 22u);
    CHECK_EQ(sum.resyncs, 33u);
    CHECK_EQ(sum.changes_dropped, 44u);
}

void only_a_count_makes_the_figures_active() {
    AudioFigures none;
    CHECK(!audio_figures_active(none));
    none.gap_max_us = 31200;
    CHECK(!audio_figures_active(none));
    u32 AudioFigures::* counts[] = {
        &AudioFigures::late_16, &AudioFigures::late_21, &AudioFigures::late_42,
        &AudioFigures::fill_resets, &AudioFigures::watch_stops, &AudioFigures::watch_restarts,
        &AudioFigures::lpib_stalls, &AudioFigures::fifo_errors, &AudioFigures::follow_restarts,
        &AudioFigures::hold_expiries, &AudioFigures::resyncs, &AudioFigures::changes_dropped,
    };
    for (auto count : counts) {
        AudioFigures f;
        f.*count = 1;
        CHECK(audio_figures_active(f));
    }
}

void the_line_names_every_figure() {
    char line[kAudioLineBytes];
    format_audio_line(sample(), line, sizeof line);
    CHECK(std::strcmp(line, "audio: gap 31200us late16 2 late21 1 late42 0 reset 1 stop 0"
                            " go 0 stall 0 fifoe 0 restart 3 hold 5 resync 1 drop 0") == 0);
}

void the_line_is_cut_to_its_capacity() {
    char cut[8];
    format_audio_line(sample(), cut, sizeof cut);
    CHECK(std::strcmp(cut, "audio: ") == 0);
}

void the_detail_line_names_every_figure() {
    char line[kAudioDetailColumns + 1];
    format_audio_detail(sample(), line);
    CHECK(std::strcmp(line, "snd gap 31ms >16:2 >21:1 >42:0 rs1 st0 go0 lp0 fe0 fr3 hd5 sy1 dr0") ==
          0);
}

void the_detail_line_holds_its_largest_figures() {
    AudioFigures f = sample();
    f.gap_max_us = static_cast<u32>(999999999999ull);
    f.late_16 = f.late_21 = f.late_42 = f.fill_resets = f.watch_stops = f.watch_restarts =
        f.lpib_stalls = f.fifo_errors = f.follow_restarts = f.hold_expiries = f.resyncs =
            f.changes_dropped = 999999999u;
    char line[kAudioDetailColumns + 1];
    format_audio_detail(f, line);
    CHECK(std::strlen(line) <= kAudioDetailColumns);
}

std::vector<std::string> note(const AudioFigures& f, u32 columns) {
    std::vector<std::string> lines;
    const u32 count = audio_note_lines(f, columns, [&lines](u32 index, const char* text) {
        CHECK_EQ(index, lines.size());
        lines.emplace_back(text);
    });
    CHECK_EQ(count, lines.size());
    return lines;
}

void a_wide_border_names_each_value_on_its_line() {
    const std::vector<std::string> lines = note(sample(), kChipsetNoteWide);
    CHECK_EQ(lines.size(), kAudioNoteItems);
    CHECK(lines[0] == "gap  31ms");
    CHECK(lines[4] == "reset 1");
    CHECK(lines[8] == "fifoe 0");
    CHECK(lines[12] == "drop 0");
}

void a_narrow_border_puts_short_values_under_their_names() {
    const std::vector<std::string> lines = note(sample(), kChipsetNoteNarrow);
    CHECK_EQ(lines.size(), kAudioNoteItems * 2);
    CHECK(lines[0] == "gap");
    CHECK(lines[1] == "31ms");
    CHECK(lines[24] == "drop");
    CHECK(lines[25] == "0");
    CHECK(note(sample(), kChipsetNoteNarrow - 1).empty());
}

}

int main() {
    the_first_span_counts_from_zero_and_copies_the_gap();
    the_next_span_counts_differences_and_both_sources_are_independent();
    a_counter_that_wrapped_gives_its_true_growth();
    paula_counters_add_field_by_field();
    only_a_count_makes_the_figures_active();
    the_line_names_every_figure();
    the_line_is_cut_to_its_capacity();
    the_detail_line_names_every_figure();
    the_detail_line_holds_its_largest_figures();
    a_wide_border_names_each_value_on_its_line();
    a_narrow_border_puts_short_values_under_their_names();
    return check::finish("test_audio_stats");
}
