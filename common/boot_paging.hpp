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
#include "paging.hpp"
#include "types.hpp"

namespace hombre {

// The page tables a loader hands the kernel, the same whichever firmware
// started it: physical memory identity mapped and direct mapped, the kernel
// window in the higher half, and the framebuffer when it lies above RAM.

namespace boot_paging_detail {

inline constexpr u64 page_size = 0x1000;
inline constexpr u64 large_page = 0x200000;
inline constexpr u64 gib = 1ull << 30;
inline constexpr u64 pdpt_span = 1ull << 39;
// Extra page-table pages beyond the estimate, for a memory map that grows
// between sizing the tables and building them.
inline constexpr u64 spare_table_pages = 16;

inline u64 round_down_large(u64 value) { return value & ~(large_page - 1); }

inline u64 round_up_large(u64 value) { return round_down_large(value + large_page - 1); }

// An upper bound on the PDPT and PD pages one range of `bytes` needs: a
// range that is not aligned to a table's span can touch one more table at
// each end.
inline u64 tables_for(u64 bytes) { return bytes / gib + 2 + bytes / pdpt_span + 2; }

}

// The physical ranges that get identity mapped and direct mapped:
// [0, ram_end) and, when the framebuffer lies above it, [fb_start, fb_end).
// All bounds are 2 MiB aligned.
struct BootCoverage {
    u64 ram_end;
    u64 fb_start;
    u64 fb_end;
};

// ram_end covers every region but device memory. fb_bytes is the size of
// the framebuffer at fb.phys, which is ignored when fb.phys is 0.
inline BootCoverage boot_coverage_of(const MemoryRegion* regions, u32 count,
                                     const FramebufferInfo& fb, u64 fb_bytes) {
    using namespace boot_paging_detail;

    u64 top = 0;
    for (u32 i = 0; i < count; ++i) {
        if (regions[i].type == MemType::Mmio) {
            continue;
        }
        const u64 end = regions[i].phys + regions[i].pages * page_size;
        if (end > top) {
            top = end;
        }
    }

    BootCoverage coverage{round_up_large(top), 0, 0};
    if (fb.phys != 0) {
        // Only the part above ram_end needs a mapping of its own.
        u64 start = round_down_large(fb.phys);
        const u64 end = round_up_large(fb.phys + fb_bytes);
        if (start < coverage.ram_end) {
            start = coverage.ram_end;
        }
        if (end > start) {
            coverage.fb_start = start;
            coverage.fb_end = end;
        }
    }
    return coverage;
}

// How many 4 KiB pages build_boot_page_tables may take for coverage, with
// room to spare.
inline u64 boot_table_pages_for(const BootCoverage& coverage) {
    using namespace boot_paging_detail;

    const u64 identity_and_direct =
        tables_for(coverage.ram_end) + tables_for(coverage.fb_end - coverage.fb_start);
    return 1 + 2 * identity_and_direct + tables_for(kKernelWindowSize) + spare_table_pages;
}

// Hands out the pages of one block set aside for the tables. Physical
// addresses are used as pointers, so the block must be identity mapped, or
// paging off, while the tables are built.
struct BootTableArena {
    u64 next;
    u64 end;

    static u64 alloc(void* ctx) {
        BootTableArena* arena = static_cast<BootTableArena*>(ctx);
        if (arena->next == arena->end) {
            return 0;
        }
        const u64 phys = arena->next;
        arena->next += boot_paging_detail::page_size;
        u64* page = to_ptr(nullptr, phys);
        for (u64 i = 0; i < boot_paging_detail::page_size / sizeof(u64); ++i) {
            page[i] = 0;
        }
        return phys;
    }

    static u64* to_ptr(void*, u64 phys) {
        return reinterpret_cast<u64*>(static_cast<usize>(phys));
    }

    PageAllocator allocator() { return PageAllocator{&alloc, &to_ptr, this}; }
};

// Builds the tables for coverage, with the kernel window at window_phys,
// from the arena's pages and returns the physical address of the PML4, or 0
// when the arena runs out.
inline u64 build_boot_page_tables(const BootCoverage& coverage, u64 window_phys,
                                  BootTableArena& arena) {
    PageTables tables(arena.allocator());
    if (!tables.ok()) {
        return 0;
    }

    const u64 flags = Present | Writable;
    // The identity map keeps the loader running across the switch to these
    // tables; the kernel itself only uses the direct map and its window.
    bool ok = tables.map_2m(0, 0, coverage.ram_end, flags) &&
              tables.map_2m(kDirectMapBase, 0, coverage.ram_end, flags) &&
              tables.map_2m(kKernelBase, window_phys, kKernelWindowSize, flags);
    if (ok && coverage.fb_end > coverage.fb_start) {
        const u64 bytes = coverage.fb_end - coverage.fb_start;
        ok = tables.map_2m(coverage.fb_start, coverage.fb_start, bytes, flags) &&
             tables.map_2m(kDirectMapBase + coverage.fb_start, coverage.fb_start, bytes, flags);
    }
    return ok && tables.ok() ? tables.root() : 0;
}

}
