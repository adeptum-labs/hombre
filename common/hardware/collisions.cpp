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

#include "collisions.hpp"

namespace hombre {

namespace {

// A line as rows of bits, one per high resolution position from 0, the
// leftmost position in each word's top bit. The latest window stop, 0x1FF
// low resolution, lies inside.
constexpr u32 kRowBits = 1024;
constexpr u32 kWordBits = 64;
constexpr u32 kRowWords = kRowBits / kWordBits;
constexpr u32 kGroups = 4;
constexpr u32 kPlaneBits = 8;      // planes 1 to 8
// CLXCON's fields.
constexpr u32 kEnableShift = 6;
constexpr u32 kOddSpriteShift = 12;
constexpr u16 kPlaneMask = 0x3F;   // CLXCON's 6-bit fields
constexpr u16 kOddPlanes = 0x55;   // planes 1, 3, 5 and 7
constexpr u16 kEvenPlanes = 0xAA;  // planes 2, 4, 6 and 8
constexpr u16 kClxcon2Planes = 0xC0;
constexpr u32 kClxcon2ValueShift = 6;
// CLXDAT's fields.
constexpr u16 kPlanesBits = 0x0001;
constexpr u32 kOddPlanesShift = 1;
constexpr u32 kEvenPlanesShift = 5;
constexpr u16 kPlayfieldBits = 0x01FF;
constexpr u16 kGroupBits = 0x7E00;

struct Row {
    u64 words[kRowWords];
};

// ORs count bits, the leftmost the top one of the low count bits of bits,
// into row from position at on; those past the row are dropped.
void put_bits(Row& row, u32 at, u64 bits, u32 count) {
    if (bits == 0 || at >= kRowBits) {
        return;
    }
    const u64 aligned = bits << (kWordBits - count);
    const u32 word = at / kWordBits;
    const u32 offset = at % kWordBits;
    row.words[word] |= aligned >> offset;
    if (offset != 0 && word + 1 < kRowWords) {
        row.words[word + 1] |= aligned << (kWordBits - offset);
    }
}

// The 16 bits of a low resolution word over the 32 high resolution
// positions they cover, each bit twice.
u32 doubled(u16 value) {
    u32 x = value;
    x = (x | (x << 8)) & 0x00FF00FFu;
    x = (x | (x << 4)) & 0x0F0F0F0Fu;
    x = (x | (x << 2)) & 0x33333333u;
    x = (x | (x << 1)) & 0x55555555u;
    return x | (x << 1);
}

// A 16-bit word over 8 super high resolution positions, each pair of bits
// OR'd.
u16 halved(u16 value) {
    u32 x = value;
    x = (x | (x >> 1)) & 0x5555;
    x = (x | (x >> 1)) & 0x3333;
    x = (x | (x >> 2)) & 0x0F0F;
    x = (x | (x >> 4)) & 0x00FF;
    return static_cast<u16>(x);
}

// The positions from from up to to, set.
void mark(Row& row, u32 from, u32 to) {
    for (u32 word = 0; word < kRowWords; ++word) {
        const u32 lo = word * kWordBits;
        const u32 hi = lo + kWordBits;
        if (to <= lo || from >= hi) {
            row.words[word] = 0;
            continue;
        }
        u64 bits = ~0ull;
        if (from > lo) {
            bits >>= from - lo;
        }
        if (to < hi) {
            bits &= ~(~0ull >> (to - lo));
        }
        row.words[word] = bits;
    }
}

bool overlap(const Row& a, const Row& b, u32 first, u32 stop) {
    for (u32 word = first; word < stop; ++word) {
        if ((a.words[word] & b.words[word]) != 0) {
            return true;
        }
    }
    return false;
}

// Where plane shows a set bit: its fetched words from the line's first
// pixel on, delayed as its odd or even set is. Only the positions from lo
// up to hi are asked for; others may be left 0.
void plane_row(const BitplaneLine& line, u32 plane, u32 lo, u32 hi, Row& row) {
    row = Row{};
    const u32 start = u32{line.first} * 2 + line.delay[plane % 2];
    const u32 words = line.words < kMaxFetchWords ? line.words : kMaxFetchWords;
    const u32 span = line.hires ? 16 : 32;
    for (u32 word = 0; word < words; ++word) {
        const u32 at = start + word * span;
        if (at >= hi) {
            break;
        }
        if (at + span <= lo) {
            continue;
        }
        const u16 value = line.data[plane][word];
        put_bits(row, at, line.hires ? value : doubled(value), span);
    }
}

// The groups' pixels: each start shows its 16 << wide pixels at its
// resolution, from its fine position past its HSTART on, or fewer when a
// later start of its sprite cuts it.
u32 group_rows(const SpriteLine& sprites, u16 clxcon, Row* groups) {
    u32 present = 0;
    const u32 starts = sprites.count;
    const u32 words = 1u << sprites.wide;
    const u32 word_span = 32u >> sprites.res;
    const u32 total = words * word_span;
    for (u32 k = 0; k < starts; ++k) {
        const SpriteStart& start = sprites.starts[k];
        const u32 sprite = start.sprite;
        const u32 group = sprite / 2;
        if ((sprite & 1) != 0 && (clxcon >> (kOddSpriteShift + group) & 1) == 0) {
            continue;
        }
        const u32 at = 2 * (u32{start.hstart} + kSpritePixelDelay) + (start.fine >> 1);
        u32 length = total;
        for (u32 j = k + 1; j < starts; ++j) {
            const SpriteStart& later = sprites.starts[j];
            if (u32{later.sprite} == sprite) {
                const u32 later_at =
                    2 * (u32{later.hstart} + kSpritePixelDelay) + (later.fine >> 1);
                const u32 cut = later_at - at;
                length = cut < total ? cut : total;
                break;
            }
        }
        for (u32 w = 0; w < words; ++w) {
            const u32 off = w * word_span;
            if (off >= length) {
                break;
            }
            const u16 d = static_cast<u16>(data_word(start, w, false) |
                                           data_word(start, w, true));
            u64 bits = 0;
            if (sprites.res == 0) {
                bits = doubled(d);
            } else if (sprites.res == 1) {
                bits = d;
            } else {
                bits = halved(d);
            }
            const u32 keep = length - off < word_span ? length - off : word_span;
            if (keep < word_span) {
                bits &= ~((u64{1} << (word_span - keep)) - 1);
            }
            if (bits == 0) {
                continue;
            }
            if ((present & (1u << group)) == 0) {
                groups[group] = Row{};
                present |= 1u << group;
            }
            put_bits(groups[group], at + off, bits, word_span);
        }
    }
    return present;
}

}

u16 line_collisions(const BitplaneLine& planes, const SpriteLine& sprites, u16 clxcon,
                    u16 known, u16 clxcon2) {
    // TODO: super high resolution lines collide.
    if (planes.planes == 0 || planes.shres) {
        return 0;
    }
    const u32 window_from = window_edge(planes.window_start, planes.window_start_fine, 2);
    const u32 window_to = window_edge(planes.window_stop, planes.window_stop_fine, 2);
    const u32 data_from = u32{planes.first} * 2;
    const u32 words = planes.words < kMaxFetchWords ? planes.words : kMaxFetchWords;
    const u32 delay = planes.delay[0] > planes.delay[1] ? planes.delay[0] : planes.delay[1];
    const u32 data_to = data_from + words * (planes.hires ? 16 : 32) + delay;
    const u32 from = window_from > data_from ? window_from : data_from;
    const u32 sprites_to = window_to < kRowBits ? window_to : kRowBits;
    const u32 planes_to = data_to < sprites_to ? data_to : sprites_to;
    if (from >= sprites_to) {
        return 0;
    }
    const u16 enables = static_cast<u16>(((clxcon >> kEnableShift) & kPlaneMask) |
                                         (clxcon2 & kClxcon2Planes));
    const u16 values = static_cast<u16>((clxcon & kPlaneMask) |
                                        ((clxcon2 & 0x03) << kClxcon2ValueShift));
    u16 found = 0;
    if (enables == 0 && from < planes_to) {
        found = kPlayfieldBits;
    }
    const bool any_sprite = sprites.count != 0;
    const bool pairs_wanted = any_sprite && (~known & kGroupBits) != 0;
    const bool planes_wanted =
        enables != 0 && from < planes_to &&
        ((~known & kPlanesBits) != 0 ||
         (any_sprite && (~known & kPlayfieldBits & ~kPlanesBits) != 0));
    if (!pairs_wanted && !planes_wanted) {
        return found;
    }
    Row groups[kGroups];
    const u32 present = any_sprite ? group_rows(sprites, clxcon, groups) : 0;
    Row span;
    mark(span, from, sprites_to);
    const u32 first = from / kWordBits;
    const u32 stop = (sprites_to + kWordBits - 1) / kWordBits;
    for (u32 group = 0; group < kGroups; ++group) {
        if ((present & (1u << group)) != 0) {
            for (u32 word = first; word < stop; ++word) {
                groups[group].words[word] &= span.words[word];
            }
        }
    }
    // The pairs in CLXDAT's order from bit 9 on.
    static constexpr u8 kPairs[6][2] = {{0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3}};
    for (u32 i = 0; i < 6; ++i) {
        const u32 a = kPairs[i][0];
        const u32 b = kPairs[i][1];
        if ((present >> a & 1) != 0 && (present >> b & 1) != 0 &&
            overlap(groups[a], groups[b], first, stop)) {
            found |= static_cast<u16>(1u << (9 + i));
        }
    }
    if (!planes_wanted) {
        return found;
    }
    // A set with an enabled plane that must be 1 but is not fetched matches
    // nowhere; it needs no work, and the sets never meet.
    const u32 fetched = planes.planes < kPlaneBits ? planes.planes : kPlaneBits;
    const u16 impossible =
        static_cast<u16>(enables & values & ~((1u << fetched) - 1) & 0xFF);
    const bool never[2] = {(impossible & kOddPlanes) != 0, (impossible & kEvenPlanes) != 0};
    // The words to look at: those the planes show, and only those where
    // a sprite is when the sets' meeting is not asked for.
    u32 lo = first;
    u32 hi = (planes_to + kWordBits - 1) / kWordBits;
    if ((known & kPlanesBits) != 0 || never[0] || never[1]) {
        u32 sprite_lo = kRowWords;
        u32 sprite_hi = 0;
        for (u32 group = 0; group < kGroups; ++group) {
            if ((present & (1u << group)) == 0) {
                continue;
            }
            for (u32 word = first; word < stop; ++word) {
                if (groups[group].words[word] != 0) {
                    sprite_lo = word < sprite_lo ? word : sprite_lo;
                    sprite_hi = word + 1 > sprite_hi ? word + 1 : sprite_hi;
                }
            }
        }
        lo = sprite_lo > lo ? sprite_lo : lo;
        hi = sprite_hi < hi ? sprite_hi : hi;
    }
    if (lo >= hi) {
        return found;
    }
    // The odd planes' match, then the even planes'.
    Row match[2];
    mark(match[0], from, planes_to);
    match[1] = match[0];
    Row row;
    for (u32 plane = 0; plane < kPlaneBits; ++plane) {
        Row& set = match[plane % 2];
        if (never[plane % 2]) {
            set = Row{};
            continue;
        }
        if (((enables >> plane) & 1) == 0) {
            continue;
        }
        const bool one = ((values >> plane) & 1) != 0;
        if (plane < fetched) {
            plane_row(planes, plane, lo * kWordBits, hi * kWordBits, row);
        } else {
            row = Row{};
        }
        for (u32 word = lo; word < hi; ++word) {
            set.words[word] &= one ? row.words[word] : ~row.words[word];
        }
    }
    if (overlap(match[0], match[1], lo, hi)) {
        found |= kPlanesBits;
    }
    for (u32 group = 0; group < kGroups; ++group) {
        if ((present & (1u << group)) == 0) {
            continue;
        }
        if (overlap(groups[group], match[0], lo, hi)) {
            found |= static_cast<u16>(1u << (kOddPlanesShift + group));
        }
        if (overlap(groups[group], match[1], lo, hi)) {
            found |= static_cast<u16>(1u << (kEvenPlanesShift + group));
        }
    }
    return found;
}

void FrameCollisions::run_to(const BitplaneLine* planes, const SpriteLine* sprites, u32 last,
                             CustomChips& chips) {
    if (lines_ >= last || !chips.collisions_wanted()) {
        return;
    }
    const u16 clxcon = chips.clxcon();
    const u16 clxcon2 = chips.clxcon2();
    u16 known = chips.collisions();
    for (; lines_ < last; ++lines_) {
        const u16 found =
            line_collisions(planes[lines_], sprites[lines_], clxcon, known, clxcon2);
        if ((found & ~known) != 0) {
            chips.add_collisions(found);
            known |= found;
        }
    }
}

}
