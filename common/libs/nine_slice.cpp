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

#include "nine_slice.hpp"

namespace hombre::chrome {

namespace {

// The source coordinate of i in a destination of dst pixels: the trailing
// border wins where the two borders meet, as the painters drew it last.
i32 source_axis(i32 i, i32 dst, i32 first, i32 last, i32 src) {
    if (i >= dst - last) {
        return src - dst + i;
    }
    if (i < first) {
        return i;
    }
    const i32 middle = dst - first - last;
    return first + ((i - first) * (src - first - last)) / middle;
}

i32 role_pen(const Look& look, u8 role, const u8 (&caller_pens)[kCallerPens]) {
    if (role >= kCallerPen) {
        const u8 pen = caller_pens[role - kCallerPen];
        return pen == 0 ? -1 : look(pen);
    }
    return look(chrome_pen_of_role(role));
}

}

void paint_nine_slice(const Surface& surface, const NineSlice& slice, const Rect& box,
                      const Look& look, u8 caller_pen) {
    const u8 caller_pens[kCallerPens] = {caller_pen, 0, 0, 0};
    paint_nine_slice(surface, slice, box, look, caller_pens);
}

void paint_nine_slice(const Surface& surface, const NineSlice& slice, const Rect& box,
                      const Look& look, const u8 (&caller_pens)[kCallerPens]) {
    const i32 w = box.x1 - box.x0 + 1;
    const i32 h = box.y1 - box.y0 + 1;
    if (w <= 0 || h <= 0) {
        return;
    }
    if (w < slice.min_width || h < slice.min_height) {
        if (slice.small != nullptr) {
            paint_nine_slice(surface, *slice.small, box, look, caller_pens);
        } else if (slice.small_pen != 0) {
            paint_outline_box(surface, box, look(slice.small_pen));
        }
        return;
    }
    for (i32 y = 0; y < h; ++y) {
        const i32 source_y = source_axis(y, h, slice.top, slice.bottom, slice.height);
        const u8* source = slice.pixels + static_cast<usize>(source_y) * slice.width;
        i32 run_x = 0;
        i32 run_pen = -1;
        for (i32 x = 0; x < w; ++x) {
            const u8 role = source[source_axis(x, w, slice.left, slice.right, slice.width)];
            const i32 pen = role == 0 ? -1 : role_pen(look, role, caller_pens);
            if (pen == run_pen) {
                continue;
            }
            if (run_pen >= 0) {
                surface.fill(surface.ctx,
                             Rect{box.x0 + run_x, box.y0 + y, box.x0 + x - 1, box.y0 + y},
                             static_cast<u8>(run_pen));
            }
            run_pen = pen;
            run_x = x;
        }
        if (run_pen >= 0) {
            surface.fill(surface.ctx, Rect{box.x0 + run_x, box.y0 + y, box.x1, box.y0 + y},
                         static_cast<u8>(run_pen));
        }
    }
}

}
