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
#include "sprites.hpp"

#include "../bit_spread.hpp"

namespace hombre {

namespace {

constexpr u16 kBitplaneDma = 0x0100;  // DMACON BPLEN
constexpr u16 kHires = 0x8000;        // BPLCON0 HIRES
constexpr u32 kPlaneCountShift = 12;  // BPLCON0 BPU2-0
constexpr u32 kPlaneCountBits = 7;
constexpr u16 kPlayfield2Priority = 0x0040;  // BPLCON2 PF2PRI
// The fetch the chips allow, and the block of colour clocks a word per
// plane takes in low resolution.
constexpr u32 kEarliestFetch = 0x18;
constexpr u32 kLatestFetch = 0xD8;
constexpr u32 kBlockClocks = 8;
// Low resolution pixels from the end of plane 1's first fetch slot to
// the first pixel it shows.
constexpr u32 kOutputDelay = 1;
constexpr u32 kMostLoresPlanes = 6;
constexpr u32 kMostHiresPlanes = 4;
// BPLCON1's delay of the odd and of the even planes, and the bits of it a
// high resolution line honours.
constexpr u32 kEvenDelayShift = 4;
constexpr u16 kDelayBits = 0xF;
constexpr u16 kHiresDelayBits = 0x7;
constexpr u32 kPf2Offsets[] = {0, 2, 4, 8, 16, 32, 64, 128};
constexpr u32 kChunk = 8;

// Copies bytes, rounded up to the next 8, eight at a time: the kernel's memcpy
// goes byte by byte, which is slow for the rows compared every frame.
void copy_eights(void* to, const void* from, u32 bytes) {
    for (u32 at = 0; at < bytes; at += 8) {
        __builtin_memcpy(static_cast<u8*>(to) + at, static_cast<const u8*>(from) + at, 8);
    }
}

u32 fetch_factor(u16 fmode) {
    const u32 bits = fmode & 3;
    return bits == 3 ? 2 : bits != 0 ? 1 : 0;
}

// Four bits with each one doubled: a nibble of a low resolution plane as
// the eight high resolution pixels it covers.
constexpr u8 kDoubled[16] = {0x00, 0x03, 0x0C, 0x0F, 0x30, 0x33, 0x3C, 0x3F,
                             0xC0, 0xC3, 0xCC, 0xCF, 0xF0, 0xF3, 0xFC, 0xFF};

// The high resolution positions from first up to stop, and the buffer whose
// first byte is position left.
struct PixelRange {
    u32 first;
    u32 stop;
    u32 left;
    u8* out;
};

// ORs eight chunky pixels, the lowest byte at position at, into those of
// them inside range.
inline void add_chunk(const PixelRange& range, u32 at, u64 pixels) {
    if (at >= range.first && at + kChunk <= range.stop) {
        u64 held;
        __builtin_memcpy(&held, range.out + (at - range.left), kChunk);
        held |= pixels;
        __builtin_memcpy(range.out + (at - range.left), &held, kChunk);
        return;
    }
    for (u32 i = 0; i < kChunk; ++i) {
        if (at + i >= range.first && at + i < range.stop) {
            range.out[at + i - range.left] |= static_cast<u8>(pixels >> (i * 8));
        }
    }
}

// ORs into range's pixels the bits of every step-th plane from first_plane
// on, a byte of the data at a time. All of them have first_plane's delay.
template <bool Fine>
void add_planes(const BitplaneLine& line, u32 first_plane, u32 step, u32 planes,
                const PixelRange& range, u32 origin) {
    // A byte of the data covers eight positions in high resolution and
    // twice as many in low.
    constexpr u32 kSpan = Fine ? kChunk : 2 * kChunk;
    const u32 start = origin + line.delay[first_plane % 2];
    if (range.stop <= start) {
        return;
    }
    const u32 words = line.words < kMaxFetchWords ? line.words : kMaxFetchWords;
    const u32 reached = (range.stop - start + kSpan - 1) / kSpan;
    const u32 end = reached < words * 2 ? reached : words * 2;
    for (u32 byte = range.first > start ? (range.first - start) / kSpan : 0; byte < end; ++byte) {
        // The high byte of a word holds its left pixels.
        const u32 down = (byte & 1) != 0 ? 0 : 8;
        u64 near = 0;
        u64 far = 0;
        for (u32 plane = first_plane; plane < planes; plane += step) {
            const u8 bits = static_cast<u8>(line.data[plane][byte >> 1] >> down);
            if constexpr (Fine) {
                near |= kBitSpread.entries[bits] << plane;
            } else {
                near |= kBitSpread.entries[kDoubled[bits >> 4]] << plane;
                far |= kBitSpread.entries[kDoubled[bits & 0xF]] << plane;
            }
        }
        const u32 at = start + byte * kSpan;
        add_chunk(range, at, near);
        if constexpr (!Fine) {
            add_chunk(range, at + kChunk, far);
        }
    }
}

// The two playfields' values: the odd planes at delay[0] give playfield 1
// and the even ones at delay[1] playfield 2; a 0 is transparent, and
// playfield 2 covers playfield 1 when both show and pf2pri says so.
template <bool Fine>
void add_dual_planes(const BitplaneLine& line, const PixelRange& range, u32 origin) {
    constexpr u32 kShift = Fine ? 0 : 1;
    const u32 words = line.words < kMaxFetchWords ? line.words : kMaxFetchWords;
    const u32 planes =
        line.planes < CustomChips::kBitplanes ? line.planes : CustomChips::kBitplanes;
    const u32 bits = words * 16;
    const u32 starts[2] = {origin + line.delay[0], origin + line.delay[1]};
    for (u32 pos = range.first; pos < range.stop; ++pos) {
        u32 value[2] = {0, 0};
        for (u32 field = 0; field < 2; ++field) {
            if (pos < starts[field]) {
                continue;
            }
            const u32 bit = (pos - starts[field]) >> kShift;
            if (bit >= bits) {
                continue;
            }
            const u16 mask = static_cast<u16>(0x8000u >> (bit & 15));
            for (u32 plane = field, colour = 0; plane < planes; plane += 2, ++colour) {
                if ((line.data[plane][bit >> 4] & mask) != 0) {
                    value[field] |= 1u << colour;
                }
            }
        }
        u8 pixel = 0;
        if (value[0] != 0) {
            pixel = static_cast<u8>(value[0]);
        }
        if (value[1] != 0 && (line.pf2pri || value[0] == 0)) {
            pixel = static_cast<u8>(kPlayfield2Code | value[1]);
        }
        range.out[pos - range.left] = pixel;
    }
}

}

u32 fetch_start(CustomChips& chips) {
    const u32 start = chips.ddfstrt();
    return start > kEarliestFetch ? start : kEarliestFetch;
}

PlaneFetch plane_fetch(CustomChips& chips) {
    const u16 needed = CustomChips::kDmaEnable | kBitplaneDma;
    const bool aga = chips.has_aga();
    const u16 con0 = chips.bplcon0();
    u32 planes = (con0 >> kPlaneCountShift) & kPlaneCountBits;
    if (aga && (con0 & CustomChips::kBpu3) != 0) {
        planes += 8;
    }
    const u32 start = fetch_start(chips);
    const u32 stop = chips.ddfstop() < kLatestFetch ? chips.ddfstop() : kLatestFetch;
    if ((chips.dmacon() & needed) != needed || planes == 0 ||
        planes > (aga ? CustomChips::kBitplanes : CustomChips::kOcsBitplanes) ||
        stop < start) {
        return PlaneFetch{};
    }
    const bool shres = aga && (con0 & CustomChips::kSuperHires) != 0;
    const bool hires = !shres && (con0 & kHires) != 0;
    const u32 res = shres ? 2 : hires ? 1 : 0;
    const u32 f = aga ? fetch_factor(chips.fmode()) : 0;
    const u32 cycle = (kBlockClocks >> res) << f;
    const u32 unit = cycle > kBlockClocks ? cycle : kBlockClocks;
    const u32 units = (stop - start + unit - 1) / unit + 1;
    const u32 words = units * ((unit / cycle) << f);
    bool shown;
    if (aga) {
        const u32 most = res <= f ? 8 : 8u >> (res - f);
        if (planes > most) {
            return PlaneFetch{};
        }
        shown = true;
    } else {
        shown = (con0 & CustomChips::kSuperHires) == 0 &&
                planes <= (hires ? kMostHiresPlanes : kMostLoresPlanes);
    }
    // Plane 1's first fetch ends min(cycle, 8) colour clocks after DDFSTRT:
    // a cycle of 8 or more uses the 8-slot order with plane 1 last.
    const u32 lead = cycle < kBlockClocks ? cycle : kBlockClocks;
    const u32 first = start * 2 + lead * 2 + kOutputDelay;
    return PlaneFetch{planes, words, shown, first, hires, shres, f,
                      (units - 1) * unit + kBlockClocks};
}

namespace {

// The plane, 1 the first, whose slot of the fetch that starts at colour clock
// start is at colour clock hpos; 0 for none.
u32 plane_of_slot(const PlaneFetch& fetch, u32 start, u32 hpos) {
    if (fetch.planes == 0 || hpos < start || hpos >= start + fetch.clocks) {
        return 0;
    }
    const u32 res = fetch.shres ? 2 : fetch.hires ? 1 : 0;
    const u32 cycle = (kBlockClocks >> res) << fetch.factor;
    const u32 block = cycle < kBlockClocks ? cycle : kBlockClocks;
    // The copper asks for every instruction; a cycle is a power of two.
    const u32 at = (hpos - start) & (cycle - 1);
    if (at >= block) {
        return 0;
    }
    // The plane in each slot of a fetch block, plane 1 last.
    constexpr u8 kSlots8[] = {8, 4, 6, 2, 7, 3, 5, 1};
    constexpr u8 kSlots4[] = {4, 2, 3, 1};
    constexpr u8 kSlots2[] = {2, 1};
    const u32 plane = block == 8 ? kSlots8[at] : block == 4 ? kSlots4[at] : kSlots2[at];
    return plane <= fetch.planes ? plane : 0;
}

}

bool fetch_takes_slot(const PlaneFetch& fetch, u32 start, u32 hpos) {
    return plane_of_slot(fetch, start, hpos) != 0;
}

u32 plane_bytes_left(const PlaneFetch& fetch, u32 start, u32 plane, u32 hpos) {
    u32 slots = 0;
    for (u32 at = hpos < start ? start : hpos; at < start + fetch.clocks; ++at) {
        slots += plane_of_slot(fetch, start, at) == plane + 1 ? 1 : 0;
    }
    return slots * (2u << fetch.factor);
}

u32 line_colours(const BitplaneLine& line) {
    if (line.ham) {
        return line.planes > CustomChips::kOcsBitplanes ? 64 : 16;
    }
    return line.dual || line.half ? 32 : 1u << line.planes;
}

void copy_shown(BitplaneLine& to, const BitplaneLine& from) {
    to.planes = from.planes;
    if (from.planes == 0) {
        return;
    }
    copy_eights(&to, &from, __builtin_offsetof(BitplaneLine, palette));
    copy_eights(to.palette, from.palette, line_colours(from) * sizeof(u32));
    for (u32 plane = 0; plane < from.planes; ++plane) {
        copy_eights(to.data[plane], from.data[plane], from.words * sizeof(u16));
    }
}

void copy_shown(SpriteLine& to, const SpriteLine& from) {
    static_assert((kMaxSpriteStarts * sizeof(SpriteStart)) % 8 == 0,
                  "copy_eights rounds the copied starts up inside their array");
    copy_eights(&to, &from, __builtin_offsetof(SpriteLine, palette));
    if (from.count == 0) {
        return;
    }
    copy_eights(to.palette, from.palette, sizeof from.palette);
    copy_eights(to.starts, from.starts, from.count * sizeof(SpriteStart));
}

void take_line_palette(CustomChips& chips, BitplaneLine& out) {
    const bool aga = chips.has_aga();
    const u32 from = out.bplam != 0 ? 0 : 1;
    const u32 colours = line_colours(out);
    if (out.ham) {
        for (u32 i = from; i < colours; ++i) {
            out.palette[i] = chips.colour_rgb(i);
        }
    } else if (out.dual) {
        const u32 pf2of = aga ? kPf2Offsets[(chips.bplcon3() >> 10) & 7] : 8;
        for (u32 i = from; i < 16; ++i) {
            out.palette[i] = chips.colour_rgb(i ^ out.bplam);
        }
        for (u32 v = 0; v < 16; ++v) {
            out.palette[16 + v] = chips.colour_rgb(((v + pf2of) & 0xFF) ^ out.bplam);
        }
    } else {
        // On an extra half bright line BPLAM's bit 5 swaps which pixels are halved, and its bits 7 and 6
        // pick nothing: the colour comes from the first 32 (window_row).
        const u32 mask = out.half ? (out.bplam & 0x1Fu) : out.bplam;
        for (u32 i = from; i < colours; ++i) {
            out.palette[i] = chips.colour_rgb(i ^ mask);
        }
    }
}

void begin_line(CustomChips& chips, const PlaneFetch& fetch, BitplaneLine& out) {
    if (!fetch.shown || fetch.words > kMaxFetchWords) {
        out.planes = 0;
        return;
    }
    out.planes = static_cast<u8>(fetch.planes);
    out.words = static_cast<u8>(fetch.words);
    out.first = static_cast<u16>(fetch.first);
    const WindowEdges edges = chips.window_edges();
    out.window_start = static_cast<u16>(edges.start);
    out.window_stop = static_cast<u16>(edges.stop);
    out.window_start_fine = static_cast<u8>(edges.start_fine);
    out.window_stop_fine = static_cast<u8>(edges.stop_fine);
    out.hires = fetch.hires;
    out.shres = fetch.shres;
    const bool aga = chips.has_aga();
    const u16 con0 = chips.bplcon0();
    out.dual = (con0 & CustomChips::kDualPlayfield) != 0;
    out.pf2pri = (chips.bplcon2() & kPlayfield2Priority) != 0;
    const bool lores = !fetch.hires && !fetch.shres;
    const bool ham_bit = (con0 & CustomChips::kHoldAndModify) != 0;
    out.ham = ham_bit && !out.dual && (aga || lores);
    out.half = fetch.planes == CustomChips::kOcsBitplanes && !out.dual && !ham_bit &&
               (aga ? (chips.bplcon2() & CustomChips::kKillEhb) == 0 : lores);
    out.lisa = aga;
    out.bplam = aga ? static_cast<u8>(chips.bplcon4() >> 8) : 0;
    const u16 con1 = chips.bplcon1();
    if (aga) {
        const u32 res = fetch.shres ? 2 : fetch.hires ? 1 : 0;
        const u32 mask = (0x40u << fetch.factor >> res) - 1;
        const u32 odd = ((con1 & 0x000Fu) << 2) | ((con1 >> 8) & 3u) |
                        (((con1 >> 10) & 3u) << 6);
        const u32 even = (((con1 >> 4) & 0x000Fu) << 2) | ((con1 >> 12) & 3u) |
                         (((con1 >> 14) & 3u) << 6);
        // Lisa counts the delay from fetch blocks laid out from low
        // resolution position 1, mask + 1 super high resolution pixels
        // apart, not from the first pixel fetched: a fetch that starts off
        // that grid shows from the first grid position plus the delay at or
        // after its first pixel.
        const u32 phase = (4u - 4u * fetch.first) & mask;
        const u32 shift = fetch.shres ? 0 : 1;
        out.delay[0] = static_cast<u8>(((odd + phase) & mask) >> shift);
        out.delay[1] = static_cast<u8>(((even + phase) & mask) >> shift);
    } else {
        const u16 bits = fetch.hires ? kHiresDelayBits : kDelayBits;
        // A low resolution pixel of delay is two high resolution ones.
        out.delay[0] = static_cast<u8>((con1 & bits) * 2);
        out.delay[1] = static_cast<u8>(((con1 >> kEvenDelayShift) & bits) * 2);
    }
    take_line_palette(chips, out);
}

bool BitplaneLine::operator==(const BitplaneLine& other) const {
    if (planes != other.planes) {
        return false;
    }
    if (planes == 0) {
        return true;
    }
    if (words != other.words || first != other.first || window_start != other.window_start ||
        window_stop != other.window_stop ||
        window_start_fine != other.window_start_fine ||
        window_stop_fine != other.window_stop_fine || hires != other.hires ||
        shres != other.shres || dual != other.dual ||
        (dual && pf2pri != other.pf2pri) || half != other.half || ham != other.ham ||
        lisa != other.lisa || bplam != other.bplam || delay[0] != other.delay[0] ||
        delay[1] != other.delay[1]) {
        return false;
    }
    const u32 colours = line_colours(*this);
    for (u32 i = bplam != 0 ? 0 : 1; i < colours; ++i) {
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
    __builtin_memset(out, 0, count);
    // The positions asked for that lie inside the horizontal window.
    const u32 scale = line.shres ? 4 : 2;
    const u32 window_start = window_edge(line.window_start, line.window_start_fine, scale);
    const u32 window_stop = window_edge(line.window_stop, line.window_stop_fine, scale);
    const u32 origin = u32{line.first} * scale;
    const PixelRange range{left > window_start ? left : window_start,
                           left + count < window_stop ? left + count : window_stop, left, out};
    if (line.planes == 0 || range.first >= range.stop) {
        return;
    }
    const bool fine = line.hires || line.shres;
    if (line.dual) {
        if (fine) {
            add_dual_planes<true>(line, range, origin);
        } else {
            add_dual_planes<false>(line, range, origin);
        }
        return;
    }
    const u32 planes =
        line.planes < CustomChips::kBitplanes ? line.planes : CustomChips::kBitplanes;
    // Planes delayed alike go in together.
    const bool alike = line.delay[0] == line.delay[1];
    const u32 groups = alike || planes == 1 ? 1 : 2;
    for (u32 group = 0; group < groups; ++group) {
        if (fine) {
            add_planes<true>(line, group, groups, planes, range, origin);
        } else {
            add_planes<false>(line, group, groups, planes, range, origin);
        }
    }
}

PlaneSpan plane_span(const BitplaneLine& line) {
    if (line.planes == 0) {
        return PlaneSpan{0, 0};
    }
    const u32 delay = line.delay[0] > line.delay[1] ? line.delay[0] : line.delay[1];
    const u32 lores_bits = line.shres ? u32{line.words} * 4
                                      : line.hires ? u32{line.words} * 8
                                                   : u32{line.words} * 16;
    const u32 start_delay = line.shres ? (delay + 3) / 4 : (delay + 1) / 2;
    const u32 data_stop = line.first + lores_bits + start_delay;
    const u32 first = line.first > line.window_start ? line.first : line.window_start;
    const u32 window_stop = window_edge(line.window_stop, line.window_stop_fine, 1);
    const u32 stop = data_stop < window_stop ? data_stop : window_stop;
    return first < stop ? PlaneSpan{first, stop} : PlaneSpan{0, 0};
}

}
