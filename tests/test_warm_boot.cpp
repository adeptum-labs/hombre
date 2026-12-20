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
#include "page_alloc.hpp"
#include "warm_boot.hpp"

#include <cstring>
#include <map>
#include <vector>

using namespace hombre;
using namespace hombre::warm_boot;

namespace {

constexpr u64 kMiB = 1ull << 20;

MemoryRegion usable(u64 phys, u64 pages) {
    return MemoryRegion{phys, pages, MemType::Usable, 0};
}

MemoryRegion loader(u64 phys, u64 pages) {
    return MemoryRegion{phys, pages, MemType::Loader, 0};
}

MemoryRegion kept(u64 phys, u64 pages) {
    return MemoryRegion{phys, pages, MemType::Loader, kRegionKeptByRestart};
}

void next_map_appends_kept_regions() {
    const MemoryRegion in[] = {usable(0x100000, 0x1000), loader(0x2000000, 16)};
    const Span keep[] = {{0x400000, 0x404000}, {0x500000, 0x5E0000}};
    MemoryRegion out[8]{};
    CHECK_EQ(build_next_map(in, 2, keep, 2, out, 8), 4u);
    CHECK_EQ(out[0].phys, 0x100000u);
    CHECK(out[1].type == MemType::Loader);
    CHECK_EQ(out[1].reserved, 0u);
    CHECK(out[2].type == MemType::Loader);
    CHECK_EQ(out[2].phys, 0x400000u);
    CHECK_EQ(out[2].pages, 4u);
    CHECK_EQ(out[2].reserved, kRegionKeptByRestart);
    CHECK_EQ(out[3].pages, 0xE0u);
    // The pages stay usable in the map, so range_is_loader sees them as
    // Loader only through the kept region.
    CHECK(range_is_loader(out, 4, 0x400000, 0x4000));
    CHECK(!range_is_loader(out, 4, 0x404000, 0x1000));
}

void next_map_drops_what_an_earlier_restart_kept() {
    const MemoryRegion in[] = {usable(0x100000, 0x1000), kept(0x400000, 4), loader(0x2000000, 1),
                               kept(0x600000, 8)};
    const Span keep[] = {{0x700000, 0x701000}};
    MemoryRegion out[5]{};
    CHECK_EQ(build_next_map(in, 4, keep, 1, out, 5), 3u);
    CHECK_EQ(out[0].phys, 0x100000u);
    CHECK_EQ(out[1].phys, 0x2000000u);
    CHECK_EQ(out[2].phys, 0x700000u);
    // A second restart from that map keeps the count where it was.
    MemoryRegion again[5]{};
    CHECK_EQ(build_next_map(out, 3, keep, 1, again, 5), 3u);
}

void next_map_refuses_what_does_not_fit() {
    const MemoryRegion in[] = {usable(0x100000, 0x1000), loader(0x2000000, 16)};
    const Span keep[] = {{0x400000, 0x404000}};
    MemoryRegion out[3]{};
    CHECK_EQ(build_next_map(in, 2, keep, 1, out, 2), 0u);
    CHECK_EQ(build_next_map(in, 2, keep, 1, out, 1), 0u);
    CHECK_EQ(build_next_map(nullptr, 2, keep, 1, out, 3), 0u);
    CHECK_EQ(build_next_map(in, 0, keep, 1, out, 3), 0u);
    const Span empty[] = {{0x400000, 0x400000}};
    CHECK_EQ(build_next_map(in, 2, empty, 1, out, 3), 0u);
    const Span unaligned[] = {{0x400010, 0x401000}};
    CHECK_EQ(build_next_map(in, 2, unaligned, 1, out, 3), 0u);
    const MemoryRegion only_kept[] = {kept(0x400000, 4)};
    CHECK_EQ(build_next_map(only_kept, 1, nullptr, 0, out, 3), 0u);
}

BootFile file(u64 phys, u64 bytes, const char* name) {
    BootFile f{};
    f.phys = phys;
    f.bytes = bytes;
    std::strncpy(f.name, name, sizeof f.name - 1);
    return f;
}

// The next kernel's page allocator never hands out a page the map keeps,
// although the Usable region under it is still there.
void allocator_leaves_kept_pages_alone() {
    struct Ram {
        std::vector<u8> bytes = std::vector<u8>(4 * kMiB);
        static u8* to_ptr(void* ctx, u64 phys) {
            return static_cast<Ram*>(ctx)->bytes.data() + phys;
        }
    } ram;
    const MemoryRegion in[] = {usable(0x100000, 0x300), kept(0x200000, 0x10)};
    const Span keep[] = {{0x300000, 0x320000}};
    MemoryRegion map[4]{};
    const u32 count = build_next_map(in, 2, keep, 1, map, 4);
    CHECK_EQ(count, 2u);
    PhysAllocator pages;
    CHECK(pages.init(map, count, &Ram::to_ptr, &ram));
    bool reused_old = false;
    for (u64 phys = pages.alloc_pages(1); phys != 0; phys = pages.alloc_pages(1)) {
        CHECK(phys < 0x300000 || phys >= 0x320000);
        reused_old = reused_old || (phys >= 0x200000 && phys < 0x210000);
    }
    // What the earlier restart kept is free again.
    CHECK(reused_old);
}

void lasting_files_end_at_the_first_carried_one() {
    const MemoryRegion map[] = {usable(0x100000, 0x8000), loader(0x3000000, 0x400),
                                kept(0x5000000, 0x100)};
    const BootFile files[] = {file(0x3000000, 901120, "a.adf"), file(0x3100000, 1000, "b.dms"),
                              file(0x5000000, 901120, "DF0-X.adf")};
    CHECK_EQ(lasting_boot_files(files, 3, map, 3), 2u);
    CHECK_EQ(lasting_boot_files(files, 2, map, 3), 2u);
    CHECK_EQ(lasting_boot_files(files, 0, map, 3), 0u);
    CHECK_EQ(lasting_boot_files(nullptr, 3, map, 3), 0u);
    CHECK(in_kept_region(map, 3, 0x50FF000, 0x1000));
    CHECK(!in_kept_region(map, 3, 0x5100000, 0x1000));
    CHECK(!in_kept_region(map, 3, 0x5000000, 0));
}

void carry_names_are_printable_and_short() {
    char name[sizeof(BootFile::name)];
    carry_name(name, 0, "Workbench3.1");
    CHECK(std::strcmp(name, "DF0-Workbench3.1.adf") == 0);
    carry_name(name, 2, "");
    CHECK(std::strcmp(name, "DF2-disk.adf") == 0);
    carry_name(name, 1, nullptr);
    CHECK(std::strcmp(name, "DF1-disk.adf") == 0);
    carry_name(name, 3, "a:b/c\x01\xE5");
    CHECK(std::strcmp(name, "DF3-a_b_c__.adf") == 0);
    carry_name(name, 0, "AVeryLongVolumeNameThatGoesOnAndOn");
    CHECK_EQ(std::strlen(name), static_cast<usize>(boot_files::kBrowserNameChars));
    CHECK(std::strcmp(name + std::strlen(name) - 4, ".adf") == 0);
}

DriveState image(u64 phys, u64 bytes, const char* volume) {
    DriveState d;
    d.has_image = true;
    d.phys = phys;
    d.bytes = bytes;
    d.pages = (bytes + kPageBytes - 1) / kPageBytes;
    std::strncpy(d.volume, volume, sizeof d.volume - 1);
    return d;
}

void boot_file_drives_keep_their_index() {
    const BootFile current[] = {file(0x3000000, 901120, "a.adf"),
                                file(0x3100000, 1000, "b.dms")};
    DriveState drives[kBootInfoDrives];
    drives[0] = image(0x8000000, 901120, "Second");
    drives[0].boot_file = 1;
    drives[1] = image(0x8100000, 901120, "First");
    drives[1].boot_file = 0;
    BootFile out[kBootFileMaxCount]{};
    const NextFiles next = plan_next_files(current, 2, drives, out);
    CHECK_EQ(next.count, 2u);
    CHECK_EQ(next.df_file[0], 1u);
    CHECK_EQ(next.df_file[1], 0u);
    CHECK_EQ(next.df_file[2], kNoBootFile);
    CHECK_EQ(next.df_file[3], kNoBootFile);
    CHECK_EQ(next.kept_count, 0u);
    CHECK_EQ(out[1].phys, 0x3100000u);
    CHECK(std::strcmp(out[0].name, "a.adf") == 0);
}

void other_images_are_carried_in_place() {
    const BootFile current[] = {file(0x3000000, 901120, "DF0-Work.adf")};
    DriveState drives[kBootInfoDrives];
    drives[0] = image(0x8000000, 901120, "Work");
    drives[1] = image(0x8200000, 901120, "Dev");
    drives[1].from_device = true;
    drives[2] = image(0x8400000, 1024, "");
    BootFile out[kBootFileMaxCount]{};
    const NextFiles next = plan_next_files(current, 1, drives, out);
    CHECK_EQ(next.count, 3u);
    CHECK_EQ(next.df_file[0], 1u);
    CHECK_EQ(next.df_file[1], kNoBootFile);
    CHECK_EQ(next.df_file[2], 2u);
    // The name the loader's file already has gets a suffix.
    CHECK(std::strcmp(out[1].name, "DF0-Work~1.adf") == 0);
    CHECK_EQ(out[1].phys, 0x8000000u);
    CHECK_EQ(out[1].bytes, 901120u);
    CHECK(std::strcmp(out[2].name, "DF2-disk.adf") == 0);
    CHECK_EQ(next.kept_count, 2u);
    CHECK_EQ(next.kept[0].start, 0x8000000u);
    CHECK_EQ(next.kept[0].end, 0x8000000u + 220 * kPageBytes);
    CHECK_EQ(next.kept[1].end, 0x8401000u);
}

void a_carried_boot_file_is_carried_again() {
    // DF0: was filled from the entry an earlier restart carried, which the
    // next map no longer keeps: the drive's own copy is carried instead.
    const BootFile current[] = {file(0x3000000, 1000, "a.dms"),
                                file(0x5000000, 901120, "DF0-Work.adf")};
    DriveState drives[kBootInfoDrives];
    drives[0] = image(0x8000000, 901120, "Work");
    drives[0].boot_file = 1;
    BootFile out[kBootFileMaxCount]{};
    const NextFiles next = plan_next_files(current, 1, drives, out);
    CHECK_EQ(next.count, 2u);
    CHECK_EQ(next.df_file[0], 1u);
    CHECK_EQ(out[1].phys, 0x8000000u);
    CHECK(std::strcmp(out[1].name, "DF0-Work.adf") == 0);
    CHECK_EQ(next.kept_count, 1u);
}

void carries_respect_the_list_limits() {
    std::vector<BootFile> current;
    for (u32 i = 0; i < kBootFileMaxCount; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, "f%u.adf", i);
        current.push_back(file(0x3000000 + i * kMiB, 1000, name));
    }
    DriveState drives[kBootInfoDrives];
    drives[0] = image(0x8000000, 901120, "Full");
    BootFile out[kBootFileMaxCount]{};
    NextFiles next = plan_next_files(current.data(), kBootFileMaxCount, drives, out);
    CHECK_EQ(next.count, kBootFileMaxCount);
    CHECK_EQ(next.df_file[0], kNoBootFile);
    CHECK_EQ(next.kept_count, 0u);

