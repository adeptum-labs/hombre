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

#include "../common/boot_info.hpp"
#include "../common/font.hpp"
#include "../common/types.hpp"

namespace hombre {

// Draws into a linear 32-bit framebuffer. Every access is bounds-checked
// against the width, height and pitch given at construction, so drawing
// outside the screen is clipped and never touches memory outside the buffer.
class Framebuffer {
public:
    // An empty framebuffer that ignores all drawing.
    constexpr Framebuffer() : base_(nullptr), width_(0), height_(0), pitch_(0), rgbx_(false) {}

    // format is kFramebufferRgbx8 or, for any other value, kFramebufferBgrx8.
    // A null base, an empty screen or a pitch shorter than a row of pixels
    // gives a framebuffer that ignores all drawing.
    Framebuffer(u8* base, u32 width, u32 height, u32 pitch_bytes, u32 format)
        : base_(base),
          width_(width),
          height_(height),
          pitch_(pitch_bytes),
          rgbx_(format == kFramebufferRgbx8) {
        if (base == nullptr || static_cast<u64>(width) * 4 > pitch_bytes) {
            width_ = 0;
            height_ = 0;
        }
    }

    u8* base() const { return base_; }
    u32 width() const { return width_; }
    u32 height() const { return height_; }
    u32 pitch() const { return pitch_; }
    bool rgbx() const { return rgbx_; }

    // Keeps a rectangle, right and bottom excluded, out of all drawing until
    // it is cleared; an empty one keeps nothing out. An interrupt may change
    // it while the code it interrupted draws a row.
    void set_hole(u32 left, u32 top, u32 right, u32 bottom) {
        hole_left_ = left;
        hole_top_ = top;
        hole_right_ = right;
        hole_bottom_ = bottom;
    }
    void clear_hole() { set_hole(0, 0, 0, 0); }

    // rgb is 0xRRGGBB.
    void fill(u32 rgb) { fill_rect(0, 0, width_, height_, rgb); }

    // Draws text with its top left corner at (x, y), 8 * scale pixels per
    // character. Characters the font has no glyph for are drawn as '?'.
    void draw_text(u32 x, u32 y, const char* text, u32 rgb, u32 scale) {
        if (text == nullptr || scale == 0 || x >= width_ || y >= height_) {
            return;
        }
        const u64 step = static_cast<u64>(scale) * 8;
        u64 left = x;
        for (; *text != '\0' && left < width_; ++text, left += step) {
            const u8* rows = glyph(*text);
            for (u32 row = 0; row < 8; ++row) {
                const u64 top = y + static_cast<u64>(row) * scale;
                if (top >= height_) {
                    break;
                }
                for (u32 column = 0; column < 8; ++column) {
                    if ((rows[row] >> column) & 1) {
                        fill_rect(left + static_cast<u64>(column) * scale, top, scale, scale, rgb);
                    }
                }
            }
        }
    }

    // Fills the part of the rectangle that lies on screen. The coordinates
    // are 64-bit so that adding a size to a position cannot wrap.
    void fill_rect(u64 left, u64 top, u64 width, u64 height, u32 rgb) {
        if (left >= width_ || top >= height_) {
            return;
        }
        const u64 right = width > width_ - left ? width_ : left + width;
        const u64 bottom = height > height_ - top ? height_ : top + height;
        const u32 value = pixel_value(rgb);
        for (u64 y = top; y < bottom; ++y) {
            u8* row = base_ + y * pitch_;
            beside_hole(left, right, y, [row, value](u64 from, u64 to) {
                for (u64 x = from; x < to; ++x) {
                    // One 32-bit store; memcpy keeps it valid for any alignment.
                    __builtin_memcpy(row + x * 4, &value, sizeof(value));
                }
            });
        }
    }

    // Draws count 0xRRGGBB pixels starting at (left, top), each as a
    // scale x scale block, clipped to the screen. The row is built in
    // memory and stored once for each row it covers.
    void put_row(u64 left, u64 top, const u32* rgb, u32 count, u32 scale) {
        if (rgb == nullptr || count == 0 || scale == 0 || left >= width_ || top >= height_) {
            return;
        }
        const u64 bottom = scale > height_ - top ? height_ : top + scale;
        const u64 wanted = static_cast<u64>(count) * scale;
        const u64 span = wanted > width_ - left ? width_ - left : wanted;
        put_blocks(left, top, bottom, span, [&](u64 i) { return pixel_value(rgb[i / scale]); });
    }

    // Draws count pixels starting at (left, top), rows high, clipped to the
    // screen. Pixel i takes the colour rgb[columns[i]], so a source pixel is
    // repeated as often as columns names it, which need not be the same for
    // every pixel. The row is built in memory and stored once for each row.
    void put_mapped_row(u64 left, u64 top, u64 rows, const u32* rgb, const u16* columns,
                        u32 count) {
        if (rgb == nullptr || columns == nullptr || count == 0 || rows == 0 || left >= width_ ||
            top >= height_) {
            return;
        }
        const u64 span = count > width_ - left ? width_ - left : count;
        const u64 bottom = rows > height_ - top ? height_ : top + rows;
        put_blocks(left, top, bottom, span,
                   [&](u64 i) { return pixel_value(rgb[columns[i]]); });
    }

