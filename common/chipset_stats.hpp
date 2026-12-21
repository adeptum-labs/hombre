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

// What the chip set's display costs and how fast a program that draws on it
// runs: counts collected over about a second, turned into figures a second,
// and the text they are shown as. Counting is adds alone; the divides are
// left to the end of a span.

namespace hombre {

// A second of the chip set's display. Frames: emulated by the copper, with a
// row that changed, drawn to their last row, and replaced by the next one
// before that. Rows and host pixels stored. Microseconds spent drawing, in
// the copper and the bitplane fetches (its blits apart) and in blits, the
// longest single tick of the display, in presenting the picture and the
// longest single present, and the share of the boot processor in its timer
// interrupt. The words blitted and the reads of VPOSR and VHPOSR. The core
// the program's task last ran on, -1 for none seen; the share of the last
// second that core spent halted in its wait loop, up to the interrupt that
// ended each halt and including the work of that interrupt (the display's
// tick, on the boot processor); and the window shown in low resolution pixels
// by lines. The translations dropped in the second: the translator's flushes,
// the cache clears the program asked for and the blocks dropped.
struct ChipsetFigures {
    u32 frames = 0;
    u32 changed = 0;
    u32 full = 0;
    u32 replaced = 0;
    u32 rows = 0;
    u64 pixels = 0;
    u32 draw_us = 0;
    u32 present_us = 0;
    u32 present_longest_us = 0;
    u32 copper_us = 0;
    u32 longest_us = 0;
    u32 irq_percent = 0;
    u32 halt_percent = 0;
    u64 blit_words = 0;
    u32 blit_us = 0;
    u32 beam_reads = 0;
    u32 late_wakes = 0;
    u32 latest_wake_us = 0;
    i32 core = -1;
    u32 width = 0;
    u32 height = 0;
    bool hires = false;
    u32 flushes = 0;
    u32 cache_clears = 0;
    u32 dropped = 0;
};

// The counts of one span. Times are in whatever unit take's to_us turns into
// microseconds.
class ChipsetMeter {
public:
    // For the processor that draws.

    // A frame of the copper became the one to draw; undrawn says the one
    // before it was not drawn to its last row.
    void frame_ready(bool undrawn) {
        ++frames_;
        replaced_ += undrawn ? 1 : 0;
        frame_changed_ = false;
    }

    // A row of the frame differed and was stored as pixels host pixels.
    void row_drawn(u64 pixels) {
        ++rows_;
        pixels_ += pixels;
        if (!frame_changed_) {
            frame_changed_ = true;
            ++changed_;
        }
    }

    // Host pixels copied from the back buffer to the framebuffer by a present.
    void pixels_presented(u64 pixels) { pixels_ += pixels; }

    void frame_drawn() { ++full_; }
    void draw_took(u64 time) { draw_ += time; }
    void present_took(u64 time) {
        present_ += time;
        if (time > present_longest_) {
            present_longest_ = time;
        }
    }
    void interrupt_took(u64 time) { interrupt_ += time; }
    void tick_took(u64 time) {
        if (time > longest_) {
            longest_ = time;
        }
    }

    // The translator's totals so far, which only grow; take turns their
    // growth into figures a second.
    void cache_totals(u64 flushes, u64 clears, u64 dropped) {
        flushes_total_ = flushes;
        cache_clears_total_ = clears;
        dropped_total_ = dropped;
    }

    // For any processor. A program may poll the beam millions of times a
    // second, so the first two are plain stores of totals that only grow:
    // no locked instruction, at the price of a count lost when two
    // processors add at once.

    // The copper and the fetches ran for time, its own blits included.
    void copper_took(u64 time) { grow(copper_total_, time); }
    void beam_read() { grow(beam_total_, 1); }
    // A wait-loop halt ended time after the line it waited for.
    void wake_late(u64 us) {
        grow(late_total_, 1);
        if (us > late_most_) {
            __atomic_store_n(&late_most_, us, __ATOMIC_RELAXED);
        }
    }
    // A processor's blit of words words ran for time.
    void blit_ran(u64 words, u64 time) {
        add(blit_words_, words);
        add(blit_time_, time);
    }