    // 14 files of 4 MiB fill the 56 MiB the list may hold.
    current.clear();
    for (u32 i = 0; i < 14; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, "g%u.adf", i);
        current.push_back(file(0x10000000 + i * 4 * kMiB, kBootFileMaxBytes, name));
    }
    next = plan_next_files(current.data(), 14, drives, out);
    CHECK_EQ(next.count, 14u);
    CHECK_EQ(next.df_file[0], kNoBootFile);

    DriveState big[kBootInfoDrives];
    big[0] = image(0x8000000, kBootFileMaxBytes + 1, "Big");
    next = plan_next_files(current.data(), 0, big, out);
    CHECK_EQ(next.count, 0u);
    CHECK_EQ(next.df_file[0], kNoBootFile);

    DriveState unaligned[kBootInfoDrives];
    unaligned[0] = image(0x8000010, 1000, "Odd");
    next = plan_next_files(current.data(), 0, unaligned, out);
    CHECK_EQ(next.df_file[0], kNoBootFile);
}

void block_layout_fits_everything() {
    const BlockLayout layout = block_layout(100);
    CHECK_EQ(layout.info_offset, 0u);
    CHECK_EQ(layout.regions_offset, kPageBytes);
    CHECK_EQ(layout.region_capacity, 100u + kMaxKept);
    CHECK(layout.files_offset >= layout.regions_offset + 105 * sizeof(MemoryRegion));
    CHECK_EQ(layout.files_offset % kPageBytes, 0u);
    CHECK(layout.stack_offset >= layout.files_offset + kBootFileMaxCount * sizeof(BootFile));
    CHECK_EQ(layout.stack_offset % kPageBytes, 0u);
    CHECK_EQ(layout.stack_bytes, kStackPages * kPageBytes);
    CHECK_EQ(layout.pages * kPageBytes, layout.stack_offset + layout.stack_bytes);
}

