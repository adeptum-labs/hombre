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

#include "types.hpp"

namespace hombre {

// Virtual address layout shared by the loader and the kernel. All physical
// memory is mapped at kDirectMapBase + phys, and the first 64 MiB of physical
// memory, which holds the kernel image, at kKernelBase + phys.
//
// The kernel is loaded at the fixed physical address 1 MiB. Its practical size
// limit is the free physical range above 1 MiB (about 7 MiB on q35 with OVMF,
// where the first reserved region follows), not this 64 MiB window. Placing
// the kernel at any free physical address is a known follow-up.
inline constexpr u64 kDirectMapBase = 0xFFFF800000000000ull;
inline constexpr u64 kKernelBase = 0xFFFFFFFF80000000ull;
inline constexpr u64 kKernelWindowSize = 64ull << 20;

enum class MemType : u32 {
    Usable = 1,
    Reserved,
    AcpiReclaimable,
    AcpiNvs,
    Mmio,
    // Covers two kinds of memory. Some stays live after the handoff: the
    // kernel image, the page tables, the kernel stack, BootInfo, the regions
    // array and the boot files. The rest is dead afterwards (loader code and
    // data, the memory map buffer). Both are reported as Loader, so a kernel
    // must not reclaim Loader regions wholesale until the live ranges are
    // described separately.
    Loader,
};

struct MemoryRegion {
    u64 phys;
    u64 pages;  // 4 KiB pages
    MemType type;
    u32 reserved;
};

// format: 0 = BGRX8 (blue in the lowest byte), 1 = RGBX8.
// phys == 0 means there is no framebuffer.
struct FramebufferInfo {
    u64 phys;
    u32 width, height, pitch_bytes;
    u32 format;
};

inline constexpr u32 kFramebufferBgrx8 = 0;
inline constexpr u32 kFramebufferRgbx8 = 1;

inline constexpr u64 boot_info_magic = 0x484F4D4252450001ull;
inline constexpr u32 boot_info_version = 4;

// The floppy images a loader copies from the boot partition before it starts
// the kernel.
struct BootFile {
    u64 phys;
    u64 bytes;
    char name[48];  // NUL terminated ASCII
};

static_assert(sizeof(BootFile) == 64);
static_assert(__builtin_offsetof(BootFile, name) == 16);

inline constexpr u32 kBootFileMaxCount = 32;
inline constexpr u32 kBootFileMaxBytes = 4u << 20;
inline constexpr u32 kBootFilesMaxBytes = 56u << 20;

inline constexpr u32 kBootFlagForceVesa = 1u << 0;
// Ctrl held at boot: the G84 display driver stops for a key before it takes
// the panel over, keeps its mode only when a key confirms it, and the 2D
// engine stays off.
inline constexpr u32 kBootFlagCareful = 1u << 1;
inline constexpr u32 kBootInfoEdidBytes = 128;

// What the loader passes to kmain. regions is a virtual address valid under
// the kernel's page tables; rsdp_phys == 0 means no ACPI RSDP.
// ap_trampoline_phys is the physical address of the four pages an application
// processor starts from, or 0 when the loader could not place them.
// files_phys is the physical address of the BootFile array, which the kernel
// reads through the direct map, and 0 when file_count is 0.
struct BootInfo {
    u64 magic;
    u32 version;
    u32 region_count;
#if __SIZEOF_POINTER__ == 8
    MemoryRegion* regions;
#else
    // A 32-bit loader stores the kernel's 64-bit pointer as a number.
    u64 regions;
#endif
    FramebufferInfo fb;
    u64 rsdp_phys;
    u64 direct_map_base;
    u64 kernel_phys_start;
    u64 kernel_phys_end;
    u64 ap_trampoline_phys;
    u32 flags;  // kBootFlagForceVesa (Alt held), kBootFlagCareful (Ctrl held)
    u32 edid_bytes;  // kBootInfoEdidBytes when edid holds a valid block
    u8 edid[kBootInfoEdidBytes];
    u32 file_count;
    u32 file_reserved;
    u64 files_phys;  // BootFile array, 0 when file_count is 0
};

static_assert(sizeof(MemoryRegion) == 24);
static_assert(__builtin_offsetof(MemoryRegion, type) == 16);
static_assert(sizeof(FramebufferInfo) == 24);
static_assert(sizeof(BootInfo) == 240);
static_assert(__builtin_offsetof(BootInfo, regions) == 16);
static_assert(__builtin_offsetof(BootInfo, fb) == 24);
static_assert(__builtin_offsetof(BootInfo, rsdp_phys) == 48);
static_assert(__builtin_offsetof(BootInfo, kernel_phys_end) == 72);
static_assert(__builtin_offsetof(BootInfo, ap_trampoline_phys) == 80);
static_assert(__builtin_offsetof(BootInfo, flags) == 88);
static_assert(__builtin_offsetof(BootInfo, edid_bytes) == 92);
static_assert(__builtin_offsetof(BootInfo, edid) == 96);
static_assert(__builtin_offsetof(BootInfo, file_count) == 224);
static_assert(__builtin_offsetof(BootInfo, files_phys) == 232);

// True when [phys, phys + bytes) lies inside one Loader region of the map.
inline bool range_is_loader(const MemoryRegion* regions, u32 region_count, u64 phys, u64 bytes) {
    constexpr u64 page_shift = 12;
    if (regions == nullptr || bytes == 0) {
        return false;
    }
    const u64 end = phys + bytes;
    if (end < phys) {
        return false;
    }
    for (u32 i = 0; i < region_count; ++i) {
        const MemoryRegion& region = regions[i];
        if (region.type != MemType::Loader || region.pages > (~region.phys >> page_shift)) {
            continue;
        }
        const u64 region_end = region.phys + (region.pages << page_shift);
        if (region.phys <= phys && end <= region_end) {
            return true;
        }
    }
    return false;
}

}