    // Ends the span of span_us microseconds and starts the next.
    // copper_words and copper_blit_time are the totals so far of the blits
    // the copper started, which are part of the time copper_took was given.
    // The core, its halted share of the span and the window are left for the
    // caller to fill in.
    template <typename ToUs>
    ChipsetFigures take(u64 span_us, u64 copper_words, u64 copper_blit_time, ToUs to_us) {
        const u64 copper = since(copper_total_, copper_seen_);
        const u64 words = drain(blit_words_) + (copper_words - copper_words_seen_);
        const u64 own_blits = copper_blit_time - copper_blit_seen_;
        const u64 blit_time = drain(blit_time_) + own_blits;
        const u64 reads = since(beam_total_, beam_seen_);
        copper_words_seen_ = copper_words;
        copper_blit_seen_ = copper_blit_time;

        ChipsetFigures out;
        const auto each_second = [span_us](u64 count) {
            return span_us == 0 ? u64{0} : (count * 1000000 + span_us / 2) / span_us;
        };
        const auto each_second32 = [&each_second](u64 count) {
            return static_cast<u32>(each_second(count));
        };
        out.frames = each_second32(frames_);
        out.changed = each_second32(changed_);
        out.full = each_second32(full_);
        out.replaced = each_second32(replaced_);
        out.rows = each_second32(rows_);
        out.pixels = each_second(pixels_);
        out.draw_us = each_second32(to_us(draw_));
        out.present_us = each_second32(to_us(present_));
        out.present_longest_us = static_cast<u32>(to_us(present_longest_));
        out.copper_us = each_second32(to_us(copper > own_blits ? copper - own_blits : 0));
        out.longest_us = static_cast<u32>(to_us(longest_));
        out.irq_percent =
            span_us == 0 ? 0 : static_cast<u32>((to_us(interrupt_) * 100 + span_us / 2) / span_us);
        out.blit_words = each_second(words);
        out.blit_us = each_second32(to_us(blit_time));
        out.beam_reads = each_second32(reads);
        out.late_wakes = each_second32(since(late_total_, late_seen_));
        out.latest_wake_us =
            static_cast<u32>(__atomic_exchange_n(&late_most_, 0, __ATOMIC_RELAXED));
        out.flushes = each_second32(since(flushes_total_, flushes_seen_));
        out.cache_clears = each_second32(since(cache_clears_total_, cache_clears_seen_));
        out.dropped = each_second32(since(dropped_total_, dropped_seen_));

        frames_ = changed_ = full_ = replaced_ = rows_ = 0;
        pixels_ = draw_ = interrupt_ = longest_ = 0;
        present_ = present_longest_ = 0;
        return out;
    }

private:
    static void add(u64& counter, u64 value) {
        __atomic_fetch_add(&counter, value, __ATOMIC_RELAXED);
    }
    static u64 drain(u64& counter) { return __atomic_exchange_n(&counter, 0, __ATOMIC_RELAXED); }
    static void grow(u64& total, u64 value) {
        __atomic_store_n(&total, __atomic_load_n(&total, __ATOMIC_RELAXED) + value,
                         __ATOMIC_RELAXED);
    }
    // What total grew by since it was seen last.
    static u64 since(const u64& total, u64& seen) {
        const u64 now = __atomic_load_n(&total, __ATOMIC_RELAXED);
        const u64 grown = now - seen;
        seen = now;
        return grown;
    }

