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

#include "handoff.hpp"

#include "../common/ap_trampoline.hpp"
#include "../common/boot_files.hpp"
#include "../common/boot_info.hpp"
#include "../common/boot_paging.hpp"
#include "../common/fat32_reader.hpp"
#include "../common/memmap.hpp"
#include "../common/serial.hpp"
#include "error_line.hpp"
#include "install.hpp"

namespace hombre {

namespace {

constexpr u64 stack_pages = 16;  // 64 KiB
constexpr u32 max_attempts = 8;
// Room in the memory-map buffer for the descriptors that the loader's own
// allocations add after the buffer has been sized.
constexpr u64 spare_descriptors = 32;

[[noreturn]] void halt() {
    for (;;) {
        asm volatile("cli; hlt");
    }
}

// Pass st == nullptr once the firmware must no longer be called.
[[noreturn]] void fatal(EfiSystemTable* st, const char* text) {
    ErrorLine(text).emit(st);
    halt();
}

[[noreturn]] void fatal(EfiSystemTable* st, const char* text, EfiStatus status) {
    ErrorLine(text).append(" status=").append_hex(status).emit(st);
    halt();
}

u64 pages_for(u64 bytes) { return (bytes + efi_page_size - 1) / efi_page_size; }

u64 allocate(EfiSystemTable* st, u64 pages, const char* what) {
    u64 phys = 0;
    const EfiStatus status = st->boot_services->allocate_pages(
        EfiAllocateType::AllocateAnyPages, EfiMemoryType::LoaderData, pages, &phys);
    if (status != efi_success) {
        ErrorLine("cannot allocate ").append(what).append(" status=").append_hex(status).emit(st);
        halt();
    }
    return phys;
}

// The four pages an application processor starts from must lie below 1 MiB,
// where a STARTUP IPI's 8-bit vector can name them. 0 when the firmware has
// no room there; the kernel then logs it and starts no application
// processors.
u64 allocate_ap_trampoline(EfiSystemTable* st) {
    u64 address = 0x9FFFF;
    const EfiStatus status = st->boot_services->allocate_pages(
        EfiAllocateType::AllocateMaxAddress, EfiMemoryType::LoaderData, kApTrampolinePages,
        &address);
    return status == efi_success ? address : 0;
}

bool same_guid(const EfiGuid& a, const EfiGuid& b) {
    if (a.data1 != b.data1 || a.data2 != b.data2 || a.data3 != b.data3) {
        return false;
    }
    for (int i = 0; i < 8; ++i) {
        if (a.data4[i] != b.data4[i]) {
            return false;
        }
    }
    return true;
}

// A missing GOP, or one without a linear 32-bit framebuffer, leaves
// fb.phys at 0.
FramebufferInfo find_framebuffer(EfiSystemTable* st, u64& fb_bytes) {
    FramebufferInfo fb{};
    fb_bytes = 0;

    EfiGraphicsOutput* gop = nullptr;
    const EfiStatus status = st->boot_services->locate_protocol(
        &efi_graphics_output_guid, nullptr, reinterpret_cast<void**>(&gop));
    if (status != efi_success || gop == nullptr || gop->mode == nullptr ||
        gop->mode->info == nullptr || gop->mode->frame_buffer_base == 0 ||
        gop->mode->frame_buffer_size == 0) {
        return fb;
    }

    const EfiGraphicsModeInfo& info = *gop->mode->info;
    switch (info.pixel_format) {
    case EfiPixelFormat::BlueGreenRedReserved8:
        fb.format = kFramebufferBgrx8;
        break;
    case EfiPixelFormat::RedGreenBlueReserved8:
        fb.format = kFramebufferRgbx8;
        break;
    default:
        return fb;
    }

    fb.phys = gop->mode->frame_buffer_base;
    fb.width = info.horizontal_resolution;
    fb.height = info.vertical_resolution;
    fb.pitch_bytes = info.pixels_per_scan_line * 4;
    fb_bytes = gop->mode->frame_buffer_size;
    return fb;
}

// 0 when the firmware publishes no ACPI 2.0 table.
u64 find_rsdp(EfiSystemTable* st) {
    for (usize i = 0; i < st->number_of_table_entries; ++i) {
        const EfiConfigurationTable& table = st->configuration_table[i];
        if (same_guid(table.vendor_guid, efi_acpi_20_table_guid)) {
            return reinterpret_cast<u64>(table.vendor_table);
        }
    }
    return 0;
}

// The floppy images in the boot volume's root, kept in LoaderData so they
// stay after boot services are gone.
struct BootFileSet {
    u64 phys = 0;
    u32 count = 0;
};

constexpr u32 kEfiFileNameChars = 255;
constexpr usize kFileInfoBytes = 1024;

struct BootCandidate {
    char name[sizeof(BootFile::name)];
    char16_t file_name[kEfiFileNameChars + 1];
    u64 bytes;
};

void log_boot_file_skip(const char16_t* file_name, const char* why) {
    char name[sizeof(BootFile::name)];
    boot_files::name_from_ucs2(name, file_name, boot_files::kBrowserNameChars);
    serial::write("boot file skipped: ");
    serial::write(name);
    serial::write(": ");
    serial::write(why);
    serial::write("\n");
}

u32 list_boot_candidates(EfiFileProtocol* root, BootCandidate* out) {
    alignas(8) u8 info_bytes[kFileInfoBytes];
    boot_files::Limit limits;
    u32 count = 0;
    const u32 name_offset = __builtin_offsetof(EfiFileInfo, file_name);
    for (;;) {
        usize size = sizeof info_bytes;
        const EfiStatus status = root->read(root, &size, info_bytes);
        if (status != efi_success) {
            serial::write("boot files: directory read failed\n");
            break;
        }
        if (size == 0) {
            break;
        }
        if (size < name_offset) {
            serial::write("boot files: bad directory entry\n");
            break;
        }
        const EfiFileInfo& info = *reinterpret_cast<const EfiFileInfo*>(info_bytes);
        if (info.size < name_offset || info.size > size) {
            serial::write("boot files: bad directory entry\n");
            break;
        }
        if ((info.attribute & efi_file_directory) != 0) {
            continue;
        }
        const char16_t* file_name =
            reinterpret_cast<const char16_t*>(info_bytes + name_offset);
        const u32 name_chars = static_cast<u32>((info.size - name_offset) / sizeof(char16_t));
        u32 n = 0;
        while (n < name_chars && file_name[n] != u'\0') {
            ++n;
        }
        if (n == name_chars || n > kEfiFileNameChars) {
            serial::write("boot files: bad directory entry\n");
            break;
        }
        const boot_files::Verdict verdict =
            boot_files::check(limits, file_name, info.file_size);
        if (verdict == boot_files::Verdict::NotDiskImage) {
            continue;
        }
        if (verdict != boot_files::Verdict::Accepted) {
            log_boot_file_skip(file_name, boot_files::to_string(verdict));
            continue;
        }
        BootCandidate& candidate = out[count++];
        boot_files::name_from_ucs2(candidate.name, file_name,
                                   boot_files::kBrowserNameChars);
        __builtin_memcpy(candidate.file_name, file_name, (n + 1) * sizeof(char16_t));
        candidate.bytes = info.file_size;
        boot_files::take(limits, info.file_size);
    }
    return count;
}

BootFileSet read_boot_files(EfiHandle image, EfiSystemTable* st) {
    BootFileSet files;
    EfiBootServices* bs = st->boot_services;

    EfiLoadedImage* loaded_image = nullptr;
    EfiStatus status = bs->handle_protocol(image, &efi_loaded_image_guid,
                                           reinterpret_cast<void**>(&loaded_image));
    if (status != efi_success) {
        serial::write("boot files: loaded image protocol unavailable\n");
        return files;
    }
    EfiSimpleFileSystem* volume = nullptr;
    status = bs->handle_protocol(loaded_image->device_handle, &efi_simple_file_system_guid,
                                 reinterpret_cast<void**>(&volume));
    if (status != efi_success) {
        serial::write("boot files: boot volume has no file system\n");
        return files;
    }
    EfiFileProtocol* root = nullptr;
    status = volume->open_volume(volume, &root);
    if (status != efi_success) {
        serial::write("boot files: cannot open boot volume\n");
        return files;
    }

    // Too large for the stack without the probe helper the loader does not link.
    static BootCandidate candidates[kBootFileMaxCount];
    const u32 candidate_count = list_boot_candidates(root, candidates);
    if (candidate_count == 0) {
        root->close(root);
        return files;
    }

    const u64 array_pages = pages_for(sizeof(BootFile) * kBootFileMaxCount);
    u64 array_phys = 0;
    status = bs->allocate_pages(EfiAllocateType::AllocateAnyPages, EfiMemoryType::LoaderData,
                                array_pages, &array_phys);
    if (status != efi_success) {
        serial::write("boot files: no memory for the list\n");
        root->close(root);
        return files;
    }
    BootFile* entries = reinterpret_cast<BootFile*>(array_phys);
    char taken[kBootFileMaxCount][sizeof(BootFile::name)]{};
    for (u32 i = 0; i < candidate_count; ++i) {
        const BootCandidate& candidate = candidates[i];
        char16_t path[kEfiFileNameChars + 2];
        path[0] = u'\\';
        u32 n = 0;
        while (candidate.file_name[n] != u'\0') {
            path[n + 1] = candidate.file_name[n];
            ++n;
        }
        path[n + 1] = u'\0';

        EfiFileProtocol* file = nullptr;
        status = root->open(root, &file, path, efi_file_mode_read, 0);
        if (status != efi_success) {
            log_boot_file_skip(candidate.file_name, "cannot open");
            continue;
        }
        const u64 pages = pages_for(candidate.bytes);
        u64 phys = 0;
        status = bs->allocate_pages(EfiAllocateType::AllocateAnyPages,
                                    EfiMemoryType::LoaderData, pages, &phys);
        if (status != efi_success) {
            file->close(file);
            log_boot_file_skip(candidate.file_name, "no memory");
            continue;
        }
        usize read_size = static_cast<usize>(candidate.bytes);
        status = file->read(file, &read_size, reinterpret_cast<void*>(phys));
        file->close(file);
        if (status != efi_success || read_size != candidate.bytes) {
            bs->free_pages(phys, pages);
            log_boot_file_skip(candidate.file_name, "cannot read");
            continue;
        }
        char name[sizeof(BootFile::name)];
        __builtin_memcpy(name, candidate.name, sizeof name);
        boot_files::make_unique_name(name, taken, files.count);
        BootFile& entry = entries[files.count];
        entry.phys = phys;
        entry.bytes = candidate.bytes;
        __builtin_memcpy(entry.name, name, sizeof entry.name);
        __builtin_memcpy(taken[files.count], name, sizeof name);
        ++files.count;
    }
    root->close(root);
    if (files.count == 0) {
        bs->free_pages(array_phys, array_pages);
        return files;
    }
    files.phys = array_phys;
    return files;
}

constexpr u32 kBootSectorMax = Fat32Reader::kMaxSectorBytes;

// The serial of the boot volume's FAT boot sector, which is its first block.
// Any failure leaves the flags 0.
void read_boot_volume_serial(EfiHandle image, EfiSystemTable* st, u32& serial, u32& flags) {
    EfiBootServices* bs = st->boot_services;
    EfiLoadedImage* loaded_image = nullptr;
    EfiBlockIo* block_io = nullptr;
    if (bs->handle_protocol(image, &efi_loaded_image_guid,
                            reinterpret_cast<void**>(&loaded_image)) != efi_success ||
        bs->handle_protocol(loaded_image->device_handle, &efi_block_io_guid,
                            reinterpret_cast<void**>(&block_io)) != efi_success ||
        block_io->media == nullptr) {
        return;
    }
    const EfiBlockIoMedia* media = block_io->media;
    if (media->block_size < 512 || media->block_size > kBootSectorMax) {
        return;
    }
    alignas(4096) static u8 block[kBootSectorMax];
    if (block_io->read_blocks(block_io, media->media_id, 0, media->block_size, block) !=
        efi_success) {
        return;
    }
    u32 found = 0;
    if (fat_boot_sector_serial(block, found)) {
        serial = found;
        flags = kBootVolumeSerialKnown;
    }
}

// Interrupts must already be off. The kernel entry is entered as if called,
// with a zero return address on its stack, so the stack is aligned the way
// the SysV ABI expects at function entry.
[[noreturn]] void enter_kernel(u64 root, u64 stack_top, u64 boot_info, u64 entry) {
    asm volatile(
        "mov %0, %%cr3\n\t"
        "mov %1, %%rsp\n\t"
        "xor %%ebp, %%ebp\n\t"
        "pushq $0\n\t"
        "jmp *%3"
        :
        : "c"(root), "d"(stack_top), "D"(boot_info), "a"(entry)
        : "memory");
    __builtin_unreachable();
}

}

void handoff_to_kernel(EfiHandle image, EfiSystemTable* st, const LoadedKernel& kernel) {
    EfiBootServices* bs = st->boot_services;

    // Read before the memory map is sized, so the images are described in it
    // and nothing allocates once boot services are about to be exited.
    const BootFileSet boot_file_set = read_boot_files(image, st);
    u32 boot_volume_serial = 0;
    u32 boot_volume_flags = 0;
    read_boot_volume_serial(image, st, boot_volume_serial, boot_volume_flags);
    install_offer(image, st);

    u64 fb_bytes = 0;
    const FramebufferInfo fb = find_framebuffer(st, fb_bytes);
    const u64 rsdp_phys = find_rsdp(st);

    // Size the memory-map buffer, growing it for as long as the firmware
    // reports it too small.
    usize map_size = 0;
    usize map_key = 0;
    usize descriptor_size = 0;
    u32 descriptor_version = 0;
    EfiStatus status =
        bs->get_memory_map(&map_size, nullptr, &map_key, &descriptor_size, &descriptor_version);
    if (status != efi_buffer_too_small) {
        fatal(st, "cannot size the memory map", status);
    }
    if (descriptor_size < sizeof(EfiMemoryDescriptor)) {
        fatal(st, "unexpected memory map descriptor size");
    }

    u64 map_phys = 0;
    u64 map_pages = 0;
    for (u32 attempt = 0;; ++attempt) {
        if (attempt == max_attempts) {
            fatal(st, "memory map keeps outgrowing its buffer");
        }
        map_pages = pages_for(map_size + spare_descriptors * descriptor_size);
        map_phys = allocate(st, map_pages, "memory map buffer");
        map_size = map_pages * efi_page_size;
        status = bs->get_memory_map(&map_size, reinterpret_cast<void*>(map_phys), &map_key,
                                    &descriptor_size, &descriptor_version);
        if (status == efi_success) {
            break;
        }
        bs->free_pages(map_phys, map_pages);
        if (status != efi_buffer_too_small) {
            fatal(st, "cannot read the memory map", status);
        }
    }
    if (descriptor_size < sizeof(EfiMemoryDescriptor)) {
        fatal(st, "unexpected memory map descriptor size");
    }

    // Every descriptor the buffer can hold fits in the region array, so the
    // conversion of a later map into it cannot run out of room.
    const u64 map_capacity = map_pages * efi_page_size;
    const u32 region_capacity = static_cast<u32>(map_capacity / descriptor_size);
    const u64 regions_phys =
        allocate(st, pages_for(region_capacity * sizeof(MemoryRegion)), "memory region array");
    MemoryRegion* regions = reinterpret_cast<MemoryRegion*>(regions_phys);

    u32 region_count = convert_efi_map(reinterpret_cast<const u8*>(map_phys), map_size,
                                       descriptor_size, regions, region_capacity);
    if (region_count == 0) {
        fatal(st, "cannot convert the memory map");
    }
    const u64 table_pages =
        boot_table_pages_for(boot_coverage_of(regions, region_count, fb, fb_bytes));
    const u64 tables_phys = allocate(st, table_pages, "page tables");
    const u64 stack_phys = allocate(st, stack_pages, "kernel stack");
    const u64 boot_info_phys = allocate(st, 1, "boot info");
    const u64 ap_trampoline_phys = allocate_ap_trampoline(st);

    // Firmware without a watchdog fails this call, which is harmless.
    bs->set_watchdog_timer(0, 0, 0, nullptr);

    // Nothing may allocate from here on: any allocation would change the
    // memory map and invalidate its key. A stale key only re-reads the map
    // into the buffer sized above.
    u32 attempts = 0;
    for (;;) {
        if (attempts == max_attempts) {
            fatal(nullptr, "cannot exit boot services: the memory map keeps changing");
        }
        ++attempts;
        map_size = map_capacity;
        status = bs->get_memory_map(&map_size, reinterpret_cast<void*>(map_phys), &map_key,
                                    &descriptor_size, &descriptor_version);
        if (status != efi_success) {
            fatal(nullptr, "cannot read the final memory map", status);
        }
        status = bs->exit_boot_services(image, map_key);
        if (status == efi_success) {
            break;
        }
        if (status != efi_invalid_parameter) {
            fatal(nullptr, "cannot exit boot services", status);
        }
    }

    // The firmware's interrupt handlers are gone with boot services.
    asm volatile("cli");

    if (attempts > 1) {
        serial::write("boot services exited after ");
        serial::write_dec(attempts);
        serial::write(" attempts\n");
    }

    region_count = convert_efi_map(reinterpret_cast<const u8*>(map_phys), map_size,
                                   descriptor_size, regions, region_capacity);
    if (region_count == 0) {
        fatal(nullptr, "cannot convert the final memory map");
    }

    BootTableArena arena{tables_phys, tables_phys + table_pages * efi_page_size};
    const u64 root =
        build_boot_page_tables(boot_coverage_of(regions, region_count, fb, fb_bytes),
                               kernel.window_phys, arena);
    if (root == 0) {
        fatal(nullptr, "cannot build the page tables");
    }

    BootInfo* info = reinterpret_cast<BootInfo*>(boot_info_phys);
    *info = BootInfo{};
    info->magic = boot_info_magic;
    info->version = boot_info_version;
    info->region_count = region_count;
    info->regions = reinterpret_cast<MemoryRegion*>(kDirectMapBase + regions_phys);
    info->fb = fb;
    info->rsdp_phys = rsdp_phys;
    info->direct_map_base = kDirectMapBase;
    info->kernel_phys_start = kernel.phys_start;
    info->kernel_phys_end = kernel.phys_end;
    info->kernel_window_phys = kernel.window_phys;
    info->ap_trampoline_phys = ap_trampoline_phys;
    info->flags = 0;
    info->edid_bytes = 0;
    info->file_count = boot_file_set.count;
    info->files_phys = boot_file_set.phys;
    boot_info_no_restart(*info);
    info->kernel_elf_phys = kernel.file_phys;
    info->kernel_elf_bytes = kernel.file_bytes;
    info->boot_volume_serial = boot_volume_serial;
    info->boot_volume_flags = boot_volume_flags;

    enter_kernel(root, kDirectMapBase + stack_phys + stack_pages * efi_page_size,
                 kDirectMapBase + boot_info_phys, kernel.entry_virt);
}

}
