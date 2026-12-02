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

#include "../common/boot_info.hpp"
#include "../common/types.hpp"

namespace hombre {

struct DisplayChoice {
    bool found = false;
    u16 mode = 0;
    FramebufferInfo fb{};
    // The bytes of the framebuffer the kernel draws in.
    u64 bytes = 0;
};

// Asks VBE for its modes and the monitor's EDID and picks the mode to use
// (common/vbe_mode.hpp), logging the choice. Switches nothing.
DisplayChoice choose_display();

// Switches to the chosen mode. False, with the screen still in text mode,
// when the BIOS refuses.
bool set_display(const DisplayChoice& choice);

}
