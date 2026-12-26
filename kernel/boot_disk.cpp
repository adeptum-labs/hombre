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

#include "archive_mounts.hpp"
#include "boot_disk.hpp"
#include "boot_store.hpp"
#include "boot_framebuffer.hpp"
#include "boot_log.hpp"
#include "boot_monitor.hpp"
#include "bochs_vga.hpp"
#include "clock.hpp"
#include "devlink.hpp"
#include "ahci.hpp"
#include "disk.hpp"
#include "ehci.hpp"
#include "hard_disks.hpp"
#include "hda.hpp"
#include "ide.hpp"
#include "hw_report.hpp"
#include "nap.hpp"
#include "nvme.hpp"
#include "ps2.hpp"
#include "usb_keyboard.hpp"
#include "usb_hotplug.hpp"
#include "usb_storage.hpp"
#include "usb_volumes.hpp"
#include "warm_boot.hpp"

#include "../common/amiga_fs.hpp"
#include "../common/amiga_fs_write.hpp"
#include "../common/floppy_watch.hpp"
#include "../common/boot_disk_kind.hpp"
#include "../common/devlink/wire.hpp"
#include "../common/disk_unit.hpp"
#include "../common/dms.hpp"
#include "../common/floppy_image.hpp"
#include "../common/hardware/floppy.hpp"
#include "../common/image/decode.hpp"
#include "../common/libs/dos/dos.hpp"
#include "../common/libs/exec/exec.hpp"
#include "../common/monitor/choice_source.hpp"
#include "../common/monitor/disk_browser.hpp"
#include "../common/monitor/machine_choice.hpp"
#include "../common/monitor/monitor_prefs.hpp"
#include "net.hpp"
#include "../common/printable.hpp"
#include "../common/serial.hpp"
#include "../common/warm_boot.hpp"
#include "g80/g80_display_api.hpp"
#include "gfx_select.hpp"
#include "amiga/run.hpp"
#include "monitor.hpp"
#include "monitor_store.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "pci.hpp"
#include "sad_disk.hpp"
#include "splash.hpp"
#include "virtio_blk.hpp"
#include "virtio_disk.hpp"

namespace hombre {

namespace {

// Constant initialised, so they sit in .bss without a constructor run:
// the floppy drives DF0: to DF3:.
constinit VirtioBlk drive_devices[kFloppyDrives];

// The hard disks, the virtio ones indexed by their slot and the SATA, IDE
// and NVMe ones after them, and the volumes they carry, which stay mounted
// for dos as the floppy volumes do.
constinit VirtioBlk hard_disk_devices[kMaxHardDisks];
constinit Disk hard_disks[kMaxHardDisks]{};
constinit HardVolume hard_volumes[kMaxHardVolumes]{};
constinit u32 hard_volume_count = 0;
constinit DiskUnits disk_units{};
// The allocator the monitor's inserts take their image pages from.
PhysAllocator* disk_allocator = nullptr;
// The floppy images the loader read from the boot partition, which the
// browser lists as BOOT:.
constinit const BootFile* boot_file_list = nullptr;
constinit u32 boot_file_count = 0;
// The boot files the loader read, ahead of those a restart carried.
constinit u32 boot_files_lasting = 0;
// The volume they were read from, when it may be written; its reader keeps a
// pointer to the window.
constinit BootVolume boot_target{};
constinit bool boot_target_found = false;
constinit Fat32Reader boot_reader{};

// The virtio-blk device in PCI slot kFirstDriveSlot + n is drive n; the one
// in slot kFirstHardDiskSlot + n is hard disk n. The rest of the hard disk
// range stays clear of the floppy fallback, although no disk is opened
// above kFirstHardDiskSlot + kMaxHardDisks - 1.
constexpr u8 kFirstDriveSlot = 0x10;
constexpr u8 kFirstHardDiskSlot = 0x18;
constexpr u8 kLastHardDiskSlot = 0x1F;

constexpr u64 page_size = 4096;
constexpr u64 max_drive_bytes = 8ull << 20;
constexpr u32 max_dms_image_bytes = 2u << 20;
constexpr u32 max_insert_bytes = kBootFileMaxBytes;
// An insert reads this much per poll, so the machine stays responsive. A
// USB stick reads a sector per transfer, so it gets less.
constexpr u32 insert_chunk_bytes = 64u << 10;
constexpr u32 usb_insert_chunk_bytes = 16u << 10;
constexpr u32 startup_read_chunk = 512;
constexpr u32 startup_print_cap = 4096;

// A disk image held in memory that the direct map reaches. phys and pages
// are the allocator's, so the pages can be given back once dos no longer
// reads the image.
struct Image {
    u8* data = nullptr;
    usize bytes = 0;
    u64 phys = 0;
    u64 pages = 0;
};

constexpr u64 pages_for(u64 bytes) {
    return (bytes + page_size - 1) / page_size;
}

void free_image(PhysAllocator& phys_pages, const Image& image) {
    if (image.phys != 0) {
        phys_pages.free_pages(image.phys, image.pages);
    }
}

void copy_text(char* out, u32 capacity, const char* text) {
    u32 i = 0;
    for (; text[i] != '\0' && i + 1 < capacity; ++i) {
        out[i] = text[i];
    }
    out[i] = '\0';
}

void append_text(char* out, u32 capacity, u32& length, const char* text) {
    for (u32 i = 0; text[i] != '\0' && length + 1 < capacity; ++i) {
        out[length++] = text[i];
    }
    out[length] = '\0';
}

void append_dec(char* out, u32 capacity, u32& length, u32 value) {
    char digits[12];
    if (format_u64(digits, sizeof digits, value, 10) != 0) {
        append_text(out, capacity, length, digits);
    }
}

// Starts a drive's device. Logs one line, after the prefix, and returns
// false when a step fails.
bool open_drive(PhysAllocator& phys_pages, MmioMapper& mmio, VirtioBlk& device,
                PciAddress address, const char* prefix) {
    serial::write(prefix);
    if (!device.init(address, mmio, phys_pages)) {
        serial::write("virtio-blk: init failed\n");
        return false;
    }
    serial::write("virtio-blk: ");
    serial::write_dec(device.sector_count());
    serial::write(" sectors\n");
    return true;
}

// Reads the whole drive into fresh pages. Logs one line and returns false on
// failure. The pages are only given back when the device can no longer
// write to them.
bool read_drive(PhysAllocator& phys_pages, VirtioBlk& device, const char* prefix,
                Image& drive) {
    const u64 sectors = device.sector_count();
    serial::write(prefix);
    if (sectors == 0) {
        serial::write("disk: empty drive\n");
        return false;
    }
    if (sectors > max_drive_bytes / kVirtioBlkSectorSize) {
        serial::write("disk too large\n");
        return false;
    }
    const u64 bytes = sectors * kVirtioBlkSectorSize;
    const u64 page_count = pages_for(bytes);
    const u64 buffer = phys_pages.alloc_pages(page_count);
    if (buffer == 0) {
        serial::write("virtio-blk: no memory\n");
        return false;
    }
    if (!device.read(0, static_cast<u32>(sectors), buffer)) {
        serial::write("virtio-blk: read failed\n");
        if (!device.quiesced()) {
            serial::write(prefix);
            serial::write("virtio-blk: device not reset, buffer kept\n");
        } else {
            phys_pages.free_pages(buffer, page_count);
        }
        return false;
    }
    serial::write("virtio-blk: read ok\n");
    drive = Image{phys_pages.to_ptr(buffer), static_cast<usize>(bytes), buffer, page_count};
    return true;
}

void write_dms_error(DmsError error, const DmsInfo& info, const char* prefix) {
    serial::write(prefix);
    serial::write("disk: dms error: ");
    serial::write(dms_error_name(error));
    if (info.failed_track != dms_detail::no_track) {
        serial::write(" track ");
        serial::write_dec(info.failed_track);
    }
    serial::write("\n");
}

// Unpacks the DMS archive in `drive` into fresh pages. Logs one line and
// returns false on failure, giving back any pages it took. The archive's
// pages stay the caller's to free.
bool unpack_dms(PhysAllocator& phys_pages, const Image& drive, const char* prefix,
                Image& image, DmsInfo* info_out = nullptr) {
    DmsInfo info;
    const DmsError header = dms_read_header(drive.data, drive.bytes, info);
    if (header != DmsError::Ok) {
        write_dms_error(header, info, prefix);
        return false;
    }
    serial::write(prefix);
    if (info.image_bytes == 0 || info.image_bytes > max_dms_image_bytes) {
        serial::write("disk: bad image size\n");
        return false;
    }
    const u64 out_pages = pages_for(info.image_bytes);
    const u64 work_pages = pages_for(sizeof(DmsWork));
    const u64 out_phys = phys_pages.alloc_pages(out_pages);
    const u64 work_phys = phys_pages.alloc_pages(work_pages);
    if (out_phys == 0 || work_phys == 0) {
        serial::write("disk: no memory\n");
        if (out_phys != 0) {
            phys_pages.free_pages(out_phys, out_pages);
        }
        if (work_phys != 0) {
            phys_pages.free_pages(work_phys, work_pages);
        }
        return false;
    }
    u8* out = phys_pages.to_ptr(out_phys);
    // The pages come back zeroed, as the unpacker needs.
    DmsWork& work = *reinterpret_cast<DmsWork*>(phys_pages.to_ptr(work_phys));
    const DmsError error =
        dms_unpack(drive.data, drive.bytes, out, info.image_bytes, work, info);
    // The work pages are always done with; the output goes back on failure.
    phys_pages.free_pages(work_phys, work_pages);
    if (error != DmsError::Ok) {
        write_dms_error(error, info, "");
        phys_pages.free_pages(out_phys, out_pages);
        return false;
    }
    serial::write("disk: DMS ");
    serial::write(dms_mode_name(info.mode));
    serial::write(", ");
    serial::write_dec(info.tracks_unpacked);
    serial::write(" tracks\n");
    if (info.filler_tracks != 0) {
        serial::write(prefix);
        serial::write("disk: DMS: ");
        serial::write_dec(info.filler_tracks);
        serial::write(" tracks hold no data (DMS!!ERR), the first track ");
        serial::write_dec(info.first_filler_track);
        serial::write("\n");
    }
    if (info.first_filler_track == 0) {
        serial::write(prefix);
        serial::write("disk: DMS: track 0 is missing from the archive: no boot block\n");
    }
    image = Image{out, info.image_bytes, out_phys, out_pages};
    if (info_out != nullptr) {
        *info_out = info;
    }
    return true;
}

u32 read_le32(const u8* data) {
    return u32{data[0]} | u32{data[1]} << 8 | u32{data[2]} << 16 | u32{data[3]} << 24;
}

// The size an ADZ's gzip trailer gives, little-endian. A drive image is
// zero-padded to a whole sector, so the trailer can lie up to 511 bytes
// before the end of what read_drive read.
bool adz_image_bytes(const u8* data, usize bytes, u32& out) {
    constexpr u32 kDdBytes = 901120;
    constexpr u32 kHdBytes = 1802240;
    constexpr usize kMaxPadding = kVirtioBlkSectorSize - 1;
    if (bytes < 4) {
        return false;
    }
    const usize first = bytes > kMaxPadding + 4 ? bytes - kMaxPadding - 4 : 0;
    for (usize at = bytes - 4;; --at) {
        bool tail_zero = true;
        for (usize i = at + 4; i < bytes && tail_zero; ++i) {
            tail_zero = data[i] == 0;
        }
        const u32 size = read_le32(data + at);
        if (tail_zero && (size == kDdBytes || size == kHdBytes)) {
            out = size;
            return true;
        }
        if (at == first) {
            return false;
        }
    }
}

// The pages an image decode takes for its decoder object, given back by the
// release of the allocation that took them.
struct AdzDecoderPages {
    struct Block {
        u64 phys;
        u64 pages;
    };
    PhysAllocator* phys_pages;
    u32 count;
    Block blocks[4];
};

void* adz_decoder_alloc(void* ctx, usize bytes) {
    AdzDecoderPages& decoder = *static_cast<AdzDecoderPages*>(ctx);
    if (decoder.count == sizeof decoder.blocks / sizeof decoder.blocks[0]) {
        return nullptr;
    }
    const u64 pages = pages_for(bytes);
    const u64 phys = decoder.phys_pages->alloc_pages(pages);
    if (phys == 0) {
        return nullptr;
    }
    decoder.blocks[decoder.count++] = AdzDecoderPages::Block{phys, pages};
    return decoder.phys_pages->to_ptr(phys);
}

void adz_decoder_release(void* ctx, void* block, usize) {
    AdzDecoderPages& decoder = *static_cast<AdzDecoderPages*>(ctx);
    for (u32 i = 0; i < decoder.count; ++i) {
        if (decoder.phys_pages->to_ptr(decoder.blocks[i].phys) == block) {
            decoder.phys_pages->free_pages(decoder.blocks[i].phys, decoder.blocks[i].pages);
            decoder.blocks[i] = decoder.blocks[--decoder.count];
            return;
        }
    }
}

void free_adz_decoder_pages(AdzDecoderPages& decoder) {
    for (u32 i = 0; i < decoder.count; ++i) {
        decoder.phys_pages->free_pages(decoder.blocks[i].phys, decoder.blocks[i].pages);
    }
    decoder.count = 0;
}

// Unpacks the ADZ archive in `drive` into fresh pages. Logs one line and
// returns false on failure, giving back any pages it took. The archive's
// pages stay the caller's to free.
bool unpack_adz(PhysAllocator& phys_pages, const Image& drive, const char* prefix,
                Image& image) {
    u32 image_bytes = 0;
    serial::write(prefix);
    if (!adz_image_bytes(drive.data, drive.bytes, image_bytes)) {
        serial::write("disk: bad image size\n");
        return false;
    }
    const u64 out_pages = pages_for(image_bytes);
    const u64 out_phys = phys_pages.alloc_pages(out_pages);
    if (out_phys == 0) {
        serial::write("disk: no memory\n");
        return false;
    }
    AdzDecoderPages decoder{&phys_pages, 0, {}};
    const image::Allocator allocator{&decoder, adz_decoder_alloc, adz_decoder_release};
    u8* out = phys_pages.to_ptr(out_phys);
    const image::Status status = image::inflate_gzip(drive.data, drive.bytes, allocator,
                                                     allocator, out, image_bytes);
    free_adz_decoder_pages(decoder);
    if (status != image::Status::Ok) {
        serial::write("disk: ADZ unpack failed\n");
        phys_pages.free_pages(out_phys, out_pages);
        return false;
    }
    serial::write("disk: ADZ\n");
    image = Image{out, image_bytes, out_phys, out_pages};
    return true;
}

// Names come off the disk, so they go through the printable filter.
void write_name(const char* name, usize max) {
    char text[40];
    sanitize_text(text, sizeof(text), name, max);
    serial::write(text);
}

struct ListContext {
    u32 count;
};

void print_entry(void* ctx, const DirEntry& entry) {
    static_cast<ListContext*>(ctx)->count += 1;
    serial::write("  ");
    write_name(entry.name, sizeof(entry.name));
    if (entry.is_dir) {
        serial::write_char('/');
    }
    serial::write_char('\n');
}

void print_root(const AdfVolume& volume) {
    ListContext context{0};
    const FsError error = adf_list(volume, "", &print_entry, &context);
    if (error != FsError::Ok) {
        serial::write("disk: list error: ");
        serial::write(fs_error_name(error));
        serial::write("\n");
    } else if (context.count == 0) {
        serial::write("  (empty)\n");
    }
}

// Prints `count` bytes of text, two spaces in front of every line. CR is
// dropped, so CRLF and LF both end a line, and bytes that are not printable
// ASCII show as '.'.
void print_text(const u8* text, u32 count, bool& at_line_start) {
    for (u32 i = 0; i < count; ++i) {
        const u8 c = text[i];
        if (c == '\r') {
            continue;
        }
        if (at_line_start) {
            serial::write("  ");
            at_line_start = false;
        }
        if (c == '\n') {
            serial::write_char('\n');
            at_line_start = true;
        } else {
            serial::write_char(printable_char(c));
        }
    }
}

void print_startup_sequence(const AdfVolume& volume) {
    DirEntry file;
    if (adf_find(volume, "S/Startup-Sequence", file) != FsError::Ok || file.is_dir) {
        serial::write("S:Startup-Sequence: not found\n");
        return;
    }
    serial::write("S:Startup-Sequence:\n");

    const u32 limit = file.size < startup_print_cap ? file.size : startup_print_cap;
    u8 chunk[startup_read_chunk];
    bool at_line_start = true;
    u32 inconsistent_total = 0;
    FsError error = FsError::Ok;
    for (u32 offset = 0; offset < limit;) {
        const u32 want = limit - offset < startup_read_chunk ? limit - offset : startup_read_chunk;
        u32 got = 0;
        u32 inconsistent = 0;
        error = adf_read(volume, file, offset, chunk, want, got, &inconsistent);
        inconsistent_total += inconsistent;
        print_text(chunk, got, at_line_start);
        if (error != FsError::Ok || got == 0) {
            break;
        }
        offset += got;
    }
    if (!at_line_start) {
        serial::write_char('\n');
    }
    if (file.size > limit) {
        serial::write("  ...\n");
    }
    if (error != FsError::Ok) {
        serial::write("disk: read error: ");
        serial::write(fs_error_name(error));
        serial::write("\n");
    }
    if (inconsistent_total != 0) {
        serial::write("disk: ");
        serial::write_dec(inconsistent_total);
        serial::write(" inconsistent data blocks\n");
    }
}

// Reads the drive's disk and unpacks it when it is a DMS or ADZ archive.
// Logs, after the prefix, and returns false when a step fails. packed tells
// whether the drive held an archive.
bool load_disk(PhysAllocator& phys_pages, MmioMapper& mmio, VirtioBlk& device,
               PciAddress address, const char* prefix, Image& image, bool& packed) {
    if (!open_drive(phys_pages, mmio, device, address, prefix)) {
        return false;
    }
    Image drive;
    if (!read_drive(phys_pages, device, prefix, drive)) {
        return false;
    }
    const DiskFormat format = detect_disk_format(drive.data, drive.bytes);
    packed = format == DiskFormat::Dms || format == DiskFormat::Adz;
    switch (format) {
    case DiskFormat::Dms: {
        const bool ok = unpack_dms(phys_pages, drive, prefix, image);
        free_image(phys_pages, drive);
        return ok;
    }
    case DiskFormat::Adz: {
        const bool ok = unpack_adz(phys_pages, drive, prefix, image);
        free_image(phys_pages, drive);
        return ok;
    }
    case DiskFormat::Adf:
        serial::write(prefix);
        serial::write("disk: ADF\n");
        image = drive;
        return true;
    case DiskFormat::Unknown:
        serial::write(prefix);
        serial::write("disk: unknown format\n");
        free_image(phys_pages, drive);
        return false;
    }
    return false;
}

// Mounts the disk's volume. Logs, after the prefix, the volume or why it
// does not mount.
BootDiskVerdict mount_disk(const Image& image, const char* prefix, AdfVolume& volume) {
    const BootDiskVerdict verdict = classify_boot_disk(image.data, image.bytes, volume);
    serial::write(prefix);
    if (verdict.kind == BootDiskKind::BootBlock) {
        serial::write("disk: ");
        serial::write(boot_disk_reason(verdict));
        serial::write("\n");
        return verdict;
    }
    if (verdict.kind == BootDiskKind::NotBootable) {
        serial::write(drive_disk(verdict) == DriveDisk::NotDos ? "disk: no file system: "
                                                                : "disk: mount error: ");
        serial::write(fs_error_name(verdict.mount_error));
        serial::write("\n");
        return verdict;
    }
    if (!volume.bootblock_checksum_ok) {
        serial::write("disk: bootblock checksum bad\n");
        serial::write(prefix);
    }
    serial::write("volume: ");
    write_name(volume.name, sizeof(volume.name));
    serial::write(volume.ffs ? " (FFS)\n" : " (OFS)\n");
    return verdict;
}

// The start of a prefs file of the volume, if it holds one.
template <u32 N>
bool read_prefs_file(const AdfVolume& volume, const char* path, u8 (&line)[N], u32& read) {
    DirEntry file{};
    if (adf_find(volume, path, file) != FsError::Ok || file.is_dir) {
        return false;
    }
    read = 0;
    return adf_read(volume, file, 0, line, sizeof line, read) == FsError::Ok;
}

// The choices the boot restores, each described once. carried, in_store and
// in_file say whether a restart, the boot store or a volume's prefs file has
// the choice, and fill in value when it does. picked says whether the user
// chose in the monitor meanwhile, take puts the value from source in place,
// and log says where it came from.

// Never carried by a restart.
struct ThemeChoice {
    chrome::Theme value = chrome::kDefaultTheme;
    ChoiceSource source = ChoiceSource::Default;

