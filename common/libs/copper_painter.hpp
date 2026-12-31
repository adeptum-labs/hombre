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

#include "gfx.hpp"
#include "../pixel_format.hpp"

namespace hombre {

// Turns rows of pixels into 0xRRGGBB with the colours a user copper list has
// set by then. Rows go from the top down; a row above the last starts the
// list again.
class CopperPainter {
public:
    constexpr CopperPainter() = default;

    // palette, 256 colours, stays as it is until the last row is painted.
    void start(const CopperTable& table, PixFmt fmt, const u32* palette) {
        table_ = &table;
        fmt_ = fmt;
        original_ = palette;
        copy_palette(palette_, original_);
        next_ = 0;
        line_ = kNoLine;
        inside_ = false;
        kept_ = false;
        left_next_ = 0;
        clear_hash();
    }

    // The colours of row y's left edge.
    void to_row(u32 y) {
        const u32 row = y - y % table_->lace;
        if (row == line_) {
            if (kept_) {
                copy_palette(palette_, left_);
                next_ = left_next_;
                inside_ = false;
                return;
            }
            if (!inside_) {
                return;
            }
            restart();
        } else if (row < line_) {
            restart();
        }
        line_ = row;
        kept_ = false;
        inside_ = false;
        while (next_ < table_->colours.size()) {
            const CopperColour& change = table_->colours[next_];
            if (change.row > row || (change.row == row && change.x > 0)) {
                break;
            }
            apply_change(change);
            ++next_;
        }
        if (table_->lace > 1 && next_ < table_->colours.size() &&
            table_->colours[next_].row == row) {
            copy_palette(left_, palette_);
            left_next_ = next_;
            kept_ = true;
        }
    }

    // Columns first to first + count of the row into out[first...]. src holds
    // its pixels from column src_first on, which show shift columns further
    // right. Before them, and in all of a row whose src is null, lie pixels
    // of pen 0, through exclusive as any other; a row without planes shows
    // colour 0.
    void paint(const u8* src, u32 src_first, u32 shift, u8 planes, u8 exclusive, u32 first,
               u32 count, u32* out) {
        const u32 end = first + count;
        u32 x = first;
        while (x < end) {
            while (next_ < table_->colours.size() &&
                   table_->colours[next_].row == line_ &&
                   table_->colours[next_].x <= x) {
                const CopperColour& change = table_->colours[next_];
                apply_change(change);
                if (change.x > 0) {
                    inside_ = true;
                }
                ++next_;
            }
            u32 stop = end;
            if (next_ < table_->colours.size() &&
                table_->colours[next_].row == line_ &&
                table_->colours[next_].x < stop) {
                stop = table_->colours[next_].x;
            }
            paint_span(src, src_first, shift, planes, exclusive, x, stop - x, out);
            x = stop;
        }
    }

private:
    struct HashEntry {
        u32 key;
        u16 pen;
    };
    static constexpr u32 kNoLine = 0xFFFFFFFFu;
    static constexpr u16 kNoPen = 0xFFFF;
    static constexpr u32 kHashSize = 512;

    static void copy_palette(u32* to, const u32* from) {
        for (u32 i = 0; i < 256; ++i) {
            to[i] = from[i];
        }
    }

    void restart() {
        copy_palette(palette_, original_);
        next_ = 0;
        clear_hash();
    }

    void clear_hash() {
        for (HashEntry& entry : hash_) {
            entry.pen = kNoPen;
        }
        hash_count_ = 0;
    }

    u32 colour_key(u32 xrgb) const {
        const u32 key = encode_rgb(fmt_, static_cast<u8>(xrgb >> 16),
                                   static_cast<u8>(xrgb >> 8), static_cast<u8>(xrgb));
        return fmt_ == PixFmt::Argb32 ? (key & 0xFFFFFFu) : key;
    }

    u32 pixel_key(u32 value) const {
        return fmt_ == PixFmt::Argb32 ? (value & 0xFFFFFFu) : value;
    }

    static u32 hash_slot(u32 key) { return (key * 2654435761u) >> 23; }

