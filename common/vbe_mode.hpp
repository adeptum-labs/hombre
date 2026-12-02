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

#include "boot_info.hpp"
#include "types.hpp"

namespace hombre {

// Picking the display mode a BIOS loader hands the kernel, from what VBE
// 2.0 and later report (INT 10h 4F00, 4F01) and the monitor's EDID (4F15).
// The kernel takes a linear framebuffer of 32-bit pixels, so only such
// modes count. The mode whose size the EDID names as the monitor's
// preferred timing wins; without one, the largest mode up to 1920x1200.

struct VbeMode {
    u16 number = 0;
    u32 width = 0;
    u32 height = 0;
    u32 pitch_bytes = 0;
    u32 phys = 0;
    u32 format = 0;  // kFramebufferBgrx8 or kFramebufferRgbx8
};

inline constexpr u32 kVbeModeInfoBytes = 256;
inline constexpr u32 kEdidBytes = 128;
inline constexpr u32 kVbeMaxWidth = 1920;
inline constexpr u32 kVbeMaxHeight = 1200;

namespace vbe_detail {

inline u32 load_u16(const u8* p) { return static_cast<u32>(p[0] | p[1] << 8); }

inline u32 load_u32(const u8* p) {
    return static_cast<u32>(p[0]) | static_cast<u32>(p[1]) << 8 |
           static_cast<u32>(p[2]) << 16 | static_cast<u32>(p[3]) << 24;
}

inline constexpr u32 attr_supported = 1u << 0;
inline constexpr u32 attr_graphics = 1u << 4;
inline constexpr u32 attr_linear = 1u << 7;
inline constexpr u32 model_direct = 6;

}

// Reads one ModeInfoBlock from 4F01. False when the mode is no supported
// graphics mode with a linear framebuffer of 32-bit pixels that are
// blue-green-red or red-green-blue with 8 bits each. From VBE 3.0 on the
// linear modes have a pitch of their own.
inline bool parse_vbe_mode(u16 number, const u8* info, u32 vbe_version, VbeMode& out) {
    using namespace vbe_detail;

    const u32 attributes = load_u16(info);
    if ((attributes & (attr_supported | attr_graphics | attr_linear)) !=
        (attr_supported | attr_graphics | attr_linear)) {
        return false;
    }
    if (info[25] != 32 || info[27] != model_direct) {
        return false;
    }
    if (info[31] != 8 || info[33] != 8 || info[35] != 8 || info[34] != 8) {
        return false;
    }
    u32 format = 0;
    if (info[32] == 16 && info[36] == 0) {
        format = kFramebufferBgrx8;
    } else if (info[32] == 0 && info[36] == 16) {
        format = kFramebufferRgbx8;
    } else {
        return false;
    }
    VbeMode mode;
    mode.number = number;
    mode.width = load_u16(info + 18);
    mode.height = load_u16(info + 20);
    mode.pitch_bytes = vbe_version >= 0x300 ? load_u16(info + 50) : load_u16(info + 16);
    mode.phys = load_u32(info + 40);
    mode.format = format;
    if (mode.width == 0 || mode.height == 0 || mode.phys == 0 ||
        mode.pitch_bytes < mode.width * 4) {
        return false;
    }
    out = mode;
    return true;
}

// The size of the preferred timing in an EDID block: its first detailed
// timing descriptor. False for a block with a bad header or checksum, or
// whose first descriptor is no timing.
inline bool edid_preferred_size(const u8* edid, u32& width, u32& height) {
    static constexpr u8 header[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    u8 sum = 0;
    for (u32 i = 0; i < kEdidBytes; ++i) {
        sum = static_cast<u8>(sum + edid[i]);
        if (i < 8 && edid[i] != header[i]) {
            return false;
        }
    }
    if (sum != 0) {
        return false;
    }
    const u8* timing = edid + 54;
    if ((timing[0] | timing[1]) == 0) {
        return false;
    }
    width = static_cast<u32>(timing[2] | (timing[4] & 0xF0) << 4);
    height = static_cast<u32>(timing[5] | (timing[7] & 0xF0) << 4);
    return width != 0 && height != 0;
}

// The index in modes[0, count) of the mode to use, or count when none fits.
// A mode must fit in video memory, vram_bytes, when that is known (not 0).
// preferred_width and preferred_height are 0 when there is no EDID.
inline u32 choose_vbe_mode(const VbeMode* modes, u32 count, u32 preferred_width,
                           u32 preferred_height, u64 vram_bytes) {
    u32 best = count;
    for (u32 i = 0; i < count; ++i) {
        const VbeMode& m = modes[i];
        if (vram_bytes != 0 && u64{m.pitch_bytes} * m.height > vram_bytes) {
            continue;
        }
        if (m.width == preferred_width && m.height == preferred_height) {
            return i;
        }
        if (m.width > kVbeMaxWidth || m.height > kVbeMaxHeight) {
            continue;
        }
        if (best == count || u64{m.width} * m.height > u64{modes[best].width} * modes[best].height) {
            best = i;
        }
    }
    return best;
}

}
