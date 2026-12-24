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

#include "../libs/accel2d.hpp"

// The CPU as the 2D engine over video memory at the address it is given.
// Every operation finishes before it returns, so fence and wait do nothing.
// Surfaces that reach past the memory it was given are refused.

namespace hombre::gfx {

class CpuAccel {
public:
    constexpr CpuAccel(u8* memory = nullptr, u32 size = 0) : memory_(memory), size_(size) {}

    Accel2D accel() {
        return Accel2D{AccelCaps{false, true, 1, 1}, this, fill, copy, scaled_copy, upload,
                       fence, wait};
    }

private:
    static bool fill(void* ctx, const Surface& surface, u32 x, u32 y, u32 w, u32 h, u32 value) {
        CpuAccel& self = *static_cast<CpuAccel*>(ctx);
        if (!self.inside(surface)) {
            return false;
        }
        const u32 step = bytes_per_pixel(surface.format);
        for (u32 row = 0; row < h; ++row) {
            u8* at = self.pixel_at(surface, x, y + row);
            for (u32 column = 0; column < w; ++column) {
                store_pixel(surface.format, at + column * step, value);
            }
        }
        return true;
    }

    static bool copy(void* ctx, const Surface& src, u32 sx, u32 sy, const Surface& dst, u32 dx,
                     u32 dy, u32 w, u32 h) {
        CpuAccel& self = *static_cast<CpuAccel*>(ctx);
        if (src.format != dst.format || !self.inside(src) || !self.inside(dst)) {
            return false;
        }
        const u32 bytes = w * bytes_per_pixel(src.format);
        // Move the rows the destination would otherwise overwrite first.
        const u64 from = static_cast<u64>(src.offset) + static_cast<u64>(sy) * src.pitch +
                         static_cast<u64>(sx) * bytes_per_pixel(src.format);
        const u64 to = static_cast<u64>(dst.offset) + static_cast<u64>(dy) * dst.pitch +
                       static_cast<u64>(dx) * bytes_per_pixel(dst.format);
        const bool upwards = to > from;
        for (u32 i = 0; i < h; ++i) {
            const u32 row = upwards ? h - 1 - i : i;
            __builtin_memmove(self.pixel_at(dst, dx, dy + row),
                              self.pixel_at(src, sx, sy + row), bytes);
        }
        return true;
    }

    static bool scaled_copy(void* ctx, const Surface& src, const Surface& dst, const Box& box,
                            const Rect& clip, const u32* lut_xrgb) {
        CpuAccel& self = *static_cast<CpuAccel*>(ctx);
        if (!self.inside(src) || !self.inside(dst)) {
            return false;
        }
        if (src.format != dst.format && is_deep(dst.format)) {
            return false;
        }
        if (src.format == SurfaceFormat::Lut8 && dst.format != SurfaceFormat::Lut8 &&
            lut_xrgb == nullptr) {
            return false;
        }
        if (box.w == 0 || box.h == 0 || clip.x1 < clip.x0 || clip.y1 < clip.y0) {
            return true;
        }
        const i64 box_right = static_cast<i64>(box.x) + box.w - 1;
        const i64 box_bottom = static_cast<i64>(box.y) + box.h - 1;
        const i64 left = clip.x0 > box.x ? clip.x0 : box.x;
        const i64 top = clip.y0 > box.y ? clip.y0 : box.y;
        const i64 right = clip.x1 < box_right ? clip.x1 : box_right;
        const i64 bottom = clip.y1 < box_bottom ? clip.y1 : box_bottom;
        for (i64 y = top; y <= bottom; ++y) {
            const u64 row = static_cast<u64>(y - box.y);
            const u32 source_y = static_cast<u32>(row * src.height / box.h);
            for (i64 x = left; x <= right; ++x) {
                const u64 column = static_cast<u64>(x - box.x);
                const u32 source_x = static_cast<u32>(column * src.width / box.w);
                const u32 stored =
                    load_pixel(src.format, self.pixel_at(src, source_x, source_y));
                u32 value = stored;
                if (dst.format != src.format) {
                    value = scanout_pixel(dst.format,
                                          xrgb_of(src.format, stored, lut_xrgb));
                }
                store_pixel(dst.format,
                            self.pixel_at(dst, static_cast<u32>(x), static_cast<u32>(y)), value);
            }
        }
        return true;
    }

    static bool upload(void* ctx, const Surface& dst, u32 x, u32 y, u32 w, u32 h, const u8* src,
                       u32 src_pitch) {
        CpuAccel& self = *static_cast<CpuAccel*>(ctx);
        if (!self.inside(dst)) {
            return false;
        }
        if (w == 0 || h == 0) {
            return true;
        }
        if (src == nullptr) {
            return false;
        }
        const u32 bytes = w * bytes_per_pixel(dst.format);
        for (u32 row = 0; row < h; ++row) {
            __builtin_memcpy(self.pixel_at(dst, x, y + row),
                             src + static_cast<u64>(row) * src_pitch, bytes);
        }
        return true;
    }

    static u64 fence(void*) { return 0; }

    static void wait(void*, u64) {}

    bool inside(const Surface& surface) const {
        if (surface.width == 0 || surface.height == 0) {
            return surface.offset <= size_;
        }
        const u64 end = static_cast<u64>(surface.offset) +
                        static_cast<u64>(surface.height - 1) * surface.pitch +
                        static_cast<u64>(surface.width) * bytes_per_pixel(surface.format);
        return end <= size_;
    }

    u8* pixel_at(const Surface& surface, u32 x, u32 y) {
        return memory_ + static_cast<u64>(surface.offset) + static_cast<u64>(y) * surface.pitch +
               static_cast<u64>(x) * bytes_per_pixel(surface.format);
    }

    u8* memory_;
    u32 size_;
};

}
