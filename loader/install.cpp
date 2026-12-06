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

#include "install.hpp"

#include "../common/format.hpp"
#include "../common/install_plan.hpp"
#include "../common/serial.hpp"
#include "error_line.hpp"

namespace hombre {

namespace {

constexpr u32 max_targets = 9;
constexpr u64 chunk_bytes = u64{install_chunk_sectors} * install_sector_bytes;
constinit u8 read_fill = 0xA5;

struct Handles {
    EfiBootServices* services;
    EfiHandle* list = nullptr;
    usize count = 0;

    explicit Handles(EfiBootServices* bs) : services(bs) {}

    ~Handles() {
        if (list != nullptr) {
            services->free_pool(list);
        }
    }
};

struct Bounce {
    EfiBootServices* services = nullptr;
    u64 base = 0;
    u64 pages = 0;
    u8* data = nullptr;
};

struct BlockDevice {
    EfiBlockIo* io = nullptr;
    u8* bounce = nullptr;
};

struct Target {
    BlockDevice device{};
    Bounce bounce{};
    u64 sectors = 0;
    bool removable = false;
    InstallPartitionTable table = InstallPartitionTable::None;
    char identity[24]{};
};

struct Offering {
    EfiBootServices* services;
    Bounce source{};
    Bounce work{};
    Target targets[max_targets]{};
    u32 count = 0;

    explicit Offering(EfiBootServices* bs) : services(bs) {}

    static void release_bounce(EfiBootServices* bs, Bounce& bounce) {
        if (bounce.services != nullptr) {
            bs->free_pages(bounce.base, static_cast<usize>(bounce.pages));
            bounce.services = nullptr;
        }
    }

