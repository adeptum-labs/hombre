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

#include "../con_spec.hpp"
#include "gfx.hpp"

#include <algorithm>

// Where the window of a CON: name opens, and with which gadgets, for the
// console handler and for the shells that NewShell opens.

namespace hombre {

struct ConWindowPlace {
    static constexpr i32 kMinWidth = 80;
    static constexpr i32 kMinHeight = 40;

    i32 left;
    i32 top;
    i32 width;
    i32 height;
};

// The window placed and sized as the name asks and kept on the screen; what
// the name leaves out reaches the screen's edge.
inline ConWindowPlace place_con_window(const ConSpec& spec, i32 screen_w, i32 screen_h) {
    constexpr i32 kMinWidth = ConWindowPlace::kMinWidth;
    constexpr i32 kMinHeight = ConWindowPlace::kMinHeight;
    const i32 left = std::clamp(spec.left, 0, std::max(0, screen_w - kMinWidth));
    const i32 top = std::clamp(spec.top, 0, std::max(0, screen_h - kMinHeight));
    const i32 room_w = screen_w - left;
    const i32 room_h = screen_h - top;
    const i32 width = spec.width == ConSpec::kDefault ? room_w : spec.width;
    const i32 height = spec.height == ConSpec::kDefault ? room_h : spec.height;
    return {left, top, std::clamp(width, std::min(kMinWidth, room_w), room_w),
            std::clamp(height, std::min(kMinHeight, room_h), room_h)};
}

// The WFLG_ flags the options of the name give the window.
inline u32 con_window_flags(const ConSpec& spec) {
    u32 flags = 0;
    if (spec.has(con_option::Backdrop)) {
        flags |= ndk::WFLG_BACKDROP;
    } else {
        flags |= spec.has(con_option::NoDrag) ? 0 : ndk::WFLG_DRAGBAR;
        flags |= spec.has(con_option::NoDepth) ? 0 : ndk::WFLG_DEPTHGADGET;
        flags |= spec.has(con_option::NoSize) ? 0 : ndk::WFLG_SIZEGADGET;
    }
    // WAIT waits for the close gadget, so it has one.
    if ((spec.has(con_option::Close) || spec.has(con_option::Wait)) &&
        !spec.has(con_option::NoClose)) {
        flags |= ndk::WFLG_CLOSEGADGET;
    }
    flags |= spec.has(con_option::NoBorder) ? ndk::WFLG_BORDERLESS : 0;
    flags |= spec.has(con_option::Inactive) ? 0 : ndk::WFLG_ACTIVATE;
    return flags;
}

}