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

#include "chipset_stats.hpp"
#include "types.hpp"

// What the sound card driver and Paula count, the figures of one span made
// from those totals, and the text they are shown as. The counters only grow
// (max_gap_us apart); the subtractions that turn them into a span happen
// when the figures are taken.

namespace hombre {

// The sound card driver's totals. The late counts are pumps whose gap to the
// one before went over 16000, 21333 and 42667 us; fill_resets restarts of
// the fill past the play position; the watch stops and restarts; LPIB stalls
// and FIFO errors. max_gap_us is the longest gap since the figures were last
// taken, not a total.
struct HdaCounters {
    u32 late_16 = 0;
    u32 late_21 = 0;
    u32 late_42 = 0;
    u32 max_gap_us = 0;
    u32 fill_resets = 0;
    u32 watch_stops = 0;
    u32 watch_restarts = 0;
    u32 lpib_stalls = 0;
    u32 fifo_errors = 0;
};

// Paula's totals: follow restarts, hold expiries, resyncs and changes
// dropped.
struct PaulaCounters {
    u32 follow_restarts = 0;
    u32 hold_expiries = 0;
    u32 resyncs = 0;
    u32 changes_dropped = 0;

    constexpr PaulaCounters operator+(const PaulaCounters& other) const {
        return {follow_restarts + other.follow_restarts,
                hold_expiries + other.hold_expiries,
                resyncs + other.resyncs,
                changes_dropped + other.changes_dropped};
    }
};

// The figures of one span: what each counter grew by, and the longest gap.
struct AudioFigures {
    u32 gap_max_us = 0;
    u32 late_16 = 0;
    u32 late_21 = 0;
    u32 late_42 = 0;
    u32 fill_resets = 0;
    u32 watch_stops = 0;
    u32 watch_restarts = 0;
    u32 lpib_stalls = 0;
    u32 fifo_errors = 0;
    u32 follow_restarts = 0;
    u32 hold_expiries = 0;
    u32 resyncs = 0;
    u32 changes_dropped = 0;
};

// Turns the totals seen at each call into the figures of the span since the
// call before.
class AudioMeter {
public:
    AudioFigures take(const HdaCounters& hda, const PaulaCounters& paula) {
        AudioFigures out;
        out.gap_max_us = hda.max_gap_us;
        out.late_16 = since(hda.late_16, seen_hda_.late_16);
        out.late_21 = since(hda.late_21, seen_hda_.late_21);
        out.late_42 = since(hda.late_42, seen_hda_.late_42);
        out.fill_resets = since(hda.fill_resets, seen_hda_.fill_resets);
        out.watch_stops = since(hda.watch_stops, seen_hda_.watch_stops);
        out.watch_restarts = since(hda.watch_restarts, seen_hda_.watch_restarts);
        out.lpib_stalls = since(hda.lpib_stalls, seen_hda_.lpib_stalls);
        out.fifo_errors = since(hda.fifo_errors, seen_hda_.fifo_errors);
        out.follow_restarts = since(paula.follow_restarts, seen_paula_.follow_restarts);
        out.hold_expiries = since(paula.hold_expiries, seen_paula_.hold_expiries);
        out.resyncs = since(paula.resyncs, seen_paula_.resyncs);
        out.changes_dropped = since(paula.changes_dropped, seen_paula_.changes_dropped);
        return out;
    }

private:
    // Unsigned subtraction turns a counter that wrapped into its true growth.
    static u32 since(u32 now, u32& seen) {
        const u32 grown = now - seen;
        seen = now;
        return grown;
    }

