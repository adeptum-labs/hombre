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

#include "../../pixel_format.hpp"
#include "../../types.hpp"
#include "../display_modes.hpp"

// The display modes as a graphics card's library counts them, and the choice
// of one for a size and a depth.

namespace hombre::rtg {

// Whether a mode is one of the display adapter's in a pixel format of its own;
// a mode of any depth stands for several of these.
inline bool is_card_mode(const display_modes::Mode& mode) { return mode.deep && !mode.any_depth; }

// The bytes of a row of a screen as wide as a deep mode, 0 if there can be
// none.
u32 row_bytes(const display_modes::Mode& mode);

// A set of pixel formats, as a bit for each.
constexpr u32 format_bit(PixFmt fmt) { return 1u << static_cast<u32>(fmt); }

enum class ModeFit : u8 {
    // The smallest mode that holds the size, else the largest.
    Area,
    // A mode with the bits, then one that holds the size, then the one nearest
    // to the size, then to the bits.
    Nearest,
};

struct WantedMode {
    u32 width = 0;
    u32 height = 0;
    u32 bits = 0;
    u32 formats = 0;
    ModeFit fit = ModeFit::Nearest;
};

// The card's mode that suits best, null when it has none in the formats. The
// first of those that suit as well.
const display_modes::Mode* choose_mode(const WantedMode& wanted);

// The card's modes in the formats, of sizes and bits a pixel within limits.
struct ModeLimits {
    u32 min_width = 0, min_height = 0, min_bits = 0;
    u32 max_width = 0xFFFFFFFF, max_height = 0xFFFFFFFF, max_bits = 0xFFFFFFFF;
    u32 formats = 0;
};

bool within(const ModeLimits& limits, const display_modes::Mode& mode);

// Calls visit(mode) for each until it gives false; false then.
template <typename Visit>
bool for_each_mode(const ModeLimits& limits, Visit visit) {
    for (u32 i = 0; i < display_modes::count(); ++i) {
        const display_modes::Mode& mode = display_modes::at(i);
        if (within(limits, mode) && !visit(mode)) {
            return false;
        }
    }
    return true;
}

}
