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


#include "bios_memory.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

constexpr u64 kMiB = 1 << 20;

// What SeaBIOS reports for a q35 machine with 1 GiB.
void add_seabios_map(BiosMemory& memory) {
    const E820Entry entries[] = {
        {0x0, 0x9FC00, 1, 1},           {0x9FC00, 0x400, 2, 1},
        {0xF0000, 0x10000, 2, 1},       {0x100000, 0x3FEDF000, 1, 1},
        {0x3FFDF000, 0x21000, 2, 1},    {0xB0000000, 0x10000000, 2, 1},
        {0xFED1C000, 0x4000, 2, 1},     {0xFEFFC000, 0x4000, 2, 1},
        {0xFFFC0000, 0x40000, 2, 1},
    };
    for (const E820Entry& e : entries) {
        CHECK(memory.add(e));
    }
}

void region_is(const MemoryRegion& r, u64 phys, u64 bytes, MemType type) {
    CHECK_EQ(r.phys, phys);
    CHECK_EQ(r.pages * 4096, bytes);
    CHECK_EQ(r.type, type);
}

void seabios_map_is_sorted_and_page_aligned() {
    BiosMemory memory;
    add_seabios_map(memory);
    MemoryRegion out[BiosMemory::kMaxRegions];
    const u32 count = memory.build(out, BiosMemory::kMaxRegions);
    CHECK_EQ(count, 9u);
    // The usable part below 640 KiB ends at a whole page; the reserved
    // EBDA starts on one.
    region_is(out[0], 0, 0x9F000, MemType::Usable);
    region_is(out[1], 0x9F000, 0x1000, MemType::Reserved);
    region_is(out[2], 0xF0000, 0x10000, MemType::Reserved);
    region_is(out[3], 0x100000, 0x3FEDF000, MemType::Usable);
    region_is(out[4], 0x3FFDF000, 0x21000, MemType::Reserved);
    region_is(out[8], 0xFFFC0000, 0x40000, MemType::Reserved);
}

void unsorted_and_overlapping_entries_resolve_to_the_stricter_type() {
    BiosMemory memory;
    CHECK(memory.add({0x200000, 0x400000, 1, 1}));
    CHECK(memory.add({0x100000, 0x200000, 1, 1}));
    // Reserved inside usable memory wins over it.
    CHECK(memory.add({0x300000, 0x1000, 2, 1}));
    // ACPI tables, NVS overlapping reclaimable.
    CHECK(memory.add({0x700000, 0x10000, 3, 1}));
    CHECK(memory.add({0x708000, 0x10000, 4, 1}));
    MemoryRegion out[BiosMemory::kMaxRegions];
    const u32 count = memory.build(out, BiosMemory::kMaxRegions);
    CHECK_EQ(count, 5u);
    region_is(out[0], 0x100000, 0x200000, MemType::Usable);
    region_is(out[1], 0x300000, 0x1000, MemType::Reserved);
    region_is(out[2], 0x301000, 0x2FF000, MemType::Usable);
    region_is(out[3], 0x700000, 0x8000, MemType::AcpiReclaimable);
    region_is(out[4], 0x708000, 0x10000, MemType::AcpiNvs);
}

void ignored_empty_and_huge_entries() {
    BiosMemory memory;
    CHECK(memory.add({0x100000, 0x100000, 1, 0}));  // marked to be ignored
    CHECK(memory.add({0x100000, 0, 1, 1}));
    CHECK(memory.add({0x100800, 0x800, 1, 1}));  // less than a whole page
    // One that runs past the top of the address space is cut short of it,
    // as a region cannot end at 2^64.
    CHECK(memory.add({0xFFFFFFFFFFFFE000ull, 0x10000, 2, 1}));
    CHECK_EQ(memory.entry_count(), 1u);
    MemoryRegion out[4];
    const u32 count = memory.build(out, 4);
    CHECK_EQ(count, 1u);
    CHECK_EQ(out[0].phys, 0xFFFFFFFFFFFFE000ull);
    CHECK_EQ(out[0].pages, 1ull);
    CHECK_EQ(out[0].type, MemType::Reserved);
}

void claims_become_loader_memory_only_where_usable() {
    BiosMemory memory;
    add_seabios_map(memory);
    CHECK(memory.claim(0, 0x80000));
    // A claim over reserved memory leaves it reserved.
    CHECK(memory.claim(0x9E000, 0xA0000));
    CHECK(!memory.claim(0x1000, 0x1800));
    MemoryRegion out[BiosMemory::kMaxRegions];
    const u32 count = memory.build(out, BiosMemory::kMaxRegions);
    region_is(out[0], 0, 0x80000, MemType::Loader);
    region_is(out[1], 0x80000, 0x1E000, MemType::Usable);
    region_is(out[2], 0x9E000, 0x1000, MemType::Loader);
    region_is(out[3], 0x9F000, 0x1000, MemType::Reserved);
    CHECK(count > 4);
}