    u64 frames_ = 0;
    u64 changed_ = 0;
    u64 full_ = 0;
    u64 replaced_ = 0;
    u64 rows_ = 0;
    u64 pixels_ = 0;
    u64 draw_ = 0;
    u64 present_ = 0;
    u64 present_longest_ = 0;
    u64 interrupt_ = 0;
    u64 longest_ = 0;
    bool frame_changed_ = false;
    u64 copper_total_ = 0;
    u64 copper_seen_ = 0;
    u64 beam_total_ = 0;
    u64 beam_seen_ = 0;
    u64 blit_words_ = 0;
    u64 blit_time_ = 0;
    u64 copper_words_seen_ = 0;
    u64 copper_blit_seen_ = 0;
    u64 late_total_ = 0;
    u64 late_seen_ = 0;
    u64 late_most_ = 0;
    u64 flushes_total_ = 0;
    u64 flushes_seen_ = 0;
    u64 cache_clears_total_ = 0;
    u64 cache_clears_seen_ = 0;
    u64 dropped_total_ = 0;
    u64 dropped_seen_ = 0;
};

namespace detail {

// Builds a text in a buffer of capacity bytes, cutting what does not fit.
struct TextBuilder {
    char* out;
    u32 capacity;
    u32 length = 0;

    TextBuilder(char* buffer, u32 bytes) : out(buffer), capacity(bytes) {
        if (capacity != 0) {
            out[0] = '\0';
        }
    }

    void add(const char* text) {
        for (; *text != '\0' && length + 1 < capacity; ++text) {
            out[length++] = *text;
            out[length] = '\0';
        }
    }

    void add_number(u64 value) {
        char digits[21];
        if (format_u64(digits, sizeof digits, value, 10) != 0) {
            add(digits);
        }
    }

    void add_signed(i64 value) {
        if (value < 0) {
            add("-");
            value = -value;
        }
        add_number(static_cast<u64>(value));
    }

    // At most four characters up to 999 million.
    void add_short(u64 value) {
        if (value < 10000) {
            add_number(value);
        } else if (value < 1000000) {
            add_number(value / 1000);
            add("k");
        } else {
            add_number(value / 1000000);
            add("M");
        }
    }

