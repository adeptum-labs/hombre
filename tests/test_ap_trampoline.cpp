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

#include "ap_trampoline.hpp"
#include "check.hpp"

#include <cstddef>
#include <cstring>

using namespace hombre;

// The startup code reads the parameter block at these offsets, so their
// layout is part of the interface.
static_assert(kApTrampolinePages == 4);
static_assert(offsetof(ApTrampolineParams, stack_top) == 0x00);
static_assert(offsetof(ApTrampolineParams, per_cpu) == 0x08);
static_assert(offsetof(ApTrampolineParams, kernel_cr3) == 0x10);
static_assert(offsetof(ApTrampolineParams, apic_id) == 0x18);
static_assert(offsetof(ApTrampolineParams, alive) == 0x1C);
static_assert(offsetof(ApTrampolineParams, cr0) == 0x20);
static_assert(offsetof(ApTrampolineParams, cr4) == 0x28);
static_assert(offsetof(ApTrampolineParams, efer) == 0x30);
static_assert(offsetof(ApTrampolineParams, pat) == 0x38);

namespace {

constexpr u64 kPhys = 0x90000;
constexpr u64 kTableFlags = Present | Writable;

alignas(4096) u8 pages[kApTrampolineBytes];
u64 kernel_pml4[512];

u64 load_u64(const u8* at) {
    u64 value = 0;
    std::memcpy(&value, at, sizeof value);
    return value;
}

void builds_the_temporary_tables() {
    std::memset(pages, 0xA5, sizeof pages);
    for (u32 i = 0; i < 512; ++i) {
        kernel_pml4[i] = 0x1000 + static_cast<u64>(i) * 0x1000;
    }
    // Entries the temporary root must not inherit.
    kernel_pml4[0] = 0xBAD000;
    kernel_pml4[255] = 0xBAD100;

    ap_trampoline_build_tables(pages, kPhys, kernel_pml4);

    const u64* pml4 = reinterpret_cast<const u64*>(pages + kApTrampolinePageBytes);
    const u64* pdpt = reinterpret_cast<const u64*>(pages + 2 * kApTrampolinePageBytes);
    const u64* pd = reinterpret_cast<const u64*>(pages + 3 * kApTrampolinePageBytes);

    // Page 0 is the code, page 2 the PDPT and page 3 the PD.
    CHECK_EQ(pml4[0], (kPhys + 2 * kApTrampolinePageBytes) | kTableFlags);
    for (u32 i = 1; i < 256; ++i) {
        CHECK_EQ(pml4[i], 0ull);
    }
    for (u32 i = 256; i < 512; ++i) {
        CHECK_EQ(pml4[i], kernel_pml4[i]);
    }

    CHECK_EQ(pdpt[0], (kPhys + 3 * kApTrampolinePageBytes) | kTableFlags);
    for (u32 i = 1; i < 512; ++i) {
        CHECK_EQ(pdpt[i], 0ull);
    }

    // A present, writable 2 MiB page at physical 0.
    CHECK_EQ(pd[0], kTableFlags | 0x80ull);
    for (u32 i = 1; i < 512; ++i) {
        CHECK_EQ(pd[i], 0ull);
    }
}

void writes_the_gdt() {
    std::memset(pages, 0x5A, sizeof pages);
    ap_trampoline_build_gdt(pages);

    const u64* gdt = reinterpret_cast<const u64*>(pages + kApTrampolineGdtOffset);
    CHECK_EQ(gdt[0], 0ull);
    CHECK_EQ(gdt[1], 0x00CF9A000000FFFFull);  // 32-bit code, base 0, 4 GiB limit
    CHECK_EQ(gdt[2], 0x00CF92000000FFFFull);  // flat data
    CHECK_EQ(gdt[3], 0x00AF9A000000FFFFull);  // 64-bit code
}

void fills_the_parameter_block() {
    std::memset(pages, 0, sizeof pages);
    ApTrampolineParams values{};
    values.stack_top = 0x1122334455667788ull;
    values.per_cpu = 0xFFFF800000123456ull;
    values.kernel_cr3 = 0x1ABCD000ull;
    values.apic_id = 0x2A;
    values.alive = 1;
    values.cr0 = 0x80000033ull;
    values.cr4 = 0x00000020ull;
    values.efer = 0xD01ull;
    values.pat = 0x0007040600070406ull;

    ap_trampoline_fill(pages, values);

    const u8* params = pages + kApTrampolineParamOffset;
    CHECK_EQ(load_u64(params + 0x00), values.stack_top);
    CHECK_EQ(load_u64(params + 0x08), values.per_cpu);
    CHECK_EQ(load_u64(params + 0x10), values.kernel_cr3);
    CHECK_EQ(load_u64(params + 0x18) & 0xFFFFFFFFull, u64{values.apic_id});
    CHECK_EQ(load_u64(params + 0x1C) & 0xFFFFFFFFull, 0ull);
    CHECK_EQ(load_u64(params + 0x20), values.cr0);
    CHECK_EQ(load_u64(params + 0x28), values.cr4);
    CHECK_EQ(load_u64(params + 0x30), values.efer);
    CHECK_EQ(load_u64(params + 0x38), values.pat);

    CHECK_EQ(ap_trampoline_params(pages).apic_id, values.apic_id);
    CHECK_EQ(ap_trampoline_params(pages).alive, 0u);
}

void sipi_vector_names_the_page() {
    CHECK_EQ(ap_trampoline_sipi_vector(0x90000), 0x90u);
    CHECK_EQ(ap_trampoline_sipi_vector(0x1000), 1u);
    CHECK_EQ(ap_trampoline_sipi_vector(0x9F000), 0x9Fu);

    CHECK(ap_trampoline_usable(0x90000));
    CHECK(ap_trampoline_usable(0x9F000));
    CHECK(ap_trampoline_usable(0xFC000));
    CHECK(!ap_trampoline_usable(0));
    CHECK(!ap_trampoline_usable(0x90100));
    CHECK(!ap_trampoline_usable(0xFD000));
}

}

int main() {
    builds_the_temporary_tables();
    writes_the_gdt();
    fills_the_parameter_block();
    sipi_vector_names_the_page();
    return check::finish("test_ap_trampoline");
}
