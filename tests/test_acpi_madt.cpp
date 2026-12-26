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

#include "acpi_processors.hpp"
#include "check.hpp"
#include "failing_memory.hpp"

using namespace hombre;

namespace {

// Above zero, which the walk reads as there being no RSDP at all.
constexpr u32 kRsdp = 0x040;
constexpr u32 kRsdt = 0x100;
constexpr u32 kXsdt = 0x200;
constexpr u32 kMadt = 0x300;

// The whole physical memory the synthetic tables live in.
u8 memory[0x14000]{};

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

u32 put_local_apic(u32 at, u32 processor_id, u32 apic_id, u32 flags) {
    memory[at] = 0;
    memory[at + 1] = 8;
    memory[at + 2] = static_cast<u8>(processor_id);
    memory[at + 3] = static_cast<u8>(apic_id);
    put_u32(at + 4, flags);
    return 8;
}

u32 put_x2_apic(u32 at, u32 apic_id, u32 flags, u32 uid) {
    memory[at] = 9;
    memory[at + 1] = 16;
    put_u32(at + 4, apic_id);
    put_u32(at + 8, flags);
    put_u32(at + 12, uid);
    return 16;
}

// An empty MADT, whose entries the caller appends; returns where they start.
u32 open_madt() {
    put_header(kMadt, "APIC", 0);
    put_u32(kMadt + 36, 0xFEE00000);
    put_u32(kMadt + 40, 1);
    return kMadt + 44;
}

void close_madt(u32 entries_end) {
    const u32 length = entries_end - kMadt;
    put_u32(kMadt + 4, length);
    seal_table(kMadt, length);
}

void put_root(u32 at, const char* signature, bool extended, u32 madt) {
    const u32 length = 36 + (extended ? 8 : 4);
    put_header(at, signature, length);
    if (extended) {
        put_u64(at + 36, madt);
    } else {
        put_u32(at + 36, madt);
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

void xsdt_lists_both_entry_kinds() {
    clear_memory();
    u32 at = open_madt();
    at += put_local_apic(at, 0, 0, 1);
    at += put_x2_apic(at, 4, 3, 4);
    at += put_local_apic(at, 1, 1, 0);
    at += put_local_apic(at, 2, 2, 2);
    close_madt(at);
    put_root(kXsdt, "XSDT", true, kMadt);
    put_rsdp(2, true, kXsdt);

    const AcpiProcessorList list = acpi_read_processors(kRsdp, &read_memory);
    CHECK_EQ(list.count(), 3u);
    CHECK_EQ(list.processors[0].apic_id, 0u);
    CHECK_EQ(list.processors[1].apic_id, 4u);
    CHECK_EQ(list.processors[2].apic_id, 2u);
}

void rsdt_lists_processors() {
    clear_memory();
    u32 at = open_madt();
    at += put_local_apic(at, 0, 0, 1);
    at += put_local_apic(at, 1, 9, 1);
    close_madt(at);
    put_root(kRsdt, "RSDT", false, kMadt);
    put_rsdp(1, false, kRsdt);

    const AcpiProcessorList list = acpi_read_processors(kRsdp, &read_memory);
    CHECK_EQ(list.count(), 2u);
    CHECK_EQ(list.processors[0].apic_id, 0u);
    CHECK_EQ(list.processors[1].apic_id, 9u);
}

// An RSDP of revision 2 or later that names both roots, the RSDT at
// offset 16 and the XSDT at offset 24.
void put_rsdp_both(u32 rsdt, u64 xsdt) {
    put_text(kRsdp, "RSD PTR ", 8);
    memory[kRsdp + 15] = 2;
    put_u32(kRsdp + 16, rsdt);
    put_u32(kRsdp + 20, 36);
    put_u64(kRsdp + 24, xsdt);
    seal(kRsdp + 8, kRsdp, 20);
    seal(kRsdp + 32, kRsdp, 36);
}

// One processor with APIC id 5 in a MADT that both roots list.
void put_tables_for_fallback() {
    clear_memory();
    u32 at = open_madt();
    at += put_local_apic(at, 0, 5, 1);
    close_madt(at);
    put_root(kRsdt, "RSDT", false, kMadt);
    put_root(kXsdt, "XSDT", true, kMadt);
}

void revision_0_reads_the_rsdt() {
    put_tables_for_fallback();
    put_rsdp(0, false, kRsdt);
    const AcpiProcessorList list = acpi_read_processors(kRsdp, &read_memory);
    CHECK_EQ(list.count(), 1u);
    CHECK_EQ(list.processors[0].apic_id, 5u);
}

void rsdt_stands_in_for_a_missing_or_broken_xsdt() {
    // No XSDT address.
    put_tables_for_fallback();
    put_rsdp_both(kRsdt, 0);
    CHECK_EQ(acpi_read_processors(kRsdp, &read_memory).count(), 1u);

    // The extended part of the RSDP fails its checksum.
    put_tables_for_fallback();
    put_rsdp_both(kRsdt, kXsdt);
    memory[kRsdp + 32] = static_cast<u8>(memory[kRsdp + 32] ^ 1);
    CHECK_EQ(acpi_read_processors(kRsdp, &read_memory).count(), 1u);

    // The XSDT fails its checksum.
    put_tables_for_fallback();
    put_rsdp_both(kRsdt, kXsdt);
    memory[kXsdt + 9] = static_cast<u8>(memory[kXsdt + 9] ^ 1);
    CHECK_EQ(acpi_read_processors(kRsdp, &read_memory).count(), 1u);

    // The XSDT points at something other than a MADT.
    put_tables_for_fallback();
    put_root(kXsdt, "XSDT", true, kRsdt);
    put_rsdp_both(kRsdt, kXsdt);
    CHECK_EQ(acpi_read_processors(kRsdp, &read_memory).count(), 1u);

    // Neither root is valid.
    put_tables_for_fallback();
    put_rsdp_both(0, 0);
    CHECK_EQ(acpi_read_processors(kRsdp, &read_memory).count(), 0u);
}

void bad_checksum_gives_empty_list() {
    clear_memory();
    u32 at = open_madt();
    at += put_local_apic(at, 0, 0, 1);
    close_madt(at);
    memory[kMadt + 9] = static_cast<u8>(memory[kMadt + 9] ^ 0xFF);
    put_root(kXsdt, "XSDT", true, kMadt);
    put_rsdp(2, true, kXsdt);

    CHECK_EQ(acpi_read_processors(kRsdp, &read_memory).count(), 0u);
}

void truncated_entry_ends_the_walk() {
    clear_memory();
    u32 at = open_madt();
    at += put_local_apic(at, 0, 7, 1);
    memory[at] = 0;
    memory[at + 1] = 16;
    close_madt(at + 2);
    put_root(kXsdt, "XSDT", true, kMadt);
    put_rsdp(2, true, kXsdt);

    const AcpiProcessorList list = acpi_read_processors(kRsdp, &read_memory);
    CHECK_EQ(list.count(), 1u);
    CHECK_EQ(list.processors[0].apic_id, 7u);
}

void no_madt_gives_empty_list() {
    clear_memory();
    put_header(kMadt, "FACP", 36);
    seal_table(kMadt, 36);
    put_root(kXsdt, "XSDT", true, kMadt);
    put_rsdp(2, true, kXsdt);

    CHECK_EQ(acpi_read_processors(kRsdp, &read_memory).count(), 0u);
}

void entries_keep_flags_and_uid() {
    clear_memory();
    u32 at = open_madt();
    at += put_local_apic(at, 0x21, 0x31, 1);
    at += put_x2_apic(at, 0x41, 2, 0x51);
    close_madt(at);
    put_root(kXsdt, "XSDT", true, kMadt);
    put_rsdp(2, true, kXsdt);

    const AcpiProcessorList list = acpi_read_processors(kRsdp, &read_memory);
    CHECK_EQ(list.count(), 2u);
    CHECK_EQ(acpi_count_processors(kRsdp, &read_memory).total, 2u);
    CHECK_EQ(acpi_count_processors(kRsdp, &read_memory).enabled, 1u);
    CHECK_EQ(list.processors[0].apic_id, 0x31u);
    CHECK_EQ(list.processors[0].flags, 1u);
    CHECK_EQ(list.processors[0].uid, 0x21u);
    CHECK(acpi_processor_enabled(list.processors[0]));
    CHECK_EQ(list.processors[1].apic_id, 0x41u);
    CHECK_EQ(list.processors[1].flags, 2u);
    CHECK_EQ(list.processors[1].uid, 0x51u);
    CHECK(!acpi_processor_enabled(list.processors[1]));
}

void totals_count_disabled_processors() {
    clear_memory();
    u32 at = open_madt();
    at += put_local_apic(at, 0, 1, 1);
    at += put_local_apic(at, 1, 2, 0);
    at += put_local_apic(at, 2, 3, 2);
    close_madt(at);
    put_root(kXsdt, "XSDT", true, kMadt);
    put_rsdp(2, true, kXsdt);

    const AcpiProcessorList list = acpi_read_processors(kRsdp, &read_memory);
    CHECK_EQ(list.count(), 2u);
    CHECK_EQ(acpi_count_processors(kRsdp, &read_memory).total, 3u);
    CHECK_EQ(acpi_count_processors(kRsdp, &read_memory).enabled, 1u);
}

void duplicate_apic_ids_keep_the_first() {
    clear_memory();
    u32 at = open_madt();
    at += put_local_apic(at, 1, 7, 1);
    at += put_local_apic(at, 2, 7, 3);
    at += put_x2_apic(at, 7, 1, 9);
    at += put_local_apic(at, 3, 8, 1);
    close_madt(at);
    put_root(kXsdt, "XSDT", true, kMadt);
    put_rsdp(2, true, kXsdt);

    const AcpiProcessorList list = acpi_read_processors(kRsdp, &read_memory);
    CHECK_EQ(list.count(), 2u);
    CHECK_EQ(list.processors[0].apic_id, 7u);
    CHECK_EQ(list.processors[0].uid, 1u);
    CHECK_EQ(list.processors[0].flags, 1u);
    CHECK_EQ(list.processors[1].apic_id, 8u);
}

void absent_apic_ids_are_skipped() {
    clear_memory();
    u32 at = open_madt();
    at += put_local_apic(at, 0, 0xFF, 1);
    at += put_x2_apic(at, 0xFFFFFFFF, 1, 0);
    at += put_local_apic(at, 1, 0, 1);
    close_madt(at);
    put_root(kXsdt, "XSDT", true, kMadt);
    put_rsdp(2, true, kXsdt);

    const AcpiProcessorList list = acpi_read_processors(kRsdp, &read_memory);
    CHECK_EQ(list.count(), 1u);
    CHECK_EQ(list.processors[0].apic_id, 0u);
}

// A processor past the 254th has no 8-bit APIC id, and a machine of thousands
// has a MADT longer than 64 KiB. The list holds them all.
void every_processor_of_a_large_machine_is_listed() {
    constexpr u32 kSmall = 254;
    constexpr u32 kProcessors = 5000;
    clear_memory();
    u32 at = open_madt();
    for (u32 i = 0; i < kProcessors; ++i) {
        at += i < kSmall ? put_local_apic(at, i & 0xFF, i, 1) : put_x2_apic(at, 2 * i, 1, i);
    }
    close_madt(at);
    CHECK(at - kMadt > 0x10000);
    put_root(kXsdt, "XSDT", true, kMadt);
    put_rsdp(2, true, kXsdt);

    const AcpiProcessorList list = acpi_read_processors(kRsdp, &read_memory);
    CHECK_EQ(list.count(), kProcessors);
    CHECK_EQ(list.lost, 0u);
    CHECK_EQ(list.processors[kSmall - 1].apic_id, kSmall - 1);
    CHECK_EQ(list.processors[kSmall].apic_id, 2 * kSmall);
    CHECK_EQ(list.processors[kProcessors - 1].apic_id, 2 * (kProcessors - 1));
    CHECK_EQ(acpi_count_processors(kRsdp, &read_memory).total, kProcessors);
    CHECK_EQ(acpi_count_processors(kRsdp, &read_memory).enabled, kProcessors);
}

// Those there is no memory to list are counted; the others stand.
void processors_without_memory_are_counted() {
    clear_memory();
    u32 at = open_madt();
    for (u32 i = 0; i < 20; ++i) {
        at += put_local_apic(at, i, i, 1);
    }
    close_madt(at);
    put_root(kXsdt, "XSDT", true, kMadt);
    put_rsdp(2, true, kXsdt);

    const FailingMemory one_block(1);
    const AcpiProcessorList list = acpi_read_processors(kRsdp, &read_memory);
    CHECK(list.count() != 0);
    CHECK_EQ(list.count() + list.lost, 20u);
    CHECK_EQ(list.processors[0].apic_id, 0u);
}

}  // namespace

int main() {
    xsdt_lists_both_entry_kinds();
    rsdt_lists_processors();
    revision_0_reads_the_rsdt();
    rsdt_stands_in_for_a_missing_or_broken_xsdt();
    bad_checksum_gives_empty_list();
    truncated_entry_ends_the_walk();
    no_madt_gives_empty_list();
    entries_keep_flags_and_uid();
    totals_count_disabled_processors();
    duplicate_apic_ids_keep_the_first();
    absent_apic_ids_are_skipped();
    every_processor_of_a_large_machine_is_listed();
    processors_without_memory_are_counted();
    return check::finish("test_acpi_madt");
}
