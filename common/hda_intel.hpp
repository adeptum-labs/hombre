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

#include "types.hpp"

namespace hombre {

// Intel PCH High Definition Audio controllers that need the backbone clock
// gate cleared (CGCTL.MISCBDCGE, PCI config 0x48 bit 6) around reset.
constexpr bool intel_hda_gates_backbone_clock(u16 vendor, u16 device) {
    if (vendor != 0x8086) {
        return false;
    }
    switch (device) {
    case 0xA170:
    case 0x9D70:
    case 0xA171:
    case 0x9D71:
    case 0xA2F0:
    case 0xA348:
    case 0x9DC8:
    case 0x02C8:
    case 0x06C8:
    case 0xA3F0:
        return true;
    default:
        return false;
    }
}

}
