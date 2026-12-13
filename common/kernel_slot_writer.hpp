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

#include "fat_writer.hpp"
#include "kernel_slot.hpp"
#include "pc_partitions.hpp"
#include "types.hpp"

namespace hombre::kernel_slot {

// Writes HOMBRE.KRN on the boot volume so that it holds a kernel only when
// the whole of it is on the medium.
//
// Only the file's own sectors are written, through the volume's FAT; the
// file is made at its full size the first time, which is the only time the
// FAT and the root directory change. In order, each step flushed:
//   1. the file's first sector with the header zeroed, read back: from here
//      on the slot is invalid and the loaders use KERNEL.ELF;
//   2. the rest of the ELF;
//   3. the whole ELF read back from the medium, past any cache, and its
//      CRC compared with the one the header will carry;
//   4. the first sector with the header, read back and compared.
// A cut at any point leaves either the slot as it was before step 1, a slot
// whose header is zero, or the new kernel whole. The loaders check the CRC
// as well, so a medium that loses a write it reported done still boots
// KERNEL.ELF.
//
// The first sector is the volume's: with 4096-byte sectors it holds the
// header and the ELF's first 3584 bytes, which steps 1 and 4 write with it.

enum class SlotWrite : u8 { More, Done, Failed };

// What the writer needs of the volume besides its reader and writer.
struct SlotVolume {
    void* ctx = nullptr;
    // Mounts the reader on the volume again and checks that it is still
    // the one the machine booted from: nullptr, or why not.
    const char* (*mount)(void* ctx) = nullptr;
    // Puts every write on the medium.
    bool (*flush)(void* ctx) = nullptr;
    // Drops what a cache in front of the disk keeps, so that the next reads
    // come from the medium.
    void (*forget)(void* ctx) = nullptr;
    // The directory entry's date and time for a new file.
    u16 date = 0;
    u16 time = 0;
    // What a volume without room for the file says.
    const char* no_room = "no room for HOMBRE.KRN (12.5 MiB)";
};

class SlotWriter {
public:
    static constexpr u32 kSliceBytes = 256 * 1024;

    constexpr explicit SlotWriter(u32 slice_bytes = kSliceBytes) : slice_(slice_bytes) {}

    // Writes `bytes` of ELF at `elf`, whose CRC-32 is `crc`, a slice at a
    // time: call it again while it returns More, with the same arguments,
    // until Done or Failed. Other arguments start over. error says why it
    // failed, in a text that lives for good.
    SlotWrite write(Fat32Reader& reader, FatWriter& writer, const SlotVolume& volume,
                    const u8* elf, u32 bytes, u32 crc, const char*& error) {
        error = nullptr;
        if (elf == nullptr || bytes == 0 || bytes > kElfMaxBytes) {
            reset();
            error = "no kernel to write";
            return SlotWrite::Failed;
        }
        if (step_ != Idle && (elf_ != elf || bytes_ != bytes || crc_ != crc)) {
            reset();
        }
        if (step_ == Idle) {
            elf_ = elf;
            bytes_ = bytes;
            crc_ = crc;
            error = start(reader, writer, volume);
        } else {
            error = resume(reader, volume);
            if (error == nullptr && step_ == Elf) {
                error = write_elf(reader, writer, volume);
            } else if (error == nullptr && step_ == Check) {
                error = check_elf(reader);
            } else if (error == nullptr && step_ == Header) {
                error = write_header(reader, writer, volume);
                if (error == nullptr) {
                    reset();
                    return SlotWrite::Done;
                }
            }
        }
        if (error != nullptr) {
            reset();
            return SlotWrite::Failed;
        }
        return SlotWrite::More;
    }

    // Zeroes HOMBRE.KRN's first sector and checks the medium holds the
    // zeros, so the loaders use KERNEL.ELF. True as well when there is no
    // HOMBRE.KRN. Stops a write under way.
    bool clear(Fat32Reader& reader, FatWriter& writer, const SlotVolume& volume,
               const char*& error) {
        reset();
        error = volume.mount(volume.ctx);
        if (error != nullptr) {
            return false;
        }
        Fat32File file;
        bool missing = false;
        error = find(reader, writer, volume, false, file, missing);
        if (error != nullptr) {
            return false;
        }
        if (missing) {
            return true;
        }
        const u32 sector = reader.geometry().sector_bytes;
        if (sector < kHeaderBytes || sector > Fat32Reader::kMaxSectorBytes) {
            error = "the boot volume cannot be read";
            return false;
        }
        fill_head(sector, nullptr, nullptr, 0);
        error = write_head(reader, writer, volume, file, sector);
        return error == nullptr;
    }

