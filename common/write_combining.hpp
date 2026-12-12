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

// Write-combining for a display adapter's video memory: the processor
// gathers the writes to it and sends them on in bursts, where uncached
// memory takes each write alone. The page attribute table names the memory
// type of the pages whose entries select it; entry 1, which a page selects
// with PWT alone, is made write-combining, and the framebuffer's and the
// MMIO window's video memory mappings select it.

inline constexpr u32 kPatEntryBits = 8;
inline constexpr u64 kPatWriteCombining = 0x01;

constexpr u64 pat_with_write_combining(u64 pat) {
    return (pat & ~(u64{0xFF} << kPatEntryBits)) | kPatWriteCombining << kPatEntryBits;
}

// Physical memory from start to end, excluded; empty when they are equal.
struct PhysRange {
    u64 start = 0;
    u64 end = 0;

    bool empty() const { return start >= end; }
};

// Why a framebuffer stays as it is mapped, or nullptr when the 2 MiB pages
// of range may be made write-combining. Those pages hold the framebuffer
// and nothing else when it starts on a 2 MiB boundary and is larger than
// 1 MiB: the device memory window holding it is a power of two in size,
// aligned to its size, so at least 2 MiB long and ending on a 2 MiB
// boundary itself. No memory the firmware describes as anything but device
// memory may lie in them, nor the memory under the kernel's own window at
// `window`, which another mapping caches.
inline const char* framebuffer_stays_uncombined(u64 phys, u64 bytes,
                                                const MemoryRegion* regions, u32 count,
                                                u64 window, PhysRange& range) {
    constexpr u64 kLargePage = u64{2} << 20;
    constexpr u64 kSmallestWindow = u64{1} << 20;
    if (phys == 0 || bytes == 0) {
        return "no framebuffer";
    }
    if ((phys & (kLargePage - 1)) != 0) {
        return "not on a 2 MiB boundary";
    }
    const u64 room = ~phys;
    if (bytes <= kSmallestWindow || room < kLargePage || bytes > room - kLargePage) {
        return "unusual size";
    }
    range = PhysRange{phys, (phys + bytes + kLargePage - 1) & ~(kLargePage - 1)};
    if (range.start < window + kKernelWindowSize && window < range.end) {
        return "under the kernel window";
    }
    for (u32 i = 0; i < count; ++i) {
        const u64 start = regions[i].phys;
        const u64 end = start + regions[i].pages * 4096;
        if (regions[i].type != MemType::Mmio && start < range.end && range.start < end) {
            return "shares its pages with memory";
        }
    }
    return nullptr;
}

}
