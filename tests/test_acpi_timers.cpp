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

#include "acpi_timers.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

// Above zero, which the walk reads as there being no RSDP at all.
constexpr u32 kRsdp = 0x040;
constexpr u32 kRsdt = 0x100;
constexpr u32 kXsdt = 0x200;
constexpr u32 kHpet = 0x300;
constexpr u32 kFadt = 0x400;
constexpr u32 kMadt = 0x600;

constexpr u32 kTmrValExt = 1u << 8;
constexpr u32 kHardwareReduced = 1u << 20;

// The whole physical memory the synthetic tables live in.
u8 memory[0x1000]{};

const u8* read_memory(u64 phys, u32 bytes) {
    if (bytes == 0 || phys > sizeof memory || bytes > sizeof memory - phys) {
        return nullptr;
    }
    return memory + phys;
}

void clear_memory() {
    for (u8& byte : memory) {
        byte = 0;
    }
}

void put_u32(u32 at, u32 value) {
    for (u32 i = 0; i < 4; ++i) {
        memory[at + i] = static_cast<u8>(value >> (8 * i));
    }
}

void put_u64(u32 at, u64 value) {
    for (u32 i = 0; i < 8; ++i) {
        memory[at + i] = static_cast<u8>(value >> (8 * i));
    }
}

void put_text(u32 at, const char* text, u32 length) {
    for (u32 i = 0; i < length; ++i) {
        memory[at + i] = static_cast<u8>(text[i]);
    }
}

// Puts the byte that makes the region from `from` sum to zero.
void seal(u32 checksum_at, u32 from, u32 length) {
    memory[checksum_at] = 0;
    u8 sum = 0;
    for (u32 i = from; i < from + length; ++i) {
        sum = static_cast<u8>(sum + memory[i]);
    }
    memory[checksum_at] = static_cast<u8>(0 - sum);
}

void put_header(u32 at, const char* signature, u32 length) {
    put_text(at, signature, 4);
    put_u32(at + 4, length);
    memory[at + 8] = 2;
}

void seal_table(u32 at, u32 length) {
    seal(at + 9, at, length);
}

void put_hpet(u8 space, u64 base) {
    put_header(kHpet, "HPET", 56);
    memory[kHpet + 40] = space;
    put_u64(kHpet + 44, base);
    seal_table(kHpet, 56);
}

void put_fadt(u32 length, u32 pm_block, u8 pm_len, u32 flags, u8 x_space, u64 x_address) {
    put_header(kFadt, "FACP", length);
    put_u32(kFadt + 76, pm_block);
    memory[kFadt + 91] = pm_len;
    put_u32(kFadt + 112, flags);
    if (length >= 220) {
        memory[kFadt + 208] = x_space;
        put_u64(kFadt + 212, x_address);
    }
    seal_table(kFadt, length);
}

void put_root(u32 at, const char* signature, bool extended, const u32* tables, u32 count) {
    const u32 length = 36 + (extended ? 8 : 4) * count;
    put_header(at, signature, length);
    for (u32 i = 0; i < count; ++i) {
        if (extended) {
            put_u64(at + 36 + 8 * i, tables[i]);
        } else {
            put_u32(at + 36 + 4 * i, tables[i]);
        }
    }
    seal_table(at, length);
}

void put_rsdp(u32 revision, bool extended, u32 root) {
    put_text(kRsdp, "RSD PTR ", 8);
    memory[kRsdp + 15] = static_cast<u8>(revision);
    put_u32(kRsdp + 16, root);
    if (extended) {
        put_u32(kRsdp + 20, 36);
        put_u64(kRsdp + 24, root);
    }
    seal(kRsdp + 8, kRsdp, 20);
    if (extended) {
        seal(kRsdp + 32, kRsdp, 36);
    }
}

void put_xsdt(const u32* tables, u32 count) {
    put_root(kXsdt, "XSDT", true, tables, count);
    put_rsdp(2, true, kXsdt);
}

void hpet_base_comes_from_its_table() {
    clear_memory();
    put_hpet(0, 0xFED00000);
    const u32 tables[] = {kHpet};
    put_xsdt(tables, 1);

    const AcpiTimers timers = acpi_read_timers(kRsdp, &read_memory);
    CHECK_EQ(timers.hpet_base, 0xFED00000ull);
}

