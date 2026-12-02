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


#include "bios_rsdp.hpp"
#include "check.hpp"

#include <cstring>
#include <vector>

using namespace hombre;

namespace {

// The first MiB of physical memory.
std::vector<u8> memory;

const u8* read(u64 phys, u32 bytes) {
    if (phys > memory.size() || bytes > memory.size() - phys) {
        return nullptr;
    }
    return memory.data() + phys;
}

void reset() {
    memory.assign(1 << 20, 0);
}

void set_ebda(u32 segment) {
    memory[0x40E] = static_cast<u8>(segment);
    memory[0x40F] = static_cast<u8>(segment >> 8);
}

void fix_sum(u64 at, u32 length, u32 sum_at) {
    memory[at + sum_at] = 0;
    u8 sum = 0;
    for (u32 i = 0; i < length; ++i) {
        sum = static_cast<u8>(sum + memory[at + i]);
    }
    memory[at + sum_at] = static_cast<u8>(-sum);
}

void put_rsdp(u64 at, u8 revision) {
    std::memcpy(memory.data() + at, "RSD PTR ", 8);
    memory[at + 15] = revision;
    memory[at + 16] = 0x00;
    memory[at + 17] = 0x10;  // an RSDT address
    if (revision >= 2) {
        memory[at + 20] = 36;
        memory[at + 24] = 0x00;
        memory[at + 25] = 0x20;  // an XSDT address
    }
    fix_sum(at, 20, 8);
    if (revision >= 2) {
        fix_sum(at, 36, 32);
    }
}

void none_found_in_empty_memory() {
    reset();
    CHECK_EQ(bios_find_rsdp(&read), 0ull);
}

void finds_one_in_the_bios_area() {
    reset();
    put_rsdp(0xF5A30, 0);
    CHECK_EQ(bios_find_rsdp(&read), 0xF5A30ull);
    put_rsdp(0xFFFE0, 0);
    // The first one found in the area wins among equals.
    CHECK_EQ(bios_find_rsdp(&read), 0xF5A30ull);
}

void finds_one_in_the_ebda() {
    reset();
    set_ebda(0x9FC0);
    put_rsdp(0x9FC00 + 0x3F0, 2);
    CHECK_EQ(bios_find_rsdp(&read), 0x9FFF0ull);
    // Past the first KiB of the EBDA is not looked at.
    reset();
    set_ebda(0x9F00);
    put_rsdp(0x9F000 + 0x400, 2);
    CHECK_EQ(bios_find_rsdp(&read), 0ull);
}

void only_on_sixteen_byte_boundaries() {
    reset();
    put_rsdp(0xE0008, 0);
    CHECK_EQ(bios_find_rsdp(&read), 0ull);
}

void bad_checksums_are_skipped() {
    reset();
    put_rsdp(0xE0000, 0);
    memory[0xE0000 + 19] ^= 1;
    CHECK_EQ(bios_find_rsdp(&read), 0ull);

    reset();
    put_rsdp(0xE0000, 2);
    memory[0xE0000 + 33] ^= 1;  // only the extended checksum breaks
    CHECK_EQ(bios_find_rsdp(&read), 0ull);
}

void revision_two_is_preferred() {
    reset();
    set_ebda(0x9FC0);
    put_rsdp(0x9FC00, 0);
    put_rsdp(0xE4000, 2);
    CHECK_EQ(bios_find_rsdp(&read), 0xE4000ull);
}

void a_bogus_ebda_segment_is_ignored() {
    reset();
    set_ebda(0xF000);
    put_rsdp(0xF0000 + 0x10, 0);
    // Found by the scan of the BIOS area, not through the EBDA pointer.
    CHECK_EQ(bios_find_rsdp(&read), 0xF0010ull);
    set_ebda(0x0010);
    CHECK_EQ(bios_find_rsdp(&read), 0xF0010ull);
}

}

int main() {
    none_found_in_empty_memory();
    finds_one_in_the_bios_area();
    finds_one_in_the_ebda();
    only_on_sixteen_byte_boundaries();
    bad_checksums_are_skipped();
    revision_two_is_preferred();
    a_bogus_ebda_segment_is_ignored();
    return check::finish("test_bios_rsdp");
}
