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
#include "../common/format.hpp"
#include "../common/kernel_image.hpp"
#include "../common/kernel_slot.hpp"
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

ErrorLine& decimal(ErrorLine& line, u64 value) {
    char digits[21];
    if (format_u64(digits, sizeof digits, value, 10) != 0) {
        line.append(digits);
    }
    return line;
}

// Reads exactly `bytes` at `offset` of the file, in as many reads as the
// firmware needs.
bool read_exact(EfiFileProtocol* file, u64 offset, u8* out, u64 bytes) {
    if (file->set_position(file, offset) != efi_success) {
        return false;
    }
    u64 done = 0;
    while (done < bytes) {
        usize chunk = bytes - done;
        if (file->read(file, &chunk, out + done) != efi_success || chunk == 0 ||
            chunk > bytes - done) {
            return false;
        }
        done += chunk;
    }
    return true;
}

// HOMBRE.KRN while choose_kernel reads it.
struct SlotContext {
    EfiSystemTable* st;
    EfiFileProtocol* root;
    EfiFileProtocol* file;
};

void slot_invalid(EfiSystemTable* st, const char* why) {
    ErrorLine("loader: HOMBRE.KRN invalid: ").append(why).append(", using KERNEL.ELF").emit(st);
}

bool slot_find(void* ctx, u32& file_bytes) {
    SlotContext& slot = *static_cast<SlotContext*>(ctx);
    EfiStatus status =
        slot.root->open(slot.root, &slot.file, u"\\HOMBRE.KRN", efi_file_mode_read, 0);
    if (status == efi_not_found) {
        slot.file = nullptr;
        return false;
    }
    u64 size = 0;
    if (status == efi_success) {
        status = slot.file->set_position(slot.file, efi_file_end_position);
    }
    if (status == efi_success) {
        status = slot.file->get_position(slot.file, &size);
    }
    if (status != efi_success) {
        if (slot.file != nullptr) {
            slot.file->close(slot.file);
            slot.file = nullptr;
        }
        slot_invalid(slot.st, "cannot open it");
        return false;
    }
    // A file past 4 GiB is still refused by its header's size.
    file_bytes = size > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<u32>(size);
    return true;
}

bool slot_read(void* ctx, u32 offset, u8* out, u32 bytes) {
    SlotContext& slot = *static_cast<SlotContext*>(ctx);
    return read_exact(slot.file, offset, out, bytes);
}

u8* slot_allocate(void* ctx, u32 bytes) {
    EfiBootServices* bs = static_cast<SlotContext*>(ctx)->st->boot_services;
    u64 phys = 0;
    if (bs->allocate_pages(EfiAllocateType::AllocateAnyPages, EfiMemoryType::LoaderData,
                           file_pages(bytes), &phys) != efi_success) {
        return nullptr;
    }
    return reinterpret_cast<u8*>(phys);
}

void slot_release(void* ctx, u8* buffer, u32 bytes) {
    EfiBootServices* bs = static_cast<SlotContext*>(ctx)->st->boot_services;
    bs->free_pages(reinterpret_cast<u64>(buffer), file_pages(bytes));
}

// Waits 1 s, 100 polls 10 ms apart. A key that waits from before the
// prompt counts too, so a key pressed early is not lost. Firmware gives no
// key stroke for Shift alone, so only a key picks KERNEL.ELF here.
bool slot_wait_for_key(void* ctx) {
    EfiSystemTable* st = static_cast<SlotContext*>(ctx)->st;
    ErrorLine("HOMBRE.KRN: press a key for KERNEL.ELF").emit(st);
    if (st->con_in == nullptr) {
        return false;
    }
    EfiSimpleTextInput* input = static_cast<EfiSimpleTextInput*>(st->con_in);
    for (u32 i = 0; i < 100; ++i) {
        EfiInputKey key{};
        if (input->read_key_stroke(input, &key) == efi_success) {
            // The key is taken, so the install offer that follows does not
            // see it.
            while (input->read_key_stroke(input, &key) == efi_success) {
            }
            return true;
        }
        st->boot_services->stall(10000);
    }
    return false;
}

