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
// memory is mapped at kDirectMapBase + phys, and the kernel window, which
// holds the kernel image, at kKernelBase: kKernelBase + x maps
// kernel_window_phys + x for the first kKernelWindowSize bytes.
//
// The kernel is linked at kKernelBase + 1 MiB, and its ELF physical
// addresses are offsets in the window. A loader claims the whole window as
// Loader memory, at any free physical address below 4 GiB that is aligned to
// kKernelWindowAlign, and places the segments at kernel_window_phys plus
// their physical address. So the kernel's size is limited by the window
// alone, not by where the firmware put its own memory, and a warm restart
// can place a larger kernel in the same window.
inline constexpr u64 kDirectMapBase = 0xFFFF800000000000ull;
inline constexpr u64 kKernelBase = 0xFFFFFFFF80000000ull;
// kernel/linker.ld checks the image against the same size.
inline constexpr u64 kKernelWindowSize = 32ull << 20;
inline constexpr u64 kKernelWindowAlign = 2ull << 20;

enum class MemType : u32 {
    Usable = 1,
    Reserved,
    AcpiReclaimable,
    AcpiNvs,
    Mmio,
    // Covers two kinds of memory. Some stays live after the handoff: the
    // kernel image, the page tables, the kernel stack, BootInfo, the regions
    // array, the boot files and the kept KERNEL.ELF. The rest is dead
    // afterwards (loader code and data, the memory map buffer). Both are
    // reported as Loader, so a kernel must not reclaim Loader regions
    // wholesale until the live ranges are described separately.
    Loader,
};

struct MemoryRegion {
    u64 phys;
    u64 pages;  // 4 KiB pages
    MemType type;
    u32 reserved;  // 0 from a loader; kRegionKeptByRestart, see there
};

// The reserved word of a Loader region that a warm restart added to the map
// it hands the next kernel: memory the previous kernel allocated and the next
// one must keep, the restart's own block and the floppy images it carries.
// Such a region overlaps the Usable region it was taken from, which the page
// allocator allows: a page is only managed when no other region covers it.
// The restart after that drops every such region again before it adds its
// own, so the map does not grow from one restart to the next.
inline constexpr u32 kRegionKeptByRestart = 0x4D524157;  // "WARM"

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
inline constexpr u32 boot_info_version = 7;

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

// warm_flags: set by a warm restart (see kernel/warm_boot.hpp) in the
// BootInfo it hands the next kernel; a loader leaves them 0.
inline constexpr u32 kWarmFlagRestarted = 1u << 0;
// The master volume the previous kernel had, when kWarmFlagVolume is set: its
// level, 0 to kWarmVolumeFull, from bit kWarmVolumeShift up.
inline constexpr u32 kWarmFlagVolume = 1u << 1;
inline constexpr u32 kWarmFlagMuted = 1u << 2;
inline constexpr u32 kWarmVolumeShift = 8;
inline constexpr u32 kWarmVolumeFull = 100;

inline constexpr u32 warm_volume_flags(u32 level, bool muted) {
    return kWarmFlagVolume | (muted ? kWarmFlagMuted : 0) |
           (level < kWarmVolumeFull ? level : kWarmVolumeFull) << kWarmVolumeShift;
}

// The volume a restart handed on; false, with both left as they were, when
// there is none.
inline bool warm_volume(u32 warm_flags, u32& level, bool& muted) {
    constexpr u32 kNeeded = kWarmFlagRestarted | kWarmFlagVolume;
    const u32 given = warm_flags >> kWarmVolumeShift & 0xFF;
    if ((warm_flags & kNeeded) != kNeeded || given > kWarmVolumeFull) {
        return false;
    }
    level = given;
    muted = (warm_flags & kWarmFlagMuted) != 0;
    return true;
}