// A KERNEL.ELF with two segments at 1 MiB and 2 MiB, as test_elf builds them.
void put(std::vector<u8>& b, u64 at, u64 value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) {
        b[at + i] = static_cast<u8>(value >> (8 * i));
    }
}

std::vector<u8> kernel_file(u64 data_paddr = 0x200000) {
    constexpr u64 header = 64;
    constexpr u64 phdr = 56;
    std::vector<u8> b(header + 2 * phdr + 0x1000, 0);
    b[0] = 0x7F;
    b[1] = 'E';
    b[2] = 'L';
    b[3] = 'F';
    b[4] = 2;
    b[5] = 1;
    b[6] = 1;
    put(b, 16, 2, 2);
    put(b, 18, 62, 2);
    put(b, 20, 1, 4);
    put(b, 24, kKernelBase + 0x100000, 8);
    put(b, 32, header, 8);
    put(b, 52, header, 2);
    put(b, 54, phdr, 2);
    put(b, 56, 2, 2);
    const u64 text_offset = header + 2 * phdr;
    const u64 loads[2][4] = {{text_offset, 0x100000, 0x10, 0x20},
                             {text_offset + 0x10, data_paddr, 0x8, 0x1000}};
    for (u64 i = 0; i < 2; ++i) {
        const u64 at = header + phdr * i;
        put(b, at + 0, 1, 4);
        put(b, at + 4, i == 0 ? 5 : 6, 4);
        put(b, at + 8, loads[i][0], 8);
        put(b, at + 16, kKernelBase + loads[i][1], 8);
        put(b, at + 24, loads[i][1], 8);
        put(b, at + 32, loads[i][2], 8);
        put(b, at + 40, loads[i][3], 8);
        put(b, at + 48, 0x1000, 8);
    }
    return b;
}

