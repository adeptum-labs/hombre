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
constexpr u32 kHiresFetchDelay = 9;
constexpr u32 kMostLoresPlanes = 6;
constexpr u32 kMostHiresPlanes = 4;
// BPLCON1's delay of the odd and of the even planes, and the bits of it a
// high resolution line honours.
constexpr u32 kEvenDelayShift = 4;
constexpr u16 kDelayBits = 0xF;
constexpr u16 kHiresDelayBits = 0x7;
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
    const u32 blocks = hires ? (stop - start) / kBlockClocks + 1
                             : (stop - start + kBlockClocks - 1) / kBlockClocks + 1;
    const bool shown =
        (con0 & kSuperHires) == 0 && planes <= (hires ? kMostHiresPlanes : kMostLoresPlanes);
    return PlaneFetch{planes, hires ? blocks * 2 : blocks, shown,
                      start * 2 + (hires ? kHiresFetchDelay : kFetchDelay), hires};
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
    out.hires = fetch.hires;
    const u16 con1 = chips.bplcon1();
    const u16 bits = fetch.hires ? kHiresDelayBits : kDelayBits;
    // A low resolution pixel of delay is two high resolution ones.
    out.delay[0] = static_cast<u8>((con1 & bits) * 2);
    out.delay[1] = static_cast<u8>(((con1 >> kEvenDelayShift) & bits) * 2);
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
        window_stop != other.window_stop || hires != other.hires ||
        delay[0] != other.delay[0] || delay[1] != other.delay[1]) {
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
    // A bit of the data covers two positions in low resolution, one in high.
    const u32 shift = line.hires ? 0 : 1;
    const u32 first = u32{line.first} * 2;
    const u32 window_start = u32{line.window_start} * 2;
    const u32 window_stop = u32{line.window_stop} * 2;
    for (u32 i = 0; i < count; ++i) {
        const u32 pos = left + i;
        u32 value = 0;
        if (planes != 0 && pos >= window_start && pos < window_stop) {
            for (u32 plane = 0; plane < planes; ++plane) {
                const u32 start = first + line.delay[plane % 2];
                if (pos < start) {
                    continue;
                }
                const u32 bit = (pos - start) >> shift;
                if (bit < bits && (line.data[plane][bit >> 4] & (0x8000u >> (bit & 15))) != 0) {
                    value |= 1u << plane;
                }
            }
        }
        out[i] = static_cast<u8>(value & (kPlaneColours - 1));
    }
}

PlaneSpan plane_span(const BitplaneLine& line) {
    if (line.planes == 0) {
        return PlaneSpan{0, 0};
    }
    const u32 delay = line.delay[0] > line.delay[1] ? line.delay[0] : line.delay[1];
    const u32 lores_bits = line.hires ? u32{line.words} * 8 : u32{line.words} * 16;
    const u32 data_stop = line.first + lores_bits + (delay + 1) / 2;
    const u32 first = line.first > line.window_start ? line.first : line.window_start;
    const u32 stop = data_stop < line.window_stop ? data_stop : line.window_stop;
    return first < stop ? PlaneSpan{first, stop} : PlaneSpan{0, 0};
}

}
