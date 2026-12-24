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


// Stage 2 of the BIOS loader, in 32-bit protected mode. It does what the
// UEFI loader does: reads the kernel from the boot partition (HOMBRE.KRN
// when it holds a valid one, else KERNEL.ELF), places its
// segments, collects the memory map, the framebuffer and the ACPI RSDP into
// a BootInfo, builds the same page tables and enters the kernel in long
// mode. Every step is logged on the screen and COM1; the display mode is
// switched last, so that any failure before it stays readable in text mode.

#include "../common/ap_trampoline.hpp"
#include "../common/bios_memory.hpp"
#include "../common/bios_rsdp.hpp"
#include "../common/boot_files.hpp"
#include "../common/boot_info.hpp"
#include "../common/boot_paging.hpp"
#include "../common/elf.hpp"
#include "../common/install_plan.hpp"
#include "../common/fat32_reader.hpp"
#include "../common/kernel_image.hpp"
#include "../common/kernel_slot.hpp"
#include "../common/pc_partitions.hpp"
#include "bios_call.hpp"
#include "disk.hpp"
#include "display.hpp"
#include "install.hpp"
#include "keys.hpp"
#include "layout.h"
#include "log.hpp"
#include "machine.hpp"

using namespace hombre;

namespace {

constexpr u64 page = 0x1000;
constexpr u64 mib = 1ull << 20;
// Everything stage 2 hands over lies below 4 GiB, where 32-bit code
// reaches it and CR3 can point.
constexpr u64 limit_4g = 1ull << 32;
// The kernel file, the boot files and the install buffer are read from
// 64 MiB up, which leaves the memory below for the kernel window. Claims
// keep them apart wherever they land.
constexpr u64 file_min = 64 * mib;
constexpr u64 stack_pages = 16;
constexpr u64 region_pages =
    (BiosMemory::kMaxRegions * sizeof(MemoryRegion) + page - 1) / page;

constinit BiosMemory memory;
constinit Fat32Reader volume;
alignas(16) constinit u8 sector[512]{};

u64 pages_for(u64 bytes) {
    return (bytes + page - 1) / page;
}

void* at(u64 phys) {
    return reinterpret_cast<void*>(static_cast<usize>(phys));
}

const u8* read_phys(u64 phys, u32 bytes) {
    if (phys == 0 || phys >= limit_4g || bytes > limit_4g - phys) {
        return nullptr;
    }
    return static_cast<const u8*>(at(phys));
}

u64 allocate(u64 pages, u64 min, const char* what) {
    const u64 phys = memory.allocate(pages, min, limit_4g);
    if (phys == 0) {
        bios_log::fatal("no memory for ", what);
    }
    return phys;
}

// The active partition of the MBR, which stage 1 booted from, as a FAT32
// volume.
void mount_boot_partition() {
    if (!disk_read(nullptr, 0, 1, sector)) {
        bios_log::fatal("cannot read the MBR");
    }
    using namespace pc_partitions_detail;
    const u8* entry = nullptr;
    for (u32 i = 0; i < mbr_entries; ++i) {
        const u8* candidate = sector + mbr_entry_base + i * mbr_entry_bytes;
        if (candidate[0] == mbr_bootable) {
            entry = candidate;
            break;
        }
    }
    if (entry == nullptr) {
        bios_log::fatal("the MBR has no active partition");
    }
    const u32 start = le32(entry + 8);
    bios_log::write("bios: boot partition at sector ");
    bios_log::write_dec(start);
    bios_log::write(", type ");
    bios_log::write_hex(entry[4]);
    bios_log::write("\n");
    const Fat32Error error = volume.mount(Fat32Device{&disk_read, nullptr}, start, 512);
    if (error != Fat32Error::Ok) {
        bios_log::fatal(to_string(error));
    }
}

// HOMBRE.KRN while choose_kernel reads it, and the pages its ELF took.
struct SlotFile {
    Fat32File file;
    u64 phys;
    u64 pages;
};

constinit SlotFile slot{};

// The prompt waits 1 s: 19 ticks at 18.2 ticks a second.
constexpr u32 slot_prompt_ticks = 19;

void write_slot_invalid(const char* why) {
    bios_log::write("bios: HOMBRE.KRN invalid: ");
    bios_log::write(why);
    bios_log::write(", using KERNEL.ELF\n");
}

bool slot_find(void*, u32& file_bytes) {
    const Fat32Error error = volume.find_in_root(kernel_slot::kFileName, slot.file);
    if (error == Fat32Error::NotFound) {
        return false;
    }
    if (error != Fat32Error::Ok) {
        write_slot_invalid(to_string(error));
        return false;
    }
    bios_log::step("reading HOMBRE.KRN");
    file_bytes = slot.file.size;
    return true;
}

bool slot_read(void*, u32 offset, u8* out, u32 bytes) {
    const bool whole_elf = bytes > kernel_slot::kHeaderBytes;
    disk_show_progress(whole_elf);
    u32 got = 0;
    const Fat32Error error = volume.read_at(slot.file, offset, out, bytes, got);
    disk_show_progress(false);
    if (whole_elf) {
        bios_log::write("\n");
    }
    return error == Fat32Error::Ok && got == bytes;
}

// From file_min up, like KERNEL.ELF, with the same spare page.
u8* slot_allocate(void*, u32 bytes) {
    slot.pages = pages_for(bytes) + 1;
    slot.phys = memory.allocate(slot.pages, file_min, limit_4g);
    return slot.phys != 0 ? static_cast<u8*>(at(slot.phys)) : nullptr;
}

// The pages go back to the map, so KERNEL.ELF is read over them and the
// kernel gets them as free memory.
void slot_release(void*, u8*, u32) {
    memory.release(slot.phys, slot.phys + slot.pages * page);
    slot.phys = 0;
}

bool slot_shift_held(void*) {
    return boot_shift_held();
}

// A key that waits in the buffer from before the prompt counts too, so a
// key pressed early is not lost.
bool slot_wait_for_key(void*) {
    bios_log::write("HOMBRE.KRN: hold Shift or press a key for KERNEL.ELF");
    u32 start = ticks();
    u32 last = start;
    bool chosen = false;
    for (;;) {
        if (key_ready() || boot_shift_held()) {
            chosen = true;
            break;
        }
        const u32 now = ticks();
        if (now < last) {
            start = now;
            last = now;
            continue;
        }
        if (static_cast<u32>(now - start) >= slot_prompt_ticks) {
            break;
        }
        if (now == last) {
            wait_10ms();
        } else {
            last = now;
        }
    }
    bios_log::write("\n");
    // The key is taken, so the install offer that follows does not see it.
    drain_keys();
    return chosen;
}

// Reads the kernel to boot into pages of its own from file_min up: the ELF
// of HOMBRE.KRN when kernel_slot::choose_kernel picks it, else KERNEL.ELF.
// Nothing HOMBRE.KRN holds can stop the boot; only a missing or unreadable
// KERNEL.ELF does.
const u8* read_kernel(u64& file_phys, u32& file_bytes) {
    const kernel_slot::SlotIo io{nullptr,       &slot_find,    &slot_read,
                                 &slot_allocate, &slot_release, &slot_shift_held,
                                 &slot_wait_for_key};
    const kernel_slot::Outcome chosen = kernel_slot::choose_kernel(io);
    switch (chosen.choice) {
    case kernel_slot::Choice::Slot:
        bios_log::write("bios: HOMBRE.KRN is ");
        bios_log::write_dec(chosen.elf_bytes);
        bios_log::write(" bytes\n");
        file_phys = slot.phys;
        file_bytes = chosen.elf_bytes;
        return chosen.elf;
    case kernel_slot::Choice::Invalid:
        write_slot_invalid(kernel_slot::to_string(chosen.error));
        break;
    case kernel_slot::Choice::KernelElfChosen:
        bios_log::write("bios: KERNEL.ELF chosen\n");
        break;
    case kernel_slot::Choice::NoSlot:
        break;
    }

    bios_log::step("reading KERNEL.ELF");
    Fat32File file;
    const Fat32Error found = volume.find_in_root("KERNEL.ELF", file);
    if (found == Fat32Error::NotFound) {
        bios_log::fatal("KERNEL.ELF not found");
    }
    if (found != Fat32Error::Ok) {
        bios_log::fatal(to_string(found));
    }
    file_phys = allocate(pages_for(file.size) + 1, file_min, "KERNEL.ELF");
    u8* image = static_cast<u8*>(at(file_phys));
    disk_show_progress(true);
    const Fat32Error read = volume.read_file(file, image, file.size);
    disk_show_progress(false);
    bios_log::write("\n");
    if (read != Fat32Error::Ok) {
        bios_log::fatal(to_string(read));
    }
    bios_log::write("bios: KERNEL.ELF is ");
    bios_log::write_dec(file.size);
    bios_log::write(" bytes\n");
    file_bytes = file.size;
    return image;
}

struct BootCandidate {
    Fat32File file;
    char name[sizeof(BootFile::name)];
};

struct BootList {
    BootCandidate items[kBootFileMaxCount];
    boot_files::Limit limits;
    u32 count;
};

void write_boot_skip(const char* name, const char* why) {
    bios_log::write("bios: boot file ");
    bios_log::write(name);
    bios_log::write(" skipped: ");
    bios_log::write(why);
    bios_log::write("\n");
}

void collect_boot_file(void* ctx, const char16_t* name, const Fat32File& file) {
    BootList& list = *static_cast<BootList*>(ctx);
    const boot_files::Verdict verdict = boot_files::check(list.limits, name, file.size);
    if (verdict == boot_files::Verdict::NotDiskImage) {
        return;
    }
    char text[sizeof(BootFile::name)];
    boot_files::name_from_ucs2(text, name, boot_files::kBrowserNameChars);
    if (verdict != boot_files::Verdict::Accepted) {
        write_boot_skip(text, boot_files::to_string(verdict));
        return;
    }
    BootCandidate& item = list.items[list.count++];
    item.file = file;
    __builtin_memcpy(item.name, text, sizeof text);
    boot_files::take(list.limits, file.size);
}

// Reads the floppy images of the boot partition's root into memory and
// fills the BootFile array files_phys points at. Files that do not fit are
// skipped, one log line each; none of them stops the boot.
u32 read_boot_files(u64& files_phys) {
    BootList list{};
    files_phys = 0;
    const Fat32Error error = volume.list_root(&collect_boot_file, &list);
    if (error != Fat32Error::Ok) {
        bios_log::write("bios: boot file list failed: ");
        bios_log::write(to_string(error));
        bios_log::write("\n");
        return 0;
    }
    if (list.count == 0) {
        return 0;
    }
    const u64 array_pages = pages_for(sizeof(BootFile) * kBootFileMaxCount);
    files_phys = memory.allocate(array_pages, file_min, limit_4g);
    if (files_phys == 0) {
        bios_log::write("bios: no memory for the boot files\n");
        return 0;
    }
    BootFile* entries = static_cast<BootFile*>(at(files_phys));
    char taken[kBootFileMaxCount][sizeof(BootFile::name)]{};
    u32 count = 0;
    for (u32 i = 0; i < list.count; ++i) {
        const BootCandidate& item = list.items[i];
        const u64 pages = pages_for(item.file.size);
        const u64 phys = memory.allocate(pages, file_min, limit_4g);
        if (phys == 0) {
            write_boot_skip(item.name, "no memory");
            continue;
        }
        const Fat32Error read =
            volume.read_file(item.file, static_cast<u8*>(at(phys)), item.file.size);
        if (read != Fat32Error::Ok) {
            write_boot_skip(item.name, to_string(read));
            continue;
        }
        char name[sizeof(BootFile::name)];
        __builtin_memcpy(name, item.name, sizeof name);
        boot_files::make_unique_name(name, taken, count);
        BootFile& entry = entries[count];
        entry.phys = phys;
        entry.bytes = item.file.size;
        __builtin_memcpy(entry.name, name, sizeof entry.name);
        __builtin_memcpy(taken[count], name, sizeof name);
        ++count;
    }
    if (count == 0) {
        files_phys = 0;
    }
    return count;
}

}