    // Stores count pixel values, already in the framebuffer's order (see
    // pixel_value), on row y from column left, as far as they lie on screen.
    // It only writes: video memory is slow to read.
    void store_row(u64 left, u64 y, const u32* values, u64 count) {
        if (left >= width_ || y >= height_) {
            return;
        }
        const u64 span = count > width_ - left ? width_ - left : count;
        u8* row = base_ + y * pitch_;
        beside_hole(left, left + span, y, [row, left, values](u64 from, u64 to) {
            __builtin_memcpy(row + from * 4, values + (from - left), (to - from) * 4);
        });
    }

    // As store_row, eight bytes at a time, in order of address: for rows
    // stored often, which the kernel's memcpy, a byte at a time, is too slow
    // for. A pixel before the first address of eight and one after the last
    // eight are stored alone. rep movsq needs no vector state, which an
    // interrupt does not save.
    void store_row_wide(u64 left, u64 y, const u32* values, u64 count) {
        if (left >= width_ || y >= height_) {
            return;
        }
        const u64 span = count > width_ - left ? width_ - left : count;
        u8* row = base_ + y * pitch_;
        beside_hole(left, left + span, y, [row, left, values](u64 from, u64 to) {
            store_wide(row + from * 4, values + (from - left), to - from);
        });
    }

    // Copies the width() pixels of row y into out, each as the four bytes
    // stored in memory, little endian, with no colour conversion. Video
    // memory is slow to read and write-combining, so loads are eight bytes
    // wide (two pixels, low half first) and unrolled; no SSE, whose state an
    // interrupt does not save.
    void load_row(u64 y, u32* out) const {
        if (out == nullptr || y >= height_) {
            return;
        }
        u64 span = width_;
        const u8* from = base_ + y * pitch_;
        if (span != 0 && (reinterpret_cast<u64>(from) & 7) != 0) {
            *out++ = *reinterpret_cast<const volatile u32*>(from);
            from += 4;
            --span;
        }
        const volatile u64* words = reinterpret_cast<const volatile u64*>(from);
        u64 pairs = span / 2;
        while (pairs >= 8) {
            const u64 w0 = words[0];
            const u64 w1 = words[1];
            const u64 w2 = words[2];
            const u64 w3 = words[3];
            const u64 w4 = words[4];
            const u64 w5 = words[5];
            const u64 w6 = words[6];
            const u64 w7 = words[7];
            store_pair(out, w0);
            store_pair(out, w1);
            store_pair(out, w2);
            store_pair(out, w3);
            store_pair(out, w4);
            store_pair(out, w5);
            store_pair(out, w6);
            store_pair(out, w7);
            words += 8;
            pairs -= 8;
        }
        for (; pairs != 0; --pairs) {
            store_pair(out, *words++);
        }
        if (span % 2 != 0) {
            *out = *reinterpret_cast<const volatile u32*>(words);
        }
    }

    // Sends on at once the writes the processor gathers, where the
    // framebuffer is write-combining, instead of when it gets to them.
    static void flush() { asm volatile("sfence" : : : "memory"); }

    // The pixel value whose little endian bytes are in the framebuffer's order.
    u32 pixel_value(u32 rgb) const {
        if (!rgbx_) {
            return rgb & 0xFFFFFF;  // B, G, R, X in memory
        }
        const u32 red = (rgb >> 16) & 0xFF;
        const u32 green = (rgb >> 8) & 0xFF;
        const u32 blue = rgb & 0xFF;
        return red | (green << 8) | (blue << 16);  // R, G, B, X in memory
    }

private:
    // How many pixels are built in memory at a time.
    static constexpr u64 kChunk = 1024;

    // Calls store(from, to) for the parts of the columns left to right
    // (excluded) of row y that lie outside the hole.
    template <typename Store>
    void beside_hole(u64 left, u64 right, u64 y, Store store) const {
        const u64 hole_left = hole_left_;
        const u64 hole_right = hole_right_;
        if (y < hole_top_ || y >= hole_bottom_ || right <= hole_left || left >= hole_right) {
            store(left, right);
            return;
        }
        if (left < hole_left) {
            store(left, hole_left);
        }
        if (hole_right < right) {
            store(hole_right, right);
        }
    }

    static void store_wide(u8* to, const u32* values, u64 span) {
        if (span != 0 && (reinterpret_cast<u64>(to) & 7) != 0) {
            __builtin_memcpy(to, values, 4);
            to += 4;
            ++values;
            --span;
        }
        u64 pairs = span / 2;
        asm volatile("rep movsq" : "+D"(to), "+S"(values), "+c"(pairs) : : "memory");
        if (span % 2 != 0) {
            __builtin_memcpy(to, values, 4);
        }
    }

    static void store_pair(u32*& out, u64 word) {
        *out++ = static_cast<u32>(word);
        *out++ = static_cast<u32>(word >> 32);
    }

    // Draws span pixels, pixel(i) the value of the i-th, on the rows top to
    // bottom (excluded) from column left. Each chunk is built in memory once
    // and stored on every row.
    template <typename Pixel>
    void put_blocks(u64 left, u64 top, u64 bottom, u64 span, Pixel pixel) {
        u32 chunk[kChunk];
        for (u64 first = 0; first < span; first += kChunk) {
            const u64 count = span - first > kChunk ? kChunk : span - first;
            for (u64 i = 0; i < count; ++i) {
                chunk[i] = pixel(first + i);
            }
            for (u64 y = top; y < bottom; ++y) {
                store_row(left + first, y, chunk, count);
            }
        }
    }

    u8* base_;
    u32 width_, height_, pitch_;
    bool rgbx_;
    u32 hole_left_ = 0;
    u32 hole_top_ = 0;
    u32 hole_right_ = 0;
    u32 hole_bottom_ = 0;
};

}
