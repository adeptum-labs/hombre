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

#include "boot_files.hpp"
#include "boot_info.hpp"
#include "elf.hpp"
#include "kernel_image.hpp"
#include "paging.hpp"
#include "types.hpp"

// The decisions of a warm restart that need no hardware: what the next
// kernel's memory map, boot file list and drive choices are, where the
// kernel's segments go again, and how the loader's page tables are put back.
// kernel/warm_boot.cpp carries them out.
//
// A warm restart starts the kernel again without resetting the machine. The
// loader's work is redone from what it left behind: KERNEL.ELF, kept in
// memory, is copied to the kernel's physical addresses again, the page tables
// are put back as the loader built them, and the entry is called on a fresh
// stack with a fresh BootInfo, as the loader called it. What the previous
// kernel allocated is forgotten: the next one builds its page allocator from
// the map again, so every Usable page that is not explicitly kept is free.

namespace hombre::warm_boot {

// A range of physical memory, [start, end).
struct Span {
    u64 start = 0;
    u64 end = 0;
};

inline bool spans_overlap(Span a, Span b) {
    return a.start < b.end && b.start < a.end;
}

inline constexpr u64 kPageBytes = 4096;

// The most Loader regions a restart adds to the map: its own block, the
// kernel file when an earlier restart kept it or the dev link received it,
// and one floppy image for each drive.
inline constexpr u32 kMaxKept = 2 + kBootInfoDrives;

// The whole pages that hold [phys, phys + bytes).
inline Span page_span(u64 phys, u64 bytes) {
    return Span{phys & ~(kPageBytes - 1), (phys + bytes + kPageBytes - 1) & ~(kPageBytes - 1)};
}

// --- memory map --------------------------------------------------------------

// The map for the next kernel: `in` without the regions an earlier restart
// added, then one Loader region marked kRegionKeptByRestart for each span in
// `keep`, which must lie in Usable memory of the map; the new region
// overlaps that memory, which the page allocator leaves alone. Returns the
// number of regions written, or 0 when they do not fit in `capacity`, a span
// is empty or not page aligned, or `in` is empty.
inline u32 build_next_map(const MemoryRegion* in, u32 in_count, const Span* keep,
                          u32 keep_count, MemoryRegion* out, u32 capacity) {
    if (in == nullptr || in_count == 0 || out == nullptr) {
        return 0;
    }
    u32 count = 0;
    for (u32 i = 0; i < in_count; ++i) {
        if (in[i].type == MemType::Loader && in[i].reserved == kRegionKeptByRestart) {
            continue;
        }
        if (count == capacity) {
            return 0;
        }
        out[count++] = in[i];
    }
    if (count == 0) {
        return 0;
    }
    for (u32 i = 0; i < keep_count; ++i) {
        const Span span = keep[i];
        if (span.end <= span.start || ((span.start | span.end) & (kPageBytes - 1)) != 0 ||
            count == capacity) {
            return 0;
        }
        out[count++] = MemoryRegion{span.start, (span.end - span.start) / kPageBytes,
                                    MemType::Loader, kRegionKeptByRestart};
    }
    return count;
}

// True when [phys, phys + bytes) touches memory an earlier restart added to
// the map, which the next map gives back.
inline bool in_kept_region(const MemoryRegion* regions, u32 count, u64 phys, u64 bytes) {
    if (bytes == 0 || phys + bytes < phys) {
        return false;
    }
    const Span range{phys, phys + bytes};
    for (u32 i = 0; i < count; ++i) {
        const MemoryRegion& region = regions[i];
        if (region.type != MemType::Loader || region.reserved != kRegionKeptByRestart ||
            region.pages > (~region.phys >> 12)) {
            continue;
        }
        if (spans_overlap(range, Span{region.phys, region.phys + region.pages * kPageBytes})) {
            return true;
        }
    }
    return false;
}

// --- boot files and drives ---------------------------------------------------

// The path a drive's image is saved to, as the monitor's browser names it
// ("DH0:Disks/x.adf", "USB0:games/x.adf"): the next kernel inserts it from
// there again. In the page of the BootInfo a restart hands on, after it.
inline constexpr u32 kWarmTargetBytes = 256;
inline constexpr u64 kWarmTargetsOffset = 2048;
struct WarmTargets {
    char path[kBootInfoDrives][kWarmTargetBytes];
};
static_assert(kWarmTargetsOffset >= sizeof(BootInfo));
static_assert(kWarmTargetsOffset + sizeof(WarmTargets) <= kPageBytes);

// What a floppy drive holds when the restart starts.
struct DriveState {
    bool has_image = false;
    // The boot file the image was read from, -1 for another source.
    i32 boot_file = -1;
    // Read from the drive's own device, which the next kernel reads again.
    bool from_device = false;
    // The image's pages, as the page allocator handed them out, and its size.
    u64 phys = 0;
    u64 pages = 0;
    u64 bytes = 0;
    // The volume on it, empty for a disk without one.
    char volume[32]{};
    // Where the image is saved, for the next kernel to read it from there;
    // empty for none.
    char target[kWarmTargetBytes]{};
};

// The targets of the drives that have one; true when any has.
inline bool warm_targets_from(const DriveState (&drives)[kBootInfoDrives], WarmTargets& out) {
    bool any = false;
    for (u32 n = 0; n < kBootInfoDrives; ++n) {
        u32 i = 0;
        for (; i + 1 < kWarmTargetBytes && drives[n].target[i] != '\0'; ++i) {
            out.path[n][i] = drives[n].target[i];
        }
        out.path[n][i] = '\0';
        any = any || i != 0;
    }
    return any;
}

// The targets the restart before left beside info, which must start its
// page; false without them. Each path ends within its field.
inline bool warm_targets_of(const BootInfo& info, WarmTargets& out) {
    constexpr u32 kNeeded = kWarmFlagRestarted | kWarmFlagDriveTargets;
    if ((info.warm_flags & kNeeded) != kNeeded) {
        return false;
    }
    __builtin_memcpy(&out, reinterpret_cast<const u8*>(&info) + kWarmTargetsOffset, sizeof out);
    for (char (&path)[kWarmTargetBytes] : out.path) {
        path[kWarmTargetBytes - 1] = '\0';
    }
    return true;
}

struct NextFiles {
    u32 count = 0;
    u8 df_file[kBootInfoDrives]{kNoBootFile, kNoBootFile, kNoBootFile, kNoBootFile};
    // The images that get Loader regions of their own.
    u32 kept_count = 0;
    Span kept[kBootInfoDrives]{};
};

// The number of leading entries of the list that stay: those whose image
// lies in memory the loader read it into. An entry an earlier restart added
// lies in a region that restart kept, which the next map gives back, so it
// and everything after it goes.
inline u32 lasting_boot_files(const BootFile* files, u32 count, const MemoryRegion* regions,
                              u32 region_count) {
    u32 kept = 0;
    while (kept < count && files != nullptr &&
           !in_kept_region(regions, region_count, files[kept].phys, files[kept].bytes)) {
        ++kept;
    }
    return kept;
}

// The name of a carried image: "DF<n>-<volume>.adf", or "DF<n>-disk.adf"
// without a volume. Characters that are not printable ASCII become '_', and
// the name stays within the browser's limit.
inline void carry_name(char (&out)[sizeof(BootFile::name)], u32 drive, const char* volume) {
    constexpr const char* suffix = ".adf";
    constexpr u32 suffix_chars = 4;
    u32 at = 0;
    out[at++] = 'D';
    out[at++] = 'F';
    out[at++] = static_cast<char>('0' + drive % 10);
    out[at++] = '-';
    const char* stem = volume != nullptr && volume[0] != '\0' ? volume : "disk";
    for (u32 i = 0; stem[i] != '\0' && at + suffix_chars < boot_files::kBrowserNameChars; ++i) {
        const u8 c = static_cast<u8>(stem[i]);
        out[at++] = c >= 0x20 && c <= 0x7E && c != ':' && c != '/' ? static_cast<char>(c) : '_';
    }
    for (u32 i = 0; i < suffix_chars; ++i) {
        out[at++] = suffix[i];
    }
    out[at] = '\0';
}

// The boot file list of the next kernel, in `out` with room for
// kBootFileMaxCount entries, and what it puts in each drive.
//
// The first `lasting` entries of `current` stay, at the same index. A drive
// whose image came from one of them gets that index. A drive whose image the
// drive's own device gave is read from the device again, so it gets none. Any
// other image (a file from a hard disk partition, or a boot file an earlier
// restart carried) is carried in place: its pages become a Loader region of
// the next map and it is appended to the list under carry_name, made unique.
// An image that would break the list's limits (kBootFileMaxCount entries,
// kBootFileMaxBytes each, kBootFilesMaxBytes together) is not carried.
inline NextFiles plan_next_files(const BootFile* current, u32 lasting,
                                 const DriveState (&drives)[kBootInfoDrives], BootFile* out) {
    NextFiles next;
    u64 total = 0;
    char taken[kBootFileMaxCount][sizeof(BootFile::name)]{};
    for (u32 i = 0; i < lasting && i < kBootFileMaxCount; ++i) {
        out[i] = current[i];
        __builtin_memcpy(taken[i], current[i].name, sizeof(BootFile::name));
        taken[i][sizeof(BootFile::name) - 1] = '\0';
        total += current[i].bytes;
        next.count = i + 1;
    }
    for (u32 n = 0; n < kBootInfoDrives; ++n) {
        const DriveState& drive = drives[n];
        if (!drive.has_image) {
            continue;
        }
        if (drive.boot_file >= 0 && static_cast<u32>(drive.boot_file) < next.count &&
            static_cast<u32>(drive.boot_file) < lasting) {
            next.df_file[n] = static_cast<u8>(drive.boot_file);
            continue;
        }
        if (drive.from_device || drive.phys == 0 || drive.bytes == 0 ||
            drive.bytes > kBootFileMaxBytes || drive.pages * kPageBytes < drive.bytes ||
            next.count == kBootFileMaxCount || total + drive.bytes > kBootFilesMaxBytes ||
            (drive.phys & (kPageBytes - 1)) != 0) {
            continue;
        }
        BootFile& file = out[next.count];
        file = BootFile{};
        file.phys = drive.phys;
        file.bytes = drive.bytes;
        carry_name(file.name, n, drive.volume);
        boot_files::make_unique_name(file.name, taken, next.count);
        __builtin_memcpy(taken[next.count], file.name, sizeof file.name);
        next.df_file[n] = static_cast<u8>(next.count);
        next.kept[next.kept_count++] = Span{drive.phys, drive.phys + drive.pages * kPageBytes};
        total += drive.bytes;
        ++next.count;
    }
    return next;
}

// --- the block a restart prepares --------------------------------------------

// One allocation, made at boot, holds what the next kernel is entered with:
// its BootInfo, its memory map, its boot file list and its stack. The restart
// keeps the block in the next map.
struct BlockLayout {
    u64 info_offset = 0;
    u64 regions_offset = 0;
    u32 region_capacity = 0;
    u64 files_offset = 0;
    u64 stack_offset = 0;
    u64 stack_bytes = 0;
    u64 pages = 0;
};

// The loaders' stack is 16 pages; the next kernel gets as much.
inline constexpr u64 kStackPages = 16;

inline BlockLayout block_layout(u32 region_count) {
    BlockLayout layout;
    layout.info_offset = 0;
    layout.regions_offset = kPageBytes;
    layout.region_capacity = region_count + kMaxKept;
    const u64 regions_bytes = u64{layout.region_capacity} * sizeof(MemoryRegion);
    layout.files_offset =
        layout.regions_offset + (regions_bytes + kPageBytes - 1) / kPageBytes * kPageBytes;
    const u64 files_bytes = u64{kBootFileMaxCount} * sizeof(BootFile);
    layout.stack_offset =
        layout.files_offset + (files_bytes + kPageBytes - 1) / kPageBytes * kPageBytes;
    layout.stack_bytes = kStackPages * kPageBytes;
    layout.pages = (layout.stack_offset + layout.stack_bytes) / kPageBytes;
    return layout;
}

static_assert(sizeof(BootInfo) <= kPageBytes);

// --- placing the kernel again ------------------------------------------------

// One segment's copy: copy_bytes from src to dst, then zero_bytes zeroed.
// Both addresses are physical.
struct CopyStep {
    u64 dst = 0;
    u64 src = 0;
    u64 copy_bytes = 0;
    u64 zero_bytes = 0;
};

struct CopyPlan {
    u64 entry = 0;
    u32 step_count = 0;
    CopyStep steps[max_elf_segments]{};
    // The pages the segments cover, which the copy overwrites.
    Span kernel{};
};

enum class CopyError : u8 {
    Ok,
    NoFile,
    BadElf,
    BadLayout,
    NotWhereLoaded,
    FileInKernel,
};

inline const char* to_string(CopyError error) {
    switch (error) {
    case CopyError::Ok:
        return "ok";
    case CopyError::NoFile:
        return "no kernel file";
    case CopyError::BadElf:
        return "kernel file invalid";
    case CopyError::BadLayout:
        return "kernel layout invalid";
    case CopyError::NotWhereLoaded:
        return "kernel file does not match the running kernel";
    case CopyError::FileInKernel:
        return "kernel file overlaps the kernel";
    }
    return "?";
}

// Plans the copy of a kernel file, `bytes` bytes at `data` that lie at
// physical `phys`, into [kernel_start, kernel_end) of the kernel window at
// `window`. Its segments must lie in that range, and the file itself
// outside it, so the copy never reads what it has already overwritten. A
// restart passes the whole window, which the loader claimed, so a kernel
// that grew since the loader placed this one fits as long as the window
// holds it.
inline CopyError plan_kernel_copy(const u8* data, u64 phys, u64 bytes, u64 window,
                                  u64 kernel_start, u64 kernel_end, CopyPlan& out) {
    out = CopyPlan{};
    if (data == nullptr || phys == 0 || bytes == 0 || phys + bytes < phys) {
        return CopyError::NoFile;
    }
    ElfImage elf{};
    if (parse_elf(data, bytes, elf) != ElfError::Ok) {
        return CopyError::BadElf;
    }
    if (check_kernel_layout(elf) != KernelLayoutError::Ok) {
        return CopyError::BadLayout;
    }
    u64 start = 0;
    u64 end = 0;
    kernel_phys_span(elf, start, end);
    start += window;
    end += window;
    if (start < kernel_start || end > kernel_end || start >= end) {
        return CopyError::NotWhereLoaded;
    }
    if (spans_overlap(Span{phys, phys + bytes}, Span{start, end})) {
        return CopyError::FileInKernel;
    }
    out.entry = elf.entry;
    out.kernel = Span{start, end};
    for (u32 i = 0; i < elf.segment_count; ++i) {
        const Segment& seg = elf.segments[i];
        if (seg.mem_size == 0) {
            continue;
        }
        CopyStep& step = out.steps[out.step_count++];
        step.dst = window + seg.paddr;
        step.src = phys + seg.file_offset;
        step.copy_bytes = seg.file_size;
        step.zero_bytes = seg.mem_size - seg.file_size;
    }
    return CopyError::Ok;
}

// The copy of a kernel file into anywhere in the window at `window`.
inline CopyError plan_kernel_copy_in_window(const u8* data, u64 phys, u64 bytes, u64 window,
                                            CopyPlan& out) {
    return plan_kernel_copy(data, phys, bytes, window, window, window + kKernelWindowSize, out);
}

// What a restart keeps in the next map, in `out`: its block, then the
// kernel file the next kernel is entered with when `keep_file` says so (a
// file the dev link received, or one an earlier restart kept, which
// build_next_map would otherwise give back), then the floppy images it
// carries. Returns the count.
inline u32 kept_spans(Span block, u64 file_phys, u64 file_bytes, bool keep_file,
                      const NextFiles& files, Span (&out)[kMaxKept]) {
    u32 count = 0;
    out[count++] = block;
    if (keep_file && file_bytes != 0) {
        out[count++] = page_span(file_phys, file_bytes);
    }
    for (u32 i = 0; i < files.kept_count && count < kMaxKept; ++i) {
        out[count++] = files.kept[i];
    }
    return count;
}

// --- the loader's page tables ------------------------------------------------

// The 2 MiB leaf the loader wrote for the page that `entry` maps: present,
// writable, nothing else. The kernel later sets no-execute on the pages of a
// code region and write-through on the framebuffer's (the PAT slot that
// gives write-combining); a restart takes both away again, so the next
// kernel finds the tables as the loader left them.
inline u64 loader_leaf(u64 entry) {
    using namespace paging_detail;
    return (entry & large_addr_mask) | Present | Writable | entry_large;
}

using TablePtr = u64* (*)(void* ctx, u64 phys);
using LoaderPage = bool (*)(void* ctx, u64 phys);

// The physical page the loader's tables map at the 2 MiB page `virt`, or
// ~0 for an address the loader maps nothing at: the direct map maps phys
// at kDirectMapBase + phys, the kernel window the kKernelWindowSize bytes at
// `window` at kKernelBase.
inline u64 loader_target(u64 virt, u64 window) {
    if (virt >= kKernelBase) {
        return virt - kKernelBase < kKernelWindowSize ? window + (virt - kKernelBase) : ~0ull;
    }
    return virt >= kDirectMapBase ? virt - kDirectMapBase : ~0ull;
}

// Puts every 2 MiB leaf of the tables that the upper half of `pml4` (the
// loader's root as it was handed over, with the kernel window at `window`)
// reaches back to loader_leaf, so the next kernel can be entered on the
// loader's tables again.
//
// Only tables the loader built are accepted: every PDPT and PD must lie in
// a page loader_page says the loader handed over, and every leaf must be a
// 2 MiB page that maps what the loader maps at its address. The kernel adds
// its own windows under PML4 entries of their own, which the restart drops
// with the rest of the root, and only changes the attributes of the loader's
// leaves; anything else (a table the kernel allocated, which the next
// kernel reuses, a 1 GiB or 4 KiB page, a leaf that maps other memory) means
// the tables are not what this code expects. Then nothing is changed and
// false comes back.
inline bool scrub_loader_tables(const u64* pml4, u64 window, TablePtr to_ptr,
                                LoaderPage loader_page, void* ctx) {
    using namespace paging_detail;
    constexpr u32 kEntries = 512;
    // Checked first, so that a refusal changes nothing.
    for (u32 pass = 0; pass < 2; ++pass) {
        for (u32 i = kEntries / 2; i < kEntries; ++i) {
            if ((pml4[i] & Present) == 0) {
                continue;
            }
            const u64 pdpt_phys = pml4[i] & table_addr_mask;
            u64* pdpt = loader_page(ctx, pdpt_phys) ? to_ptr(ctx, pdpt_phys) : nullptr;
            if (pdpt == nullptr) {
                return false;
            }
            for (u32 j = 0; j < kEntries; ++j) {
                if ((pdpt[j] & Present) == 0) {
                    continue;
                }
                const u64 pd_phys = pdpt[j] & table_addr_mask;
                u64* pd = (pdpt[j] & entry_large) == 0 && loader_page(ctx, pd_phys)
                              ? to_ptr(ctx, pd_phys)
                              : nullptr;
                if (pd == nullptr) {
                    return false;
                }
                for (u32 k = 0; k < kEntries; ++k) {
                    if ((pd[k] & Present) == 0) {
                        continue;
                    }
                    const u64 virt = 0xFFFF000000000000ull | u64{i} << 39 | u64{j} << 30 |
                                     u64{k} << 21;
                    if ((pd[k] & entry_large) == 0 ||
                        (pd[k] & large_addr_mask) != loader_target(virt, window)) {
                        return false;
                    }
                    if (pass == 1) {
                        pd[k] = loader_leaf(pd[k]);
                    }
                }
            }
        }
    }
    return true;
}

// --- what the copy code reads ------------------------------------------------

// The parameters of the copy code, which run from the AP trampoline pages:
// every address is virtual, in the direct map, which maps the same physical
// memory before and after the root is put back. The offsets are part of
// the copy code in kernel/warm_boot.cpp.
struct StubStep {
    u64 dst;
    u64 src;
    u64 copy_bytes;
    u64 zero_bytes;
};

struct StubParams {
    u64 cr3;         // the loader's root, physical
    u64 pml4;        // the root itself
    u64 pml4_copy;   // the root as the loader handed it over
    u64 stack_top;   // the next kernel's stack
    u64 boot_info;   // the next kernel's BootInfo
    u64 entry;       // the kernel entry
    u64 step_count;
    u64 reserved;
    StubStep steps[max_elf_segments];
};

static_assert(__builtin_offsetof(StubParams, cr3) == 0);
static_assert(__builtin_offsetof(StubParams, pml4) == 8);
static_assert(__builtin_offsetof(StubParams, pml4_copy) == 16);
static_assert(__builtin_offsetof(StubParams, stack_top) == 24);
static_assert(__builtin_offsetof(StubParams, boot_info) == 32);
static_assert(__builtin_offsetof(StubParams, entry) == 40);
static_assert(__builtin_offsetof(StubParams, step_count) == 48);
static_assert(__builtin_offsetof(StubParams, steps) == 64);
static_assert(sizeof(StubStep) == 32);

// Where the pieces go in the four trampoline pages: the code from the
// start of page 0, its parameters at kStubParamsOffset, the copy of the root
// in page 1.
inline constexpr u64 kStubParamsOffset = 0x800;
inline constexpr u64 kStubRootCopyOffset = 0x1000;
static_assert(kStubParamsOffset + sizeof(StubParams) <= kStubRootCopyOffset);

}