    // Whether a write is under way.
    bool busy() const { return step_ != Idle; }

private:
    enum Step : u8 { Idle, Elf, Check, Header };

    void reset() {
        step_ = Idle;
        elf_ = nullptr;
        bytes_ = 0;
        crc_ = 0;
        file_ = Fat32File{};
        sector_ = 0;
        at_ = 0;
        check_ = 0;
    }

    // Finds HOMBRE.KRN, made at its full size when `create` and it is
    // missing; `missing` tells when it is missing and was not made.
    static const char* find(Fat32Reader& reader, FatWriter& writer, const SlotVolume& volume,
                            bool create, Fat32File& file, bool& missing) {
        missing = false;
        const Fat32Error found = reader.find_in_root(kFileName, file);
        if (found == Fat32Error::NotFound && !create) {
            missing = true;
            return nullptr;
        }
        if (found == Fat32Error::NotFound) {
            // The file's clusters are zeroed as it is made, 12.5 MiB, which
            // makes the first save take a few seconds longer.
            const FatWriteError error =
                writer.create_file(reader, kFileName, kFileBytes, volume.date, volume.time, file);
            if (error == FatWriteError::NoSpace) {
                return volume.no_room;
            }
            if (error != FatWriteError::Ok) {
                return to_string(error);
            }
            return volume.flush(volume.ctx) ? nullptr : "disk flush failed";
        }
        if (found != Fat32Error::Ok) {
            return "the boot volume cannot be read";
        }
        if ((file.attributes & 0x10) != 0 || file.size != kFileBytes) {
            return "HOMBRE.KRN has the wrong size";
        }
        return nullptr;
    }

    // The file's first sector: the header, or zeros in its place, then as
    // much of the ELF as the sector holds past it.
    void fill_head(u32 sector, const u8* header, const u8* elf, u32 bytes) {
        for (u32 i = 0; i < kHeaderBytes; ++i) {
            head_[i] = header != nullptr ? header[i] : 0;
        }
        for (u32 i = kHeaderBytes; i < sector; ++i) {
            head_[i] = i - kHeaderBytes < bytes ? elf[i - kHeaderBytes] : 0;
        }
    }

    // Writes the first sector, flushes, and checks that the medium holds it.
    const char* write_head(Fat32Reader& reader, FatWriter& writer, const SlotVolume& volume,
                           const Fat32File& file, u32 sector) {
        if (writer.write(reader, file, 0, head_, sector) != FatWriteError::Ok) {
            return "disk write failed";
        }
        if (!volume.flush(volume.ctx)) {
            return "disk flush failed";
        }
        volume.forget(volume.ctx);
        u32 got = 0;
        if (reader.read_at(file, 0, read_, sector, got) != Fat32Error::Ok || got != sector) {
            return "the boot volume cannot be read";
        }
        for (u32 i = 0; i < sector; ++i) {
            if (read_[i] != head_[i]) {
                return "HOMBRE.KRN reads back wrong";
            }
        }
        return nullptr;
    }

    // Step 1: HOMBRE.KRN found or made, and its first sector written with
    // the header zeroed.
    const char* start(Fat32Reader& reader, FatWriter& writer, const SlotVolume& volume) {
        const char* error = volume.mount(volume.ctx);
        if (error != nullptr) {
            return error;
        }
        bool missing = false;
        error = find(reader, writer, volume, true, file_, missing);
        if (error != nullptr) {
            return error;
        }
        sector_ = reader.geometry().sector_bytes;
        const u64 end = u64{kHeaderBytes} + bytes_;
        if (sector_ < kHeaderBytes || sector_ > Fat32Reader::kMaxSectorBytes ||
            (end + sector_ - 1) / sector_ * sector_ > file_.size) {
            return "the kernel does not fit HOMBRE.KRN";
        }
        fill_head(sector_, nullptr, elf_, bytes_);
        error = write_head(reader, writer, volume, file_, sector_);
        if (error != nullptr) {
            return error;
        }
        step_ = Elf;
        at_ = sector_;
        return nullptr;
    }

