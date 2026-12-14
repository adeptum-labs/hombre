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

#include "amiga_fs.hpp"
#include "disk_unit.hpp"

namespace hombre {

// Where a floppy's image is saved: the drive, the partition file or the FAT
// file it was read from. Sectors are the image's own 512-byte sectors.
struct ImageStore {
    void* ctx = nullptr;
    // Null where the image cannot be saved: it is then write-protected.
    bool (*write)(void* ctx, u32 sector, const u8* data) = nullptr;
    bool (*flush)(void* ctx) = nullptr;
    // Told once memory holds a written sector, for those that keep what
    // they made of it.
    void (*written)(void* ctx, u32 sector) = nullptr;
};

// A floppy image a drive holds in memory, saved sector by sector. A write
// reaches the store first and memory only once the store took it, so memory
// never holds what the saved image lacks, and the store sees the writes in
// the order they come. The first store failure write-protects the image for
// as long as the drive holds it.
class FloppyImage {
public:
    static constexpr u32 kSectorBytes = 512;

    void attach(u8* data, u32 bytes, const ImageStore& store) {
        data_ = data;
        sectors_ = bytes / kSectorBytes;
        store_ = store;
        failed_ = false;
    }
    void detach() { attach(nullptr, 0, ImageStore{}); }
    // Takes the store away, when what it saves to is no longer this image's.
    void stop_saving() { store_ = ImageStore{}; }

    bool holds() const { return data_ != nullptr; }
    bool writable() const { return holds() && store_.write != nullptr && !failed_; }
    bool failed() const { return failed_; }
    u32 sectors() const { return sectors_; }
    u8* data() const { return data_; }
    // Counts the sectors handed to the store, for a reader of what it saves
    // to: what was read across a change of the count may be stale.
    u32 saves() const { return saves_; }

    bool read(u32 sector, u8* out) const {
        if (sector >= sectors_) {
            return false;
        }
        __builtin_memcpy(out, at(sector), kSectorBytes);
        return true;
    }

    bool write(u32 sector, const u8* in) {
        if (!store_sector(sector, in)) {
            return false;
        }
        __builtin_memcpy(at(sector), in, kSectorBytes);
        if (store_.written != nullptr) {
            store_.written(store_.ctx, sector);
        }
        return true;
    }

    // Saves a sector memory already holds, as disk DMA writes them.
    bool save(u32 sector) { return sector < sectors_ && store_sector(sector, at(sector)); }

    // True with nothing to save; false once a save failed.
    bool flush() {
        if (!writable()) {
            return !failed_;
        }
        if (store_.flush != nullptr && !store_.flush(store_.ctx)) {
            failed_ = true;
            return false;
        }
        return true;
    }

    // The image as a volume reads and writes it. Without a store, or once a
    // save failed, it has no write, so the writer and Info see a protected
    // disk.
    BlockSource block_source() {
        const bool can = writable();
        return BlockSource{this, &read_block, can ? &write_block : nullptr,
                           can ? &flush_block : nullptr};
    }

    // trackdisk.device's unit for the image; the product name stays.
    void fill_unit(DiskUnit& unit) {
        const bool can = writable();
        unit.ctx = this;
        unit.read = &read_sector;
        unit.write = can ? &write_sector : nullptr;
        unit.flush = can ? &flush_unit : nullptr;
        unit.sectors = sectors_;
    }

private:
    u8* at(u32 sector) const { return data_ + u64{sector} * kSectorBytes; }

    bool store_sector(u32 sector, const u8* in) {
        if (!writable() || sector >= sectors_) {
            return false;
        }
        ++saves_;
        failed_ = !store_.write(store_.ctx, sector, in);
        return !failed_;
    }

    static FloppyImage& of(void* ctx) { return *static_cast<FloppyImage*>(ctx); }
    static bool read_block(void* ctx, u32 block, u8* out) { return of(ctx).read(block, out); }
    static bool write_block(void* ctx, u32 block, const u8* in) {
        return of(ctx).write(block, in);
    }
    static bool flush_block(void* ctx) { return of(ctx).flush(); }
    static bool read_sector(void* ctx, u64 sector, u8* out) {
        return sector <= ~u32{0} && of(ctx).read(static_cast<u32>(sector), out);
    }
    static bool write_sector(void* ctx, u64 sector, const u8* in) {
        return sector <= ~u32{0} && of(ctx).write(static_cast<u32>(sector), in);
    }
    static bool flush_unit(void* ctx) { return of(ctx).flush(); }

    u8* data_ = nullptr;
    u32 sectors_ = 0;
    ImageStore store_{};
    bool failed_ = false;
    u32 saves_ = 0;
};

}
