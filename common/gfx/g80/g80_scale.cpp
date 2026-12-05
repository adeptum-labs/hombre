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

#include "g80_scale.hpp"

namespace hombre::gfx::g80 {

namespace {

constexpr u64 kUnit = 1u << 20;

constexpr u64 ceil_div(u64 value, u64 divisor) {
    return (value + divisor - 1) / divisor;
}

// The number of destination pixels one piece may hold before the rounded
// step can cross a source pixel boundary.
constexpr u32 tile_length(ScaleConvention convention, u32 box) {
    if (convention == ScaleConvention::Center) {
        return static_cast<u32>((kUnit + box - 1) / (2 * static_cast<u64>(box)));
    }
    return static_cast<u32>((kUnit - 1) / box);
}

}

ScalePlan plan_scaled_blit(ScaleConvention convention, u32 source, u32 box, u32 first, u32 count) {
    ScalePlan plan{};
    if (box == 0 || first >= box || count > box - first) {
        return plan;
    }
    if (count == 0) {
        plan.valid = true;
        return plan;
    }

    const u32 length = tile_length(convention, box);
    if (length == 0) {
        return plan;
    }
    const u64 step = convention == ScaleConvention::Center
                         ? 2 * ceil_div(static_cast<u64>(source) << 19, box)
                         : ceil_div(static_cast<u64>(source) << 20, box);

    u32 done = 0;
    while (done < count) {
        if (plan.count == kMaxScaleTiles) {
            return ScalePlan{};
        }
        const u32 at = first + done;
        if (source != 0 && static_cast<u64>(at) > ((~u64{0} >> 20) / source)) {
            return ScalePlan{};
        }
        const u64 start = ceil_div(static_cast<u64>(at) * source << 20, box);
        ScaleTile& tile = plan.tiles[plan.count++];
        tile.first = at;
        tile.count = count - done < length ? count - done : length;
        tile.src = static_cast<i64>(start) -
                   (convention == ScaleConvention::Center ? static_cast<i64>(step / 2) : 0);
        tile.du = step;
        done += tile.count;
    }
    plan.valid = true;
    return plan;
}

}