    // Mounts again for a later slice and finds the same file.
    const char* resume(Fat32Reader& reader, const SlotVolume& volume) {
        const char* error = volume.mount(volume.ctx);
        if (error != nullptr) {
            return error;
        }
        Fat32File file;
        if (reader.find_in_root(kFileName, file) != Fat32Error::Ok ||
            file.first_cluster != file_.first_cluster || file.size != file_.size ||
            reader.geometry().sector_bytes != sector_) {
            return "HOMBRE.KRN changed while it was written";
        }
        return nullptr;
    }

    // Step 2, a slice at a time; the last partial sector goes through a
    // zero-padded copy.
    const char* write_elf(Fat32Reader& reader, FatWriter& writer, const SlotVolume& volume) {
        const u32 end = kHeaderBytes + bytes_;
        const u32 whole_end = end / sector_ * sector_;
        u32 budget = slice_ / sector_ * sector_;
        budget = budget != 0 ? budget : sector_;
        while (at_ < end && budget > 0) {
            FatWriteError error = FatWriteError::Ok;
            if (at_ < whole_end) {
                const u32 left = whole_end - at_;
                const u32 take = left < budget ? left : budget;
                error = writer.write(reader, file_, at_, elf_ + (at_ - kHeaderBytes), take);
                at_ += take;
                budget -= take;
            } else {
                const u32 left = end - at_;
                for (u32 i = 0; i < sector_; ++i) {
                    head_[i] = i < left ? elf_[at_ - kHeaderBytes + i] : 0;
                }
                error = writer.write(reader, file_, at_, head_, sector_);
                at_ += sector_;
                budget = 0;
            }
            if (error != FatWriteError::Ok) {
                return to_string(error);
            }
        }
        if (at_ < end) {
            return nullptr;
        }
        if (!volume.flush(volume.ctx)) {
            return "disk flush failed";
        }
        volume.forget(volume.ctx);
        reader.forget_cache();
        step_ = Check;
        at_ = 0;
        check_ = 0xFFFFFFFFu;
        return nullptr;
    }

    // Step 3, a slice at a time; the last compares the CRC.
    const char* check_elf(Fat32Reader& reader) {
        u32 budget = slice_;
        while (at_ < bytes_ && budget > 0) {
            const u32 left = bytes_ - at_;
            const u32 take = left < sizeof read_ ? left : static_cast<u32>(sizeof read_);
            u32 got = 0;
            if (reader.read_at(file_, kHeaderBytes + at_, read_, take, got) != Fat32Error::Ok ||
                got != take) {
                return "the boot volume cannot be read";
            }
            check_ = pc_partitions_detail::crc32_update(check_, read_, take);
            at_ += take;
            budget -= take < budget ? take : budget;
        }
        if (at_ < bytes_) {
            return nullptr;
        }
        if ((check_ ^ 0xFFFFFFFFu) != crc_) {
            return "HOMBRE.KRN reads back wrong";
        }
        step_ = Header;
        return nullptr;
    }

    // Step 4: the header that makes the slot valid. One that does not read
    // back right is zeroed again, as far as the medium lets it.
    const char* write_header(Fat32Reader& reader, FatWriter& writer, const SlotVolume& volume) {
        u8 header[kHeaderBytes];
        encode_header(header, bytes_, crc_);
        fill_head(sector_, header, elf_, bytes_);
        const char* error = write_head(reader, writer, volume, file_, sector_);
        if (error != nullptr) {
            fill_head(sector_, nullptr, elf_, bytes_);
            writer.write(reader, file_, 0, head_, sector_);
            volume.flush(volume.ctx);
        }
        return error;
    }

    u32 slice_;
    Step step_ = Idle;
    const u8* elf_ = nullptr;
    u32 bytes_ = 0;
    u32 crc_ = 0;
    Fat32File file_{};
    // The volume's sector size, and the file offset or ELF byte the step
    // has reached.
    u32 sector_ = 0;
    u32 at_ = 0;
    // The CRC-32 of what was read back so far.
    u32 check_ = 0;
    u8 head_[Fat32Reader::kMaxSectorBytes]{};
    u8 read_[Fat32Reader::kMaxSectorBytes]{};
};

}