    void hash_put(u32 key, u16 pen) {
        u32 slot = hash_slot(key);
        while (hash_[slot].pen != kNoPen && hash_[slot].key != key) {
            slot = (slot + 1) & (kHashSize - 1);
        }
        if (hash_[slot].pen == kNoPen) {
            hash_[slot].key = key;
            hash_[slot].pen = pen;
            ++hash_count_;
        } else {
            hash_[slot].pen = pen;
        }
    }

    bool hash_find(u32 key, u16& pen) const {
        u32 slot = hash_slot(key);
        for (u32 probe = 0; probe < kHashSize; ++probe) {
            const HashEntry& entry = hash_[slot];
            if (entry.pen == kNoPen) {
                return false;
            }
            if (entry.key == key) {
                pen = entry.pen;
                return true;
            }
            slot = (slot + 1) & (kHashSize - 1);
        }
        return false;
    }

    void apply_change(const CopperColour& change) {
        u32& colour = palette_[change.pen];
        colour = change.low ? ((colour & 0xF0F0F0u) | change.rgb) : change.rgb;
        if (fmt_ != PixFmt::Lut8) {
            hash_put(colour_key(original_[change.pen]), change.pen);
        }
    }

    u32 colour_of(u8 pen) const { return palette_[pen] & 0xFFFFFFu; }

    static void fill_colour(u32 first, u32 count, u32 colour, u32* out) {
        for (u32 i = 0; i < count; ++i) {
            out[first + i] = colour;
        }
    }

    void paint_span(const u8* src, u32 src_first, u32 shift, u8 planes, u8 exclusive,
                    u32 first, u32 count, u32* out) {
        if (count == 0) {
            return;
        }
        const u8 empty = planes != 0 && fmt_ == PixFmt::Lut8 ? exclusive : 0;
        if (src == nullptr || planes == 0) {
            fill_colour(first, count, colour_of(empty), out);
            return;
        }
        const u32 source_start = shift + src_first;
        const u32 end = first + count;
        u32 start = first;
        if (start < source_start) {
            const u32 gap_end = end < source_start ? end : source_start;
            fill_colour(start, gap_end - start, colour_of(empty), out);
            start = gap_end;
        }
        if (start >= end) {
            return;
        }
        const u32 step = bytes_per_pixel(fmt_);
        const u8* pixels = src + (start - source_start) * step;
        const u32 len = end - start;
        if (fmt_ == PixFmt::Lut8) {
            for (u32 i = 0; i < len; ++i) {
                const u32 pen = (static_cast<u32>(pixels[i]) & planes) ^ exclusive;
                out[start + i] = palette_[pen] & 0xFFFFFFu;
            }
            return;
        }
        if (hash_count_ == 0) {
            row_to_framebuffer(fmt_, pixels, len, nullptr, true, out + start);
            return;
        }
        u32 last_value = 0;
        u32 last_colour = 0;
        bool have_last = false;
        for (u32 i = 0; i < len; ++i) {
            const u32 value = load_pixel(fmt_, pixels + i * step);
            if (!have_last || value != last_value) {
                u16 pen = 0;
                if (hash_find(pixel_key(value), pen)) {
                    last_colour = palette_[pen] & 0xFFFFFFu;
                } else {
                    u8 r = 0, g = 0, b = 0;
                    decode_rgb(fmt_, value, r, g, b);
                    last_colour = (u32{r} << 16) | (u32{g} << 8) | b;
                }
                last_value = value;
                have_last = true;
            }
            out[start + i] = last_colour;
        }
    }

    const CopperTable* table_ = nullptr;
    PixFmt fmt_ = PixFmt::Lut8;
    const u32* original_ = nullptr;
    u32 palette_[256]{};
    u32 next_ = 0;
    u32 line_ = kNoLine;
    bool inside_ = false;
    u32 left_[256]{};
    u32 left_next_ = 0;
    bool kept_ = false;
    HashEntry hash_[kHashSize]{};
    u32 hash_count_ = 0;
};

}