    HdaCounters seen_hda_;
    PaulaCounters seen_paula_;
};

// True when the span saw any count; the longest gap alone is not one.
constexpr bool audio_figures_active(const AudioFigures& f) {
    return f.late_16 != 0 || f.late_21 != 0 || f.late_42 != 0 || f.fill_resets != 0 ||
           f.watch_stops != 0 || f.watch_restarts != 0 || f.lpib_stalls != 0 ||
           f.fifo_errors != 0 || f.follow_restarts != 0 || f.hold_expiries != 0 ||
           f.resyncs != 0 || f.changes_dropped != 0;
}

// The serial log's line of a span, which kAudioLineBytes holds whole.
inline constexpr u32 kAudioLineBytes = 192;

inline void format_audio_line(const AudioFigures& f, char* out, u32 capacity) {
    detail::TextBuilder line(out, capacity);
    line.field("audio: gap ", f.gap_max_us, "us");
    line.field(" late16 ", f.late_16);
    line.field(" late21 ", f.late_21);
    line.field(" late42 ", f.late_42);
    line.field(" reset ", f.fill_resets);
    line.field(" stop ", f.watch_stops);
    line.field(" go ", f.watch_restarts);
    line.field(" stall ", f.lpib_stalls);
    line.field(" fifoe ", f.fifo_errors);
    line.field(" restart ", f.follow_restarts);
    line.field(" hold ", f.hold_expiries);
    line.field(" resync ", f.resyncs);
    line.field(" drop ", f.changes_dropped);
}

// All the figures as one short line of at most kAudioDetailColumns
// characters, for under the picture.
inline constexpr u32 kAudioDetailColumns = 73;

inline void format_audio_detail(const AudioFigures& f, char (&line)[kAudioDetailColumns + 1]) {
    detail::TextBuilder text(line, sizeof line);
    text.add("snd gap ");
    text.add_short(f.gap_max_us / 1000);
    text.add("ms");
    const auto show = [&text](const char* name, u32 value) {
        text.add(name);
        text.add_short(value);
    };
    show(" >16:", f.late_16);
    show(" >21:", f.late_21);
    show(" >42:", f.late_42);
    show(" rs", f.fill_resets);
    show(" st", f.watch_stops);
    show(" go", f.watch_restarts);
    show(" lp", f.lpib_stalls);
    show(" fe", f.fifo_errors);
    show(" fr", f.follow_restarts);
    show(" hd", f.hold_expiries);
    show(" sy", f.resyncs);
    show(" dr", f.changes_dropped);
}

// The figures on the screen are a column of lines beside the picture, in
// characters: a name and its value on one line where kChipsetNoteWide fit,
// else the value, shortened, under its name. Fewer than kChipsetNoteNarrow
// hold nothing.
inline constexpr u32 kAudioNoteItems = 13;

template <typename Line>
u32 audio_note_lines(const AudioFigures& f, u32 columns, Line line) {
    if (columns < kChipsetNoteNarrow) {
        return 0;
    }
    struct Item {
        const char* name;
        u64 value;
        const char* unit = "";
    };
    const Item items[kAudioNoteItems] = {
        {"gap", f.gap_max_us / 1000, "ms"},
        {">16", f.late_16},
        {">21", f.late_21},
        {">42", f.late_42},
        {"reset", f.fill_resets},
        {"stop", f.watch_stops},
        {"go", f.watch_restarts},
        {"stall", f.lpib_stalls},
        {"fifoe", f.fifo_errors},
        {"fwd", f.follow_restarts},
        {"hold", f.hold_expiries},
        {"sync", f.resyncs},
        {"drop", f.changes_dropped},
    };
    const bool wide = columns >= kChipsetNoteWide;
    u32 count = 0;
    for (const Item& item : items) {
        char text[32];
        detail::TextBuilder built(text, sizeof text);
        built.add(item.name);
        if (wide) {
            do {
                built.add(" ");
            } while (built.length < 5);
        } else {
            line(count++, text);
            built = detail::TextBuilder(text, sizeof text);
        }
        if (wide) {
            built.add_number(item.value);
        } else {
            built.add_short(item.value);
        }
        built.add(item.unit);
        line(count++, text);
    }
    return count;
}

}