    void field(const char* name, u64 value, const char* unit = "") {
        add(name);
        add_number(value);
        add(unit);
    }
};

}

// The serial log's line of a second, which kChipsetLineBytes holds whole.
inline constexpr u32 kChipsetLineBytes = 320;

inline void format_chipset_line(const ChipsetFigures& f, char* out, u32 capacity) {
    detail::TextBuilder line(out, capacity);
    line.field("chipset: frames ", f.frames);
    line.field(" new ", f.changed);
    line.field(" full ", f.full);
    line.field(" replaced ", f.replaced);
    line.field(" rows ", f.rows);
    line.field(" px ", f.pixels);
    line.field(" draw ", f.draw_us, "us");
    line.field(" pres ", f.present_us, "us");
    line.field(" presmax ", f.present_longest_us, "us");
    line.field(" copper ", f.copper_us, "us");
    line.field(" tick ", f.longest_us, "us");
    line.field(" irq ", f.irq_percent, "%");
    line.field(" halt ", f.halt_percent, "%");
    line.field(" blit ", f.blit_words, "w");
    line.field(" ", f.blit_us, "us");
    line.field(" vpos ", f.beam_reads);
    line.field(" late ", f.late_wakes);
    line.field(" ", f.latest_wake_us, "us");
    line.add(" core ");
    line.add_signed(f.core);
    line.field(" ", f.width);
    line.field("x", f.height);
    line.add(f.hires ? " hires" : " lores");
    line.field(" flush ", f.flushes);
    line.field(" clear ", f.cache_clears);
    line.field(" drop ", f.dropped);
}

// The figures on the screen are a column of lines beside the picture, in
// characters: a name and its value on one line where kChipsetNoteWide fit,
// else the value, shortened, under its name. Fewer than kChipsetNoteNarrow
// hold nothing.
inline constexpr u32 kChipsetNoteWide = 13;
inline constexpr u32 kChipsetNoteNarrow = 4;
inline constexpr u32 kChipsetNoteItems = 22;

// Calls line(index, text) for each line of the column, columns characters
// wide, and returns how many there are.
template <typename Line>
u32 chipset_note_lines(const ChipsetFigures& f, u32 columns, Line line) {
    if (columns < kChipsetNoteNarrow) {
        return 0;
    }
    struct Item {
        const char* name;
        u64 value;
        bool none = false;
        const char* narrow = nullptr;
    };
    const Item items[kChipsetNoteItems] = {
        {"new", f.changed},
        {"emu", f.frames},
        {"full", f.full},
        {"repl", f.replaced},
        {"rows", f.rows},
        {"px", f.pixels},
        {"draw", f.draw_us},
        {"pres", f.present_us},
        {"presmax", f.present_longest_us, false, "pmax"},
        {"cop", f.copper_us},
        {"tick", f.longest_us},
        {"irq%", f.irq_percent},
        {"halt%", f.halt_percent, false, "hlt%"},
        {"blt", f.blit_words},
        {"bltt", f.blit_us},
        {"vpos", f.beam_reads},
        {"core", static_cast<u64>(f.core), f.core < 0},
        {"wide", f.width},
        {"high", f.height},
        {"hres", f.hires ? 1u : 0u},
        {"flush", f.flushes, false, "fls"},
        {"clear", f.cache_clears, false, "clr"},
    };
    const bool wide = columns >= kChipsetNoteWide;
    u32 count = 0;
    for (const Item& item : items) {
        char text[24];
        detail::TextBuilder built(text, sizeof text);
        built.add(!wide && item.narrow != nullptr ? item.narrow : item.name);
        if (wide) {
            do {
                built.add(" ");
            } while (built.length < 5);
        } else {
            line(count++, text);
            built = detail::TextBuilder(text, sizeof text);
        }
        if (item.none) {
            built.add("-");
        } else if (wide) {
            built.add_number(item.value);
        } else {
            built.add_short(item.value);
        }
        line(count++, text);
    }
    return count;
}

// All the figures as two lines of at most kChipsetDetailColumns characters,
// for where there is width for them: under the picture, and in the system
// monitor.
inline constexpr u32 kChipsetDetailColumns = 73;

inline void format_chipset_detail(const ChipsetFigures& f, char (&first)[kChipsetDetailColumns + 1],
                                  char (&second)[kChipsetDetailColumns + 1]) {
    detail::TextBuilder one(first, sizeof first);
    one.field("new ", f.changed);
    one.add("/");
    one.add_number(f.frames);
    one.field(" full ", f.full);
    one.field(" rep ", f.replaced);
    one.add(" rws ");
    one.add_short(f.rows);
    one.add(" px ");
    one.add_short(f.pixels);
    one.field(" irq ", f.irq_percent, "%");
    one.add(" core ");
    one.add_signed(f.core);
    one.field(" ", f.width);
    one.field("x", f.height, f.hires ? "H" : "");
    one.add(" vpos ");
    one.add_short(f.beam_reads);
    detail::TextBuilder two(second, sizeof second);
    two.add("us: draw ");
    two.add_short(f.draw_us);
    two.add(" pres ");
    two.add_short(f.present_us);
    two.add(" presmax ");
    two.add_short(f.present_longest_us);
    two.add(" copper ");
    two.add_short(f.copper_us);
    two.add(" tick ");
    two.add_short(f.longest_us);
    two.add(" blit ");
    two.add_short(f.blit_us);
    two.add("/");
    two.add_short(f.blit_words);
    two.add("w");
}

// The system monitor's few words of it.
inline void format_chipset_summary(u32 changed, u32 draw_us, char* out, u32 capacity) {
    detail::TextBuilder text(out, capacity);
    text.field("chip set ", changed, " fps");
    text.field(", drawing ", (draw_us + 500) / 1000, " ms/s");
}

}