    bool carried(u32) { return false; }
    bool in_store() { return monitor_store::load_theme(boot_store_text(), value); }
    bool in_file(const AdfVolume& volume) {
        u8 line[64]{};
        u32 read = 0;
        return read_prefs_file(volume, "Prefs/Env-Archive/Sys/monitor.prefs", line, read) &&
               monitor_prefs::parse_theme(reinterpret_cast<const char*>(line), read, value);
    }
    bool picked() const { return boot_monitor::theme_picked(); }

    void take() {
        chrome::set_theme(value);
        monitor_set_theme(value);
        if (source == ChoiceSource::File) {
            monitor_store_theme(value);
        }
    }

    void log(const char* from) const {
        serial::write("theme: ");
        serial::write(monitor_prefs::theme_name(value));
        serial::write(", ");
        serial::write(from);
        serial::write("\n");
    }
};

struct VolumeChoice {
    Volume value;
    ChoiceSource source = ChoiceSource::Default;

    // Set at once, before anything can play.
    bool carried(u32 warm_flags) {
        if (!warm_volume(warm_flags, value.level, value.muted)) {
            return false;
        }
        set_master_volume(value);
        return true;
    }
    bool in_store() { return monitor_store::load_volume(boot_store_text(), value); }
    // A file that does not hold a volume counts as none.
    bool in_file(const AdfVolume& volume) {
        u8 line[64]{};
        u32 read = 0;
        return read_prefs_file(volume, "Prefs/Env-Archive/Sys/volume.prefs", line, read) &&
               monitor_prefs::parse_volume(reinterpret_cast<const char*>(line), read, value);
    }
    bool picked() const { return boot_monitor::volume_picked(); }

    void take() {
        if (source == ChoiceSource::Carried) {
            // Stored again when the store holds another.
            Volume stored;
            if (!monitor_store::load_volume(boot_store_text(), stored) ||
                stored.level != value.level || stored.muted != value.muted) {
                monitor_store_volume(value, true);
            }
            return;
        }
        set_master_volume(value);
        if (source == ChoiceSource::File) {
            monitor_store_volume(value, true);
        }
    }

    void log(const char* from) const {
        Volume volume;
        chosen_master_volume(volume);
        serial::write("sound: volume ");
        serial::write_dec(volume.level);
        serial::write(volume.muted ? "% muted, " : "%, ");
        serial::write(from);
        serial::write("\n");
    }
};

// The processor, chip set, floppy speed, joystick and maximum speed tick.
struct HardwareChoice {
    monitor_prefs::Hardware value;
    ChoiceSource source = ChoiceSource::Default;

    bool carried(u32 warm_flags) {
        u8 cpu = 0;
        u8 chipset = 0;
        u8 floppy = 0;
        u8 joystick = 1;
        u8 max_speed = 0;
        bool unsaved = false;
        if (!warm_hardware(warm_flags, cpu, chipset, floppy, joystick, max_speed, unsaved)) {
            return false;
        }
        value = monitor_prefs::hardware_from_codes(cpu, chipset, floppy, joystick, max_speed);
        g_machine_choice.carry(value, unsaved);
        return true;
    }
    bool in_store() { return monitor_store::load_hardware(boot_store_text(), value); }
    bool in_file(const AdfVolume& volume) {
        u8 line[96]{};
        u32 read = 0;
        return read_prefs_file(volume, "Prefs/Env-Archive/Sys/hardware.prefs", line, read) &&
               monitor_prefs::parse_hardware(reinterpret_cast<const char*>(line), read, value);
    }
    bool picked() const { return g_machine_choice.picked(); }

    void take() {
        if (source == ChoiceSource::Carried) {
            return;
        }
        g_machine_choice.set_saved(value);
        if (source == ChoiceSource::File) {
            g_machine_choice.mark_unsaved();
        }
    }

    void log(const char* from) const {
        const monitor_prefs::Hardware hardware = g_machine_choice.chosen();
        serial::write("hardware: ");
        serial::write(monitor_prefs::cpu_label(hardware.cpu));
        serial::write(", ");
        serial::write(monitor_prefs::chipset_label(hardware.chipset));
        serial::write(", ");
        serial::write(monitor_prefs::floppy_label(hardware.floppy));
        serial::write(", ");
        serial::write(monitor_prefs::joystick_label(hardware.joystick));
        if (hardware.max_speed == monitor_prefs::MaxSpeedChoice::On) {
            serial::write(", maximum speed");
        }
        serial::write(", ");
        serial::write(from);
        serial::write("\n");
    }
};

struct SavedChoices {
    ThemeChoice theme;
    VolumeChoice volume;
    HardwareChoice hardware;