void allocations_avoid_claims_and_stay_in_bounds() {
    BiosMemory memory;
    add_seabios_map(memory);
    CHECK(memory.claim(0, 0x80000));
    CHECK(memory.is_free(kMiB, 8 * kMiB));
    CHECK(memory.claim(kMiB, 7 * kMiB));
    CHECK(!memory.is_free(kMiB, 8 * kMiB));
    CHECK(!memory.is_free(0x9F000, 0xA0000));
    CHECK(!memory.is_free(0x3FFDE000, 0x3FFE0000));

    // Four pages below 640 KiB, past the claimed loader area.
    CHECK_EQ(memory.allocate(4, 0x1000, 0xA0000), 0x80000ull);
    CHECK_EQ(memory.allocate(4, 0x1000, 0xA0000), 0x84000ull);
    // Above 1 MiB, past the kernel.
    CHECK_EQ(memory.allocate(16, kMiB, 1ull << 32), 7 * kMiB);
    CHECK_EQ(memory.allocate(1, kMiB, 1ull << 32), 7 * kMiB + 0x10000);
    // From 64 MiB on.
    CHECK_EQ(memory.allocate(1536, 64 * kMiB, 1ull << 32), 64 * kMiB);
    // Too large for any usable range.
    CHECK_EQ(memory.allocate(0x40000, kMiB, 1ull << 32), 0ull);
    // Nothing fits below 640 KiB that large.
    CHECK_EQ(memory.allocate(64, 0x1000, 0xA0000), 0ull);

    MemoryRegion out[BiosMemory::kMaxRegions];
    const u32 count = memory.build(out, BiosMemory::kMaxRegions);
    u64 loader = 0;
    u64 usable = 0;
    for (u32 i = 0; i < count; ++i) {
        if (out[i].type == MemType::Loader) {
            loader += out[i].pages;
        } else if (out[i].type == MemType::Usable) {
            usable += out[i].pages;
        }
        if (i > 0) {
            CHECK(out[i - 1].phys + out[i - 1].pages * 4096 <= out[i].phys);
        }
    }
    CHECK_EQ(loader, (0x80000 + 0x8000 + 6 * kMiB + 0x11000 + 1536 * 4096) / 4096ull);
    CHECK_EQ(loader + usable, (0x9F000 + 0x3FEDF000) / 4096ull);
}

void aligned_allocations_skip_to_the_next_multiple() {
    BiosMemory memory;
    add_seabios_map(memory);
    CHECK(memory.claim(0, 0x80000));
    CHECK(memory.claim(kMiB, kMiB + 0x5000));
    // The first 2 MiB multiple past the claim.
    CHECK_EQ(memory.allocate(8192, kMiB, 1ull << 32, 2 * kMiB), 2 * kMiB);
    // The pages before it are still free for unaligned allocations.
    CHECK_EQ(memory.allocate(1, kMiB, 1ull << 32), kMiB + 0x5000);
    // The next one starts past the first, at a multiple again.
    CHECK_EQ(memory.allocate(1, kMiB, 1ull << 32, 2 * kMiB), 34 * kMiB);
    // A minimum between multiples rounds up.
    CHECK_EQ(memory.allocate(1, 35 * kMiB, 1ull << 32, 2 * kMiB), 36 * kMiB);
    // An alignment that is not a power of two, or below a page, is refused.
    CHECK_EQ(memory.allocate(1, kMiB, 1ull << 32, 3 * kMiB), 0ull);
    CHECK_EQ(memory.allocate(1, kMiB, 1ull << 32, 2048), 0ull);
    // No aligned run of that size lies below the limit.
    CHECK_EQ(memory.allocate(8192, kMiB, 64 * kMiB, 32 * kMiB), 0ull);
}

void released_pages_are_handed_out_again() {
    BiosMemory memory;
    add_seabios_map(memory);
    const u64 first = memory.allocate(256, 64 * kMiB, 1ull << 32);
    CHECK_EQ(first, 64 * kMiB);
    CHECK(!memory.is_free(first, first + kMiB));
    // Only the exact bounds of a claim give it back.
    CHECK(!memory.release(first, first + 0x1000));
    CHECK(!memory.release(first + 0x1000, first + kMiB));
    CHECK(memory.release(first, first + kMiB));
    CHECK(memory.is_free(first, first + kMiB));
    CHECK(!memory.release(first, first + kMiB));
    CHECK_EQ(memory.allocate(16, 64 * kMiB, 1ull << 32), 64 * kMiB);
}

void full_tables_are_refused() {
    BiosMemory memory;
    for (u32 i = 0; i < BiosMemory::kMaxEntries; ++i) {
        CHECK(memory.add({u64{i} * 0x2000, 0x1000, i % 2 + 1, 1}));
    }
    CHECK(!memory.add({0x10000000, 0x1000, 1, 1}));
    for (u32 i = 0; i < BiosMemory::kMaxClaims; ++i) {
        CHECK(memory.claim(u64{i} * 0x2000, u64{i} * 0x2000 + 0x1000));
    }
    CHECK(!memory.claim(0x10000000, 0x10001000));
    MemoryRegion out[BiosMemory::kMaxRegions];
    CHECK(memory.build(out, BiosMemory::kMaxRegions) > 0);
    CHECK_EQ(memory.build(out, 3), 0u);
}

}

int main() {
    seabios_map_is_sorted_and_page_aligned();
    unsorted_and_overlapping_entries_resolve_to_the_stricter_type();
    ignored_empty_and_huge_entries();
    claims_become_loader_memory_only_where_usable();
    allocations_avoid_claims_and_stay_in_bounds();
    aligned_allocations_skip_to_the_next_multiple();
    released_pages_are_handed_out_again();
    full_tables_are_refused();
    return check::finish("test_bios_memory");
}
