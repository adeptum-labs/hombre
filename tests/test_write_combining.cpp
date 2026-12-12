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

#include "check.hpp"
#include "write_combining.hpp"

#include <cstring>

using namespace hombre;

namespace {

constexpr u64 kMiB = u64{1} << 20;
constexpr u64 kPowerOnPat = 0x0007040600070406ull;

// Entry 1 becomes write-combining; the other seven keep their types.
void the_table_gets_write_combining_in_entry_one() {
    CHECK_EQ(pat_with_write_combining(kPowerOnPat), 0x0007040600070106ull);
    CHECK_EQ(pat_with_write_combining(~u64{0}), 0xFFFFFFFFFFFF01FFull);
    CHECK_EQ(pat_with_write_combining(pat_with_write_combining(kPowerOnPat)),
             pat_with_write_combining(kPowerOnPat));
}

// Where the tests' loader put the kernel window.
constexpr u64 kWindow = 0x2000000;

const char* verdict(u64 phys, u64 bytes, const MemoryRegion* regions, u32 count,
                    PhysRange& range) {
    return framebuffer_stays_uncombined(phys, bytes, regions, count, kWindow, range);
}

// A framebuffer at the start of a device window gets its whole 2 MiB pages.
void an_aligned_framebuffer_gets_its_whole_pages() {
    const MemoryRegion regions[] = {
        {0, 0x80000, MemType::Usable, 0},
        {0xFEC00000, 1, MemType::Mmio, 0},
        {0xC0000000, 0x1000, MemType::Mmio, 0},
    };
    PhysRange range;
    CHECK(verdict(0xC0000000, 1920ull * 1080 * 4, regions, 3, range) == nullptr);
    CHECK_EQ(range.start, 0xC0000000ull);
    CHECK_EQ(range.end, 0xC0000000ull + 8 * kMiB);
    CHECK(verdict(0x4000000000ull, 4 * kMiB, regions, 3, range) == nullptr);
    CHECK_EQ(range.end, 0x4000000000ull + 4 * kMiB);
}

// Anything that may share a page with other memory stays as it is.
void a_framebuffer_that_may_share_its_pages_stays_uncombined() {
    const MemoryRegion regions[] = {
        {0, 0x40000, MemType::Usable, 0},
        {0xC0800000, 0x10, MemType::Reserved, 0},
    };
    PhysRange range;
    CHECK(std::strcmp(verdict(0, 4 * kMiB, regions, 2, range), "no framebuffer") == 0);
    CHECK(std::strcmp(verdict(0xC0001000, 4 * kMiB, regions, 2, range),
                      "not on a 2 MiB boundary") == 0);
    CHECK(std::strcmp(verdict(0xC0000000, kMiB, regions, 2, range), "unusual size") == 0);
    CHECK(std::strcmp(verdict(0xFFFFFFFFFFE00000ull, 4 * kMiB, regions, 2, range),
                      "unusual size") == 0);
    CHECK(std::strcmp(verdict(kWindow, 4 * kMiB, regions, 2, range),
                      "under the kernel window") == 0);
    CHECK(std::strcmp(verdict(kWindow - 2 * kMiB, 3 * kMiB, regions, 2, range),
                      "under the kernel window") == 0);
    CHECK(std::strcmp(verdict(kWindow + kKernelWindowSize - 2 * kMiB, 4 * kMiB, regions, 2,
                              range),
                      "under the kernel window") == 0);
    // Just outside the window, the usable memory there is what rules it out.
    CHECK(std::strcmp(verdict(kWindow + kKernelWindowSize, 4 * kMiB, regions, 2, range),
                      "shares its pages with memory") == 0);
    CHECK(std::strcmp(verdict(kWindow - 4 * kMiB, 4 * kMiB, regions, 2, range),
                      "shares its pages with memory") == 0);
    // 9 MiB rounds up to 10, past the reserved region at 8 MiB; 7 MiB ends
    // where it starts.
    CHECK(std::strcmp(verdict(0xC0000000, 9 * kMiB, regions, 2, range),
                      "shares its pages with memory") == 0);
    CHECK(verdict(0xC0000000, 7 * kMiB, regions, 2, range) == nullptr);
    // A framebuffer in usable memory, as some firmware gives one.
    CHECK(std::strcmp(verdict(0x10000000, 4 * kMiB, regions, 2, range),
                      "shares its pages with memory") == 0);
}

}

int main() {
    the_table_gets_write_combining_in_entry_one();
    an_aligned_framebuffer_gets_its_whole_pages();
    a_framebuffer_that_may_share_its_pages_stays_uncombined();
    return check::finish("test_write_combining");
}