    ~Offering() {
        release_bounce(services, source);
        release_bounce(services, work);
        for (u32 i = 0; i < count; ++i) {
            release_bounce(services, targets[i].bounce);
        }
    }
};

u64 pages_for(u64 bytes) {
    return (bytes + efi_page_size - 1) / efi_page_size;
}

bool make_bounce(EfiBootServices* bs, u32 io_align, u64 bytes, Bounce& out) {
    const u64 align = io_align > 1u ? io_align : 1u;
    const u64 pages = pages_for(bytes + align);
    u64 base = 0;
    if (bs->allocate_pages(EfiAllocateType::AllocateAnyPages, EfiMemoryType::LoaderData, pages,
                           &base) != efi_success) {
        return false;
    }
    out.services = bs;
    out.base = base;
    out.pages = pages;
    out.data = reinterpret_cast<u8*>((base + align - 1) & ~(align - 1));
    return true;
}

bool block_read(void* ctx, u64 sector, u32 count, u8* out) {
    BlockDevice& device = *static_cast<BlockDevice*>(ctx);
    read_fill = static_cast<u8>(read_fill ^ 0xFF);
    __builtin_memset(device.bounce, read_fill, count * install_sector_bytes);
    const EfiStatus status =
        device.io->read_blocks(device.io, device.io->media->media_id, sector,
                               count * install_sector_bytes, device.bounce);
    if (status != efi_success) {
        return false;
    }
    __builtin_memcpy(out, device.bounce, count * install_sector_bytes);
    return true;
}

bool block_write(void* ctx, u64 sector, u32 count, const u8* in) {
    BlockDevice& device = *static_cast<BlockDevice*>(ctx);
    __builtin_memcpy(device.bounce, in, count * install_sector_bytes);
    return device.io->write_blocks(device.io, device.io->media->media_id, sector,
                                   count * install_sector_bytes, device.bounce) ==
           efi_success;
}

void say(EfiSystemTable* st, const char* text) {
    serial::write(text);
    char16_t wide[160];
    usize n = 0;
    while (text[n] != '\0' && n + 1 < 160) {
        wide[n] = static_cast<char16_t>(text[n]);
        ++n;
    }
    wide[n] = u'\0';
    st->con_out->output_string(st->con_out, wide);
}

void newline(EfiSystemTable* st) {
    serial::write("\n");
    st->con_out->output_string(st->con_out, u"\r\n");
}

void echo(EfiSystemTable* st, char16_t c) {
    const char16_t text[2] = {c, u'\0'};
    st->con_out->output_string(st->con_out, text);
}

ErrorLine& decimal(ErrorLine& line, u64 value) {
    char digits[21];
    if (format_u64(digits, sizeof digits, value, 10) != 0) {
        line.append(digits);
    }
    return line;
}

bool wait_key(EfiBootServices* bs, EfiSimpleTextInput* input, EfiInputKey& key) {
    for (;;) {
        const EfiStatus status = input->read_key_stroke(input, &key);
        if (status == efi_success) {
            return true;
        }
        if (status != efi_not_ready) {
            return false;
        }
        bs->stall(10000);
    }
}

bool escape_key(const EfiInputKey& key) {
    return key.unicode_char == u'\x1B' || key.scan_code == 0x17;
}

void drain_keys(EfiSimpleTextInput* input) {
    EfiInputKey key{};
    while (input->read_key_stroke(input, &key) == efi_success) {
    }
}

void erase_last(EfiSystemTable* st) {
    st->con_out->output_string(st->con_out, u"\b \b");
}

bool wait_for_install_key(EfiBootServices* bs, EfiSimpleTextInput* input) {
    for (u32 i = 0; i < 30; ++i) {
        EfiInputKey key{};
        const EfiStatus status = input->read_key_stroke(input, &key);
        if (status == efi_success) {
            if (key.unicode_char == u'i' || key.unicode_char == u'I') {
                return true;
            }
        } else if (status != efi_not_ready) {
            return false;
        }
        bs->stall(100000);
    }
    return false;
}

bool choose_target(EfiSystemTable* st, EfiBootServices* bs, EfiSimpleTextInput* input,
                   const Target* targets, u32 count, u32& index) {
    drain_keys(input);
    for (u32 i = 0; i < count; ++i) {
        ErrorLine line("");
        decimal(line, i + 1).append(": ");
        decimal(line, targets[i].sectors / 2048);
        line.append(" MiB, ")
            .append(partition_table_text(targets[i].table))
            .append(", ")
            .append(targets[i].identity);
        if (targets[i].removable) {
            line.append(", removable");
        }
        line.emit(st);
    }
    char number[21]{};
    say(st, "Choose a disk from 1 to ");
    if (format_u64(number, sizeof number, count, 10) != 0) {
        say(st, number);
    }
    say(st, ", Esc to cancel: ");

    EfiInputKey key{};
    if (!wait_key(bs, input, key) || escape_key(key)) {
        newline(st);
        return false;
    }
    echo(st, key.unicode_char);
    newline(st);
    if (key.unicode_char < u'1' || key.unicode_char >= static_cast<char16_t>(u'1' + count)) {
        return false;
    }
    index = static_cast<u32>(key.unicode_char - u'1');
    return true;
}

bool confirm_erase(EfiSystemTable* st, EfiBootServices* bs, EfiSimpleTextInput* input, u32 number,
                   u64 mib) {
    drain_keys(input);
    ErrorLine line("Everything on disk ");
    decimal(line, number).append(" (");
    decimal(line, mib);
    line.append(" MiB) will be erased.").emit(st);
    say(st, "Type YES and press Enter: ");

    YesLine typed;
    for (;;) {
        EfiInputKey key{};
        if (!wait_key(bs, input, key) || escape_key(key)) {
            newline(st);
            return false;
        }
        if (key.unicode_char == u'\r' || key.unicode_char == u'\n') {
            break;
        }
        if (key.unicode_char == u'\b') {
            if (typed.backspace()) {
                erase_last(st);
            }
            continue;
        }
        if (key.unicode_char >= 0x20 && key.unicode_char < 0x7F) {
            typed.push(static_cast<char>(key.unicode_char));
            echo(st, key.unicode_char);
        }
    }
    newline(st);
    return typed.is_yes();
}

bool sector_error(InstallResult result) {
    return result == InstallResult::SourceReadError ||
           result == InstallResult::TargetReadError ||
           result == InstallResult::TargetWriteError ||
           result == InstallResult::VerifyError;
}

void progress(void* ctx, u64 done, u64) {
    if (done % 2048 == 0) {
        EfiSystemTable* st = static_cast<EfiSystemTable*>(ctx);
        serial::write(".");
        st->con_out->output_string(st->con_out, u".");
    }
}

}

void install_offer(EfiHandle image, EfiSystemTable* st) {
    EfiBootServices* bs = st->boot_services;
    bs->set_watchdog_timer(0, 0, 0, nullptr);
    if (st->con_out == nullptr || st->con_in == nullptr) {
        return;
    }
    EfiSimpleTextInput* input = static_cast<EfiSimpleTextInput*>(st->con_in);

    Handles handles{bs};
    const EfiStatus located =
        bs->locate_handle_buffer(EfiLocateSearchType::ByProtocol, &efi_block_io_guid, nullptr,
                                 &handles.count, &handles.list);
    if (located != efi_success || handles.list == nullptr) {
        return;
    }

    EfiLoadedImage* loaded = nullptr;
    if (bs->handle_protocol(image, &efi_loaded_image_guid,
                            reinterpret_cast<void**>(&loaded)) != efi_success ||
        loaded == nullptr) {
        return;
    }
    void* image_path = nullptr;
    if (bs->handle_protocol(loaded->device_handle, &efi_device_path_guid, &image_path) !=
            efi_success ||
        image_path == nullptr) {
        return;
    }

    EfiHandle boot_handle = nullptr;
    EfiBlockIo* boot_io = nullptr;
    u32 boot_matches = 0;
    for (usize i = 0; i < handles.count; ++i) {
        EfiBlockIo* io = nullptr;
        if (bs->handle_protocol(handles.list[i], &efi_block_io_guid,
                                reinterpret_cast<void**>(&io)) != efi_success ||
            io == nullptr || io->media == nullptr || io->media->logical_partition) {
            continue;
        }
        void* path = nullptr;
        if (bs->handle_protocol(handles.list[i], &efi_device_path_guid, &path) != efi_success ||
            path == nullptr) {
            continue;
        }
        if (device_path_starts_with(static_cast<const u8*>(path),
                                    static_cast<const u8*>(image_path))) {
            ++boot_matches;
            boot_handle = handles.list[i];
            boot_io = io;
        }
    }
    if (boot_matches != 1 || boot_io == nullptr || !boot_io->media->media_present ||
        boot_io->media->block_size != install_sector_bytes) {
        return;
    }

    Offering offering{bs};
    if (!make_bounce(bs, boot_io->media->io_align, chunk_bytes, offering.source) ||
        !make_bounce(bs, 0, install_buffer_bytes, offering.work)) {
        return;
    }
    u8* const buffer = offering.work.data;
    BlockDevice source_device{boot_io, offering.source.data};
    const u64 source_sectors =
        boot_io->media->last_block == ~0ull ? 0 : boot_io->media->last_block + 1;
    const InstallSource source{&block_read, &source_device, source_sectors};

    const InstallOutcome analysis = analyze_install_source(source, buffer);
    if (!analysis.ok()) {
        return;
    }
    const u64 required = install_required_sectors(analysis);

    for (usize i = 0; i < handles.count && offering.count < max_targets; ++i) {
        if (handles.list[i] == boot_handle) {
            continue;
        }
        EfiBlockIo* io = nullptr;
        if (bs->handle_protocol(handles.list[i], &efi_block_io_guid,
                                reinterpret_cast<void**>(&io)) != efi_success ||
            io == nullptr || io == boot_io || io->media == nullptr) {
            continue;
        }
        const EfiBlockIoMedia* media = io->media;
        if (media->logical_partition || !media->media_present || media->read_only ||
            media->block_size != install_sector_bytes || media->last_block == ~0ull) {
            continue;
        }
        const u64 sectors = media->last_block + 1;
        if (sectors < required) {
            continue;
        }
        Target& target = offering.targets[offering.count];
        if (!make_bounce(bs, media->io_align, chunk_bytes, target.bounce)) {
            continue;
        }
        target.device.io = io;
        target.device.bounce = target.bounce.data;
        target.sectors = sectors;
        target.removable = media->removable_media;
        u8 first[install_sector_bytes];
        if (!block_read(&target.device, 0, 1, first)) {
            Offering::release_bounce(bs, target.bounce);
            continue;
        }
        target.table = partition_table_kind(first);
        void* path = nullptr;
        if (bs->handle_protocol(handles.list[i], &efi_device_path_guid, &path) != efi_success) {
            path = nullptr;
        }
        device_path_describe(static_cast<const u8*>(path), target.identity,
                             sizeof target.identity);
        ++offering.count;
    }
    if (offering.count == 0) {
        return;
    }

    say(st, "Press I within 3 seconds to install Hombre to a hard disk");
    const bool answer = wait_for_install_key(bs, input);
    newline(st);
    if (!answer) {
        return;
    }

    u32 index = 0;
    if (!choose_target(st, bs, input, offering.targets, offering.count, index)) {
        ErrorLine("Installation cancelled.").emit(st);
        return;
    }
    Target& target = offering.targets[index];
    if (!confirm_erase(st, bs, input, index + 1, target.sectors / 2048)) {
        ErrorLine("Installation cancelled.").emit(st);
        return;
    }

    const InstallTarget target_io{&block_read, &block_write, &target.device};
    const InstallOutcome result =
        install_boot_medium(source, target_io, target.sectors, buffer, &progress, st);
    newline(st);
    if (result.ok()) {
        if (target.device.io->flush_blocks(target.device.io) != efi_success) {
            ErrorLine("Installed, but the disk could not be flushed. Check that it boots.")
                .emit(st);
            return;
        }
        ErrorLine("Installed. Remove the boot medium before the next start.").emit(st);
        return;
    }
    ErrorLine line("Installation failed: ");
    line.append(install_result_text(result.result));
    if (sector_error(result.result)) {
        line.append(" at sector ");
        decimal(line, result.failed_sector);
    }
    line.append(result.target_touched ? ". The disk will not boot."
                                      : ". The disk was not changed.")
        .emit(st);
}

}