extern "C" [[noreturn]] void stage2_main(u32 drive) {
    bios_log::init();
    bios_log::write("\nHombre loader (BIOS)\n");

    bios_log::step("checking the processor");
    const u32 cr4 = check_processor();

    bios_log::step("enabling the A20 line");
    enable_a20();

    bios_log::step("reading the memory map");
    read_memory_map(memory);
    // The interrupt vectors, the BIOS data, the stack, both stages and the
    // bounce buffer.
    if (!memory.claim(0, BOUNCE_BUFFER + BOUNCE_BYTES)) {
        bios_log::fatal("cannot claim the loader's own memory");
    }

    bios_log::step("opening the boot disk");
    disk_init(static_cast<u8>(drive));
    mount_boot_partition();

    u64 file_phys = 0;
    u32 file_bytes = 0;
    const u8* image = read_kernel(file_phys, file_bytes);

    bios_log::step("loading the kernel");
    ElfImage elf{};
    const ElfError elf_error = parse_elf(image, file_bytes, elf);
    if (elf_error != ElfError::Ok) {
        bios_log::fatal("KERNEL.ELF invalid: ", to_string(elf_error));
    }
    const KernelLayoutError layout = check_kernel_layout(elf);
    if (layout != KernelLayoutError::Ok) {
        bios_log::fatal(to_string(layout));
    }
    // The whole window is claimed, not only the segments' pages, so that a
    // warm restart can place a larger kernel in it.
    const u64 window =
        memory.allocate(kKernelWindowSize / page, mib, limit_4g, kKernelWindowAlign);
    if (window == 0) {
        bios_log::fatal("no memory below 4 GiB for the kernel window");
    }
    u64 kernel_start = 0;
    u64 kernel_end = 0;
    kernel_phys_span(elf, kernel_start, kernel_end);
    kernel_start += window;
    kernel_end += window;
    for (u32 i = 0; i < elf.segment_count; ++i) {
        const Segment& seg = elf.segments[i];
        if (seg.mem_size == 0) {
            continue;
        }
        u8* destination = static_cast<u8*>(at(window + seg.paddr));
        __builtin_memcpy(destination, image + seg.file_offset, static_cast<usize>(seg.file_size));
        __builtin_memset(destination + seg.file_size, 0,
                         static_cast<usize>(seg.mem_size - seg.file_size));
    }
    bios_log::write("kernel loaded: entry=");
    bios_log::write_hex(elf.entry);
    bios_log::write(" segments=");
    bios_log::write_dec(elf.segment_count);
    bios_log::write(" window=");
    bios_log::write_hex(window);
    bios_log::write("\n");

    bios_log::step("reading the boot files");
    u64 boot_files_phys = 0;
    const u32 boot_file_count = read_boot_files(boot_files_phys);
    bios_log::write("bios: ");
    bios_log::write_dec(boot_file_count);
    bios_log::write(" boot files\n");

    const u64 install_phys =
        memory.allocate(pages_for(install_buffer_bytes), file_min, limit_4g);
    install_offer(install_phys != 0 ? static_cast<u8*>(at(install_phys)) : nullptr);

    bios_log::step("finding the ACPI tables");
    const u64 rsdp = bios_find_rsdp(&read_phys);
    if (rsdp != 0) {
        bios_log::write("bios: rsdp at ");
        bios_log::write_hex(rsdp);
        bios_log::write(", revision ");
        bios_log::write_dec(read_phys(rsdp, 20)[15]);
        bios_log::write("\n");
    } else {
        bios_log::write("bios: no ACPI tables\n");
    }

    // The four pages an application processor starts from, below 640 KiB
    // where a STARTUP IPI can name them; 0 when there is no room, and the
    // kernel then starts no other processors.
    const u64 trampoline = memory.allocate(kApTrampolinePages, page, 0xA0000);
    bios_log::write("bios: ap trampoline at ");
    bios_log::write_hex(trampoline);
    bios_log::write("\n");

    bios_log::step("choosing a display mode");
    DisplayChoice display = choose_display();

    bios_log::step("building the page tables");
    const u64 stack_phys = allocate(stack_pages, mib, "the kernel stack");
    const u64 info_phys = allocate(1, mib, "the boot info");
    const u64 regions_phys = allocate(region_pages, mib, "the memory map");
    MemoryRegion* regions = static_cast<MemoryRegion*>(at(regions_phys));
    // The tables are sized from the map as it is now; what is claimed
    // after this changes no region's extent.
    u32 region_count = memory.build(regions, BiosMemory::kMaxRegions);
    const BootCoverage coverage =
        boot_coverage_of(regions, region_count, display.fb, display.found ? display.bytes : 0);
    const u64 table_pages = boot_table_pages_for(coverage);
    const u64 tables_phys = allocate(table_pages, mib, "the page tables");
    region_count = memory.build(regions, BiosMemory::kMaxRegions);
    if (region_count == 0) {
        bios_log::fatal("cannot build the memory map");
    }
    BootTableArena arena{tables_phys, tables_phys + table_pages * page};
    const u64 root = build_boot_page_tables(coverage, window, arena);
    if (root == 0) {
        bios_log::fatal("cannot build the page tables");
    }
    bios_log::write("bios: ");
    bios_log::write_dec(region_count);
    bios_log::write(" memory regions, ");
    bios_log::write_dec((arena.next - tables_phys) / page);
    bios_log::write(" page-table pages\n");

    BootInfo* info = static_cast<BootInfo*>(at(info_phys));
    *info = BootInfo{};
    info->magic = boot_info_magic;
    info->version = boot_info_version;
    info->region_count = region_count;
    info->regions = kDirectMapBase + regions_phys;
    info->fb = display.found ? display.fb : FramebufferInfo{};
    info->rsdp_phys = rsdp;
    info->direct_map_base = kDirectMapBase;
    info->kernel_phys_start = kernel_start;
    info->kernel_phys_end = kernel_end;
    info->kernel_window_phys = window;
    info->ap_trampoline_phys = trampoline;
    info->flags = (display.force_vesa ? kBootFlagForceVesa : 0) |
                  (display.careful ? kBootFlagCareful : 0);
    info->edid_bytes = display.edid_bytes;
    __builtin_memcpy(info->edid, display.edid, sizeof info->edid);
    info->file_count = boot_file_count;
    info->files_phys = boot_files_phys;
    // The file stays where it was read, in memory the map reports as Loader,
    // so the kernel can place itself again for a warm restart.
    boot_info_no_restart(*info);
    info->kernel_elf_phys = file_phys;
    info->kernel_elf_bytes = file_bytes;
    u32 volume_serial = 0;
    const bool serial_known = volume.volume_serial(volume_serial);
    info->boot_volume_serial = serial_known ? volume_serial : 0;
    info->boot_volume_flags = serial_known ? kBootVolumeSerialKnown : 0;

    static LongModeJump jump;
    jump.entry = elf.entry;
    jump.stack = kDirectMapBase + stack_phys + stack_pages * page;
    jump.info = kDirectMapBase + info_phys;

    bios_log::step("starting the kernel");
    if (display.found) {
        if (!set_display(display)) {
            info->fb = FramebufferInfo{};
            bios_log::write("bios: the BIOS refused the display mode, no framebuffer\n");
        } else {
            // The screen shows graphics now; the rest goes to COM1 alone.
            bios_log::detail_begin();
            bios_log::write("display mode set");
            bios_log::detail_end();
        }
    }
    enter_long_mode(static_cast<u32>(root), cr4, &jump);
}