// The processor, chip set, floppy speed, keyboard joystick and maximum speed
// ticks the monitor's Hardware tab chose, when kWarmFlagHardware is set: the
// processor's code in bits 16 and 17, the chip set's in bits 18 and 19
// (monitor_prefs::CpuChoice and ChipsetChoice), kWarmFlagHardwareUnsaved when
// the kernel before had not saved them yet, and the floppy speed's code
// (monitor_prefs::FloppyChoice) in bit 20. The keyboard joystick's choice
// (monitor_prefs::JoystickChoice) is in bit 21 when kWarmFlagHardwareJoystick
// is set; without the flag it is on. The maximum speed ticks
// (monitor_prefs::MaxSpeedChoice) are in bits 22 and 23 for the 68000 and the
// 68020 when kWarmFlagHardwareSpeed is set; without the flag both are off.
inline constexpr u32 kWarmFlagHardware = 1u << 3;
inline constexpr u32 kWarmFlagHardwareUnsaved = 1u << 4;
// The restart left, after the BootInfo in its page, the file each floppy
// drive's image is saved to (WarmTargets, common/warm_boot.hpp).
inline constexpr u32 kWarmFlagDriveTargets = 1u << 5;
inline constexpr u32 kWarmFlagHardwareJoystick = 1u << 6;
inline constexpr u32 kWarmFlagHardwareSpeed = 1u << 7;
inline constexpr u32 kWarmCpuShift = 16;
inline constexpr u32 kWarmChipsetShift = 18;
inline constexpr u32 kWarmFloppyShift = 20;
inline constexpr u32 kWarmJoystickShift = 21;
inline constexpr u32 kWarmMax68000Shift = 22;
inline constexpr u32 kWarmMax68020Shift = 23;
inline constexpr u32 kWarmCpuCodes = 3;

inline constexpr u32 warm_hardware_flags(u8 cpu, u8 chipset, u8 floppy, u8 joystick,
                                         u8 max68000, u8 max68020, bool unsaved) {
    return kWarmFlagHardware | kWarmFlagHardwareJoystick | kWarmFlagHardwareSpeed |
           (unsaved ? kWarmFlagHardwareUnsaved : 0) |
           (static_cast<u32>(cpu) & 3) << kWarmCpuShift |
           (static_cast<u32>(chipset) & 3) << kWarmChipsetShift |
           (static_cast<u32>(floppy) & 1) << kWarmFloppyShift |
           (static_cast<u32>(joystick) & 1) << kWarmJoystickShift |
           (static_cast<u32>(max68000) & 1) << kWarmMax68000Shift |
           (static_cast<u32>(max68020) & 1) << kWarmMax68020Shift;
}

// The choice a restart handed on; false, with all seven left as they were,
// when there is none.
inline bool warm_hardware(u32 warm_flags, u8& cpu, u8& chipset, u8& floppy, u8& joystick,
                          u8& max68000, u8& max68020, bool& unsaved) {
    constexpr u32 kNeeded = kWarmFlagRestarted | kWarmFlagHardware;
    const u32 given = warm_flags >> kWarmCpuShift & 3;
    if ((warm_flags & kNeeded) != kNeeded || given >= kWarmCpuCodes) {
        return false;
    }
    cpu = static_cast<u8>(given);
    chipset = static_cast<u8>(warm_flags >> kWarmChipsetShift & 3);
    floppy = static_cast<u8>(warm_flags >> kWarmFloppyShift & 1);
    joystick = (warm_flags & kWarmFlagHardwareJoystick) != 0
                   ? static_cast<u8>(warm_flags >> kWarmJoystickShift & 1)
                   : static_cast<u8>(1);
    const bool speed = (warm_flags & kWarmFlagHardwareSpeed) != 0;
    max68000 = static_cast<u8>(speed ? warm_flags >> kWarmMax68000Shift & 1 : 0);
    max68020 = static_cast<u8>(speed ? warm_flags >> kWarmMax68020Shift & 1 : 0);
    unsaved = (warm_flags & kWarmFlagHardwareUnsaved) != 0;
    return true;
}

