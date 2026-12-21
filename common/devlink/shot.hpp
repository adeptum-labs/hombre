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

#include "noise.hpp"

namespace hombre::devlink {

inline constexpr u8 kShotEncodingRows = 1;
inline constexpr u8 kShotRowRaw = 0x00;
inline constexpr u8 kShotRowSame = 0x01;
inline constexpr u8 kShotRowRuns = 0x02;
inline constexpr u32 kShotRunMax = 32768;

// Every row RAW is the largest an encoded picture can be.
constexpr u64 shot_bound(u32 width, u32 height) {
    return static_cast<u64>(height) * (1 + 4 * static_cast<u64>(width));
}

namespace shot_detail {

inline void put16(u8* p, u16 value) {
    p[0] = static_cast<u8>(value);
    p[1] = static_cast<u8>(value >> 8);
}

inline void put32(u8* p, u32 value) {
    for (u32 i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(value >> (8 * i));
    }
}

inline bool rows_equal(const u32* a, const u32* b, u32 width) {
    for (u32 i = 0; i < width; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

inline u32 equal_run(const u32* row, u32 at, u32 width) {
    const u32 left = width - at;
    const u32 limit = left < kShotRunMax ? left : kShotRunMax;
    u32 n = 1;
    while (n < limit && row[at + n] == row[at]) {
        ++n;
    }
    return n;
}

inline u32 literal_run(const u32* row, u32 at, u32 width) {
    u32 n = 0;
    while (n < kShotRunMax && n < width - at) {
        const u32 p = at + n;
        if (width - p >= 3 && row[p] == row[p + 1] && row[p + 1] == row[p + 2]) {
            break;
        }
        ++n;
    }
    return n;
}

template <typename Run>
inline void for_each_run(const u32* row, u32 width, Run run) {
    for (u32 at = 0; at < width;) {
        const u32 n = equal_run(row, at, width);
        if (n >= 3) {
            run(true, at, n);
            at += n;
        } else {
            const u32 count = literal_run(row, at, width);
            run(false, at, count);
            at += count;
        }
    }
}

// The bytes of the RUNS runs, tag not counted.
inline usize runs_size(const u32* row, u32 width) {
    usize bytes = 0;
    for_each_run(row, width, [&](bool repeat, u32, u32 count) {
        bytes += repeat ? usize{6} : 2 + 4 * static_cast<usize>(count);
    });
    return bytes;
}

inline void write_runs(const u32* row, u32 width, u8* out) {
    u8* p = out;
    for_each_run(row, width, [&](bool repeat, u32 first, u32 count) {
        if (repeat) {
            put16(p, static_cast<u16>(0x8000 | (count - 1)));
            put32(p + 2, row[first]);
            p += 6;
        } else {
            put16(p, static_cast<u16>(count - 1));
            for (u32 i = 0; i < count; ++i) {
                put32(p + 2 + 4 * static_cast<usize>(i), row[first + i]);
            }
            p += 2 + 4 * static_cast<usize>(count);
        }
    });
}

}

// A row is a tag byte and its body: SAME has none, RAW has width 4-byte
// little-endian pixels, RUNS has 2-byte little-endian run headers with count
// minus one; the high bit holds one pixel repeated 3 to kShotRunMax times, a
// clear high bit holds 1 to kShotRunMax literal pixels.
//
// row holds width pixels masked by the caller with 0x00FFFFFF: the byte after
// the three colour bytes is not part of the picture, and the encoder does not
// mask. above is the previous row of the picture, or nullptr for row 0. The
// bytes written never exceed 1 + 4 * width, and nothing is allocated.
inline usize encode_shot_row(const u32* row, const u32* above, u32 width, u8* out) {
    if (above != nullptr && shot_detail::rows_equal(row, above, width)) {
        out[0] = kShotRowSame;
        return 1;
    }
    const usize raw = 1 + 4 * static_cast<usize>(width);
    const usize runs = 1 + shot_detail::runs_size(row, width);
    if (runs < raw) {
        out[0] = kShotRowRuns;
        shot_detail::write_runs(row, width, out + 1);
        return runs;
    }
    out[0] = kShotRowRaw;
    for (u32 i = 0; i < width; ++i) {
        shot_detail::put32(out + 1 + 4 * static_cast<usize>(i), row[i]);
    }
    return raw;
}

}
