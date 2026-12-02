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

#include "bitplanes.hpp"

namespace hombre {

namespace {

constexpr u16 kBitplaneDma = 0x0100;  // DMACON BPLEN
constexpr u16 kHires = 0x8000;        // BPLCON0 HIRES
constexpr u16 kSuperHires = 0x0040;   // BPLCON0 SHRES
constexpr u32 kPlaneCountShift = 12;  // BPLCON0 BPU2-0
constexpr u32 kPlaneCountBits = 7;
// The fetch the chips allow, and the block of colour clocks a word per
// plane takes in low resolution.
constexpr u32 kEarliestFetch = 0x18;
constexpr u32 kLatestFetch = 0xD8;
constexpr u32 kBlockClocks = 8;
// Low resolution pixels from the start of the fetch to its first pixel.
constexpr u32 kFetchDelay = 17;
constexpr u32 kWindowStopHigh = 0x100;
constexpr u32 kLineHigh = 0x100;
constexpr u16 kLineBit7 = 0x8000;

}

u32 fetch_start(CustomChips& chips) {
    const u32 start = chips.ddfstrt();
    return start > kEarliestFetch ? start : kEarliestFetch;
}

PlaneFetch plane_fetch(CustomChips& chips) {
    const u16 needed = CustomChips::kDmaEnable | kBitplaneDma;
    const u16 con0 = chips.bplcon0();
    const u32 planes = (con0 >> kPlaneCountShift) & kPlaneCountBits;
    const u32 start = fetch_start(chips);
    const u32 stop = chips.ddfstop() < kLatestFetch ? chips.ddfstop() : kLatestFetch;
    if ((chips.dmacon() & needed) != needed || planes == 0 ||
        planes > CustomChips::kBitplanes || stop < start) {
        return PlaneFetch{};
    }
    const bool hires = (con0 & kHires) != 0;
    const u32 blocks = (stop - start) / kBlockClocks + 1;
    return PlaneFetch{planes, hires ? blocks * 2 : blocks, !hires && (con0 & kSuperHires) == 0,
                      start * 2 + kFetchDelay};
}

bool in_vertical_window(u16 diwstrt, u16 diwstop, u32 line) {
    const u32 first = diwstrt >> 8;
    const u32 stop = (diwstop >> 8) | ((diwstop & kLineBit7) != 0 ? 0 : kLineHigh);
    return line >= first && line < stop;
}

void begin_line(CustomChips& chips, const PlaneFetch& fetch, BitplaneLine& out) {
    if (!fetch.shown || fetch.words > kMaxFetchWords) {
        out.planes = 0;
        return;
    }
    out.planes = static_cast<u8>(fetch.planes);
    out.words = static_cast<u8>(fetch.words);
    out.first = static_cast<u16>(fetch.first);
    out.window_start = chips.diwstrt() & 0xFF;
    out.window_stop = static_cast<u16>((chips.diwstop() & 0xFF) | kWindowStopHigh);
    for (u32 i = 1; i < kPlaneColours; ++i) {
        out.palette[i] = chips.colour(i);
    }
}

bool BitplaneLine::operator==(const BitplaneLine& other) const {
    if (planes != other.planes) {
        return false;
    }
    if (planes == 0) {
        return true;
    }
    if (words != other.words || first != other.first || window_start != other.window_start ||
        window_stop != other.window_stop) {
        return false;
    }
    const u32 colours = planes < 5 ? 1u << planes : kPlaneColours;
    for (u32 i = 1; i < colours; ++i) {
        if (palette[i] != other.palette[i]) {
            return false;
        }
    }
    for (u32 plane = 0; plane < planes; ++plane) {
        for (u32 word = 0; word < words; ++word) {
            if (data[plane][word] != other.data[plane][word]) {
                return false;
            }
        }
    }
    return true;
}

void plane_pixels(const BitplaneLine& line, u32 left, u32 count, u8* out) {
    const u32 bits = u32{line.words} * 16;
    const u32 planes = line.planes < CustomChips::kBitplanes ? line.planes
                                                             : CustomChips::kBitplanes;
    for (u32 i = 0; i < count; ++i) {
        const u32 pos = left + i;
        u32 value = 0;
        if (planes != 0 && pos >= line.window_start && pos < line.window_stop &&
            pos >= line.first && pos - line.first < bits) {
            const u32 bit = pos - line.first;
            const u16 mask = static_cast<u16>(0x8000u >> (bit & 15));
            for (u32 plane = 0; plane < planes; ++plane) {
                if ((line.data[plane][bit >> 4] & mask) != 0) {
                    value |= 1u << plane;
                }
            }
        }
        out[i] = static_cast<u8>(value & (kPlaneColours - 1));
    }
}

}
