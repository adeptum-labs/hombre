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

#include "../common/types.hpp"

namespace hombre {

// Where a panel goes on a picture: low in the middle, enlarged by a whole
// number as the system monitor's window is.
struct PanelPlace {
    // The view a panel is sized for, the system monitor's.
    static constexpr u32 kViewWidth = 640;
    static constexpr u32 kViewHeight = 400;

    bool fits = false;
    u32 left = 0;
    u32 top = 0;
    u32 width = 0;
    u32 height = 0;
    u32 scale = 1;
};

inline PanelPlace panel_place(u32 picture_width, u32 picture_height, u32 width, u32 height) {
    const u32 across = picture_width / PanelPlace::kViewWidth;
    const u32 down = picture_height / PanelPlace::kViewHeight;
    const u32 least = across < down ? across : down;
    const u32 scale = least > 0 ? least : 1;
    const u64 wide = u64{width} * scale;
    const u64 high = u64{height} * scale;
    if (width == 0 || height == 0 || wide > picture_width || high > picture_height / 2) {
        return PanelPlace{};
    }
    PanelPlace place{};
    place.fits = true;
    place.width = static_cast<u32>(wide);
    place.height = static_cast<u32>(high);
    place.left = (picture_width - place.width) / 2;
    place.top = picture_height - picture_height / 8 - place.height;
    place.scale = scale;
    return place;
}

}
