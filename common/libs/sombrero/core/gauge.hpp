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

#include "paint.hpp"

// A gauge: how far a level has come between two ends, with marks along it
// and a text over it.

namespace hombre::sombrero {

struct Gauge {
    i32 least = 0;
    i32 most = 100;
    i32 level = 0;
    bool upright = false;  // it fills from the bottom
    u32 ticks = 0;         // marks between the ends
    bool half_ticks = false;  // a shorter one between each two of them
    i32 tick_size = 5;
    // The pens to use instead of the skin's, -1 for those.
    i32 tick_pen = -1;
    i32 text_pen = -1;
    i32 fill_pen = -1;
    i32 empty_pen = -1;

    // The level of a hundred, 0 where the ends do not lie apart.
    u32 percent() const;
    // The text is not drawn where it does not fit in the height.
    void paint(const Canvas&, const Font&, const Rect&, const Text&, Align) const;

private:
    // How many of so many pixels are filled.
    i32 filled(i32 pixels) const;
};

}