// Reads HOMBRE.KRN's ELF when kernel_slot::choose_kernel picks it. False
// when KERNEL.ELF is to be read instead; whatever HOMBRE.KRN holds, it
// stops nothing.
bool read_slot(EfiSystemTable* st, EfiFileProtocol* root, u8*& buffer, u64& size) {
    SlotContext slot{st, root, nullptr};
    const kernel_slot::SlotIo io{&slot,          &slot_find,    &slot_read,
                                 &slot_allocate, &slot_release, nullptr,
                                 &slot_wait_for_key};
    const kernel_slot::Outcome chosen = kernel_slot::choose_kernel(io);
    if (slot.file != nullptr) {
        slot.file->close(slot.file);
    }
    switch (chosen.choice) {
    case kernel_slot::Choice::Slot: {
        ErrorLine line("loader: HOMBRE.KRN is ");
        decimal(line, chosen.elf_bytes).append(" bytes").emit(st);
        buffer = chosen.elf;
        size = chosen.elf_bytes;
        return true;
    }
    case kernel_slot::Choice::Invalid:
        slot_invalid(st, kernel_slot::to_string(chosen.error));
        break;
    case kernel_slot::Choice::KernelElfChosen:
        ErrorLine("loader: KERNEL.ELF chosen").emit(st);
        break;
    case kernel_slot::Choice::NoSlot:
        break;
    }
    return false;
}

// Reads the kernel into LoaderData pages of its own: the ELF of HOMBRE.KRN
// when it holds a valid one and no key asks otherwise, else KERNEL.ELF. The
// kernel keeps the pages for a warm restart, so they stay allocated on
// success; a caller that fails later gives them back with free_pages.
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

    if (read_slot(st, root, buffer, size)) {
        root->close(root);
        return efi_success;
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

// Claims the kernel window, kKernelWindowSize bytes aligned to
// kKernelWindowAlign below 4 GiB, as LoaderData. The firmware cannot align
// an allocation, so a block one alignment larger is taken and the pages
// before and after the window are given back.
EfiStatus claim_window(EfiBootServices* bs, u64& window) {
    constexpr u64 align_pages = kKernelWindowAlign / efi_page_size;
    constexpr u64 block_pages = kKernelWindowSize / efi_page_size + align_pages - 1;
    u64 block = 0xFFFFFFFFull;
    const EfiStatus status = bs->allocate_pages(EfiAllocateType::AllocateMaxAddress,
                                                EfiMemoryType::LoaderData, block_pages, &block);
    if (status != efi_success) {
        return status;
    }
    window = (block + kKernelWindowAlign - 1) & ~(kKernelWindowAlign - 1);
    const u64 head_pages = (window - block) / efi_page_size;
    const u64 tail_pages = block_pages - head_pages - kKernelWindowSize / efi_page_size;
    if (head_pages != 0) {
        bs->free_pages(block, head_pages);
    }
    if (tail_pages != 0) {
        bs->free_pages(window + kKernelWindowSize, tail_pages);
    }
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

    // The whole window is claimed, not only the segments' pages, so that a
    // warm restart can place a larger kernel in it.
    u64 window = 0;
    status = claim_window(bs, window);
    if (status != efi_success) {
        bs->free_pages(reinterpret_cast<u64>(file), file_pages(file_size));
        return fail_status(st, status, "cannot claim the kernel window below 4 GiB");
    }
    for (u32 i = 0; i < elf.segment_count; ++i) {
        const Segment& seg = elf.segments[i];
        if (seg.mem_size == 0) {
            continue;
        }
        // The pages are identity mapped while boot services run.
        u8* destination = reinterpret_cast<u8*>(window + seg.paddr);
        __builtin_memcpy(destination, file + seg.file_offset, seg.file_size);
        __builtin_memset(destination + seg.file_size, 0, seg.mem_size - seg.file_size);
    }
    u64 phys_start = 0;
    u64 phys_end = 0;
    kernel_phys_span(elf, phys_start, phys_end);

    out.entry_virt = elf.entry;
    out.window_phys = window;
    out.phys_start = window + phys_start;
    out.phys_end = window + phys_end;
    // The pages are LoaderData, which the memory map reports as Loader, so
    // the kernel leaves them alone.
    out.file_phys = reinterpret_cast<u64>(file);
    out.file_bytes = file_size;

    serial::write("kernel loaded: entry=0x");
    serial::write_hex(elf.entry);
    serial::write(" segments=");
    serial::write_dec(elf.segment_count);
    serial::write(" window=0x");
    serial::write_hex(window);
    serial::write("\n");
    return efi_success;
}

}
