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

#include "../../types.hpp"
#include "../deep_bitmaps.hpp"
#include "../native.hpp"

// The locks a program takes on a deep bitmap to reach its pixels itself.

namespace hombre {

class Graphics;

// Where a program that locked a bitmap finds its pixels.
struct LockedPixels {
    u32 base = 0;
    u32 width = 0;
    u32 height = 0;
};

// Locks the bitmap for the caller as ObtainSemaphore would: its own lock and,
// for a window's, that of the window's layer. False when it is not deep or
// went while the caller waited.
bool lock_deep_bitmap(Graphics& graphics, u32 bitmap);

// What the caller may write to from now on, once the accelerator is done with
// it. A window's bitmap holds the window only, but a program locks it as the
// screen's, as on a graphics card, and writes at the window's place on the
// screen. The base moves back by that place, so those writes land in the
// window's own pixels, and the size reaches to the window's far edges.
LockedPixels locked_pixels(native::Bus& b, const DeepBitmap& deep);

// Gives the locks back if asked to and shows what the program wrote.
void finish_deep_bitmap(Graphics& graphics, u32 bitmap, bool unlock);

}