// Where the tests' loader put the kernel window.
constexpr u64 kWindow = 0x6000000;

void copy_plan_places_every_segment() {
    const std::vector<u8> elf = kernel_file();
    CopyPlan plan;
    CHECK(plan_kernel_copy(elf.data(), 0x4000000, elf.size(), kWindow, kWindow + 0x100000,
                           kWindow + 0x201000, plan) == CopyError::Ok);
    CHECK_EQ(plan.entry, kKernelBase + 0x100000);
    CHECK_EQ(plan.step_count, 2u);
    CHECK_EQ(plan.steps[0].dst, kWindow + 0x100000);
    CHECK_EQ(plan.steps[0].src, 0x4000000u + 64 + 2 * 56);
    CHECK_EQ(plan.steps[0].copy_bytes, 0x10u);
    CHECK_EQ(plan.steps[0].zero_bytes, 0x10u);
    CHECK_EQ(plan.steps[1].dst, kWindow + 0x200000);
    CHECK_EQ(plan.steps[1].copy_bytes, 0x8u);
    CHECK_EQ(plan.steps[1].zero_bytes, 0xFF8u);
    CHECK_EQ(plan.kernel.start, kWindow + 0x100000);
    CHECK_EQ(plan.kernel.end, kWindow + 0x201000);
}

void copy_plan_refuses_a_file_that_does_not_fit() {
    const std::vector<u8> elf = kernel_file();
    const u64 start = kWindow + 0x100000;
    const u64 end = kWindow + 0x201000;
    CopyPlan plan;
    CHECK(plan_kernel_copy(nullptr, 0x4000000, elf.size(), kWindow, start, end, plan) ==
          CopyError::NoFile);
    CHECK(plan_kernel_copy(elf.data(), 0, elf.size(), kWindow, start, end, plan) ==
          CopyError::NoFile);
    CHECK(plan_kernel_copy(elf.data(), 0x4000000, 0, kWindow, start, end, plan) ==
          CopyError::NoFile);
    std::vector<u8> bad = elf;
    bad[1] = 'X';
    CHECK(plan_kernel_copy(bad.data(), 0x4000000, bad.size(), kWindow, start, end, plan) ==
          CopyError::BadElf);
    const std::vector<u8> high = kernel_file(kKernelWindowSize);
    CHECK(plan_kernel_copy(high.data(), 0x8000000, high.size(), kWindow, start, end, plan) ==
          CopyError::BadLayout);
    // Another kernel than the one the loader placed.
    CHECK(plan_kernel_copy(elf.data(), 0x4000000, elf.size(), kWindow, start, end - 0x1000,
                           plan) == CopyError::NotWhereLoaded);
    CHECK(plan_kernel_copy(elf.data(), 0x4000000, elf.size(), kWindow, start + 0x1000, end,
                           plan) == CopyError::NotWhereLoaded);
    // The same kernel in another window.
    CHECK(plan_kernel_copy(elf.data(), 0x4000000, elf.size(), kWindow + 0x200000, start, end,
                           plan) == CopyError::NotWhereLoaded);
    // A file inside the kernel's own pages would be overwritten while read.
    CHECK(plan_kernel_copy(elf.data(), kWindow + 0x180000, elf.size(), kWindow, start, end,
                           plan) == CopyError::FileInKernel);
    CHECK(std::strcmp(to_string(CopyError::FileInKernel), "kernel file overlaps the kernel") ==
          0);
}

