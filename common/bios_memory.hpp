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

// The memory map of a machine started by a legacy BIOS, from what INT 15h
// E820 (or E801) reports, and the pages the BIOS loader claims from it.
//
// The BIOS may list ranges out of order, overlapping and not page aligned.
// Usable ranges are rounded inwards to whole 4 KiB pages and the others
// outwards; where ranges overlap, the more restrictive type wins
// (Reserved, then ACPI NVS, then ACPI reclaimable, then usable). A claim
// turns usable memory into Loader memory and never changes memory of
// another type. The result is sorted, without overlaps, and adjacent
// regions of one type are merged.

struct E820Entry {
    u64 base;
    u64 length;
    u32 type;
    // The ACPI 3.0 extended attributes; bit 0 clear means the entry is to
    // be ignored. A BIOS that returns 20-byte entries has none: use 1.
    u32 attributes;
};

static_assert(sizeof(E820Entry) == 24);

struct PhysClaim {
    u64 start;
    u64 end;
};

namespace bios_memory_detail {

inline constexpr u64 page_mask = 0xFFF;

inline u32 rank(MemType type) {
    switch (type) {
    case MemType::Usable:
        return 0;
    case MemType::Loader:
        return 1;
    case MemType::AcpiReclaimable:
        return 2;
    case MemType::AcpiNvs:
        return 3;
    default:
        return 4;
    }
}

inline MemType type_of(u32 e820_type) {
    switch (e820_type) {
    case 1:
        return MemType::Usable;
    case 3:
        return MemType::AcpiReclaimable;
    case 4:
        return MemType::AcpiNvs;
    default:
        return MemType::Reserved;
    }
}

}

class BiosMemory {
public:
    static constexpr u32 kMaxEntries = 128;
    static constexpr u32 kMaxClaims = 48;
    // Every range has two bounds, and the regions lie between them.
    static constexpr u32 kMaxRegions = 2 * (kMaxEntries + kMaxClaims);

    // Adds one entry as the BIOS returned it; false when the table is full.
    // Empty entries and those marked to be ignored are dropped.
    bool add(const E820Entry& entry) {
        using namespace bios_memory_detail;

        if (entry.length == 0 || (entry.attributes & 1) == 0) {
            return true;
        }
        if (entry_count_ == kMaxEntries) {
            return false;
        }
        // An entry that runs past the top of the address space is cut at it.
        u64 end = entry.length > ~entry.base ? ~0ull : entry.base + entry.length;
        u64 start = entry.base;
        const MemType type = type_of(entry.type);
        if (type == MemType::Usable) {
            start = start > ~page_mask ? ~page_mask : (start + page_mask) & ~page_mask;
            end &= ~page_mask;
        } else {
            start &= ~page_mask;
            end = end > ~page_mask ? ~page_mask : (end + page_mask) & ~page_mask;
        }
        if (end > start) {
            spans_[entry_count_++] = Span{start, end, type};
        }
        return true;
    }

    u32 entry_count() const { return entry_count_; }

    // Marks [start, end), which must be page aligned, as the loader's.
    bool claim(u64 start, u64 end) {
        if (claim_count_ == kMaxClaims || end <= start ||
            ((start | end) & bios_memory_detail::page_mask) != 0) {
            return false;
        }
        claims_[claim_count_++] = PhysClaim{start, end};
        return true;
    }

    // Gives back the pages of an earlier claim or allocation, which must be
    // named by its exact bounds; false when no claim has them.
    bool release(u64 start, u64 end) {
        for (u32 i = 0; i < claim_count_; ++i) {
            if (claims_[i].start == start && claims_[i].end == end) {
                claims_[i] = claims_[--claim_count_];
                return true;
            }
        }
        return false;
    }

    // True when every page of [start, end) is usable and unclaimed.
    bool is_free(u64 start, u64 end) {
        const u32 count = build(scratch_, kMaxRegions);
        u64 at = start;
        for (u32 i = 0; i < count && at < end; ++i) {
            const u64 r_start = scratch_[i].phys;
            const u64 r_end = r_start + scratch_[i].pages * 4096;
            if (scratch_[i].type == MemType::Usable && r_start <= at && at < r_end) {
                at = r_end;
            }
        }
        return start < end && at >= end;
    }

