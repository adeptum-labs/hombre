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

#include "../types.hpp"

// The screen keeps the start of the adapter's video memory; the guest's
// window maps whole 2 MiB pages of what is left.

namespace hombre::gfx {

inline constexpr u64 kVramPageBytes = 2ull << 20;

// The bytes of video memory the screen keeps to itself: those of the largest
// mode the adapter can show, at most half of the memory, rounded up to a
// page.
constexpr u64 screen_reserve(u64 vram_bytes, u64 largest_mode_bytes) {
    const u64 half = vram_bytes / 2;
    const u64 wanted = largest_mode_bytes < half ? largest_mode_bytes : half;
    return (wanted + kVramPageBytes - 1) / kVramPageBytes * kVramPageBytes;
}

// The bytes of video memory the window maps: the pages of [reserve, total).
constexpr u64 window_bytes(u64 vram_bytes, u64 reserve_bytes) {
    const u64 free = vram_bytes > reserve_bytes ? vram_bytes - reserve_bytes : 0;
    return free / kVramPageBytes * kVramPageBytes;
}

// The pages of [start, end) a window maps, at most cap bytes.
constexpr u64 window_span(u64 start, u64 end, u64 cap) {
    const u64 free = end > start ? (end - start) / kVramPageBytes * kVramPageBytes : 0;
    const u64 allowed = cap / kVramPageBytes * kVramPageBytes;
    return free < allowed ? free : allowed;
}

// The part of a window of `bytes` that fits between the end of the guest's
// RAM, at ram_bytes, and limit, in whole pages.
constexpr u64 window_fit(u64 bytes, u64 ram_bytes, u64 limit) {
    const u64 room = limit > ram_bytes ? (limit - ram_bytes) / kVramPageBytes * kVramPageBytes : 0;
    return bytes < room ? bytes : room;
}

}