// A restart places its kernel anywhere in the window, so a kernel that grew
// since the loader placed the running one still goes in.
void copy_plan_takes_the_whole_window() {
    const std::vector<u8> grown = kernel_file(0x1E00000);
    CopyPlan plan;
    CHECK(plan_kernel_copy_in_window(grown.data(), 0x4000000, grown.size(), kWindow, plan) ==
          CopyError::Ok);
    CHECK_EQ(plan.kernel.start, kWindow + 0x100000);
    CHECK_EQ(plan.kernel.end, kWindow + 0x1E01000);
    CHECK_EQ(plan.steps[1].dst, kWindow + 0x1E00000);
    // A segment that ends past the window is no kernel a loader would place.
    const std::vector<u8> past = kernel_file(kKernelWindowSize - 0x800);
    CHECK(plan_kernel_copy_in_window(past.data(), 0x4000000, past.size(), kWindow, plan) ==
          CopyError::BadLayout);
    // The file may lie right below or right after the window, not in it.
    const std::vector<u8> elf = kernel_file();
    CHECK(plan_kernel_copy_in_window(elf.data(), kWindow - 0x2000, elf.size(), kWindow, plan) ==
          CopyError::Ok);
    CHECK(plan_kernel_copy_in_window(elf.data(), kWindow + kKernelWindowSize, elf.size(),
                                     kWindow, plan) == CopyError::Ok);
    // Below the kernel's first page but inside the window it is still clear
    // of the copy; on its pages it is not.
    CHECK(plan_kernel_copy_in_window(elf.data(), kWindow + 0x80000, elf.size(), kWindow, plan) ==
          CopyError::Ok);
    CHECK(plan_kernel_copy_in_window(elf.data(), kWindow + 0x100800, elf.size(), kWindow,
                                     plan) == CopyError::FileInKernel);
    CHECK(plan_kernel_copy_in_window(elf.data(), kWindow + 0x200000 - 0x80, elf.size(), kWindow,
                                     plan) == CopyError::FileInKernel);
}

void kept_spans_hold_the_block_file_and_images() {
    NextFiles files;
    files.kept_count = 2;
    files.kept[0] = Span{0x700000, 0x7E0000};
    files.kept[1] = Span{0x900000, 0x9E0000};
    const Span block{0x300000, 0x320000};
    Span out[kMaxKept]{};
    CHECK_EQ(kept_spans(block, 0x5000000, 0x523456, true, files, out), 4u);
    CHECK_EQ(out[0].start, 0x300000u);
    CHECK_EQ(out[1].start, 0x5000000u);
    CHECK_EQ(out[1].end, 0x5524000u);
    CHECK_EQ(out[2].start, 0x700000u);
    CHECK_EQ(out[3].end, 0x9E0000u);
    CHECK_EQ(kept_spans(block, 0x5000000, 0x523456, false, files, out), 3u);
    CHECK_EQ(out[1].start, 0x700000u);
    CHECK_EQ(page_span(0x5000123, 1).start, 0x5000000u);
    CHECK_EQ(page_span(0x5000123, 1).end, 0x5001000u);
    // Every drive carried and the file kept still fit the block's map.
    NextFiles full;
    full.kept_count = kBootInfoDrives;
    for (u32 n = 0; n < kBootInfoDrives; ++n) {
        full.kept[n] = Span{0x1000000 + n * 0x100000, 0x10E0000 + n * 0x100000};
    }
    const u32 count = kept_spans(block, 0x5000000, 0x523456, true, full, out);
    CHECK_EQ(count, kMaxKept);
    const MemoryRegion in[] = {usable(0x100000, 0x8000), kept(0x4000000, 0x600),
                               loader(0x6000000, 0x2000)};
    const BlockLayout layout = block_layout(3);
    std::vector<MemoryRegion> map(layout.region_capacity);
    const u32 regions = build_next_map(in, 3, out, count, map.data(), layout.region_capacity);
    CHECK_EQ(regions, 2u + kMaxKept);
    CHECK(in_kept_region(map.data(), regions, 0x5000000, 0x523456));
    CHECK(!in_kept_region(map.data(), regions, 0x4000000, 0x1000));
    for (u32 n = 0; n < kBootInfoDrives; ++n) {
        CHECK(in_kept_region(map.data(), regions, 0x1000000 + n * 0x100000, 0xE0000));
    }
}

// Page-table pages by physical address.
struct Tables {
    std::map<u64, std::vector<u64>> pages;

    u64* page(u64 phys) {
        auto& p = pages[phys];
        if (p.empty()) {
            p.assign(512, 0);
        }
        return p.data();
    }

    static u64* to_ptr(void* ctx, u64 phys) {
        Tables* t = static_cast<Tables*>(ctx);
        auto it = t->pages.find(phys);
        return it == t->pages.end() ? nullptr : it->second.data();
    }
};