    // Claims and returns the lowest `pages` free pages that lie in
    // [min, limit) and start at a multiple of `align`, a power of two of at
    // least a page, or returns 0 when there are none.
    u64 allocate(u64 pages, u64 min, u64 limit, u64 align = 4096) {
        if (pages == 0 || pages > (~0ull >> 12) || align < 4096 || (align & (align - 1)) != 0) {
            return 0;
        }
        const u64 bytes = pages * 4096;
        const u32 count = build(scratch_, kMaxRegions);
        for (u32 i = 0; i < count; ++i) {
            if (scratch_[i].type != MemType::Usable) {
                continue;
            }
            u64 start = scratch_[i].phys;
            u64 end = start + scratch_[i].pages * 4096;
            if (start < min) {
                start = min;
            }
            if (start > ~(align - 1)) {
                continue;
            }
            start = (start + align - 1) & ~(align - 1);
            if (end > limit) {
                end = limit & ~bios_memory_detail::page_mask;
            }
            if (end > start && end - start >= bytes) {
                return claim(start, start + bytes) ? start : 0;
            }
        }
        return 0;
    }

    // Writes the memory map into out[0, capacity) and returns the number of
    // regions, or 0 when they do not fit.
    u32 build(MemoryRegion* out, u32 capacity) const {
        using namespace bios_memory_detail;

        u64 bounds[kMaxRegions];
        u32 bound_count = 0;
        for (u32 i = 0; i < entry_count_; ++i) {
            bound_count = insert(bounds, bound_count, spans_[i].start);
            bound_count = insert(bounds, bound_count, spans_[i].end);
        }
        for (u32 i = 0; i < claim_count_; ++i) {
            bound_count = insert(bounds, bound_count, claims_[i].start);
            bound_count = insert(bounds, bound_count, claims_[i].end);
        }

        u32 count = 0;
        for (u32 b = 0; b + 1 < bound_count; ++b) {
            const u64 start = bounds[b];
            const u64 end = bounds[b + 1];
            bool covered = false;
            MemType type = MemType::Usable;
            for (u32 i = 0; i < entry_count_; ++i) {
                if (spans_[i].start <= start && end <= spans_[i].end &&
                    (!covered || rank(spans_[i].type) > rank(type))) {
                    type = spans_[i].type;
                    covered = true;
                }
            }
            if (!covered) {
                continue;
            }
            if (type == MemType::Usable) {
                for (u32 i = 0; i < claim_count_; ++i) {
                    if (claims_[i].start <= start && end <= claims_[i].end) {
                        type = MemType::Loader;
                    }
                }
            }
            const u64 pages = (end - start) >> 12;
            if (count > 0) {
                MemoryRegion& last = out[count - 1];
                if (last.type == type && last.phys + last.pages * 4096 == start) {
                    last.pages += pages;
                    continue;
                }
            }
            if (count == capacity) {
                return 0;
            }
            out[count++] = MemoryRegion{start, pages, type, 0};
        }
        return count;
    }

private:
    struct Span {
        u64 start;
        u64 end;
        MemType type;
    };

    // Inserts value into the sorted bounds[0, count) unless it is there.
    static u32 insert(u64* bounds, u32 count, u64 value) {
        u32 at = count;
        while (at > 0 && bounds[at - 1] > value) {
            --at;
        }
        if (at > 0 && bounds[at - 1] == value) {
            return count;
        }
        for (u32 i = count; i > at; --i) {
            bounds[i] = bounds[i - 1];
        }
        bounds[at] = value;
        return count + 1;
    }

    Span spans_[kMaxEntries]{};
    u32 entry_count_ = 0;
    PhysClaim claims_[kMaxClaims]{};
    u32 claim_count_ = 0;
    MemoryRegion scratch_[kMaxRegions]{};
};

}
