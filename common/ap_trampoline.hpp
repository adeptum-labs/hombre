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

#include "paging.hpp"
#include "types.hpp"

namespace hombre {

// The loader leaves four pages below 1 MiB where an application processor
// can start: page 0 holds the 16-, 32- and 64-bit startup code, its GDT and
// the parameter block, and pages 1 to 3 are the temporary PML4, PDPT and PD
// that map the first 2 MiB and the kernel's upper half until the processor
// reaches kernel code.
inline constexpr u32 kApTrampolinePages = 4;
inline constexpr u32 kApTrampolinePageBytes = 0x1000;
inline constexpr u32 kApTrampolineBytes = kApTrampolinePages * kApTrampolinePageBytes;

inline constexpr u32 kApTrampolineGdtOffset = 0x600;
inline constexpr u32 kApTrampolineGdtEntries = 4;
inline constexpr u32 kApTrampolineGdtBytes = kApTrampolineGdtEntries * 8;
// The 16-bit code writes the GDT pointer and the far pointer it jumps
// through into these slots of page 0.
inline constexpr u32 kApTrampolineGdtPointerOffset = 0x620;
inline constexpr u32 kApTrampolineFarPointerOffset = 0x630;
inline constexpr u32 kApTrampolineParamOffset = 0x800;

inline constexpr u16 kApTrampolineCodeSelector32 = 0x08;
inline constexpr u16 kApTrampolineDataSelector = 0x10;
inline constexpr u16 kApTrampolineCodeSelector64 = 0x18;

// The GDT the 16-bit code loads before it leaves real mode: a null entry, a
// 32-bit code segment, a flat data segment and a 64-bit code segment.
inline constexpr u64 kApTrampolineGdt[kApTrampolineGdtEntries] = {
    0x0000000000000000ull,
    0x00CF9A000000FFFFull,
    0x00CF92000000FFFFull,
    0x00AF9A000000FFFFull,
};

// What the startup code reads from page 0 and what ap_main copies from the
// boot core. The 64-bit code loads the stack, the per-CPU pointer and the
// kernel CR3 from it, the AP writes the alive word once it runs, and the
// boot core fills in the rest.
struct ApTrampolineParams {
    u64 stack_top;
    u64 per_cpu;
    u64 kernel_cr3;
    u32 apic_id;
    u32 alive;
    u64 cr0;
    u64 cr4;
    u64 efer;
    u64 pat;
};

static_assert(sizeof(ApTrampolineParams) == 64);
static_assert(__builtin_offsetof(ApTrampolineParams, stack_top) == 0x00);
static_assert(__builtin_offsetof(ApTrampolineParams, per_cpu) == 0x08);
static_assert(__builtin_offsetof(ApTrampolineParams, kernel_cr3) == 0x10);
static_assert(__builtin_offsetof(ApTrampolineParams, apic_id) == 0x18);
static_assert(__builtin_offsetof(ApTrampolineParams, alive) == 0x1C);
static_assert(__builtin_offsetof(ApTrampolineParams, cr0) == 0x20);
static_assert(__builtin_offsetof(ApTrampolineParams, cr4) == 0x28);
static_assert(__builtin_offsetof(ApTrampolineParams, efer) == 0x30);
static_assert(__builtin_offsetof(ApTrampolineParams, pat) == 0x38);

static_assert(kApTrampolineGdtOffset + kApTrampolineGdtBytes <=
              kApTrampolineGdtPointerOffset);
static_assert(kApTrampolineGdtPointerOffset + 6 <= kApTrampolineFarPointerOffset);
static_assert(kApTrampolineFarPointerOffset + 6 <= kApTrampolineParamOffset);
static_assert(kApTrampolineParamOffset + sizeof(ApTrampolineParams) <=
              kApTrampolinePageBytes);

// The parameter block of page 0, which must be the page's start.
inline ApTrampolineParams& ap_trampoline_params(u8* page0) {
    return *reinterpret_cast<ApTrampolineParams*>(page0 + kApTrampolineParamOffset);
}

// Fills the parameter block, with the alive word cleared for the boot core
// to wait on.
inline void ap_trampoline_fill(u8* page0, const ApTrampolineParams& values) {
    ApTrampolineParams& params = ap_trampoline_params(page0);
    params = values;
    params.alive = 0;
}

// Writes the GDT that the startup code loads in real mode.
inline void ap_trampoline_build_gdt(u8* page0) {
    u64* gdt = reinterpret_cast<u64*>(page0 + kApTrampolineGdtOffset);
    for (u32 i = 0; i < kApTrampolineGdtEntries; ++i) {
        gdt[i] = kApTrampolineGdt[i];
    }
}

// Fills pages 1 to 3 with the tables the processor starts on. `phys` is the
// physical address of page 0 and `kernel_pml4` the kernel's own root table,
// whose upper entries map the kernel and the direct map.
inline void ap_trampoline_build_tables(u8* page0, u64 phys, const u64* kernel_pml4) {
    constexpr u64 table_flags = Present | Writable;
    u64* pml4 = reinterpret_cast<u64*>(page0 + kApTrampolinePageBytes);
    u64* pdpt = reinterpret_cast<u64*>(page0 + 2 * kApTrampolinePageBytes);
    u64* pd = reinterpret_cast<u64*>(page0 + 3 * kApTrampolinePageBytes);
    for (u32 i = 0; i < 512; ++i) {
        pml4[i] = 0;
        pdpt[i] = 0;
        pd[i] = 0;
    }
    pml4[0] = (phys + 2 * kApTrampolinePageBytes) | table_flags;
    for (u32 i = 256; i < 512; ++i) {
        pml4[i] = kernel_pml4[i];
    }
    pdpt[0] = (phys + 3 * kApTrampolinePageBytes) | table_flags;
    // The startup code, its GDT and its parameter block all lie in the first
    // 2 MiB, so one 2 MiB identity page is enough.
    pd[0] = table_flags | paging_detail::entry_large;
}

// A STARTUP IPI names the page of the trampoline's physical address.
constexpr u32 ap_trampoline_sipi_vector(u64 phys) {
    return static_cast<u32>(phys >> 12);
}

// True when the trampoline at `phys` lies wholly in the first MiB, where a
// STARTUP vector can name it.
constexpr bool ap_trampoline_usable(u64 phys) {
    return phys != 0 && (phys & (kApTrampolinePageBytes - 1)) == 0 &&
           phys <= 0x100000 - kApTrampolineBytes;
}

}