bool loader_page(void*, u64 phys) {
    return phys >= 0x10000 && phys < 0x20000;
}

void scrub_puts_the_loader_leaves_back() {
    using namespace paging_detail;
    Tables t;
    u64* pml4 = t.page(0x10000);
    u64* pdpt = t.page(0x11000);
    u64* pd = t.page(0x12000);
    u64* low = t.page(0x13000);
    u64* window_pdpt = t.page(0x14000);
    u64* window_pd = t.page(0x15000);
    pml4[0] = 0x13000 | Present | Writable;  // the identity map: left alone
    low[0] = 0x99000 | Present | Writable;
    pml4[256] = 0x11000 | Present | Writable;
    pdpt[0] = 0x12000 | Present | Writable;
    pd[0] = 0x000000 | Present | Writable | entry_large;
    pd[1] = 0x200000 | Present | Writable | entry_large | NoExecute | (1u << 5) | (1u << 6);
    pd[2] = 0x400000 | Present | Writable | entry_large | WriteThrough;
    pml4[511] = 0x14000 | Present | Writable;
    window_pdpt[510] = 0x15000 | Present | Writable;
    window_pd[1] = (kWindow + 0x200000) | Present | Writable | entry_large | NoExecute;
    CHECK(scrub_loader_tables(pml4, kWindow, &Tables::to_ptr, &loader_page, &t));
    CHECK_EQ(pd[0], 0x000000u | Present | Writable | entry_large);
    CHECK_EQ(pd[1], 0x200000u | Present | Writable | entry_large);
    CHECK_EQ(pd[2], 0x400000u | Present | Writable | entry_large);
    CHECK_EQ(window_pd[1], (kWindow + 0x200000) | Present | Writable | entry_large);
    CHECK_EQ(low[0], 0x99000u | Present | Writable);
}

void scrub_refuses_tables_a_loader_does_not_build() {
    using namespace paging_detail;
    Tables t;
    u64* pml4 = t.page(0x10000);
    u64* pdpt = t.page(0x11000);
    u64* pd = t.page(0x12000);
    pml4[256] = 0x11000 | Present | Writable;
    pdpt[0] = 0x12000 | Present | Writable;
    pd[0] = 0x000000 | Present | Writable | entry_large | NoExecute;
    const u64 marked = pd[0];
    pd[1] = 0x13000 | Present | Writable;  // a 4 KiB page table
    CHECK(!scrub_loader_tables(pml4, kWindow, &Tables::to_ptr, &loader_page, &t));
    // Nothing changed.
    CHECK_EQ(pd[0], marked);

    pd[1] = 0x400000 | Present | Writable | entry_large;  // maps other memory
    CHECK(!scrub_loader_tables(pml4, kWindow, &Tables::to_ptr, &loader_page, &t));
    pd[1] = 0x200000 | Present | Writable | entry_large;
    pdpt[1] = 0x40000000 | Present | Writable | entry_large;  // 1 GiB page
    CHECK(!scrub_loader_tables(pml4, kWindow, &Tables::to_ptr, &loader_page, &t));
    t.page(0x30000);
    pdpt[1] = 0x30000 | Present | Writable;  // a table outside the loader's
    CHECK(!scrub_loader_tables(pml4, kWindow, &Tables::to_ptr, &loader_page, &t));
    pdpt[1] = 0x19000 | Present | Writable;  // a table that is not there
    CHECK(!scrub_loader_tables(pml4, kWindow, &Tables::to_ptr, &loader_page, &t));
    pdpt[1] = 0;
    CHECK_EQ(pd[0], marked);
    CHECK(scrub_loader_tables(pml4, kWindow, &Tables::to_ptr, &loader_page, &t));
    CHECK_EQ(pd[0], 0x000000u | Present | Writable | entry_large);
}

void loader_targets_follow_the_layout() {
    CHECK_EQ(loader_target(kDirectMapBase, kWindow), 0u);
    CHECK_EQ(loader_target(kDirectMapBase + 0x40000000, kWindow), 0x40000000u);
    CHECK_EQ(loader_target(kKernelBase, kWindow), kWindow);
    CHECK_EQ(loader_target(kKernelBase + 0x200000, kWindow), kWindow + 0x200000);
    CHECK_EQ(loader_target(kKernelBase + kKernelWindowSize - 0x200000, kWindow),
             kWindow + kKernelWindowSize - 0x200000);
    CHECK_EQ(loader_target(kKernelBase + kKernelWindowSize, kWindow), ~0ull);
    CHECK_EQ(loader_target(0xFFFF7FFFFFE00000ull, kWindow), ~0ull);
}

