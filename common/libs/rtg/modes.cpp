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

#include "modes.hpp"

#include "../deep_bitmaps.hpp"

namespace hombre::rtg {

using display_modes::Mode;

namespace {

u32 apart(u32 a, u32 b) { return a > b ? a - b : b - a; }

u32 area(const Mode& mode) { return u32{mode.width} * mode.height; }

bool suits_better(const WantedMode& wanted, const Mode& mode, const Mode& best) {
    const u32 bits = pixel_bits(mode.pixfmt);
    const u32 best_bits = pixel_bits(best.pixfmt);
    const bool deep_enough = bits >= wanted.bits;
    if (wanted.fit == ModeFit::Nearest && deep_enough != (best_bits >= wanted.bits)) {
        return deep_enough;
    }
    const auto holds = [&](const Mode& m) {
        return m.width >= wanted.width && m.height >= wanted.height;
    };
    if (holds(mode) != holds(best)) {
        return holds(mode);
    }
    if (wanted.fit == ModeFit::Area) {
        return holds(mode) ? area(mode) < area(best) : area(mode) > area(best);
    }
    const auto distance = [&](const Mode& m) {
        return u64{apart(m.width, wanted.width)} + apart(m.height, wanted.height);
    };
    if (distance(mode) != distance(best)) {
        return distance(mode) < distance(best);
    }
    return apart(bits, wanted.bits) < apart(best_bits, wanted.bits);
}

}

u32 row_bytes(const Mode& mode) {
    u32 row = 0;
    u32 bytes = 0;
    return mode.deep && deep_size(mode.width, mode.height, mode.pixfmt, row, bytes) ? row : 0;
}

const Mode* choose_mode(const WantedMode& wanted) {
    const Mode* best = nullptr;
    ModeLimits limits;
    limits.formats = wanted.formats;
    for_each_mode(limits, [&](const Mode& mode) {
        if (best == nullptr || suits_better(wanted, mode, *best)) {
            best = &mode;
        }
        return true;
    });
    return best;
}

bool within(const ModeLimits& limits, const Mode& mode) {
    const u32 bits = pixel_bits(mode.pixfmt);
    return is_card_mode(mode) && (limits.formats & format_bit(mode.pixfmt)) != 0 &&
           mode.width >= limits.min_width && mode.width <= limits.max_width &&
           mode.height >= limits.min_height && mode.height <= limits.max_height &&
           bits >= limits.min_bits && bits <= limits.max_bits;
}

}
