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


#include "boot_paging.hpp"
#include "check.hpp"

#include <cstdint>
#include <cstdlib>

using namespace hombre;

namespace {

constexpr u64 k2M = 0x200000;
constexpr u64 kGiB = 1ull << 30;

MemoryRegion region(u64 phys, u64 bytes, MemType type) {
    return MemoryRegion{phys, bytes / 4096, type, 0};
}

// A block of page-aligned host memory whose addresses stand in for
// physical ones, as the loaders use physical addresses as pointers.
struct Block {
    u8* memory;
    u64 pages;

    explicit Block(u64 page_count)
        : memory(static_cast<u8*>(std::aligned_alloc(4096, page_count * 4096))),
          pages(page_count) {}
    ~Block() { std::free(memory); }

    BootTableArena arena() const {
        const u64 start = reinterpret_cast<std::uintptr_t>(memory);
        return BootTableArena{start, start + pages * 4096};
    }
};

bool translates_to(u64 root, BootTableArena& arena, u64 virt, u64 expected) {
    u64 phys = 0;
    return translate(root, arena.allocator(), virt, phys) && phys == expected;
}

bool is_mapped(u64 root, BootTableArena& arena, u64 virt) {
    u64 phys = 0;
    return translate(root, arena.allocator(), virt, phys);
}

void coverage_rounds_ram_up_and_skips_device_memory() {
    const MemoryRegion regions[] = {
        region(0, 0x9F000, MemType::Usable),
        region(0x100000, 0x3FF00000 - 0x100000 + 0x1000, MemType::Usable),
        region(0xFEC00000, 0x1000, MemType::Mmio),
    };
    const BootCoverage c = boot_coverage_of(regions, 3, FramebufferInfo{}, 0);
    CHECK_EQ(c.ram_end, 0x40000000ull);
    CHECK_EQ(c.fb_start, 0ull);
    CHECK_EQ(c.fb_end, 0ull);
}

void coverage_counts_reserved_memory() {
    // A BIOS lists its ROM as reserved below 4 GiB; the ACPI tables may lie
    // in such memory, so it is mapped too.
    const MemoryRegion regions[] = {
        region(0x100000, 0x1000000, MemType::Usable),
        region(0xFFFC0000, 0x40000, MemType::Reserved),
    };
    const BootCoverage c = boot_coverage_of(regions, 2, FramebufferInfo{}, 0);
    CHECK_EQ(c.ram_end, 4 * kGiB);
}

void framebuffer_above_ram_gets_its_own_range() {
    const MemoryRegion regions[] = {region(0, 64 << 20, MemType::Usable)};
    FramebufferInfo fb{};
    fb.phys = 0xC0100000;
    const BootCoverage c = boot_coverage_of(regions, 1, fb, 0x300000);
    CHECK_EQ(c.ram_end, u64{64} << 20);
    CHECK_EQ(c.fb_start, 0xC0000000ull);
    CHECK_EQ(c.fb_end, 0xC0400000ull);
}

void framebuffer_inside_ram_needs_nothing_more() {
    const MemoryRegion regions[] = {region(0, 2 * kGiB, MemType::Usable)};
    FramebufferInfo fb{};
    fb.phys = 0x80000000 - 0x100000;
    BootCoverage c = boot_coverage_of(regions, 1, fb, 0x100000);
    CHECK_EQ(c.fb_end, 0ull);
    // Straddling the end of RAM, only the part above it is added.
    c = boot_coverage_of(regions, 1, fb, 0x300000);
    CHECK_EQ(c.fb_start, 2 * kGiB);
    CHECK_EQ(c.fb_end, 2 * kGiB + k2M);
}

void tables_fit_their_estimate_and_map_every_range() {
    const MemoryRegion regions[] = {
        region(0, 0x9F000, MemType::Usable),
        region(0x100000, 3 * kGiB, MemType::Usable),
        region(0xFFFC0000, 0x40000, MemType::Reserved),
    };
    FramebufferInfo fb{};
    fb.phys = 0xE000000000ull;
    const BootCoverage c = boot_coverage_of(regions, 3, fb, 8 << 20);
    const u64 pages = boot_table_pages_for(c);
    Block block(pages);
    BootTableArena arena = block.arena();
    const u64 window = 0x7C000000;
    const u64 root = build_boot_page_tables(c, window, arena);
    CHECK(root != 0);
    CHECK(arena.next <= arena.end);

    CHECK(translates_to(root, arena, 0x7C00, 0x7C00));
    CHECK(translates_to(root, arena, 4 * kGiB - 1, 4 * kGiB - 1));
    CHECK(!is_mapped(root, arena, 4 * kGiB));
    CHECK(translates_to(root, arena, kDirectMapBase + 0x123456, 0x123456));
    CHECK(translates_to(root, arena, kDirectMapBase + 4 * kGiB - 1, 4 * kGiB - 1));
    CHECK(translates_to(root, arena, kKernelBase, window));
    CHECK(translates_to(root, arena, kKernelBase + 0x100000, window + 0x100000));
    CHECK(translates_to(root, arena, kKernelBase + kKernelWindowSize - 1,
                        window + kKernelWindowSize - 1));
    CHECK(!is_mapped(root, arena, kKernelBase + kKernelWindowSize));
    CHECK(translates_to(root, arena, 0xE000000000ull + 0x1234, 0xE000000000ull + 0x1234));
    CHECK(translates_to(root, arena, kDirectMapBase + 0xE000000000ull + (8 << 20) - 1,
                        0xE000000000ull + (8 << 20) - 1));
    CHECK(!is_mapped(root, arena, 0xE000000000ull + (8 << 20)));
}

void tables_fail_when_the_arena_runs_out() {
    const MemoryRegion regions[] = {region(0, 4 * kGiB, MemType::Usable)};
    const BootCoverage c = boot_coverage_of(regions, 1, FramebufferInfo{}, 0);
    Block block(4);
    BootTableArena arena = block.arena();
    CHECK_EQ(build_boot_page_tables(c, 0x200000, arena), 0ull);
    CHECK_EQ(arena.next, arena.end);
}

void arena_hands_out_zeroed_pages_in_order() {
    Block block(2);
    for (u64 i = 0; i < 2 * 4096; ++i) {
        block.memory[i] = 0xAA;
    }
    BootTableArena arena = block.arena();
    const u64 first = BootTableArena::alloc(&arena);
    const u64 second = BootTableArena::alloc(&arena);
    CHECK_EQ(first, reinterpret_cast<std::uintptr_t>(block.memory));
    CHECK_EQ(second, first + 4096);
    CHECK_EQ(BootTableArena::alloc(&arena), 0ull);
    for (u64 i = 0; i < 2 * 4096; ++i) {
        CHECK_EQ(block.memory[i], 0u);
    }
}

}

int main() {
    coverage_rounds_ram_up_and_skips_device_memory();
    coverage_counts_reserved_memory();
    framebuffer_above_ram_gets_its_own_range();
    framebuffer_inside_ram_needs_nothing_more();
    tables_fit_their_estimate_and_map_every_range();
    tables_fail_when_the_arena_runs_out();
    arena_hands_out_zeroed_pages_in_order();
    return check::finish("test_boot_paging");
}