void no_restart_fields_are_empty() {
    BootInfo info{};
    info.kernel_elf_phys = 1;
    info.kernel_elf_bytes = 2;
    info.warm_flags = kWarmFlagRestarted;
    info.df_file[0] = 3;
    boot_info_no_restart(info);
    CHECK_EQ(info.kernel_elf_phys, 0u);
    CHECK_EQ(info.kernel_elf_bytes, 0u);
    CHECK_EQ(info.warm_flags, 0u);
    for (u8 file : info.df_file) {
        CHECK_EQ(file, kNoBootFile);
    }
}

void a_restart_carries_the_volume() {
    for (u32 level = 0; level <= 100; ++level) {
        for (const bool muted : {false, true}) {
            BootInfo info{};
            info.warm_flags = kWarmFlagRestarted | warm_volume_flags(level, muted);
            u32 read = 1000;
            bool read_muted = !muted;
            CHECK(warm_volume(info.warm_flags, read, read_muted));
            CHECK_EQ(read, level);
            CHECK(read_muted == muted);
        }
    }
    CHECK((warm_volume_flags(0, false) & kWarmFlagRestarted) == 0);
}

void a_volume_not_given_is_left_alone() {
    BootInfo info{};
    info.warm_flags = kWarmFlagRestarted | warm_volume_flags(70, true);
    boot_info_no_restart(info);
    u32 level = 12;
    bool muted = true;
    CHECK(!warm_volume(info.warm_flags, level, muted));
    // A restart with no volume to hand on, a word that did not come from a
    // restart, and a level beyond full.
    CHECK(!warm_volume(kWarmFlagRestarted, level, muted));
    CHECK(!warm_volume(warm_volume_flags(70, false), level, muted));
    CHECK(!warm_volume(kWarmFlagRestarted | kWarmFlagVolume | 101u << kWarmVolumeShift, level,
                       muted));
    CHECK_EQ(level, 12u);
    CHECK(muted);
}

void a_restart_carries_the_hardware_choice() {
    CHECK_EQ(warm_hardware_flags(1, 0, 0, 1, 0, 0, false), 0x2100C8u);
    CHECK_EQ(warm_hardware_flags(2, 3, 0, 0, 1, 1, true), 0xCE00D8u);
    CHECK_EQ(warm_hardware_flags(1, 0, 1, 1, 0, 0, false), 0x3100C8u);
    CHECK((warm_hardware_flags(0, 0, 0, 0, 0, 0, false) & kWarmFlagHardwareJoystick) != 0);
    for (u8 cpu = 0; cpu < 3; ++cpu) {
        for (u8 chipset = 0; chipset < 4; ++chipset) {
            for (u8 floppy = 0; floppy < 2; ++floppy) {
                for (u8 joystick = 0; joystick < 2; ++joystick) {
                    for (u8 max68000 = 0; max68000 < 2; ++max68000) {
                        for (u8 max68020 = 0; max68020 < 2; ++max68020) {
                            for (const bool unsaved : {false, true}) {
                                BootInfo info{};
                                info.warm_flags =
                                    kWarmFlagRestarted | warm_volume_flags(70, true) |
                                    warm_hardware_flags(cpu, chipset, floppy, joystick,
                                                        max68000, max68020, unsaved);
                                u8 read_cpu = 9;
                                u8 read_chipset = 9;
                                u8 read_floppy = 9;
                                u8 read_joystick = 9;
                                u8 read_max68000 = 9;
                                u8 read_max68020 = 9;
                                bool read_unsaved = !unsaved;
                                CHECK(warm_hardware(info.warm_flags, read_cpu, read_chipset,
                                                    read_floppy, read_joystick, read_max68000,
                                                    read_max68020, read_unsaved));
                                CHECK_EQ(read_cpu, cpu);
                                CHECK_EQ(read_chipset, chipset);
                                CHECK_EQ(read_floppy, floppy);
                                CHECK_EQ(read_joystick, joystick);
                                CHECK_EQ(read_max68000, max68000);
                                CHECK_EQ(read_max68020, max68020);
                                CHECK(read_unsaved == unsaved);
                                u32 level = 0;
                                bool muted = false;
                                CHECK(warm_volume(info.warm_flags, level, muted));
                                CHECK_EQ(level, 70u);
                                CHECK(muted);
                            }
                        }
                    }
                }
            }
        }
    }
}

