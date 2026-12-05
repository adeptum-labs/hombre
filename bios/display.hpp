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
#include "../common/vbe_mode.hpp"

namespace hombre {

// The BootInfo flags the keys held at start give. shift_state is what INT
// 16h AH=02h returns in AL: bit 2 is Ctrl, bit 3 Alt. Alt keeps every GPU
// driver off; Ctrl asks for a careful boot of the G84 display driver.
constexpr u32 boot_key_flags(u32 shift_state) {
    u32 flags = 0;
    if ((shift_state & 0x08) != 0) {
        flags |= kBootFlagForceVesa;
    }
    if ((shift_state & 0x04) != 0) {
        flags |= kBootFlagCareful;
    }
    return flags;
}

struct DisplayChoice {
    bool found = false;
    bool force_vesa = false;
    bool careful = false;
    u16 mode = 0;
    FramebufferInfo fb{};
    // The bytes of the framebuffer the kernel draws in.
    u64 bytes = 0;
    // The block read_edid accepted, for the display driver's own check.
    u32 edid_bytes = 0;
    u8 edid[kEdidBytes] = {};
};

// Asks VBE for its modes and the monitor's EDID and picks the mode to use
// (common/vbe_mode.hpp), logging the choice. Switches nothing.
DisplayChoice choose_display();

// Switches to the chosen mode. False, with the screen still in text mode,
// when the BIOS refuses.
bool set_display(const DisplayChoice& choice);

}
