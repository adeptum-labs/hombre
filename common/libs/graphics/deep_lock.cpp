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

#include "deep_lock.hpp"

#include "../exec/exec.hpp"
#include "../raster.hpp"
#include "graphics.hpp"
#include "lock_set.hpp"

namespace hombre {

bool lock_deep_bitmap(Graphics& graphics, u32 bitmap) {
    Exec& exec = graphics.exec();
    for (;;) {
        const DeepBitmap* deep = graphics.deep(bitmap);
        if (deep == nullptr) {
            return false;
        }
        const u32 layer = deep->layer;
        const u32 own = graphics.make_bitmap_lock(bitmap);
        if (own == 0) {
            return false;
        }
        LockSet locks(exec);
        locks.add(own);
        if (layer != 0 && exec.lockable(layer + ndk::ly_Lock)) {
            locks.add(layer + ndk::ly_Lock);
        }
        if (!locks.obtain()) {
            return false;
        }
        deep = graphics.deep(bitmap);
        if (deep != nullptr && deep->layer == layer && graphics.bitmap_lock(bitmap) == own) {
            locks.keep();
            return true;
        }
    }
}

LockedPixels locked_pixels(native::Bus& b, const DeepBitmap& deep) {
    // Work the accelerator still has queued, from a native that did not wait
    // for it, must land first.
    raster::wait_accel();
    LockedPixels out{deep.pixels, deep.width, deep.height};
    if (deep.layer != 0) {
        using i16 = __INT16_TYPE__;
        const i32 min_x = static_cast<i16>(b.r16(deep.layer + ndk::ly_MinX));
        const i32 min_y = static_cast<i16>(b.r16(deep.layer + ndk::ly_MinY));
        if (b.ok() && min_x >= 0 && min_y >= 0) {
            out.base -= static_cast<u32>(min_y) * deep.bytes_per_row +
                        static_cast<u32>(min_x) * bytes_per_pixel(deep.fmt);
            out.width += static_cast<u32>(min_x);
            out.height += static_cast<u32>(min_y);
        }
    }
    return out;
}

void finish_deep_bitmap(Graphics& graphics, u32 bitmap, bool unlock) {
    const DeepBitmap* deep = graphics.deep(bitmap);
    if (deep == nullptr) {
        return;
    }
    const u32 layer = deep->layer;
    const Rect all{0, 0, static_cast<i32>(deep->width) - 1, static_cast<i32>(deep->height) - 1};
    Exec& exec = graphics.exec();
    const u32 own = graphics.bitmap_lock(bitmap);
    // The layer's lock goes only with the bitmap's, which it came with.
    if (unlock && own != 0 && exec.holds_semaphore(own)) {
        exec.release_semaphore(own);
        if (layer != 0) {
            exec.release_semaphore(layer + ndk::ly_Lock);
        }
    }
    if (all.x1 >= 0 && all.y1 >= 0) {
        graphics.report_bitmap(bitmap, all);
    }
}

}
