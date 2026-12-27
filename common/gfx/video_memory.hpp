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
#include "vram_heap.hpp"

// What graphics.library knows of the guest's window onto the adapter's
// video memory. alloc gives the guest address of bytes in it, aligned to
// kVideoAlignment, or 0; free gives one of its own back; contains tells an
// address of the window from exec's memory; usage tells how full it is. With
// no functions, every pixel stays in RAM.

namespace hombre::gfx {

inline constexpr u32 kVideoAlignment = 64;

// The guest address of the window, its bytes, those that are free and the
// most of them in one piece.
struct VideoMemoryUsage {
    u32 base = 0;
    u32 total = 0;
    u32 free = 0;
    u32 largest = 0;
};

struct VideoMemory {
    void* ctx = nullptr;
    u32 (*alloc)(void* ctx, u32 bytes, VramHeap::Kind kind) = nullptr;
    void (*free)(void* ctx, u32 address) = nullptr;
    bool (*contains)(void* ctx, u32 address) = nullptr;
    VideoMemoryUsage (*usage)(void* ctx) = nullptr;
};

}