void hpet_outside_memory_space_is_ignored() {
    clear_memory();
    put_hpet(1, 0xFED00000);
    const u32 tables[] = {kHpet};
    put_xsdt(tables, 1);

    CHECK_EQ(acpi_read_timers(kRsdp, &read_memory).hpet_base, 0u);
}

void pm_timer_prefers_the_extended_block() {
    clear_memory();
    put_fadt(276, 0x408, 4, kTmrValExt, 1, 0x1808);
    const u32 tables[] = {kFadt};
    put_xsdt(tables, 1);

    const AcpiTimers timers = acpi_read_timers(kRsdp, &read_memory);
    CHECK_EQ(timers.pm_timer_port, 0x1808);
    CHECK(timers.pm_timer_32bit);
}

void pm_timer_from_the_short_block() {
    clear_memory();
    put_fadt(116, 0x408, 4, 0, 0, 0);
    const u32 tables[] = {kFadt};
    put_xsdt(tables, 1);

    const AcpiTimers timers = acpi_read_timers(kRsdp, &read_memory);
    CHECK_EQ(timers.pm_timer_port, 0x408);
    CHECK(!timers.pm_timer_32bit);
}

void pm_timer_len_other_than_4_is_ignored() {
    clear_memory();
    put_fadt(116, 0x408, 2, 0, 0, 0);
    const u32 tables[] = {kFadt};
    put_xsdt(tables, 1);

    CHECK_EQ(acpi_read_timers(kRsdp, &read_memory).pm_timer_port, 0);
}

void extended_block_in_memory_falls_back() {
    clear_memory();
    put_fadt(276, 0x1808, 4, 0, 0, 0xFED00000);
    const u32 tables[] = {kFadt};
    put_xsdt(tables, 1);

    const AcpiTimers timers = acpi_read_timers(kRsdp, &read_memory);
    CHECK_EQ(timers.pm_timer_port, 0x1808);
    CHECK(!timers.pm_timer_32bit);
}

void hardware_reduced_has_no_pm_timer() {
    clear_memory();
    put_fadt(276, 0x1808, 4, kHardwareReduced, 1, 0x1808);
    const u32 tables[] = {kFadt};
    put_xsdt(tables, 1);

    CHECK_EQ(acpi_read_timers(kRsdp, &read_memory).pm_timer_port, 0);
}

void bad_checksum_hides_the_table() {
    clear_memory();
    put_hpet(0, 0xFED00000);
    memory[kHpet + 9] = static_cast<u8>(memory[kHpet + 9] ^ 0xFF);
    const u32 tables[] = {kHpet};
    put_xsdt(tables, 1);

    CHECK_EQ(acpi_read_timers(kRsdp, &read_memory).hpet_base, 0u);
}

void rsdt_only_machine_finds_both() {
    clear_memory();
    put_hpet(0, 0xFED00000);
    put_fadt(116, 0x408, 4, 0, 0, 0);
    const u32 tables[] = {kHpet, kFadt};
    put_root(kRsdt, "RSDT", false, tables, 2);
    put_rsdp(0, false, kRsdt);

    const AcpiTimers timers = acpi_read_timers(kRsdp, &read_memory);
    CHECK_EQ(timers.hpet_base, 0xFED00000ull);
    CHECK_EQ(timers.pm_timer_port, 0x408);
}

void madt_is_still_found() {
    clear_memory();
    put_header(kMadt, "APIC", 44);
    put_u32(kMadt + 36, 0xFEE00000);
    put_u32(kMadt + 40, 1);
    seal_table(kMadt, 44);
    const u32 tables[] = {kMadt};
    put_xsdt(tables, 1);

    const u8* found = acpi_detail::find_listed(kXsdt, true, &read_memory, "APIC");
    CHECK(found == memory + kMadt);
    CHECK(acpi_detail::find_madt(kXsdt, true, &read_memory) == found);
}

}

int main() {
    hpet_base_comes_from_its_table();
    hpet_outside_memory_space_is_ignored();
    pm_timer_prefers_the_extended_block();
    pm_timer_from_the_short_block();
    pm_timer_len_other_than_4_is_ignored();
    extended_block_in_memory_falls_back();
    hardware_reduced_has_no_pm_timer();
    bad_checksum_hides_the_table();
    rsdt_only_machine_finds_both();
    madt_is_still_found();
    return check::finish("test_acpi_timers");
}
