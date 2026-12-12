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
#include "elf.hpp"
#include "types.hpp"

namespace hombre {

// What a loader checks of a parsed KERNEL.ELF before it places any of it:
// where its segments go and that the kernel can reach them.

enum class KernelLayoutError : u8 {
    Ok,
    NoSegments,
    EntryOutsideSegments,
    AddressOverflow,
    NotAtKernelBase,
    BeyondKernelWindow,
};

// The page-aligned range [start, end) covering [address, address + length),
// computed without wrapping. Fails when the range does not fit below the top
// of the address space.
inline bool kernel_page_range(u64 address, u64 length, u64& start, u64& end) {
    constexpr u64 page_mask = 0xFFF;
    if (length > ~address) {
        return false;
    }
    const u64 exact_end = address + length;
    if (exact_end > ~page_mask) {
        return false;
    }
    start = address & ~page_mask;
    end = (exact_end + page_mask) & ~page_mask;
    return true;
}

inline bool kernel_entry_in_segments(const ElfImage& image) {
    for (u32 i = 0; i < image.segment_count; ++i) {
        const Segment& seg = image.segments[i];
        // vaddr <= entry first, so the subtraction cannot wrap.
        if (image.entry >= seg.vaddr && image.entry - seg.vaddr < seg.mem_size) {
            return true;
        }
    }
    return false;
}

// The kernel is only reachable through the kernel window, which maps
// kKernelBase + x to the window's physical start plus x for the first
// kKernelWindowSize bytes, so every segment must sit inside it, and the
// entry must lie in a segment.
inline KernelLayoutError check_kernel_layout(const ElfImage& image) {
    if (image.segment_count == 0) {
        return KernelLayoutError::NoSegments;
    }
    if (!kernel_entry_in_segments(image)) {
        return KernelLayoutError::EntryOutsideSegments;
    }
    for (u32 i = 0; i < image.segment_count; ++i) {
        const Segment& seg = image.segments[i];
        u64 start = 0;
        u64 end = 0;
        if (!kernel_page_range(seg.paddr, seg.mem_size, start, end)) {
            return KernelLayoutError::AddressOverflow;
        }
        if (seg.vaddr - seg.paddr != kKernelBase) {
            return KernelLayoutError::NotAtKernelBase;
        }
        if (end > kKernelWindowSize) {
            return KernelLayoutError::BeyondKernelWindow;
        }
    }
    return KernelLayoutError::Ok;
}

// The line a loader reports for a layout error.
inline const char* to_string(KernelLayoutError error) {
    switch (error) {
    case KernelLayoutError::Ok:
        return "KERNEL.ELF ok";
    case KernelLayoutError::NoSegments:
        return "KERNEL.ELF invalid: no loadable segments";
    case KernelLayoutError::EntryOutsideSegments:
        return "KERNEL.ELF invalid: entry outside loaded segments";
    case KernelLayoutError::AddressOverflow:
        return "KERNEL.ELF invalid: segment address overflow";
    case KernelLayoutError::NotAtKernelBase:
        return "KERNEL.ELF invalid: segment not at the kernel base offset";
    case KernelLayoutError::BeyondKernelWindow:
        return "KERNEL.ELF invalid: segment beyond the kernel window";
    }
    return "KERNEL.ELF invalid";
}

// The page-rounded range [start, end) the segments of a checked image
// occupy, as offsets in the kernel window; segments without memory take
// none. Both are 0 when no segment has memory.
inline void kernel_phys_span(const ElfImage& image, u64& start, u64& end) {
    start = ~0ull;
    end = 0;
    for (u32 i = 0; i < image.segment_count; ++i) {
        const Segment& seg = image.segments[i];
        if (seg.mem_size == 0) {
            continue;
        }
        u64 seg_start = 0;
        u64 seg_end = 0;
        kernel_page_range(seg.paddr, seg.mem_size, seg_start, seg_end);
        if (seg_start < start) {
            start = seg_start;
        }
        if (seg_end > end) {
            end = seg_end;
        }
    }
    if (end == 0) {
        start = 0;
    }
}

}