    // In the order they are taken and logged.
    template <typename Act>
    void each(Act act) {
        act(theme);
        act(volume);
        act(hardware);
    }
};

// The drive a virtio-blk device at the address is: its PCI slot on bus 0,
// or kFloppyDrives for none.
u32 drive_of(PciAddress address) {
    if (address.bus != 0 || address.function != 0 || address.device < kFirstDriveSlot ||
        address.device >= kFirstDriveSlot + kFloppyDrives) {
        return kFloppyDrives;
    }
    return address.device - kFirstDriveSlot;
}

// True for the device slots that hold hard disks, which the floppy
// discovery leaves alone.
bool in_hard_disk_slot(PciAddress address) {
    return address.bus == 0 && address.device >= kFirstHardDiskSlot &&
           address.device <= kLastHardDiskSlot;
}

bool same_address(PciAddress a, PciAddress b) {
    return a.bus == b.bus && a.device == b.device && a.function == b.function;
}

// The volumes stay mounted for as long as dos holds their disk, and the
// image pages behind them are given back once a replacement has dropped
// every lock and open file of the old disk.
constinit AdfVolume drive_volumes[kFloppyDrives]{};

constinit Image drive_images[kFloppyDrives]{};
// Counts the changes to each drive's image, so the boot's wait for a disk
// sees one the monitor makes.
constinit u32 image_changes[kFloppyDrives]{};
// Where each drive's image came from, which a warm restart needs to know:
// the index of a boot file, or one of these.
constexpr i32 kSourceDevice = -1;  // the drive's own device, or no image
constexpr i32 kSourceOther = -2;   // a file of a partition or stick, or the dev link's
constinit i32 image_sources[kFloppyDrives]{kSourceDevice, kSourceDevice, kSourceDevice,
                                           kSourceDevice};
constinit DiskUnits floppy_units{};
// The boot waits at the sad disk for a disk in DF0: to boot.
constinit bool sad_disk_waiting = false;

// --- floppy media ------------------------------------------------------------

constinit FloppyWatch floppy_watches[kFloppyDrives]{};
PhysAllocator* watch_pages = nullptr;
u64 watch_scratch = 0;  // a page the signature reads go to
u64 write_bounce = 0;   // the page a device save goes out from
u64 watch_next_us = 0;
constexpr u64 media_poll_us = 1000000;

// The signature of the drive's medium, read into the page. False when a
// read fails.
bool floppy_signature(VirtioBlk& device, u64 page, MediumSignature& out) {
    return read_medium_signature(
        device.sector_count(),
        [&](u64 sector) -> const u8* {
            return device.read(sector, 1, page) ? watch_pages->to_ptr(page) : nullptr;
        },
        out);
}

// The pages the signature reads go to and the saves go out from, allocated
// once for the boot and the polls after it.
bool floppy_scratch_start(PhysAllocator& phys_pages) {
    watch_pages = &phys_pages;
    if (watch_scratch == 0) {
        watch_scratch = phys_pages.alloc_pages(1);
        write_bounce = phys_pages.alloc_pages(1);
    }
    return watch_scratch != 0;
}

enum class SaveKind : u8 { None, Device, Partition, Fat };

constexpr u32 kMaxImageSectors = 1802240 / FloppyImage::kSectorBytes;

// Where a drive's image is saved, and how its sectors map onto the medium.
struct ImageSave {
    SaveKind kind;
    u32 drive;                    // the drive it serves, for the model and the watch
    BlockSource partition;        // Partition: the hard volume's source
    UsbVolumeMount stick;         // Fat: the stick's window with write, guarded
    bool on_stick;                // Fat: else on the boot volume, through window
    FatDiskWindow window;
    BlockCache* cache;            // Fat: flushed after each change
    const void* medium;           // with sector[0], tells one file from another
    bool carried;                 // where is a path a restart inserts from again
    ImageFile pin;                // Partition: the file dos keeps out of use
    char where[kDiskPathBytes];   // "its drive", "DH0:Disks/x.adf", "BOOT:x.adf"
    u64 sector[kMaxImageSectors];  // Partition: block; Fat: window sector
};
static_assert(kDiskPathBytes <= warm_boot::kWarmTargetBytes);
static_assert(__is_trivially_copyable(ImageSave));

// The drive's FloppyImage, which dos's volume and trackdisk's unit read and
// write, and where it is saved. The next image is made ready in the spare,
// so that a change dos refuses leaves the drive's slot as it was.
struct Slot {
    FloppyImage image;
    ImageSave save;
};

constinit Slot slots[kFloppyDrives + 1]{};
constinit u8 slot_of[kFloppyDrives]{0, 1, 2, 3};
constinit u8 spare_slot = kFloppyDrives;
constinit bool failure_seen[kFloppyDrives]{};
// Sectors disk DMA changed in memory, per drive and track.
constinit u32 dma_dirty[kFloppyDrives][kFloppyTracks]{};
// The paths a restart is to insert the drives' disks from again.
constinit char image_targets[kFloppyDrives][kDiskPathBytes]{};

Slot& drive_slot(u32 n) {
    return slots[slot_of[n]];
}

u8* writable_data(u32 n) {
    const FloppyImage& image = drive_slot(n).image;
    return image.writable() ? image.data() : nullptr;
}

bool dma_pending(u32 n) {
    for (const u32& mask : dma_dirty[n]) {
        if (__atomic_load_n(&mask, __ATOMIC_ACQUIRE) != 0) {
            return true;
        }
    }
    return false;
}

// Saves what disk DMA changed. Sectors of a disk that may not be saved any
// more are dropped.
void save_dma_writes(u32 n) {
    FloppyImage& image = drive_slot(n).image;
    const u32 per_track = image.sectors() / kFloppyTracks;
    bool saved = false;
    for (u32 track = 0; track < kFloppyTracks; ++track) {
        const u32 mask = __atomic_exchange_n(&dma_dirty[n][track], 0, __ATOMIC_ACQUIRE);
        for (u32 sector = 0; sector < per_track; ++sector) {
            if ((mask & (1u << sector)) != 0) {
                saved = image.save(track * per_track + sector) || saved;
            }
        }
    }
    if (saved) {
        image.flush();
    }
}

// Not by assignment from a temporary, which would take stack for one. All
// zero is a save of kind None.
void clear_save(ImageSave& save) {
    __builtin_memset(static_cast<void*>(&save), 0, sizeof save);
}

void clear_slot(Slot& slot) {
    slot.image.detach();
    clear_save(slot.save);
}

void set_floppy_unit(u32 n) {
    drive_slot(n).image.fill_unit(floppy_units.unit[n]);
    floppy_units.unit[n].changes = image_changes[n];
}

// One unit per drive. A drive without a disk has no sectors, so OpenDevice
// succeeds and TD_CHANGESTATE says there is no disk, as on an Amiga.
void start_floppy_units() {
    floppy_units = DiskUnits{};
    floppy_units.count = kFloppyDrives;
    for (u32 n = 0; n < kFloppyDrives; ++n) {
        DiskUnit& unit = floppy_units.unit[n];
        unit.product[0] = 'D';
        unit.product[1] = 'F';
        unit.product[2] = static_cast<char>('0' + n);
        set_floppy_unit(n);
    }
}

// A warm restart, run from the timer interrupt, may stop this code anywhere
// and read the drive (boot_disk_warm_drives): the image goes out first, the
// source is set, and the image comes back with its data pointer last, so the
// restart sees either no image or the new one with its own source.
void remember_image(u32 n, const Image& image, i32 source = kSourceDevice) {
    Image& kept = drive_images[n];
    __atomic_store_n(&kept.data, nullptr, __ATOMIC_RELEASE);
    __atomic_store_n(&image_sources[n], source, __ATOMIC_RELEASE);
    kept.bytes = image.bytes;
    kept.phys = image.phys;
    kept.pages = image.pages;
    __atomic_store_n(&kept.data, image.data, __ATOMIC_RELEASE);
    ++image_changes[n];
    set_floppy_unit(n);
    set_floppy_model_image(n, image.data, static_cast<u32>(image.bytes));
    set_floppy_model_writable(n, writable_data(n));
}

void forget_image(PhysAllocator& phys_pages, u32 n) {
    set_floppy_model_image(n, nullptr, 0);
    const Image old = drive_images[n];
    // The data pointer first, as remember_image orders it.
    __atomic_store_n(&drive_images[n].data, nullptr, __ATOMIC_RELEASE);
    drive_images[n] = Image{};
    __atomic_store_n(&image_sources[n], kSourceDevice, __ATOMIC_RELEASE);
    ++image_changes[n];
    image_targets[n][0] = '\0';
    // The model holds the disk no more, so no further write can come.
    save_dma_writes(n);
    clear_slot(drive_slot(n));
    set_floppy_unit(n);
    free_image(phys_pages, old);
}

ImageSave& save_of(void* ctx) { return *static_cast<ImageSave*>(ctx); }

// Writes a sector to the drive's own device, unless it holds another disk
// by now: the poll then reads that one.
bool write_to_device(u32 n, u32 sector, const u8* data) {
    VirtioBlk& device = drive_devices[n];
    FloppyWatch& watch = floppy_watches[n];
    const bool same = watch.may_write([&](MediumSignature& now) {
        return device.refresh_capacity() && floppy_signature(device, write_bounce, now);
    });
    if (!same) {
        return false;
    }
    __builtin_memcpy(watch_pages->to_ptr(write_bounce), data, kVirtioBlkSectorSize);
    if (!device.write(sector, 1, write_bounce)) {
        return false;
    }
    watch.wrote(sector, data);
    return true;
}

bool save_write(void* ctx, u32 sector, const u8* data) {
    const ImageSave& s = save_of(ctx);
    switch (s.kind) {
    case SaveKind::Device:
        return write_to_device(s.drive, sector, data);
    case SaveKind::Partition:
        return s.partition.write(s.partition.ctx, static_cast<u32>(s.sector[sector]), data);
    case SaveKind::Fat:
        return s.on_stick ? usb_volume_mount_write(s.stick, s.sector[sector], data)
                          : s.window.write(s.window.ctx, s.sector[sector], data);
    case SaveKind::None:
        break;
    }
    return false;
}

bool save_flush(void* ctx) {
    const ImageSave& s = save_of(ctx);
    switch (s.kind) {
    case SaveKind::Device:
        floppy_watches[s.drive].recheck();
        return drive_devices[s.drive].flush();
    case SaveKind::Partition:
        return s.partition.flush == nullptr || s.partition.flush(s.partition.ctx);
    case SaveKind::Fat:
        return (!s.on_stick || s.stick.valid()) && s.cache->flush();
    case SaveKind::None:
        break;
    }
    return false;
}

void save_written(void* ctx, u32) {
    floppy_model_written(save_of(ctx).drive);
}

ImageStore store_of(ImageSave& save) {
    return ImageStore{&save, &save_write, &save_flush, &save_written};
}

// Where an image came from.
struct ImageOrigin {
    i32 source = kSourceDevice;   // image_sources' value for it
    SaveKind kind = SaveKind::None;
    const char* why = nullptr;    // why it stays write-protected, when known up front
    // Partition
    u32 hard = 0;
    AdfFileStamp file{};          // as it was when the reading began
    // Fat: the file, found by the reader on a stick's mount or on the boot
    // volume
    Fat32Reader* reader = nullptr;
    Fat32File fat_file{};
    const UsbVolumeMount* stick = nullptr;   // null for the boot volume
    BlockCache* cache = nullptr;
    const char* path = "";        // the browser's path of the file
};

// Fills save for an image that is its drive's whole device.
const char* save_to_device(ImageSave& save, u32 n, const Image& image) {
    const VirtioBlk& device = drive_devices[n];
    if (device.read_only()) {
        return "read-only drive";
    }
    if (device.sector_count() != image.bytes / kVirtioBlkSectorSize || write_bounce == 0) {
        return "image is not the whole drive";
    }
    save.kind = SaveKind::Device;
    save.medium = &device;
    copy_text(save.where, sizeof save.where, "its drive");
    return nullptr;
}

// Whether drive n already saves to the file, which dos then pins for it.
bool saves_to(u32 n, const ImageFile& file) {
    const ImageFile& held = drive_slot(n).save.pin;
    return held.used && held.volume == file.volume && held.header_block == file.header_block;
}

// Fills save for an image read from a file of a partition. The volume is
// read again, as a disk tool may have formatted the partition since boot.
const char* save_to_partition(ImageSave& save, u32 n, const Image& image,
                              const ImageOrigin& origin, const Dos* dos) {
    const AdfVolume& mounted = hard_volumes[origin.hard].volume;
    const ImageFile pin{true, kFloppyDrives + origin.hard,
                        origin.file.header_block};
    if (mounted.source.write == nullptr) {
        return "partition cannot be written";
    }
    if (dos != nullptr && !dos->has_disk(pin.volume)) {
        return "partition held out of use";
    }
    AdfVolume volume{};
    if (adf_mount_partition(mounted.source, mounted.first_block, mounted.block_count,
                            mounted.reserved, volume) != FsError::Ok) {
        return "partition cannot be read";
    }
    if (!volume.ffs) {
        return "OFS partition";
    }
    char partition[kDiskPartitionBytes];
    char rest[kDiskPathBytes];
    disk_browser_split(origin.path, partition, rest);
    AdfFileStamp now{};
    if (adf_file_stamp(volume, rest, now) != FsError::Ok || !(now == origin.file)) {
        return "file changed while read";
    }
    if (origin.file.size != image.bytes) {
        return "file size";
    }
    if (dos != nullptr && !saves_to(n, pin) && dos->file_in_use(pin.volume, pin.header_block)) {
        return "file in use";
    }
    const u32 sectors = static_cast<u32>(image.bytes / kVirtioBlkSectorSize);
    if (adf_file_blocks(volume, pin.header_block, save.sector, sectors) != FsError::Ok) {
        return "file blocks unusable";
    }
    for (u32 i = 0; i < sectors; ++i) {
        save.sector[i] += volume.first_block;
    }
    save.kind = SaveKind::Partition;
    save.partition = volume.source;
    save.medium = volume.source.ctx;
    save.carried = true;
    save.pin = pin;
    copy_text(save.where, sizeof save.where, origin.path);
    return nullptr;
}

// Fills save for an image read from a file of a FAT volume. The chain of the
// file gives the sectors, which are all that is ever written.
const char* save_to_fat(ImageSave& save, const Image& image, const ImageOrigin& origin) {
    if (origin.stick != nullptr && !origin.stick->valid()) {
        return "stick gone";
    }
    const FatDiskWindow& window =
        origin.stick != nullptr ? origin.stick->stick : boot_target.window;
    if (window.write == nullptr || origin.cache == nullptr) {
        return "volume cannot be written";
    }
    if (origin.fat_file.size != image.bytes) {
        return "file size";
    }
    const u32 sectors = static_cast<u32>(image.bytes / kVirtioBlkSectorSize);
    if (fat_file_sectors(*origin.reader, origin.fat_file, window.lba_bytes, save.sector,
                         sectors) != Fat32Error::Ok) {
        return "file sectors unusable";
    }
    for (u32 i = 0; i < sectors; ++i) {
        if (save.sector[i] >= window.sectors) {
            return "file outside its volume";
        }
    }
    save.kind = SaveKind::Fat;
    save.on_stick = origin.stick != nullptr;
    if (save.on_stick) {
        save.stick = *origin.stick;
    } else {
        save.window = window;
    }
    save.cache = origin.cache;
    save.medium = origin.cache;
    // A boot file is carried by its number.
    save.carried = save.on_stick;
    copy_text(save.where, sizeof save.where, origin.path);
    return nullptr;
}

// Fills save for the image in drive n and returns nullptr, or says why the
// image cannot be saved.
const char* make_save(ImageSave& save, u32 n, const Image& image, const ImageOrigin& origin,
                      const Dos* dos) {
    if (image.bytes != 901120 && image.bytes != 1802240) {
        return "not a plain ADF";
    }
    switch (origin.kind) {
    case SaveKind::None:
        break;
    case SaveKind::Device:
        return save_to_device(save, n, image);
    case SaveKind::Partition:
        return save_to_partition(save, n, image, origin, dos);
    case SaveKind::Fat:
        return save_to_fat(save, image, origin);
    }
    return "nowhere to save it";  // the dev link, a boot file's memory copy
}

// Why a file another drive saves to cannot be saved to from drive n too,
// or nullptr.
const char* in_other_drive(u32 n, const ImageSave& save) {
    static constinit char text[] = "in DF0:";
    for (u32 m = 0; m < kFloppyDrives; ++m) {
        const ImageSave& other = drive_slot(m).save;
        const bool gone =
            other.kind == SaveKind::Fat && other.on_stick && !other.stick.valid();
        if (m != n && other.kind != SaveKind::None && !gone && other.medium == save.medium &&
            other.sector[0] == save.sector[0]) {
            text[5] = static_cast<char>('0' + m);
            return text;
        }
    }
    return nullptr;
}

void log_save(u32 n, const ImageSave& save, const char* why) {
    serial::write("disk: DF");
    serial::write_dec(n);
    if (why == nullptr) {
        char where[kDiskPathBytes];
        sanitize_text(where, sizeof where, save.where, sizeof save.where);
        serial::write(": saved to ");
        serial::write(where);
    } else {
        serial::write(": write-protected: ");
        serial::write(why);
    }
    serial::write("\n");
}

// Makes the spare slot ready to hold the image in drive n: attached, and
// saved where origin allows. Logs which.
void prepare_slot(u32 n, const Image& image, bool packed, const ImageOrigin& origin,
                  const Dos* dos = nullptr) {
    Slot& slot = slots[spare_slot];
    clear_slot(slot);
    const char* why = packed ? "packed image" : origin.why;
    if (why == nullptr) {
        why = make_save(slot.save, n, image, origin, dos);
    }
    if (why == nullptr) {
        why = in_other_drive(n, slot.save);
    }
    if (why != nullptr) {
        clear_save(slot.save);
    }
    slot.save.drive = n;
    slot.image.attach(image.data, static_cast<u32>(image.bytes),
                      why == nullptr ? store_of(slot.save) : ImageStore{});
    log_save(n, slot.save, why);
}

// The spare goes unused: the drive keeps its slot.
void drop_slot() {
    clear_slot(slots[spare_slot]);
}

// The spare becomes drive n's slot and the old one the spare; the image is
// remembered as the drive's.
void commit_slot(PhysAllocator& phys_pages, u32 n, const Image& image, i32 source) {
    forget_image(phys_pages, n);
    const u8 fresh = spare_slot;
    spare_slot = slot_of[n];
    slot_of[n] = fresh;
    failure_seen[n] = false;
    const ImageSave& save = drive_slot(n).save;
    copy_text(image_targets[n], sizeof image_targets[n], save.carried ? save.where : "");
    remember_image(n, image, source);
}

// The origin of what a drive's own device holds.
constexpr ImageOrigin own_device{kSourceDevice, SaveKind::Device};

// Holds the image in drive n where no dos takes part.
void hold_image(PhysAllocator& phys_pages, u32 n, const Image& image, bool packed,
                const ImageOrigin& origin = own_device) {
    prepare_slot(n, image, packed, origin);
    commit_slot(phys_pages, n, image, origin.source);
}

// A drive whose save failed reads as write-protected from then on: to
// trackdisk at once, to dos here. While a task holds the DOS list, dos is
// left to be told by a later poll.
void save_floppies(Dos* dos, bool dos_held = false) {
    for (u32 n = 0; n < kFloppyDrives; ++n) {
        save_dma_writes(n);
        if (!drive_slot(n).image.failed() || failure_seen[n]) {
            continue;
        }
        set_floppy_unit(n);
        set_floppy_model_writable(n, nullptr);
        if (dos_held) {
            continue;
        }
        failure_seen[n] = true;
        serial::write("disk: DF");
        serial::write_dec(n);
        serial::write(": saving failed, now write-protected\n");
        if (dos != nullptr) {
            dos->protect_disk(n);
        }
    }
}

// The volume mounted from the image memory of a slot, read and written
// through the slot instead: the same bytes, saved as they change.
void through_slot(AdfVolume& volume, u32 slot) {
    volume.image = nullptr;
    volume.source = slots[slot].image.block_source();
}

// dos's way to the disk in a floppy drive, volume or not.
bool floppy_medium(void*, u32 drive, BlockSource& source, u32& blocks) {
    if (drive >= kFloppyDrives || !drive_slot(drive).image.holds()) {
        return false;
    }
    source = drive_slot(drive).image.block_source();
    blocks = drive_slot(drive).image.sectors();
    return true;
}

// The boot mounted the volumes from image memory: dos is handed them
// through the drives' slots, and the drive model the images themselves.
void hand_over_drives(Drives& drives) {
    for (u32 n = 0; n < kFloppyDrives; ++n) {
        if (drives.volume[n] == &drive_volumes[n] &&
            drive_volumes[n].image == drive_slot(n).image.data()) {
            through_slot(drive_volumes[n], slot_of[n]);
        }
        drives.floppy_file[n] = drive_slot(n).save.pin;
        drives.floppy_image[n] = drive_images[n].data;
        drives.floppy_bytes[n] = static_cast<u32>(drive_images[n].bytes);
        drives.floppy_writable[n] = writable_data(n);
    }
    drives.floppy_medium = FloppyMedium{nullptr, &floppy_medium};
}

// Changes the disk dos has in a drive. A boot block's program runs without
// dos, which then has nothing to change.
bool dos_replaces(Dos* dos, u32 n, const AdfVolume* volume, bool not_dos = false,
                  const ImageFile& file = {}) {
    return dos == nullptr || dos->replace_disk(n, volume, not_dos, file);
}

// Starts watching the drives whose device came up.
void floppy_watch_start(PhysAllocator& phys_pages, const bool* present) {
    if (!floppy_scratch_start(phys_pages)) {
        return;
    }
    for (u32 n = 0; n < kFloppyDrives; ++n) {
        FloppyWatch& watch = floppy_watches[n];
        watch = FloppyWatch{};
        if (present[n] && drive_devices[n].sector_count() != 0 &&
            floppy_signature(drive_devices[n], watch_scratch, watch.signature)) {
            watch.active = true;
        }
    }
}

// Reads the drive's new disk, which dos and trackdisk.device then have,
// whether or not it holds a volume; a medium that is no floppy disk takes
// the disk out.
void floppy_reload(Dos* dos, u32 n) {
    char prefix[] = "drive 0: ";
    prefix[6] = static_cast<char>('0' + n);
    Image drive;
    Image image;
    if (drive_slot(n).save.kind == SaveKind::Device) {
        drive_slot(n).image.stop_saving();
        set_floppy_unit(n);
    }
    bool loaded = read_drive(*watch_pages, drive_devices[n], prefix, drive);
    bool packed = false;
    if (loaded) {
        const DiskFormat format = detect_disk_format(drive.data, drive.bytes);
        packed = format == DiskFormat::Dms || format == DiskFormat::Adz;
        switch (format) {
        case DiskFormat::Dms:
            loaded = unpack_dms(*watch_pages, drive, prefix, image);
            free_image(*watch_pages, drive);
            break;
        case DiskFormat::Adz:
            loaded = unpack_adz(*watch_pages, drive, prefix, image);
            free_image(*watch_pages, drive);
            break;
        case DiskFormat::Adf:
            serial::write(prefix);
            serial::write("disk: ADF\n");
            image = drive;
            break;
        case DiskFormat::Unknown:
            serial::write(prefix);
            serial::write("disk: unknown format\n");
            free_image(*watch_pages, drive);
            loaded = false;
            break;
        }
    }
    if (!loaded) {
        if (dos_replaces(dos, n, nullptr)) {
            forget_image(*watch_pages, n);
        }
        return;
    }
    // Without dos any disk will do: the program reads it itself.
    if (dos == nullptr) {
        hold_image(*watch_pages, n, image, packed);
        return;
    }
    prepare_slot(n, image, packed, own_device, dos);
    const DriveDisk disk = drive_disk(mount_disk(image, prefix, drive_volumes[n]));
    if (disk == DriveDisk::Volume) {
        through_slot(drive_volumes[n], spare_slot);
    }
    const bool replaced =
        dos->replace_disk(n, disk == DriveDisk::Volume ? &drive_volumes[n] : nullptr,
                          disk == DriveDisk::NotDos);
    if (!replaced || disk == DriveDisk::Rejected) {
        drop_slot();
        free_image(*watch_pages, image);
        if (replaced) {
            forget_image(*watch_pages, n);
        }
        return;
    }
    commit_slot(*watch_pages, n, image, kSourceDevice);
}

// A boot that starts nothing still drives the screen with the chosen driver,
// so a machine without a system disk can show whether it works.
void take_sad_disk_display(const BootInfo& info) {
    gfx_select::select(g80::g80_display_probe(info));
    if (!gfx_select::display_native()) {
        return;
    }
    const bool log_shown = boot_log::shown();
    boot_log::stop_drawing();
    Framebuffer fb;
    if (gfx_select::take_over_display(make_framebuffer(info), fb)) {
        set_scanout_framebuffer(fb);
        boot_log::set_screen(fb);
    }
    if (log_shown) {
        boot_log::show();
    }
}

// Takes the screen over from the splash for the sad disk, unless the boot
// log is already on it.
Framebuffer start_sad_disk(const BootInfo& info) {
    splash_end();
    take_sad_disk_display(info);
    Framebuffer fb = make_framebuffer(info);
    if (!boot_log::shown()) {
        fb.fill_rect(0, 0, fb.width(), fb.height(), 0x000000);
    }
    return fb;
}

// Waits one frame of the sad disk. Nothing but the monitor's window needs a
// tick meanwhile, so core 0's may come slow while it is not over the screen.
void sad_disk_wait_frame() {
    if (!boot_monitor::covered()) {
        apic_slow_timer_to(kApicIdleTimerHz);
    }
    sleep_us(kSadDiskFrameUs);
    apic_resume_timer();
}

// One frame of the sad disk, which the monitor's window and the boot log
// take turns to replace. The count of frames tells the monitor the boot still
// runs.
void sad_disk_frame(Framebuffer& fb, u32 frame) {
    boot_monitor::poll();
    boot_log::poll_input();
    if (boot_monitor::covered()) {
        return;
    }
    if (boot_log::shown()) {
        boot_log::turn_pages();
        return;
    }
    // Shift may have turned the log off: its screen is cleared first.
    if (!boot_log::make_way()) {
        return;
    }
    SadDisk(frame).paint(fb);
    // Shift may have shown the log while this frame was painted.
    if (boot_log::shown()) {
        boot_log::show();
    }
}

// Mounts what the monitor put in DF1: to DF3: while the boot waits, as the
// disks read at boot were, and forgets one that is no floppy disk. `changes`
// holds the image change each drive was last seen at.
void follow_waiting_drives(PhysAllocator& phys_pages, Drives& drives,
                           u32 (&changes)[kFloppyDrives]) {
    for (u32 n = 1; n < kFloppyDrives; ++n) {
        if (image_changes[n] == changes[n]) {
            continue;
        }
        changes[n] = image_changes[n];
        if (drive_images[n].data == nullptr) {
            drives.volume[n] = nullptr;
            drives.not_dos[n] = false;
            continue;
        }
        char prefix[] = "drive 0: ";
        prefix[6] = static_cast<char>('0' + n);
        const DriveDisk disk =
            drive_disk(mount_disk(drive_images[n], prefix, drive_volumes[n]));
        drives.volume[n] = disk == DriveDisk::Volume ? &drive_volumes[n] : nullptr;
        drives.not_dos[n] = disk == DriveDisk::NotDos;
        if (disk == DriveDisk::Rejected) {
            forget_image(phys_pages, n);
            changes[n] = image_changes[n];
        }
    }
}

// Puts a new medium of a DF0: that is there into the drive's image, in place
// of what the monitor may have put there. A drive that is absent has no
// medium to touch.
void wait_for_df0_medium(PhysAllocator& phys_pages, MmioMapper& mmio, PciAddress address,
                         bool watching, MediumSignature& signature) {
    MediumSignature changed{};
    if (!watching || !drive_devices[0].refresh_capacity() ||
        !floppy_signature(drive_devices[0], watch_scratch, changed) || changed == signature) {
        return;
    }
    signature = changed;
    serial::write("disk: DF0: new disk\n");
    Image image;
    bool packed = false;
    if (load_disk(phys_pages, mmio, drive_devices[0], address, "", image, packed)) {
        hold_image(phys_pages, 0, image, packed);
    } else {
        forget_image(phys_pages, 0);
    }
}

// Waits at the sad disk until DF0: holds a volume or a boot block disk, from
// a new medium or from the monitor, and returns it mounted: a volume in
// drive_volumes[0], a boot block disk in drive_images[0]. A paired PC that
// asks the dev link for dos work ends the wait too, with NotBootable: the
// system then starts without a disk. The monitor's window holds either
// back until it is closed.
BootDiskVerdict wait_for_bootable_df0(const BootInfo& info, PhysAllocator& phys_pages,
                                      MmioMapper& mmio, const bool* present,
                                      const PciAddress* addresses, Drives& drives) {
    Framebuffer fb = start_sad_disk(info);
    boot_log::sad_disk_ready();
    serial::write("disk: DF0: waiting for another disk\n");
    // The boot has nothing to start: the log says it stops here, as a
    // machine without a disk always has.
    serial::write("halting\n");
    boot_monitor::start(info);
    const bool watching = present[0] && floppy_scratch_start(phys_pages);
    MediumSignature signature{};
    if (watching) {
        floppy_signature(drive_devices[0], watch_scratch, signature);
    }
    u32 changes[kFloppyDrives] = {image_changes[0], image_changes[1], image_changes[2],
                                  image_changes[3]};
    constexpr u32 kFramesPerPoll = media_poll_us / kSadDiskFrameUs;
    sad_disk_waiting = true;
    for (u32 frame = 0;; ++frame) {
        sad_disk_frame(fb, frame);
        sad_disk_wait_frame();
        boot_disk_poll(nullptr);
        follow_waiting_drives(phys_pages, drives, changes);
        if (frame % kFramesPerPoll == 0) {
            wait_for_df0_medium(phys_pages, mmio, addresses[0], watching, signature);
        }
        if (boot_monitor::covered()) {
            continue;
        }
        if (drive_images[0].data == nullptr) {
            if (devlink_system_wanted()) {
                serial::write("disk: DF0: none, starting for the dev link\n");
                sad_disk_waiting = false;
                boot_monitor::stop();
                boot_log::sad_disk_left();
                return BootDiskVerdict{BootDiskKind::NotBootable, FsError::NotDos};
            }
            continue;
        }
        const BootDiskVerdict verdict = mount_disk(drive_images[0], "", drive_volumes[0]);
        if (verdict.kind == BootDiskKind::NotBootable) {
            forget_image(phys_pages, 0);
            continue;
        }
        // A window that opened while the disk was mounted holds the boot
        // back, as one open now would.
        if (boot_monitor::covered()) {
            continue;
        }
        sad_disk_waiting = false;
        boot_monitor::stop();
        boot_log::sad_disk_left();
        return verdict;
    }
}

// Starts the boot block's program from the disk in DF0:.
[[noreturn]] void boot_boot_block(const BootInfo& info, PhysAllocator& phys_pages,
                                  MmioMapper& mmio, Drives& drives, const bool* present) {
    bochs_vga_init(mmio);
    gfx_select::select(g80::g80_display_probe(info));
    floppy_watch_start(phys_pages, present);
    hand_over_drives(drives);
    boot_log::wait_after_hardware_report();
    m68k_run_boot_block(info, phys_pages, drives);
}

// Accepts the loader's file list only when every field lies within what a
// loader could have written; the browser then never reads outside it.
void use_boot_files(const BootInfo& info, PhysAllocator& phys_pages) {
    boot_file_list = nullptr;
    boot_file_count = 0;
    if (info.file_count == 0) {
        return;
    }
    if (info.file_count > kBootFileMaxCount || info.files_phys == 0) {
        serial::write("boot files: bad boot info\n");
        return;
    }
    const u64 array_bytes = u64{info.file_count} * sizeof(BootFile);
    if (!range_is_loader(info.regions, info.region_count, info.files_phys, array_bytes)) {
        serial::write("boot files: bad boot info\n");
        return;
    }
    const BootFile* files =
        reinterpret_cast<const BootFile*>(phys_pages.to_ptr(info.files_phys));
    bool sane = files != nullptr;
    u64 total = 0;
    for (u32 i = 0; sane && i < info.file_count; ++i) {
        const BootFile& file = files[i];
        u32 name_length = 0;
        while (name_length < sizeof file.name && file.name[name_length] != '\0') {
            ++name_length;
        }
        sane = name_length != 0 && name_length < sizeof file.name &&
               name_length <= boot_files::kBrowserNameChars && file.phys != 0 &&
               file.bytes != 0 && file.bytes <= kBootFileMaxBytes &&
               range_is_loader(info.regions, info.region_count, file.phys, file.bytes);
        for (u32 c = 0; sane && c < name_length; ++c) {
            const u8 ch = static_cast<u8>(file.name[c]);
            sane = ch >= 0x20 && ch <= 0x7E;
        }
        total += file.bytes;
        sane = sane && total <= kBootFilesMaxBytes;
    }
    if (!sane) {
        serial::write("boot files: bad boot info\n");
        return;
    }
    boot_file_list = files;
    boot_file_count = info.file_count;
    boot_files_lasting =
        warm_boot::lasting_boot_files(files, info.file_count, info.regions, info.region_count);
    serial::write("boot files: ");
    serial::write_dec(boot_file_count);
    serial::write("\n");
}

bool insert_boot_file_now(u32 drive, const BootFile& file);
bool insert_path_now(u32 drive, const char* path);
const char* published_status_text();

// Puts in each drive the file a warm restart named for it, the way the
// monitor's insert does, so an archive is unpacked as it is there: the file
// the drive saved to, else the boot file carried for it. Marks the drives
// that got their disk. A name outside the list is left out: the field comes
// from memory the previous kernel wrote.
void fill_drives_for_restart(const BootInfo& info, bool (&filled)[kFloppyDrives]) {
    for (u32 n = 0; n < kFloppyDrives; ++n) {
        filled[n] = false;
        const warm_boot::WarmTargets* targets = warm_boot_targets();
        if (targets != nullptr && targets->path[n][0] != '\0') {
            filled[n] = insert_path_now(n, targets->path[n]);
            serial::write("warm: DF");
            serial::write_dec(n);
            serial::write(filled[n] ? ": inserted from " : ": not inserted from ");
            write_name(targets->path[n], warm_boot::kWarmTargetBytes);
            serial::write("\n");
            if (filled[n]) {
                continue;
            }
        }
        const u8 index = info.df_file[n];
        if (index == kNoBootFile) {
            continue;
        }
        serial::write("warm: DF");
        serial::write_dec(n);
        serial::write(": ");
        if ((info.warm_flags & kWarmFlagRestarted) == 0 || index >= boot_file_count) {
            serial::write("no such boot file\n");
            continue;
        }
        write_name(boot_file_list[index].name, sizeof boot_file_list[index].name);
        serial::write("\n");
        filled[n] = insert_boot_file_now(n, boot_file_list[index]);
        if (!filled[n]) {
            serial::write("warm: DF");
            serial::write_dec(n);
            serial::write(": ");
            serial::write(published_status_text());
            serial::write("\n");
        }
    }
}

// Reads the prefs files of the volume or volumes prefs_from names, until read
// says one had what it wanted.
template <typename Read>
bool find_prefs(ThemeVolume prefs_from, const bool (&floppy_mounted)[kFloppyDrives], Read read) {
    if (prefs_from == ThemeVolume::Df0) {
        return read(drive_volumes[0]);
    }
    if (prefs_from == ThemeVolume::BootHard) {
        const HardVolume* boot_hard = nullptr;
        i32 best_priority = 0;
        for (u32 i = 0; i < hard_volume_count && i < kHardVolumes; ++i) {
            const HardVolume& hard = hard_volumes[i];
            if (hard.mounted && hard.bootable &&
                (boot_hard == nullptr || hard.boot_pri > best_priority)) {
                boot_hard = &hard;
                best_priority = hard.boot_pri;
            }
        }
        return boot_hard != nullptr && read(boot_hard->volume);
    }
    for (u32 i = 0; i < hard_volume_count && i < kHardVolumes; ++i) {
        if (hard_volumes[i].mounted && read(hard_volumes[i].volume)) {
            return true;
        }
    }
    for (u32 n = 0; n < kFloppyDrives; ++n) {
        if (floppy_mounted[n] && read(drive_volumes[n])) {
            return true;
        }
    }
    return false;
}

void restore_choices(SavedChoices& choices, ThemeVolume prefs_from,
                     const bool (&floppy_mounted)[kFloppyDrives]) {
    choices.each([&](auto& choice) {
        choice.source = choice_source(
            choice.source == ChoiceSource::Carried, [&] { return choice.in_store(); },
            [&] {
                return find_prefs(
                    prefs_from, floppy_mounted,
                    [&](const AdfVolume& volume) { return choice.in_file(volume); });
            });
        if (choice.source == ChoiceSource::Default) {
            choice.log("default");
            return;
        }
        choice.take();
        choice.log(choice.source == ChoiceSource::Carried ? "carried over the restart"
                                                          : "saved");
    });
}

// The disk the system starts from after the sad disk names the choices
// nothing else decided.
void restore_waited_choices(SavedChoices& choices, bool diskless) {
    choices.each([&](auto& choice) {
        if (waited_disk_names_choice(choice.source, choice.picked(), diskless) &&
            choice.in_file(drive_volumes[0])) {
            choice.source = ChoiceSource::File;
            choice.take();
            choice.log("saved");
        }
    });
}

}

void boot_disk_run(const BootInfo& info, PhysAllocator& phys_pages, MmioMapper& mmio) {
    disk_allocator = &phys_pages;
    // The boot saves to the drives' devices before it watches them.
    floppy_scratch_start(phys_pages);
    use_boot_files(info, phys_pages);
    gfx_select::start(info, mmio);
    start_floppy_units();
    // What a restart handed on is in place before the sad disk, from where
    // another restart hands it on again.
    SavedChoices choices;
    choices.each([&](auto& choice) {
        if (choice.carried(info.warm_flags)) {
            choice.source = ChoiceSource::Carried;
        }
    });
    // The keyboard and the audio controller come up before the disks are
    // looked at: a boot that ends at the sad disk can still show the log,
    // and the hardware report has the codecs to describe.
    usb_keyboard_start(mmio, phys_pages);
    // USB 2.0 controllers serve sticks only; their keyboards and mice
    // belong to the companion controllers.
    ehci_start(mmio, phys_pages);
    ps2_init();
    hda_init(mmio, phys_pages);
    log_hardware_report(info);
    boot_log::wait_after_hardware_report();
    splash_progress(3, kSplashKernelSteps);

    // Each floppy by its slot; a single device elsewhere is DF0: as before
    // drives had slots. The hard disks are found from the same scan.
    PciAddress found[kFloppyDrives + kMaxHardDisks];
    const u32 count = virtio_blk_find_all(found, kFloppyDrives + kMaxHardDisks);
    PciAddress addresses[kFloppyDrives]{};
    bool present[kFloppyDrives]{};
    for (u32 i = 0; i < count; ++i) {
        const u32 drive = drive_of(found[i]);
        if (drive < kFloppyDrives && !present[drive]) {
            addresses[drive] = found[i];
            present[drive] = true;
        }
    }
    if (!present[0] && count == 1 && drive_of(found[0]) == kFloppyDrives &&
        !in_hard_disk_slot(found[0])) {
        addresses[0] = found[0];
        present[0] = true;
    }
    for (u32 i = 0; i < count; ++i) {
        bool used = false;
        for (u32 n = 0; n < kFloppyDrives; ++n) {
            used = used || (present[n] && same_address(addresses[n], found[i]));
        }
        if (!used && !in_hard_disk_slot(found[i])) {
            serial::write("virtio-blk: device in no drive slot ignored\n");
        }
    }

    // Hard disks by their slot. Their lines are logged before the boot disk
    // is looked for, so a machine with only hard disks still says what it
    // found.
    bool disk_present[kMaxHardDisks]{};
    u32 hard_disk_slots = 0;
    for (u32 i = 0; i < count; ++i) {
        if (!in_hard_disk_slot(found[i]) || found[i].function != 0) {
            continue;
        }
        const u32 disk = found[i].device - kFirstHardDiskSlot;
        if (disk >= kMaxHardDisks || disk_present[disk]) {
            continue;
        }
        disk_present[disk] = true;
        if (hard_disk_slots <= disk) {
            hard_disk_slots = disk + 1;
        }
        char prefix[] = "hd0: ";
        prefix[2] = static_cast<char>('0' + disk);
        if (!virtio_disk_open(hard_disk_devices[disk], found[i], mmio, phys_pages,
                              hard_disks[disk])) {
            serial::write(prefix);
            serial::write("virtio-blk: init failed\n");
        }
    }
    // SATA, IDE and NVMe disks take the slots after the virtio ones.
    if (hard_disk_slots < kMaxHardDisks) {
        hard_disk_slots += ahci_open_disks(mmio, phys_pages, hard_disks + hard_disk_slots,
                                           kMaxHardDisks - hard_disk_slots);
    }
    if (hard_disk_slots < kMaxHardDisks) {
        hard_disk_slots += ide_open_disks(phys_pages, hard_disks + hard_disk_slots,
                                          kMaxHardDisks - hard_disk_slots);
    }
    if (hard_disk_slots < kMaxHardDisks) {
        hard_disk_slots += nvme_open_disks(mmio, phys_pages, hard_disks + hard_disk_slots,
                                           kMaxHardDisks - hard_disk_slots);
    }
    // USB sticks last: their controllers came up with the keyboard.
    if (hard_disk_slots < kMaxHardDisks) {
        usb_storage_open_disks(mmio, phys_pages, hard_disks + hard_disk_slots,
                               kMaxHardDisks - hard_disk_slots);
    }
    const u32 hard_count =
        hard_disks_mount(hard_disks, kMaxHardDisks, phys_pages, hard_volumes, kMaxHardVolumes,
                         disk_units);
    hard_volume_count = hard_count;
    // The sticks' FAT volumes, for the monitor to insert floppy images from.
    usb_volumes_find(hard_disks, kMaxHardDisks);
    boot_target_found = boot_store_volume(info, boot_target);
    boot_store_open(info, phys_pages);
    net_start(info, phys_pages, mmio);
    bool hard_boot = false;
    i32 hard_boot_priority = 0;
    for (u32 i = 0; i < hard_count; ++i) {
        const HardVolume& hard = hard_volumes[i];
        if (!hard.mounted || !hard.bootable) {
            continue;
        }
        if (!hard_boot || hard.boot_pri > hard_boot_priority) {
            hard_boot_priority = hard.boot_pri;
        }
        hard_boot = true;
    }

    // A warm restart names the disks the monitor had put in the drives. They
    // go in before anything is read from the drives' own devices, which then
    // only come up to be watched for a new medium.
    bool filled[kFloppyDrives]{};
    fill_drives_for_restart(info, filled);

    // DF0: is a bootable volume at priority 5, as on the Amiga; a bootable
    // hard disk partition with a higher priority boots instead. A DF0: that
    // cannot boot at all leaves the boot to a hard disk; without one the
    // boot waits at the sad disk for another.
    if (!present[0] && !hard_boot && !filled[0]) {
        serial::write("no boot disk\n");
    }
    Image boot;
    bool boot_loaded = false;
    bool boot_packed = false;
    if (filled[0]) {
        boot = drive_images[0];
        boot_loaded = true;
        if (present[0]) {
            open_drive(phys_pages, mmio, drive_devices[0], addresses[0], "");
        }
    } else {
        boot_loaded = present[0] && load_disk(phys_pages, mmio, drive_devices[0], addresses[0],
                                              "", boot, boot_packed);
    }
    splash_progress(4, kSplashKernelSteps);
    // The keyboard and the audio controller, step 5, came up before the
    // disks were looked at.
    splash_progress(5, kSplashKernelSteps);
    BootDiskVerdict verdict{BootDiskKind::NotBootable, FsError::NotDos};
    bool df0 = false;
    bool floppy_mounted[kFloppyDrives]{};
    if (boot_loaded) {
        verdict = mount_disk(boot, "", drive_volumes[0]);
        df0 = verdict.kind == BootDiskKind::Volume;
        floppy_mounted[0] = df0;
        // A disk that does not start stays in DF0: for dos, when a hard
        // disk boots; without one the boot waits for another.
        const bool keep = df0 || verdict.kind == BootDiskKind::BootBlock ||
                          (hard_boot && drive_disk(verdict) == DriveDisk::NotDos);
        if (filled[0]) {
            if (!keep) {
                forget_image(phys_pages, 0);
            }
        } else if (keep) {
            hold_image(phys_pages, 0, boot, boot_packed);
        } else {
            free_image(phys_pages, boot);
        }
    }
    // The disk the monitor put in DF0: before a warm restart was the user's
    // choice: it boots before any hard disk partition, whose priorities then
    // count as at most DF0:'s, and DF0: wins among equals.
    const bool df0_chosen =
        filled[0] && (df0 || (boot_loaded && verdict.kind == BootDiskKind::BootBlock));
    if (df0_chosen && hard_boot_priority > kDf0BootPriority) {
        hard_boot_priority = kDf0BootPriority;
    }
    // DF1: to DF3: are empty unless their disk reads. They are read before
    // DF0: may start from its boot block, which never comes back.
    Drives drives;
    drives.units = &disk_units;
    drives.floppy_units = &floppy_units;
    for (u32 n = 1; n < kFloppyDrives; ++n) {
        char prefix[] = "drive 0: ";
        prefix[6] = static_cast<char>('0' + n);
        if (filled[n]) {
            const DriveDisk disk =
                drive_disk(mount_disk(drive_images[n], prefix, drive_volumes[n]));
            if (disk == DriveDisk::Volume) {
                drives.volume[n] = &drive_volumes[n];
                floppy_mounted[n] = true;
            } else if (disk == DriveDisk::NotDos) {
                drives.not_dos[n] = true;
            } else {
                forget_image(phys_pages, n);
            }
            if (present[n]) {
                open_drive(phys_pages, mmio, drive_devices[n], addresses[n], prefix);
            }
            continue;
        }
        if (!present[n]) {
            serial::write(prefix);
            serial::write("no disk\n");
            continue;
        }
        Image image;
        bool packed = false;
        if (load_disk(phys_pages, mmio, drive_devices[n], addresses[n], prefix, image,
                      packed)) {
            const DriveDisk disk = drive_disk(mount_disk(image, prefix, drive_volumes[n]));
            if (disk == DriveDisk::Rejected) {
                free_image(phys_pages, image);
                continue;
            }
            if (disk == DriveDisk::Volume) {
                drives.volume[n] = &drive_volumes[n];
                floppy_mounted[n] = true;
            } else {
                drives.not_dos[n] = true;
            }
            hold_image(phys_pages, n, image, packed);
        }
    }
    const bool boot_block = boot_loaded && verdict.kind == BootDiskKind::BootBlock;
    const bool hard_boot_wins =
        boot_block ? hard_disk_boots_before_df0(hard_boot, hard_boot_priority) : hard_boot;
    // The saved theme and volume are in place before any 68k code runs, and
    // before the sad disk: from the volume the system starts from, or, when a
    // boot block starts or nothing can boot, the first hard partition and
    // then the first floppy that has the file.
    const ThemeVolume prefs_from =
        theme_volume(df0, boot_block, hard_boot, hard_boot_priority);
    restore_choices(choices, prefs_from, floppy_mounted);
    if (!df0 && boot_block && !hard_boot_wins) {
        boot_boot_block(info, phys_pages, mmio, drives, present);
    }
    // Started for the dev link with nothing to boot from: dos has RAM:
    // alone, and no command runs from a disk.
    bool diskless = false;
    if (!df0 && hard_boot_wins) {
        drives.not_dos[0] = boot_loaded && drive_disk(verdict) == DriveDisk::NotDos;
        if (boot_loaded) {
            serial::write("disk: DF0: not started: ");
            serial::write(boot_disk_reason(verdict));
            serial::write("\n");
        }
    } else if (!df0) {
        const BootDiskVerdict waited =
            wait_for_bootable_df0(info, phys_pages, mmio, present, addresses, drives);
        if (waited.kind == BootDiskKind::BootBlock) {
            boot_boot_block(info, phys_pages, mmio, drives, present);
        }
        diskless = waited.kind == BootDiskKind::NotBootable;
        restore_waited_choices(choices, diskless);
        df0 = !diskless;
    }
    splash_progress(6, kSplashKernelSteps);
    if (df0) {
        drives.volume[0] = &drive_volumes[0];
        print_root(drive_volumes[0]);
        print_startup_sequence(drive_volumes[0]);
    }

    drives.hard_disk_room = HardDiskRoom{&hard_disk_kind, &hard_disk_room, &hard_disk_make_room};
    // The hard disk partitions follow the floppy drives.
    for (u32 i = 0; i < hard_count && i < kHardVolumes; ++i) {
        const HardVolume& hard = hard_volumes[i];
        DriveInfo& drive = drives.info[kFloppyDrives + i];
        drives.volume[kFloppyDrives + i] = &hard.volume;
        drives.not_dos[kFloppyDrives + i] = !hard.mounted;
        __builtin_memcpy(drive.device, hard.device, sizeof drive.device);
        drive.boot_pri = df0_chosen && hard.boot_pri > kDf0BootPriority ? kDf0BootPriority
                                                                         : hard.boot_pri;
        drive.bootable = hard.bootable;
        __builtin_memcpy(drive.env, hard.env, sizeof drive.env);
        drive.has_env = true;
        drive.unit = hard.unit;
    }
    floppy_watch_start(phys_pages, present);
    bochs_vga_init(mmio);
    gfx_select::select(g80::g80_display_probe(info));
    boot_log::wait_after_hardware_report();
    hand_over_drives(drives);
    m68k_run_command(info, phys_pages, drives, diskless ? "" : "C:Version", "");
}

void boot_disk_halt(const BootInfo& info) {
    // Nothing can be started and nothing watched: the sad disk weeps for
    // good, until Shift shows the boot log in its place.
    serial::write("halting\n");
    Framebuffer fb = start_sad_disk(info);
    boot_log::sad_disk_ready();
    boot_monitor::start(info);
    for (u32 frame = 0;; ++frame) {
        sad_disk_frame(fb, frame);
        sad_disk_wait_frame();
        boot_disk_poll(nullptr);
    }
}

void boot_disk_dma_written(u32 drive, u32 track, u32 mask) {
    if (drive < kFloppyDrives && track < kFloppyTracks) {
        __atomic_fetch_or(&dma_dirty[drive][track], mask, __ATOMIC_RELEASE);
    }
}

bool boot_disk_has_image(u32 drive) {
    return drive < kFloppyDrives && drive_images[drive].data != nullptr;
}

static_assert(kFloppyDrives == kBootInfoDrives);

void boot_disk_warm_drives(warm_boot::DriveState (&out)[kBootInfoDrives]) {
    for (u32 n = 0; n < kFloppyDrives; ++n) {
        warm_boot::DriveState& drive = out[n];
        drive = warm_boot::DriveState{};
        const Image& image = drive_images[n];
        if (__atomic_load_n(&image.data, __ATOMIC_ACQUIRE) == nullptr || image.phys == 0) {
            continue;
        }
        const i32 source = __atomic_load_n(&image_sources[n], __ATOMIC_ACQUIRE);
        drive.has_image = true;
        drive.boot_file = source >= 0 ? source : -1;
        drive.from_device = source == kSourceDevice;
        drive.phys = image.phys;
        drive.pages = image.pages;
        drive.bytes = image.bytes;
        // What a save failed on, or has yet to reach, holds less than
        // memory: the pages are carried instead.
        if (dma_pending(n) || drive_slot(n).image.failed()) {
            drive.boot_file = -1;
            drive.from_device = false;
        } else {
            copy_text(drive.target, sizeof drive.target, image_targets[n]);
        }
        // Mounted again, as the volume dos had may be another drive's: this
        // only reads the image.
        AdfVolume volume{};
        if (adf_mount(image.data, image.bytes, volume) == FsError::Ok) {
            sanitize_text(drive.volume, sizeof drive.volume, volume.name, sizeof volume.name);
        }
    }
}

const BootFile* boot_disk_files(u32& count) {
    count = boot_file_count;
    return boot_file_list;
}

bool boot_disk_quiesce() {
    bool stopped = true;
    for (VirtioBlk& device : drive_devices) {
        stopped = device.quiesce() && stopped;
    }
    for (VirtioBlk& device : hard_disk_devices) {
        stopped = device.quiesce() && stopped;
    }
    return stopped;
}

void boot_disk_poll_media(Dos* dos) {
    if (watch_pages == nullptr || watch_scratch == 0) {
        return;
    }
    // A change that dos cannot take now is seen again by a later poll.
    const u64 now = clock_us();
    if (now == 0 || now < watch_next_us ||
        (dos != nullptr && !dos->disk_change_possible())) {
        return;
    }
    watch_next_us = now + media_poll_us;
    for (u32 n = 0; n < kFloppyDrives; ++n) {
        FloppyWatch& watch = floppy_watches[n];
        MediumSignature signature{};
        watch.recheck();
        if (!watch.active || !drive_devices[n].refresh_capacity() ||
            !floppy_signature(drive_devices[n], watch_scratch, signature) ||
            signature == watch.signature) {
            continue;
        }
        watch.signature = signature;
        floppy_reload(dos, n);
    }
}

namespace {

// The request the interrupt remembers and the results it copies: the
// generation counts are odd while their buffer is being written, so a
// reader that sees an odd or changed count keeps what it had.
inline void memory_barrier() {
    asm volatile("" ::: "memory");
}

constinit u32 request_seq = 0;
constinit MonitorRequest pending_request{};
constinit u32 handled_seq = 0;
constinit u32 publish_seq = 0;
constinit MonitorListing published_listing{};
constinit char published_status[sizeof(MonitorSnapshot::status)]{};
constinit MonitorListing shown_listing{};
constinit char shown_status[sizeof(MonitorSnapshot::status)]{};
constinit bool waiting_published = false;

// One file being read into the drive's next image, a chunk per poll, from
// a hard disk partition, a boot file or, with `fat`, a USB stick's volume.
struct InsertJob {
    bool active = false;
    u32 drive = 0;
    const AdfVolume* source = nullptr;
    const BootFile* boot_file = nullptr;
    bool fat = false;
    Fat32Reader* reader = nullptr;   // fat: of fat_file
    Fat32File fat_file{};
    DirEntry file{};
    AdfFileStamp stamp{};
    u32 hard = 0;                 // the partition `file` is on
    u32 size = 0;
    u32 offset = 0;
    u64 phys = 0;
    u64 pages = 0;
    u32 saves = 0;                // of the drive's image when the reading began
    char path[kDiskPathBytes]{};
};

constinit InsertJob insert{};
// The USB volumes are mounted again for each request: the browser's on its
// own reader, so that browsing goes on beside an insert, which keeps the
// other mounted until it ends.
constinit Fat32Reader browse_reader{};
constinit Fat32Reader insert_reader{};
// What each reader mounted: once the stick is pulled out, the reads through
// it fail and the insert ends with a read error.
constinit UsbVolumeMount browse_mount{};
constinit UsbVolumeMount insert_mount{};

// Finds on the boot volume the file the loader read from there, to read it
// from the volume again: the loader's copy goes stale with the first write.
// Mounted each time, which drops the FAT a log save may have changed.
bool find_on_boot_volume(const BootFile& file, Fat32File& out) {
    return boot_target_found &&
           static_cast<u32>(&file - boot_file_list) < boot_files_lasting &&
           (file.bytes == 901120 || file.bytes == 1802240) &&
           fat_volume_mount(boot_reader, boot_target.window, boot_target.volume) ==
               Fat32Error::Ok &&
           boot_reader.find_path(file.name, out) == Fat32Error::Ok &&
           (out.attributes & 0x10) == 0 && out.size == file.bytes;
}

// Publishes the status and whether the listing is still loading; the
// entries and the path stay as they were.
void publish_status(const char* text, bool loading) {
    ++publish_seq;
    memory_barrier();
    published_listing.loading = loading;
    copy_text(published_status, sizeof published_status, text);
    memory_barrier();
    ++publish_seq;
}

void publish_error(const char* what, FsError error) {
    char text[sizeof published_status];
    u32 n = 0;
    append_text(text, sizeof text, n, what);
    append_text(text, sizeof text, n, ": ");
    append_text(text, sizeof text, n, fs_error_name(error));
    publish_status(text, false);
}

void publish_fat_error(const char* what, Fat32Error error) {
    char text[sizeof published_status];
    u32 n = 0;
    append_text(text, sizeof text, n, what);
    append_text(text, sizeof text, n, ": ");
    append_text(text, sizeof text, n, to_string(error));
    publish_status(text, false);
}

void abandon_insert() {
    free_image(*disk_allocator, Image{nullptr, 0, insert.phys, insert.pages});
    insert = InsertJob{};
}

void fail_insert(const char* why) {
    abandon_insert();
    publish_status(why, false);
}

bool take_request(MonitorRequest& out) {
    for (;;) {
        const u32 first = request_seq;
        memory_barrier();
        if ((first & 1) != 0) {
            continue;
        }
        if (first == handled_seq) {
            return false;
        }
        out = pending_request;
        memory_barrier();
        if (request_seq != first) {
            continue;
        }
        handled_seq = first;
        return true;
    }
}

bool same_device(const char* a, const char* b) {
    while (*a != '\0' &&
           disk_browser_detail::fold_ascii(*a) == disk_browser_detail::fold_ascii(*b)) {
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

const AdfVolume* partition_volume(const char* name, u32* index = nullptr) {
    for (u32 i = 0; i < hard_volume_count && i < kMaxHardVolumes; ++i) {
        if (same_device(hard_volumes[i].device, name)) {
            HardVolume& hard = hard_volumes[i];
            // It may have been formatted since the boot.
            const AdfVolume was = hard.volume;
            AdfVolume now{};
            const bool readable = adf_mount_partition(was.source, was.first_block,
                                                      was.block_count, was.reserved,
                                                      now) == FsError::Ok;
            if (!readable) {
                return nullptr;
            }
            if (!hard.mounted || now.dos_type != was.dos_type ||
                !same_device(now.name, was.name)) {
                hard.volume = now;
                hard.mounted = true;
            }
            if (index != nullptr) {
                *index = i;
            }
            return &hard.volume;
        }
    }
    return nullptr;
}

void publish_listing_error(const char* path, const char* error) {
    ++publish_seq;
    memory_barrier();
    published_listing = MonitorListing{};
    copy_text(published_listing.path, sizeof published_listing.path, path);
    copy_text(published_listing.error, sizeof published_listing.error, error);
    memory_barrier();
    ++publish_seq;
}

// Lists a directory of a USB stick's volume. The listing is made in a
// buffer of its own, as the reads take a while, and published whole.
void list_usb_directory(const char* path, const char* device, const char* rest,
                        MonitorFilter filter) {
    const Fat32Error error = usb_volume_mount(device, browse_reader, browse_mount);
    if (error != Fat32Error::Ok) {
        publish_listing_error(path, to_string(error));
        return;
    }
    static constinit MonitorListing listing{};
    disk_browser_list_fat_directory(browse_reader, rest, listing, filter);
    ++publish_seq;
    memory_barrier();
    published_listing = listing;
    copy_text(published_listing.path, sizeof published_listing.path, path);
    memory_barrier();
    ++publish_seq;
}

// Lists a directory of the boot volume as it lies there, for the archives
// the browser offers; the floppy images of the loader's list are not it.
void list_boot_directory(const char* path, const char* rest) {
    if (!boot_target_found) {
        publish_listing_error(path, "no boot volume");
        return;
    }
    const Fat32Error error =
        fat_volume_mount(browse_reader, boot_target.window, boot_target.volume);
    if (error != Fat32Error::Ok) {
        publish_listing_error(path, to_string(error));
        return;
    }
    static constinit MonitorListing listing{};
    disk_browser_list_fat_directory(browse_reader, rest, listing, MonitorFilter::Archives);
    ++publish_seq;
    memory_barrier();
    published_listing = listing;
    copy_text(published_listing.path, sizeof published_listing.path, path);
    memory_barrier();
    ++publish_seq;
}

void list_directory(const MonitorRequest& request) {
    const MonitorFilter filter =
        request.filter == static_cast<u8>(MonitorFilter::Archives) ? MonitorFilter::Archives
                                                                   : MonitorFilter::Images;
    if (request.path[0] == '\0') {
        const char* devices[kMaxHardVolumes + kMaxUsbVolumes];
        u32 count = 0;
        for (u32 i = 0; i < hard_volume_count && i < kMaxHardVolumes; ++i) {
            devices[count++] = hard_volumes[i].device;
        }
        for (u32 i = 0; i < usb_volume_count() && i < kMaxUsbVolumes; ++i) {
            devices[count++] = usb_volume_device(i);
        }
        ++publish_seq;
        memory_barrier();
        disk_browser_list_partitions(devices, count, published_listing,
                                     filter == MonitorFilter::Archives ? boot_target_found
                                                                       : boot_file_count != 0);
        memory_barrier();
        ++publish_seq;
        return;
    }
    char partition[kDiskPartitionBytes];
    char rest[kDiskPathBytes];
    const bool split = disk_browser_split(request.path, partition, rest);
    if (split && same_device(partition, "BOOT") && filter == MonitorFilter::Archives) {
        list_boot_directory(request.path, rest);
        return;
    }
    if (split && same_device(partition, "BOOT") && boot_file_count != 0) {
        if (rest[0] != '\0') {
            publish_listing_error(request.path, "not a directory");
            return;
        }
        ++publish_seq;
        memory_barrier();
        disk_browser_list_boot_files(boot_file_list, boot_file_count, request.path,
                                     published_listing);
        memory_barrier();
        ++publish_seq;
        return;
    }
    const AdfVolume* volume = split ? partition_volume(partition) : nullptr;
    if (volume == nullptr && split && usb_volume_exists(partition)) {
        list_usb_directory(request.path, partition, rest, filter);
        return;
    }
    if (volume == nullptr) {
        publish_listing_error(request.path, "no such partition");
        return;
    }
    ++publish_seq;
    memory_barrier();
    disk_browser_list_directory(*volume, rest, published_listing, filter);
    copy_text(published_listing.path, sizeof published_listing.path, request.path);
    memory_barrier();
    ++publish_seq;
}

void start_insert(const MonitorRequest& request) {
    if (request.drive >= kFloppyDrives) {
        publish_status("insert: no such drive", false);
        return;
    }
    char partition[kDiskPartitionBytes];
    char rest[kDiskPathBytes];
    const bool split = disk_browser_split(request.path, partition, rest);
    char leaf_dir[kDiskPathBytes];
    char leaf[kDiskPathBytes];
    if (split && disk_browser_split_leaf(rest, leaf_dir, leaf) && disk_browser_refuses(leaf)) {
        publish_status("This file cannot be inserted.", false);
        return;
    }
    const bool from_boot = split && same_device(partition, "BOOT");
    const bool from_usb = split && !from_boot && partition_volume(partition) == nullptr &&
                          usb_volume_exists(partition);
    const AdfVolume* volume = nullptr;
    const BootFile* boot_file = nullptr;
    DirEntry file{};
    Fat32File fat_file{};
    AdfFileStamp stamp{};
    u32 hard = 0;
    u32 size = 0;
    bool from_volume = false;
    if (from_usb) {
        const Fat32Error error =
            usb_volume_mount(partition, insert_reader, insert_mount, true);
        if (error != Fat32Error::Ok) {
            publish_fat_error("insert", error);
            return;
        }
        char dir[kDiskPathBytes];
        char name[kDiskPathBytes];
        if (!disk_browser_split_leaf(rest, dir, name) ||
            !disk_browser_find_fat_file(insert_reader, dir, name, fat_file)) {
            publish_status("insert: no such file", false);
            return;
        }
        if ((fat_file.attributes & 0x10) != 0) {
            publish_status("insert: not a file", false);
            return;
        }
        size = fat_file.size;
    } else if (from_boot) {
        if (boot_file_count != 0) {
            boot_file = disk_browser_find_boot_file(boot_file_list, boot_file_count, rest);
        }
        if (boot_file == nullptr) {
            publish_status("insert: no such file", false);
            return;
        }
        size = static_cast<u32>(boot_file->bytes);
        from_volume = find_on_boot_volume(*boot_file, fat_file);
    } else {
        if (split) {
            volume = partition_volume(partition, &hard);
        }
        if (volume == nullptr) {
            publish_status("insert: no such partition", false);
            return;
        }
        FsError error = adf_find(*volume, rest, file);
        if (error == FsError::Ok && !file.is_dir) {
            error = adf_file_stamp(*volume, rest, stamp);
        }
        if (error != FsError::Ok) {
            publish_error("insert", error);
            return;
        }
        if (file.is_dir) {
            publish_status("insert: not a file", false);
            return;
        }
        size = file.size;
    }
    if (size > max_insert_bytes) {
        publish_status("insert: file larger than 4 MiB", false);
        return;
    }
    if (size == 0) {
        publish_status("insert: empty file", false);
        return;
    }
    const u64 pages = pages_for(size);
    const u64 phys = disk_allocator->alloc_pages(pages);
    if (phys == 0) {
        publish_status("insert: no memory", false);
        return;
    }
    insert = InsertJob{};
    insert.active = true;
    insert.drive = request.drive;
    insert.source = volume;
    insert.boot_file = boot_file;
    insert.fat = from_usb || from_volume;
    insert.reader = from_volume ? &boot_reader : &insert_reader;
    insert.fat_file = fat_file;
    insert.file = file;
    insert.stamp = stamp;
    insert.hard = hard;
    copy_text(insert.path, sizeof insert.path, request.path);
    insert.saves = drive_slot(request.drive).image.saves();
    insert.size = size;
    insert.phys = phys;
    insert.pages = pages;
    publish_status("insert: reading", true);
}

// How putting an image in a drive went.
enum class PutResult : u8 {
    Inserted,
    DmsFailed,      // a DMS archive that did not unpack
    AdzFailed,      // an ADZ archive that did not unpack
    UnknownFormat,  // neither DMS, ADZ nor a floppy's size
    Rejected,       // no floppy disk, or one that cannot be read
    NotBootable,    // the sad disk would not boot it
    ReplaceFailed,  // dos's DOS list locks could not be had
};

struct PutOutcome {
    PutResult result;
    FsError mount_error;
    // Inserted: the status line, "inserted DF<n>" and, with dos, the volume.
    char text[sizeof published_status];
};

// Puts the image, whose pages it takes over, in the drive: unpacks a DMS or
// ADZ archive, refuses an image that is no floppy disk and gives dos the
// disk. `classify` looks at the disk without dos too; `must_boot` also
// refuses a disk the sad disk would not boot. Publishes the outcome for the
// monitor.
PutOutcome put_in_drive(Dos* dos, u32 drive, Image image, const ImageOrigin& origin,
                        bool classify, bool must_boot) {
    PutOutcome outcome{PutResult::Inserted, FsError::Ok, {}};
    bool packed = false;
    switch (detect_disk_format(image.data, image.bytes)) {
    case DiskFormat::Dms: {
        Image unpacked;
        DmsInfo info{};
        const bool ok = unpack_dms(*disk_allocator, image, "monitor: ", unpacked, &info);
        free_image(*disk_allocator, image);
        if (!ok) {
            publish_status("insert: DMS unpack failed", false);
            outcome.result = PutResult::DmsFailed;
            return outcome;
        }
        image = unpacked;
        packed = true;
        if (info.first_filler_track == 0) {
            publish_status("insert: the archive has no track 0", false);
        }
        break;
    }
    case DiskFormat::Adz: {
        Image unpacked;
        const bool ok = unpack_adz(*disk_allocator, image, "monitor: ", unpacked);
        free_image(*disk_allocator, image);
        if (!ok) {
            publish_status("insert: ADZ unpack failed", false);
            outcome.result = PutResult::AdzFailed;
            return outcome;
        }
        image = unpacked;
        packed = true;
        break;
    }
    case DiskFormat::Adf:
        break;
    case DiskFormat::Unknown:
        free_image(*disk_allocator, image);
        publish_status("insert: unknown format", false);
        outcome.result = PutResult::UnknownFormat;
        return outcome;
    }
    prepare_slot(drive, image, packed, origin, dos);
    // A boot block's program reads the disk itself, so without dos there is
    // nothing to mount. A disk without a volume goes in all the same: only
    // an image that is no floppy disk is refused.
    AdfVolume volume{};
    DriveDisk disk = DriveDisk::Volume;
    if (dos != nullptr || classify) {
        const BootDiskVerdict verdict = classify_boot_disk(image.data, image.bytes, volume);
        disk = drive_disk(verdict);
        outcome.mount_error = verdict.mount_error;
        if (disk == DriveDisk::Rejected) {
            drop_slot();
            free_image(*disk_allocator, image);
            publish_error("insert: mount", verdict.mount_error);
            outcome.result = PutResult::Rejected;
            return outcome;
        }
        if (must_boot && verdict.kind == BootDiskKind::NotBootable) {
            drop_slot();
            free_image(*disk_allocator, image);
            publish_error("insert: not bootable", verdict.mount_error);
            outcome.result = PutResult::NotBootable;
            return outcome;
        }
    }
    if (disk == DriveDisk::Volume) {
        through_slot(volume, spare_slot);
    }
    // The file is kept out of use whatever dos makes of the disk:
    // trackdisk.device writes a disk without a volume too.
    const ImageFile pin = slots[spare_slot].save.pin;
    if (!dos_replaces(dos, drive, disk == DriveDisk::Volume ? &volume : nullptr,
                      disk == DriveDisk::NotDos, pin)) {
        drop_slot();
        free_image(*disk_allocator, image);
        publish_status("insert: replace failed", false);
        outcome.result = PutResult::ReplaceFailed;
        return outcome;
    }
    commit_slot(*disk_allocator, drive, image, origin.source);
    u32 n = 0;
    append_text(outcome.text, sizeof outcome.text, n, "inserted DF");
    append_dec(outcome.text, sizeof outcome.text, n, drive);
    if (dos != nullptr) {
        append_text(outcome.text, sizeof outcome.text, n, ": ");
        append_text(outcome.text, sizeof outcome.text, n,
                    disk == DriveDisk::Volume ? volume.name : "NDOS");
        if (!drive_slot(drive).image.writable()) {
            append_text(outcome.text, sizeof outcome.text, n, " (write-protected)");
        }
    }
    publish_status(outcome.text, false);
    return outcome;
}

void finish_insert(Dos* dos) {
    const u32 drive = insert.drive;
    // Writes to the drive's disk while this was read may have changed the
    // file: it is read again.
    const u32 saves = drive_slot(drive).image.saves();
    if (saves != insert.saves) {
        insert.saves = saves;
        insert.offset = 0;
        return;
    }
    ImageOrigin origin{insert.boot_file != nullptr
                           ? static_cast<i32>(insert.boot_file - boot_file_list)
                           : kSourceOther};
    char path[kDiskPathBytes];
    path[0] = '\0';
    if (insert.source != nullptr) {
        origin.kind = SaveKind::Partition;
        origin.hard = insert.hard;
        origin.file = insert.stamp;
        copy_text(path, sizeof path, insert.path);
        origin.path = path;
    } else if (insert.reader == &boot_reader) {
        u32 n = 0;
        append_text(path, sizeof path, n, "BOOT:");
        append_text(path, sizeof path, n, insert.boot_file->name);
        origin.kind = SaveKind::Fat;
        origin.reader = &boot_reader;
        origin.fat_file = insert.fat_file;
        origin.cache = boot_target.cache;
        origin.path = path;
    } else if (insert.boot_file != nullptr) {
        origin.why = "boot file not on a writable boot volume";
    } else if (insert.fat) {
        copy_text(path, sizeof path, insert.path);
        char partition[kDiskPartitionBytes];
        char rest[kDiskPathBytes];
        disk_browser_split(path, partition, rest);
        origin.kind = SaveKind::Fat;
        origin.reader = &insert_reader;
        origin.fat_file = insert.fat_file;
        origin.stick = &insert_mount;
        origin.cache = usb_volume_cache(partition);
        origin.path = path;
    }
    const Image image{disk_allocator->to_ptr(insert.phys), insert.size, insert.phys,
                      insert.pages};
    insert = InsertJob{};
    put_in_drive(dos, drive, image, origin, false, false);
}

void run_insert_step(Dos* dos) {
    const u32 left = insert.size - insert.offset;
    const u32 chunk = insert.fat ? usb_insert_chunk_bytes : insert_chunk_bytes;
    const u32 want = left < chunk ? left : chunk;
    u8* out = disk_allocator->to_ptr(insert.phys) + insert.offset;
    u32 got = 0;
    if (insert.fat) {
        const Fat32Error error =
            insert.reader->read_at(insert.fat_file, insert.offset, out, want, got);
        if (error != Fat32Error::Ok) {
            abandon_insert();
            publish_fat_error("insert: read", error);
            return;
        }
        if (got != want) {
            fail_insert("insert: short read");
            return;
        }
    } else if (insert.boot_file != nullptr) {
        const u8* source = disk_allocator->to_ptr(insert.boot_file->phys);
        if (source == nullptr) {
            fail_insert("insert: source unavailable");
            return;
        }
        __builtin_memcpy(out, source + insert.offset, want);
        got = want;
    } else {
        const FsError error = adf_read(*insert.source, insert.file, insert.offset, out, want, got);
        if (error != FsError::Ok) {
            publish_error("insert: read", error);
            abandon_insert();
            return;
        }
        if (got != want) {
            fail_insert("insert: short read");
            return;
        }
    }
    insert.offset += got;
    if (insert.offset == insert.size) {
        finish_insert(dos);
    }
}

// Carries out an insert of the file at path at once, for the boot itself: no
// dos runs yet. True when the drive holds a new disk afterwards.
bool insert_path_now(u32 drive, const char* path) {
    MonitorRequest request{};
    request.op = MonitorOp::Insert;
    request.drive = drive;
    copy_text(request.path, sizeof request.path, path);
    const u32 changes = image_changes[drive];
    start_insert(request);
    while (insert.active) {
        run_insert_step(nullptr);
    }
    return image_changes[drive] != changes && drive_images[drive].data != nullptr;
}

bool insert_boot_file_now(u32 drive, const BootFile& file) {
    char path[kDiskPathBytes];
    u32 n = 0;
    append_text(path, sizeof path, n, "BOOT:");
    append_text(path, sizeof path, n, file.name);
    return insert_path_now(drive, path) && image_sources[drive] >= 0;
}

const char* published_status_text() {
    return published_status;
}

void eject(Dos* dos, const MonitorRequest& request) {
    if (request.drive >= kFloppyDrives) {
        publish_status("eject: no such drive", false);
        return;
    }
    if (!dos_replaces(dos, request.drive, nullptr)) {
        publish_status("eject: replace failed", false);
        return;
    }
    forget_image(*disk_allocator, request.drive);
    char text[sizeof published_status];
    u32 n = 0;
    append_text(text, sizeof text, n, "ejected DF");
    append_dec(text, sizeof text, n, request.drive);
    publish_status(text, false);
}

// The dev link's answer to an insert that did not go in.
const char* link_refusal(const PutOutcome& outcome, char (&text)[devlink::kMaxText + 1]) {
    u32 n = 0;
    switch (outcome.result) {
    case PutResult::Inserted:
        return outcome.text;
    case PutResult::DmsFailed:
        return "not a disk image: DMS unpack failed";
    case PutResult::AdzFailed:
        return "not a disk image: ADZ unpack failed";
    case PutResult::UnknownFormat:
        return "not a disk image";
    case PutResult::Rejected:
        append_text(text, sizeof text, n, "not a disk image: ");
        append_text(text, sizeof text, n, fs_error_name(outcome.mount_error));
        return text;
    case PutResult::NotBootable:
        append_text(text, sizeof text, n, "not bootable: ");
        append_text(text, sizeof text, n, fs_error_name(outcome.mount_error));
        return text;
    case PutResult::ReplaceFailed:
        break;
    }
    return "drive busy: DOS list locked";
}

// Puts the image the dev link received in the drive, from pages of its own,
// as the monitor's insert would; at the sad disk only a disk it boots goes
// in DF0:. Or takes the drive's disk out, as the monitor's eject does.
void run_link_disk_job(Dos* dos, const DevLinkDiskJob& job) {
    if (job.kind == DevLinkDiskJob::ReserveArchive || job.kind == DevLinkDiskJob::MountArchive ||
        job.kind == DevLinkDiskJob::UnmountArchive) {
        if (dos == nullptr) {
            devlink_disk_job_done(false, "not ready: DOS is not running");
            return;
        }
        archive_mounts_link_job(*dos, job);
        return;
    }
    if (job.kind == DevLinkDiskJob::Eject) {
        if (!dos_replaces(dos, job.drive, nullptr)) {
            publish_status("eject: replace failed", false);
            devlink_disk_job_done(false, "drive busy: DOS list locked");
            return;
        }
        forget_image(*disk_allocator, job.drive);
        char text[sizeof published_status];
        u32 n = 0;
        append_text(text, sizeof text, n, "ejected DF");
        append_dec(text, sizeof text, n, job.drive);
        publish_status(text, false);
        devlink_disk_job_done(true, text);
        return;
    }
    const u64 pages = pages_for(job.bytes);
    const u64 phys = disk_allocator->alloc_pages(pages);
    if (phys == 0) {
        publish_status("insert: no memory", false);
        devlink_disk_job_done(false, "no memory");
        return;
    }
    u8* const data = disk_allocator->to_ptr(phys);
    __builtin_memcpy(data, job.data, job.bytes);
    const bool must_boot = dos == nullptr && sad_disk_waiting && job.drive == 0;
    const PutOutcome outcome = put_in_drive(dos, job.drive, Image{data, job.bytes, phys, pages},
                                            ImageOrigin{kSourceOther, SaveKind::None, "dev link"}, true,
                                            must_boot);
    char text[devlink::kMaxText + 1]{};
    devlink_disk_job_done(outcome.result == PutResult::Inserted, link_refusal(outcome, text));
}

void run_request(Dos* dos, const MonitorRequest& request) {
    switch (request.op) {
    case MonitorOp::ListDirectory:
        list_directory(request);
        break;
    case MonitorOp::Insert:
        start_insert(request);
        break;
    case MonitorOp::Eject:
        eject(dos, request);
        break;
    case MonitorOp::MountArchive:
    case MonitorOp::UnmountArchive:
    case MonitorOp::CancelUnmount:
        if (dos == nullptr) {
            publish_status("mount: DOS is not running", false);
            break;
        }
        archive_mounts_request(*dos, request);
        break;
    default:
        break;
    }
}

// The USB volumes the shown listing of the partitions was made with: once
// a stick comes or goes, the listing is made again.
constinit u32 listed_usb_changes = 0;

void poll_usb_sticks() {
    usb_hotplug_poll(*disk_allocator);
    const u32 changes = usb_volumes_changes();
    if (changes == listed_usb_changes) {
        return;
    }
    listed_usb_changes = changes;
    if (published_listing.path[0] == '\0' && published_listing.error[0] == '\0' &&
        request_seq == handled_seq) {
        list_directory(MonitorRequest{});
    }
}

void note_waiting(const char* why) {
    if (waiting_published || (request_seq == handled_seq && !insert.active)) {
        return;
    }
    waiting_published = true;
    publish_status(why, true);
}

}

void boot_disk_request(const MonitorRequest& request) {
    ++request_seq;
    memory_barrier();
    pending_request = request;
    memory_barrier();
    ++request_seq;
}

void boot_disk_poll(Dos* dos) {
    if (disk_allocator == nullptr) {
        return;
    }
    save_floppies(dos);
    // Sticks come and go whatever dos does: the browser lists them and
    // nothing of dos reads the ones plugged in after boot.
    poll_usb_sticks();
    // The DOS list guards dos, which a boot block and the sad disk run
    // without.
    if (dos != nullptr && !dos->disk_change_possible()) {
        note_waiting("disk request waiting: DOS list locked");
        devlink_disk_waits("DOS list locked");
        return;
    }
    waiting_published = false;
    devlink_disk_waits(nullptr);
    net_poll_save();
    monitor_store_poll();
    // The dev link's change goes first: the PC waits for its answer.
    DevLinkDiskJob link_job{};
    if (devlink_take_disk_job(link_job)) {
        run_link_disk_job(dos, link_job);
        return;
    }
    MonitorRequest request;
    if (take_request(request)) {
        // Browsing goes on beside an insert; another change replaces it.
        if (request.op != MonitorOp::ListDirectory) {
            abandon_insert();
        }
        run_request(dos, request);
        return;
    }
    if (insert.active) {
        run_insert_step(dos);
    }
}

void boot_disk_poll(Dos* dos, Exec& exec) {
    // The archives are looked at on every pass, whatever else keeps the
    // rest from running.
    archive_mounts_poll(dos, dos != nullptr && !exec.forbidden() && dos->disk_change_possible());
    if (disk_allocator == nullptr) {
        return;
    }
    // Forbid guards the DOS list as the tasks hold it.
    if (dos != nullptr && exec.forbidden()) {
        save_floppies(nullptr, true);
        poll_usb_sticks();
        note_waiting("disk request waiting: Forbid held");
        devlink_disk_waits("Forbid held");
        return;
    }
    boot_disk_poll(dos);
}

void boot_disk_snapshot(MonitorSnapshot& out) {
    const u32 first = publish_seq;
    memory_barrier();
    if ((first & 1) == 0) {
        out.listing = published_listing;
        copy_text(out.status, sizeof out.status, published_status);
        memory_barrier();
        if (publish_seq == first) {
            shown_listing = out.listing;
            copy_text(shown_status, sizeof shown_status, out.status);
        } else {
            out.listing = shown_listing;
            copy_text(out.status, sizeof out.status, shown_status);
        }
    } else {
        out.listing = shown_listing;
        copy_text(out.status, sizeof out.status, shown_status);
    }
    if (request_seq != handled_seq) {
        out.listing.loading = true;
    }
    archive_mounts_snapshot(out, out.archive_first);
}


bool boot_disk_boot_volume(BootVolume& out) {
    if (!boot_target_found) {
        return false;
    }
    out = boot_target;
    return true;
}

const AdfVolume* boot_disk_partition(const char* device, u32* index) {
    return partition_volume(device, index);
}

u32 boot_disk_partition_volume_id(u32 index) {
    return kFloppyDrives + index;
}

void boot_disk_publish_status(const char* text, bool loading) {
    publish_status(text, loading);
}

}
