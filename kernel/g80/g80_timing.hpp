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

#include "../../common/types.hpp"
#include "../../common/vbe_mode.hpp"
#include "g80_regs.hpp"

// Timing and geometry arithmetic for the display engine: turning the raster
// registers into a mode, reading the monitor's preferred timing, fitting a
// smaller picture into the panel and decoding the pixel clock generator.

namespace hombre::g80 {

struct RasterState {
    u32 width = 0;
    u32 height = 0;
    u32 htotal = 0;
    u32 vtotal = 0;
    u32 hsync_start = 0;
    u32 hsync_end = 0;
    u32 vsync_start = 0;
    u32 vsync_end = 0;
    u32 clock_khz = 0;
    bool valid = false;
};

// The engine counts from one unit before a sync pulse up to it, and the
// blank end is measured from the sync start.
constexpr RasterState decode_raster(u32 size, u32 sync_end, u32 blank_end, u32 blank_start,
                                    u32 clock) {
    RasterState raster{};
    raster.htotal = size & 0x7fff;
    raster.vtotal = (size >> 16) & 0x7fff;
    raster.clock_khz = clock & 0x3fffff;

    const u32 hblank_end = blank_end & 0x7fff;
    const u32 vblank_end = (blank_end >> 16) & 0x7fff;
    const u32 hblank_start = blank_start & 0x7fff;
    const u32 vblank_start = (blank_start >> 16) & 0x7fff;
    if (hblank_start <= hblank_end || vblank_start <= vblank_end || raster.htotal == 0 ||
        raster.vtotal == 0 || raster.clock_khz == 0) {
        return raster;
    }
    raster.width = hblank_start - hblank_end;
    raster.height = vblank_start - vblank_end;
    if (raster.width > raster.htotal || raster.height > raster.vtotal ||
        raster.htotal <= hblank_end + 1 || raster.vtotal <= vblank_end + 1) {
        return raster;
    }
    raster.hsync_start = raster.htotal - hblank_end - 1;
    raster.hsync_end = raster.hsync_start + (sync_end & 0x7fff) + 1;
    raster.vsync_start = raster.vtotal - vblank_end - 1;
    raster.vsync_end = raster.vsync_start + ((sync_end >> 16) & 0x7fff) + 1;
    raster.valid = true;
    return raster;
}

constexpr u32 raster_size_value(const RasterState& raster) {
    return g80_encode_size(raster.htotal, raster.vtotal);
}

constexpr u32 raster_sync_end_value(const RasterState& raster) {
    return g80_encode_size(raster.hsync_end - raster.hsync_start - 1,
                           raster.vsync_end - raster.vsync_start - 1);
}

constexpr u32 raster_blank_end_value(const RasterState& raster) {
    return g80_encode_size(raster.htotal - raster.hsync_start - 1,
                           raster.vtotal - raster.vsync_start - 1);
}

constexpr u32 raster_blank_start_value(const RasterState& raster) {
    return g80_encode_size(raster.htotal - raster.hsync_start - 1 + raster.width,
                           raster.vtotal - raster.vsync_start - 1 + raster.height);
}

struct EdidTiming {
    u32 clock_khz = 0;
    u32 hactive = 0;
    u32 hblank = 0;
    u32 vactive = 0;
    u32 vblank = 0;
    u32 hsync_off = 0;
    u32 hsync_width = 0;
    u32 vsync_off = 0;
    u32 vsync_width = 0;
};

constexpr bool edid_block_valid(const u8* edid) {
    constexpr u8 header[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    if (edid == nullptr) {
        return false;
    }
    u8 sum = 0;
    for (u32 i = 0; i < kEdidBytes; ++i) {
        sum = static_cast<u8>(sum + edid[i]);
        if (i < 8 && edid[i] != header[i]) {
            return false;
        }
    }
    return sum == 0;
}

// The first detailed timing descriptor, bytes 54 to 71 of the block.
constexpr bool decode_edid_timing(const u8* timing, EdidTiming& out) {
    if (timing == nullptr) {
        return false;
    }
    EdidTiming value{};
    value.clock_khz = (timing[0] | timing[1] << 8) * 10;
    value.hactive = timing[2] | (timing[4] & 0xF0) << 4;
    value.hblank = timing[3] | (timing[4] & 0x0F) << 8;
    value.vactive = timing[5] | (timing[7] & 0xF0) << 4;
    value.vblank = timing[6] | (timing[7] & 0x0F) << 8;
    value.hsync_off = timing[8] | (timing[11] & 0xC0) << 2;
    value.hsync_width = timing[9] | (timing[11] & 0x30) << 4;
    value.vsync_off = timing[10] >> 4 | (timing[11] & 0x0C) << 2;
    value.vsync_width = (timing[10] & 0x0F) | (timing[11] & 0x03) << 4;
    if (value.clock_khz == 0 || value.hactive == 0 || value.vactive == 0) {
        return false;
    }
    out = value;
    return true;
}

constexpr bool decode_edid(const u8* edid, EdidTiming& out) {
    return edid_block_valid(edid) && decode_edid_timing(edid + 54, out);
}

constexpr u32 pitch_for(u32 width) {
    return g80_align_up(width * 4, 256);
}

struct AspectSize {
    u32 width = 0;
    u32 height = 0;
};

// The largest picture with the source's aspect that fits in the native
// size, each side at least one pixel.
constexpr AspectSize fit_aspect(u32 width, u32 height, u32 native_width, u32 native_height) {
    if (width == 0 || height == 0 || native_width == 0 || native_height == 0) {
        return AspectSize{};
    }
    AspectSize fit{};
    if (static_cast<u64>(width) * native_height >= static_cast<u64>(height) * native_width) {
        fit.width = native_width;
        fit.height = static_cast<u32>((static_cast<u64>(height) * native_width + width / 2) /
                                      width);
    } else {
        fit.height = native_height;
        fit.width = static_cast<u32>((static_cast<u64>(width) * native_height + height / 2) /
                                     height);
    }
    if (fit.width < 1) {
        fit.width = 1;
    }
    if (fit.height < 1) {
        fit.height = 1;
    }
    if (fit.width > native_width) {
        fit.width = native_width;
    }
    if (fit.height > native_height) {
        fit.height = native_height;
    }
    return fit;
}

// Two taps in each direction resample a smaller picture onto the native
// raster. A head whose input limit is known and smaller than the surface
// takes no taps, leaving the picture at its own size.
constexpr u32 scaler_for(u32 width, u32 height, u32 out_width, u32 out_height, u32 head_caps) {
    if (width == out_width && height == out_height) {
        return 0;
    }
    const u32 input_limit = head_caps & 0x7fff;
    if (input_limit != 0 && width > input_limit) {
        return 0;
    }
    return 9;
}

struct VpllCoefficients {
    u32 n1 = 0;
    u32 m1 = 0;
    u32 n2 = 0;
    u32 m2 = 0;
    u32 p = 0;
    bool one_stage = false;
};

constexpr VpllCoefficients decode_vpll(u32 stage1, u32 stage2, u32 control) {
    VpllCoefficients pll{};
    pll.n1 = stage1 & 0xff;
    pll.m1 = (stage1 >> 16) & 0xff;
    pll.n2 = stage2 & 0xff;
    pll.m2 = (stage2 >> 16) & 0xff;
    pll.p = (stage2 >> 28) & 0x7;
    pll.one_stage = (control & (1u << 8)) != 0;
    return pll;
}

constexpr u32 vpll_khz(u32 reference_khz, const VpllCoefficients& pll) {
    if (pll.m1 == 0 || (!pll.one_stage && pll.m2 == 0)) {
        return 0;
    }
    u64 khz = static_cast<u64>(reference_khz) * pll.n1 / pll.m1;
    if (!pll.one_stage) {
        khz = khz * pll.n2 / pll.m2;
    }
    return static_cast<u32>(khz >> pll.p);
}

constexpr bool close_frequency(u32 measured, u32 expected) {
    if (measured == expected) {
        return true;
    }
    const u32 difference = measured > expected ? measured - expected : expected - measured;
    return static_cast<u64>(difference) * 100 <= static_cast<u64>(expected);
}

constexpr u32 crystal_khz(u32 pextdev_boot0) {
    switch (pextdev_boot0 & 0x00400040) {
    case 0x00000040:
        return 14318;
    case 0x00400000:
        return 27000;
    case 0x00400040:
        return 25000;
    default:
        return 13500;
    }
}

}