// The value of df_file[n] for a drive the kernel does not fill from the
// boot files.
inline constexpr u8 kNoBootFile = 0xFF;
inline constexpr u32 kBootInfoDrives = 4;

// What the loader passes to kmain. regions is a virtual address valid under
// the kernel's page tables; rsdp_phys == 0 means no ACPI RSDP.
// ap_trampoline_phys is the physical address of the four pages an application
// processor starts from, or 0 when the loader could not place them.
// files_phys is the physical address of the BootFile array, which the kernel
// reads through the direct map, and 0 when file_count is 0.
// kernel_elf_phys and kernel_elf_bytes describe KERNEL.ELF as the loader
// read it, kept in memory that a Loader region of the map covers, so that the
// kernel can place itself again for a warm restart; both are 0 when the
// loader did not keep it. df_file[n] names the boot file the kernel puts in
// DFn: before it decides what to boot, kNoBootFile for none; a loader sets
// all four to kNoBootFile. The kernel checks every one of these fields
// before it relies on it. boot_volume_serial is the FAT serial of the boot
// volume, meaningful only with kBootVolumeSerialKnown in boot_volume_flags.
// kernel_window_phys is where the kernel window starts in physical memory;
// kernel_phys_start and kernel_phys_end are physical addresses inside it.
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
    u64 kernel_elf_phys;
    u64 kernel_elf_bytes;
    u32 warm_flags;  // kWarmFlagRestarted and the volume
    u8 df_file[kBootInfoDrives];
    u32 boot_volume_serial;
    u32 boot_volume_flags;
    u64 kernel_window_phys;
};

// Fields are only ever appended, so a loader may be newer than the kernel.
inline constexpr u32 kBootVolumeSerialKnown = 1u << 0;

// The serial as a volume label shows it, e.g. "1A2B-3C4D".
inline void boot_volume_serial_text(char (&out)[10], u32 serial) {
    constexpr char kDigits[] = "0123456789ABCDEF";
    const u32 halves[] = {serial >> 16, serial};
    for (u32 half = 0; half < 2; ++half) {
        for (u32 digit = 0; digit < 4; ++digit) {
            out[half * 5 + digit] = kDigits[(halves[half] >> (12 - digit * 4)) & 0xF];
        }
    }
    out[4] = '-';
    out[9] = '\0';
}

static_assert(sizeof(MemoryRegion) == 24);
static_assert(__builtin_offsetof(MemoryRegion, type) == 16);
static_assert(sizeof(FramebufferInfo) == 24);
static_assert(sizeof(BootInfo) == 280);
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
static_assert(__builtin_offsetof(BootInfo, kernel_elf_phys) == 240);
static_assert(__builtin_offsetof(BootInfo, kernel_elf_bytes) == 248);
static_assert(__builtin_offsetof(BootInfo, warm_flags) == 256);
static_assert(__builtin_offsetof(BootInfo, df_file) == 260);
static_assert(__builtin_offsetof(BootInfo, boot_volume_serial) == 264);
static_assert(__builtin_offsetof(BootInfo, boot_volume_flags) == 268);
static_assert(__builtin_offsetof(BootInfo, kernel_window_phys) == 272);

// A loader may be newer than the kernel: fields are only ever appended, so a
// kernel takes any version from its own on.
constexpr bool boot_info_accepted(const BootInfo& info) {
    return info.magic == boot_info_magic && info.version >= boot_info_version;
}

// Fills the fields a loader has nothing to say in: no kept kernel file, no
// restart, no drive to fill.
inline void boot_info_no_restart(BootInfo& info) {
    info.kernel_elf_phys = 0;
    info.kernel_elf_bytes = 0;
    info.warm_flags = 0;
    for (u8& file : info.df_file) {
        file = kNoBootFile;
    }
}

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
