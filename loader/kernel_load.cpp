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

#include "kernel_load.hpp"

#include "../common/boot_info.hpp"
#include "../common/elf.hpp"
#include "../common/kernel_image.hpp"
#include "../common/serial.hpp"
#include "error_line.hpp"

namespace hombre {

namespace {

EfiStatus fail(EfiSystemTable* st, EfiStatus status, const char* text) {
    ErrorLine(text).emit(st);
    return status;
}

EfiStatus fail_status(EfiSystemTable* st, EfiStatus status, const char* text) {
    ErrorLine(text).append(" status=").append_hex(status).emit(st);
    return status;
}

u64 file_pages(u64 bytes) { return (bytes + efi_page_size - 1) / efi_page_size; }

// Reads the whole file into LoaderData pages of its own. The kernel keeps
// them for a warm restart, so they stay allocated on success; a caller that
// fails later gives them back with free_pages.
EfiStatus read_kernel_file(EfiHandle image, EfiSystemTable* st, u8*& buffer, u64& size) {
    EfiBootServices* bs = st->boot_services;

    EfiLoadedImage* loaded_image = nullptr;
    EfiStatus status = bs->handle_protocol(image, &efi_loaded_image_guid,
                                           reinterpret_cast<void**>(&loaded_image));
    if (status != efi_success) {
        return fail_status(st, status, "loaded image protocol unavailable");
    }

    EfiSimpleFileSystem* volume = nullptr;
    status = bs->handle_protocol(loaded_image->device_handle, &efi_simple_file_system_guid,
                                 reinterpret_cast<void**>(&volume));
    if (status != efi_success) {
        return fail_status(st, status, "boot volume has no file system");
    }

    EfiFileProtocol* root = nullptr;
    status = volume->open_volume(volume, &root);
    if (status != efi_success) {
        return fail_status(st, status, "cannot open boot volume");
    }

    EfiFileProtocol* file = nullptr;
    status = root->open(root, &file, u"\\KERNEL.ELF", efi_file_mode_read, 0);
    root->close(root);
    if (status == efi_not_found) {
        return fail(st, status, "KERNEL.ELF not found");
    }
    if (status != efi_success) {
        return fail_status(st, status, "cannot open KERNEL.ELF");
    }

    u64 file_size = 0;
    status = file->set_position(file, efi_file_end_position);
    if (status == efi_success) {
        status = file->get_position(file, &file_size);
    }
    if (status == efi_success) {
        status = file->set_position(file, 0);
    }
    if (status != efi_success) {
        file->close(file);
        return fail_status(st, status, "cannot size KERNEL.ELF");
    }

    u64 memory_phys = 0;
    status = file_size == 0 ? efi_load_error
                            : bs->allocate_pages(EfiAllocateType::AllocateAnyPages,
                                                 EfiMemoryType::LoaderData,
                                                 file_pages(file_size), &memory_phys);
    void* memory = reinterpret_cast<void*>(memory_phys);
    if (status != efi_success) {
        file->close(file);
        return fail_status(st, status, "cannot allocate buffer for KERNEL.ELF");
    }

    usize read_size = file_size;
    status = file->read(file, &read_size, memory);
    file->close(file);
    if (status != efi_success || read_size != file_size) {
        bs->free_pages(memory_phys, file_pages(file_size));
        return fail_status(st, status != efi_success ? status : efi_load_error,
                           "cannot read KERNEL.ELF");
    }

    buffer = static_cast<u8*>(memory);
    size = file_size;
    return efi_success;
}

}

EfiStatus load_kernel(EfiHandle image, EfiSystemTable* st, LoadedKernel& out) {
    EfiBootServices* bs = st->boot_services;

    u8* file = nullptr;
    u64 file_size = 0;
    EfiStatus status = read_kernel_file(image, st, file, file_size);
    if (status != efi_success) {
        return status;
    }

    ElfImage elf{};
    const ElfError error = parse_elf(file, file_size, elf);
    if (error != ElfError::Ok) {
        bs->free_pages(reinterpret_cast<u64>(file), file_pages(file_size));
        ErrorLine("KERNEL.ELF invalid: ").append(to_string(error)).emit(st);
        return efi_load_error;
    }
    // Every range is checked before anything is claimed.
    const KernelLayoutError layout = check_kernel_layout(elf);
    if (layout != KernelLayoutError::Ok) {
        bs->free_pages(reinterpret_cast<u64>(file), file_pages(file_size));
        return fail(st, efi_load_error, to_string(layout));
    }

    // The kernel is linked for the fixed physical address 1 MiB, so each
    // segment is claimed at exactly its own address. The free range above
    // 1 MiB (about 7 MiB on q35 with OVMF) limits the kernel size, not the
    // 64 MiB window. Placing it at any free physical address is a known
    // follow-up.
    u64 phys_start = ~0ull;
    u64 phys_end = 0;
    for (u32 i = 0; i < elf.segment_count; ++i) {
        const Segment& seg = elf.segments[i];
        if (seg.mem_size == 0) {
            continue;
        }

        u64 start = 0;
        u64 end = 0;
        kernel_page_range(seg.paddr, seg.mem_size, start, end);

        u64 claimed = start;
        status = bs->allocate_pages(EfiAllocateType::AllocateAddress, EfiMemoryType::LoaderData,
                                    (end - start) / efi_page_size, &claimed);
        if (status != efi_success) {
            bs->free_pages(reinterpret_cast<u64>(file), file_pages(file_size));
            ErrorLine("cannot claim memory at ").append_hex(start).append(" status=")
                .append_hex(status)
                .append(": kernel does not fit at its fixed physical address").emit(st);
            return status;
        }

        // The pages are identity mapped while boot services run.
        u8* destination = reinterpret_cast<u8*>(seg.paddr);
        __builtin_memcpy(destination, file + seg.file_offset, seg.file_size);
        __builtin_memset(destination + seg.file_size, 0, seg.mem_size - seg.file_size);

        if (start < phys_start) {
            phys_start = start;
        }
        if (end > phys_end) {
            phys_end = end;
        }
    }

    out.entry_virt = elf.entry;
    out.phys_start = phys_start;
    out.phys_end = phys_end;
    // The pages are LoaderData, which the memory map reports as Loader, so
    // the kernel leaves them alone.
    out.file_phys = reinterpret_cast<u64>(file);
    out.file_bytes = file_size;

    serial::write("kernel loaded: entry=0x");
    serial::write_hex(elf.entry);
    serial::write(" segments=");
    serial::write_dec(elf.segment_count);
    serial::write("\n");
    return efi_success;
}

}
