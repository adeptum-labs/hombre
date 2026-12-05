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

#include "check.hpp"
#include "g80/g80_timing.hpp"

#include <cstring>

using namespace hombre;
using namespace hombre::g80;

namespace {

RasterState raster_for(u32 width, u32 height, u32 htotal, u32 hsync_start, u32 hsync_end,
                       u32 vtotal, u32 vsync_start, u32 vsync_end) {
    RasterState raster{};
    raster.width = width;
    raster.height = height;
    raster.htotal = htotal;
    raster.vtotal = vtotal;
    raster.hsync_start = hsync_start;
    raster.hsync_end = hsync_end;
    raster.vsync_start = vsync_start;
    raster.vsync_end = vsync_end;
    raster.clock_khz = 60000;
    raster.valid = true;
    return raster;
}

void round_trip(const RasterState& input) {
    const RasterState decoded = decode_raster(
        raster_size_value(input), raster_sync_end_value(input), raster_blank_end_value(input),
        raster_blank_start_value(input), input.clock_khz);
    CHECK(decoded.valid);
    CHECK_EQ(decoded.width, input.width);
    CHECK_EQ(decoded.height, input.height);
    CHECK_EQ(decoded.htotal, input.htotal);
    CHECK_EQ(decoded.vtotal, input.vtotal);
    CHECK_EQ(decoded.hsync_start, input.hsync_start);
    CHECK_EQ(decoded.hsync_end, input.hsync_end);
    CHECK_EQ(decoded.vsync_start, input.vsync_start);
    CHECK_EQ(decoded.vsync_end, input.vsync_end);
    CHECK_EQ(decoded.clock_khz, input.clock_khz);
}

void make_edid(u8* edid, u32 width, u32 height) {
    std::memset(edid, 0, kEdidBytes);
    static constexpr u8 header[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    for (u32 i = 0; i < 8; ++i) {
        edid[i] = header[i];
    }
    u8* timing = edid + 54;
    timing[0] = static_cast<u8>(8875);
    timing[1] = static_cast<u8>(8875 >> 8);
    timing[2] = static_cast<u8>(width);
    timing[4] = static_cast<u8>((width >> 8) << 4);
    timing[3] = 160;
    timing[5] = static_cast<u8>(height);
    timing[7] = static_cast<u8>((height >> 8) << 4);
    timing[6] = 26;
    timing[8] = 48;
    timing[9] = 8;
    timing[10] = 0x36;
    timing[11] = 0;
    u8 sum = 0;
    for (u32 i = 0; i < kEdidBytes - 1; ++i) {
        sum = static_cast<u8>(sum + edid[i]);
    }
    edid[kEdidBytes - 1] = static_cast<u8>(0x100 - sum);
}

}

int main() {
    const RasterState fixture = decode_raster(0x039E0640, 0x0005001F, 0x0016006F, 0x039A060F,
                                              0x00815AAE);
    CHECK(fixture.valid);
    CHECK_EQ(fixture.width, 1440u);
    CHECK_EQ(fixture.height, 900u);
    CHECK_EQ(fixture.htotal, 1600u);
    CHECK_EQ(fixture.vtotal, 926u);
    CHECK_EQ(fixture.hsync_start, 1488u);
    CHECK_EQ(fixture.hsync_end, 1520u);
    CHECK_EQ(fixture.vsync_start, 903u);
    CHECK_EQ(fixture.vsync_end, 909u);
    CHECK_EQ(fixture.clock_khz, 88750u);

    round_trip(raster_for(640, 480, 800, 656, 752, 525, 490, 492));
    round_trip(raster_for(800, 600, 1056, 840, 968, 628, 601, 605));
    round_trip(raster_for(1024, 768, 1344, 1048, 1184, 806, 771, 777));
    round_trip(raster_for(1280, 800, 1440, 1288, 1320, 823, 803, 806));
    round_trip(raster_for(1440, 900, 1600, 1488, 1520, 926, 903, 909));
    round_trip(raster_for(320, 200, 400, 328, 376, 449, 407, 411));

    const RasterState blank_order =
        decode_raster(g80_encode_size(100, 100), 1, g80_encode_size(50, 10),
                      g80_encode_size(40, 90), 1000);
    CHECK(!blank_order.valid);
    const RasterState display_past_total =
        decode_raster(g80_encode_size(100, 100), 1, g80_encode_size(10, 10),
                      g80_encode_size(120, 90), 1000);
    CHECK(!display_past_total.valid);
    CHECK(!decode_raster(0, 1, g80_encode_size(10, 10), g80_encode_size(20, 20), 1000).valid);
    CHECK(!decode_raster(g80_encode_size(100, 100), 1, g80_encode_size(10, 10),
                         g80_encode_size(20, 20), 0)
               .valid);

    u8 edid[kEdidBytes];
    make_edid(edid, 1440, 900);
    EdidTiming timing{};
    CHECK(decode_edid(edid, timing));
    CHECK_EQ(timing.hactive, 1440u);
    CHECK_EQ(timing.vactive, 900u);
    CHECK_EQ(timing.hblank, 160u);
    CHECK_EQ(timing.vblank, 26u);
    CHECK_EQ(timing.clock_khz, 88750u);
    CHECK_EQ(timing.hsync_off, 48u);
    CHECK_EQ(timing.hsync_width, 8u);
    CHECK_EQ(timing.vsync_off, 3u);
    CHECK_EQ(timing.vsync_width, 6u);

    u8 corrupt[kEdidBytes];
    std::memcpy(corrupt, edid, kEdidBytes);
    corrupt[0] = 0x12;
    CHECK(!decode_edid(corrupt, timing));
    std::memcpy(corrupt, edid, kEdidBytes);
    corrupt[127] = static_cast<u8>(corrupt[127] + 1);
    CHECK(!decode_edid(corrupt, timing));
    std::memcpy(corrupt, edid, kEdidBytes);
    corrupt[54] = 0;
    corrupt[55] = 0;
    u8 sum = 0;
    for (u32 i = 0; i < kEdidBytes - 1; ++i) {
        sum = static_cast<u8>(sum + corrupt[i]);
    }
    corrupt[127] = static_cast<u8>(0x100 - sum);
    CHECK(!decode_edid(corrupt, timing));

    CHECK_EQ(pitch_for(320), 1280u);
    CHECK_EQ(pitch_for(640), 2560u);
    CHECK_EQ(pitch_for(800), 3328u);
    CHECK_EQ(pitch_for(1024), 4096u);
    CHECK_EQ(pitch_for(1440), 5888u);

    const AspectSize p640 = fit_aspect(640, 480, 1440, 900);
    CHECK_EQ(p640.width, 1200u);
    CHECK_EQ(p640.height, 900u);
    const AspectSize p800 = fit_aspect(800, 600, 1440, 900);
    CHECK_EQ(p800.width, 1200u);
    CHECK_EQ(p800.height, 900u);
    const AspectSize p1024 = fit_aspect(1024, 768, 1440, 900);
    CHECK_EQ(p1024.width, 1200u);
    CHECK_EQ(p1024.height, 900u);
    const AspectSize p1280 = fit_aspect(1280, 800, 1440, 900);
    CHECK_EQ(p1280.width, 1440u);
    CHECK_EQ(p1280.height, 900u);
    const AspectSize p1440 = fit_aspect(1440, 900, 1440, 900);
    CHECK_EQ(p1440.width, 1440u);
    CHECK_EQ(p1440.height, 900u);
    const AspectSize p320 = fit_aspect(320, 200, 1440, 900);
    CHECK_EQ(p320.width, 1440u);
    CHECK_EQ(p320.height, 900u);
    const AspectSize p641 = fit_aspect(641, 479, 1440, 900);
    CHECK_EQ(p641.width, 1204u);
    CHECK_EQ(p641.height, 900u);

    CHECK_EQ(scaler_for(1440, 900, 1440, 900, 0), 0u);
    CHECK_EQ(scaler_for(800, 600, 1200, 900, 0), 9u);
    CHECK_EQ(scaler_for(800, 600, 1200, 900, 700), 0u);
    CHECK_EQ(scaler_for(640, 480, 1200, 900, 640), 9u);

    const VpllCoefficients vpll = decode_vpll(0x001B0047, 0x00040005, 0);
    CHECK_EQ(vpll.n1, 71u);
    CHECK_EQ(vpll.m1, 27u);
    CHECK_EQ(vpll.n2, 5u);
    CHECK_EQ(vpll.m2, 4u);
    CHECK_EQ(vpll.p, 0u);
    CHECK(!vpll.one_stage);
    CHECK_EQ(vpll_khz(27000, vpll), 88750u);
    const VpllCoefficients one = decode_vpll(0x001B001B, 0, 1u << 8);
    CHECK(one.one_stage);
    CHECK_EQ(vpll_khz(27000, one), 27000u);
    CHECK_EQ(vpll_khz(27000, VpllCoefficients{}), 0u);
    CHECK(close_frequency(88750, 88750));
    CHECK(close_frequency(88000, 88750));
    CHECK(!close_frequency(80000, 88750));
    CHECK_EQ(crystal_khz(0x00400000), 27000u);
    CHECK_EQ(crystal_khz(0x00000000), 13500u);
    CHECK_EQ(crystal_khz(0x00400040), 25000u);
    CHECK_EQ(crystal_khz(0x00000040), 14318u);

    return check::finish("test_g80_timing");
}