void a_hardware_choice_not_given_is_left_alone() {
    BootInfo info{};
    info.warm_flags = kWarmFlagRestarted | warm_hardware_flags(1, 0, 1, 0, 1, 1, true);
    boot_info_no_restart(info);
    u8 cpu = 7;
    u8 chipset = 7;
    u8 floppy = 7;
    u8 joystick = 7;
    u8 max68000 = 7;
    u8 max68020 = 7;
    bool unsaved = true;
    CHECK(!warm_hardware(info.warm_flags, cpu, chipset, floppy, joystick, max68000, max68020,
                         unsaved));
    CHECK(!warm_hardware(kWarmFlagRestarted, cpu, chipset, floppy, joystick, max68000, max68020,
                         unsaved));
    CHECK(!warm_hardware(warm_hardware_flags(1, 0, 1, 0, 0, 0, false), cpu, chipset, floppy,
                         joystick, max68000, max68020, unsaved));
    CHECK(!warm_hardware(kWarmFlagRestarted | kWarmFlagHardware | 3u << kWarmCpuShift, cpu,
                         chipset, floppy, joystick, max68000, max68020, unsaved));
    CHECK_EQ(cpu, 7u);
    CHECK_EQ(chipset, 7u);
    CHECK_EQ(floppy, 7u);
    CHECK_EQ(joystick, 7u);
    CHECK_EQ(max68000, 7u);
    CHECK_EQ(max68020, 7u);
    CHECK(unsaved);
}

// A restart from a kernel before the joystick choice has no flag for it: the
// joystick is on.
void a_hardware_choice_without_the_joystick_flag_means_on() {
    const u32 old_flags =
        kWarmFlagRestarted | kWarmFlagHardware | 1u << kWarmCpuShift | 1u << kWarmFloppyShift;
    u8 cpu = 9;
    u8 chipset = 9;
    u8 floppy = 9;
    u8 joystick = 9;
    u8 max68000 = 9;
    u8 max68020 = 9;
    bool unsaved = true;
    CHECK(warm_hardware(old_flags, cpu, chipset, floppy, joystick, max68000, max68020, unsaved));
    CHECK_EQ(cpu, 1u);
    CHECK_EQ(chipset, 0u);
    CHECK_EQ(floppy, 1u);
    CHECK_EQ(joystick, 1u);
    CHECK_EQ(max68000, 0u);
    CHECK_EQ(max68020, 0u);
    CHECK(!unsaved);
}

// The paths a restart leaves beside its BootInfo come back, ended within
// their fields, and only with both flags.
void drive_targets_round_trip() {
    alignas(kPageBytes) static u8 page[kPageBytes]{};
    BootInfo& info = *reinterpret_cast<BootInfo*>(page);
    WarmTargets& stored = *reinterpret_cast<WarmTargets*>(page + kWarmTargetsOffset);
    DriveState drives[kBootInfoDrives]{};
    CHECK(!warm_targets_from(drives, stored));
    std::strcpy(drives[1].target, "DH0:Disks/x.adf");
    CHECK(warm_targets_from(drives, stored));
    WarmTargets out{};
    CHECK(!warm_targets_of(info, out));
    info.warm_flags = kWarmFlagDriveTargets;
    CHECK(!warm_targets_of(info, out));
    info.warm_flags = kWarmFlagDriveTargets | kWarmFlagRestarted;
    CHECK(warm_targets_of(info, out));
    CHECK(std::strcmp(out.path[1], "DH0:Disks/x.adf") == 0);
    CHECK_EQ(out.path[0][0], '\0');
    std::memset(stored.path[2], 'a', kWarmTargetBytes);
    CHECK(warm_targets_of(info, out));
    CHECK_EQ(std::strlen(out.path[2]), usize{kWarmTargetBytes - 1});
}

}

int main() {
    drive_targets_round_trip();
    next_map_appends_kept_regions();
    next_map_drops_what_an_earlier_restart_kept();
    next_map_refuses_what_does_not_fit();
    allocator_leaves_kept_pages_alone();
    lasting_files_end_at_the_first_carried_one();
    carry_names_are_printable_and_short();
    boot_file_drives_keep_their_index();
    other_images_are_carried_in_place();
    a_carried_boot_file_is_carried_again();
    carries_respect_the_list_limits();
    block_layout_fits_everything();
    copy_plan_places_every_segment();
    copy_plan_refuses_a_file_that_does_not_fit();
    copy_plan_takes_the_whole_window();
    kept_spans_hold_the_block_file_and_images();
    scrub_puts_the_loader_leaves_back();
    scrub_refuses_tables_a_loader_does_not_build();
    loader_targets_follow_the_layout();
    no_restart_fields_are_empty();
    a_restart_carries_the_volume();
    a_volume_not_given_is_left_alone();
    a_restart_carries_the_hardware_choice();
    a_hardware_choice_not_given_is_left_alone();
    a_hardware_choice_without_the_joystick_flag_means_on();
    return check::finish("test_warm_boot");
}
