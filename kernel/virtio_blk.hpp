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

#include "../common/types.hpp"
#include "../common/virtio_ring.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "pci.hpp"
#include "virtio_pci.hpp"

// A polled virtio-blk driver for modern (1.x) virtio over PCI. This header
// holds the device's own layouts and request chains, which touch no hardware;
// the ring and the PCI capability walk it shares with the other virtio
// drivers are in common/virtio_ring.hpp and virtio_pci.hpp. The parts that
// talk to the device are in virtio_blk.cpp and are kernel only.

namespace hombre {

inline constexpr u16 kVirtioBlkModernDevice = 0x1042;
inline constexpr u16 kVirtioBlkTransitionalDevice = 0x1001;

// The device refuses writes.
inline constexpr u64 kVirtioBlkFeatureRo = 1ull << 5;
// The device takes flush requests, so writes may sit in its cache until one.
inline constexpr u64 kVirtioBlkFeatureFlush = 1ull << 9;

inline constexpr u32 kVirtioBlkTypeIn = 0;
inline constexpr u32 kVirtioBlkTypeOut = 1;
inline constexpr u32 kVirtioBlkTypeFlush = 4;
inline constexpr u8 kVirtioBlkStatusOk = 0;
inline constexpr u32 kVirtioBlkSectorSize = 512;
// Each request moves at most 64 KiB.
inline constexpr u32 kVirtioBlkMaxChunkSectors = 128;
// The queue is never made larger than this; one request uses three entries.
inline constexpr u16 kVirtqMaxSize = 16;

struct VirtioBlkRequestHeader {
    u32 type;
    u32 reserved;
    u64 sector;
};

static_assert(sizeof(VirtioBlkRequestHeader) == 16);

// Fills descriptors 0..2 for one read or write: the request header (device
// reads it), the data buffer (device writes it for a read, reads it for a
// write) and the status byte (device writes it). Returns the head index, 0.
inline u16 virtio_build_data_chain(VirtqDesc* desc, u64 header_phys, u64 data_phys,
                                   u32 data_bytes, u64 status_phys, bool device_writes_data) {
    const u16 data_flags = device_writes_data ? kVirtqDescNext | kVirtqDescWrite : kVirtqDescNext;
    desc[0] = VirtqDesc{header_phys, sizeof(VirtioBlkRequestHeader), kVirtqDescNext, 1};
    desc[1] = VirtqDesc{data_phys, data_bytes, data_flags, 2};
    desc[2] = VirtqDesc{status_phys, 1, kVirtqDescWrite, 0};
    return 0;
}

inline u16 virtio_build_read_chain(VirtqDesc* desc, u64 header_phys, u64 data_phys,
                                   u32 data_bytes, u64 status_phys) {
    return virtio_build_data_chain(desc, header_phys, data_phys, data_bytes, status_phys, true);
}

// Fills descriptors 0..1 for a flush, which carries no data: the request
// header and the status byte. Returns the head index, 0.
inline u16 virtio_build_flush_chain(VirtqDesc* desc, u64 header_phys, u64 status_phys) {
    desc[0] = VirtqDesc{header_phys, sizeof(VirtioBlkRequestHeader), kVirtqDescNext, 1};
    desc[1] = VirtqDesc{status_phys, 1, kVirtqDescWrite, 0};
    return 0;
}

// True when [sector, sector + sectors) is a non-empty range inside a drive
// of `capacity` sectors. Written so that nothing can overflow.
constexpr bool virtio_blk_range_ok(u64 sector, u64 sectors, u64 capacity) {
    return sectors != 0 && sector < capacity && sectors <= capacity - sector;
}

// True when a buffer of `sectors` sectors at dest_phys is not at address 0
// and does not run past the end of the 64-bit address space.
constexpr bool virtio_blk_dest_ok(u64 dest_phys, u32 sectors) {
    const u64 bytes = static_cast<u64>(sectors) * kVirtioBlkSectorSize;
    return dest_phys != 0 && (bytes == 0 || bytes - 1 <= ~dest_phys);
}

constexpr u32 virtio_blk_chunk_sectors(u32 remaining) {
    return remaining < kVirtioBlkMaxChunkSectors ? remaining : kVirtioBlkMaxChunkSectors;
}

// One virtio-blk device driven through queue 0 without interrupts. Only one
// request is in flight at a time.
class VirtioBlk {
public:
    // Brings the device up: maps its common, notify and device regions,
    // negotiates VIRTIO_F_VERSION_1, and the read-only and flush features
    // when the device offers them, and sets up queue 0 in pages from
    // `pages`. Returns false, with the device reset and the pages given
    // back, when a region is missing or the device refuses a step.
    bool init(PciAddress address, MmioMapper& mmio, PhysAllocator& pages);

    // The drive's size in 512-byte sectors, read from the device
    // configuration at init.
    u64 sector_count() const { return capacity_; }

    // Reads the size from the device configuration again, for a medium the
    // host has changed under the device. True when it is a size the device
    // gave twice the same; the size answered by sector_count is then new.
    bool refresh_capacity();

    // Reads `sectors` sectors from `sector` on into physical memory at
    // dest_phys, in requests of at most 64 KiB. Returns false for an empty
    // range or one past the end of the drive, a destination at 0 or one
    // that wraps, an error status from the device, or a request that does
    // not complete in time. A timeout or a used entry for an unknown
    // request resets the device, so every later read fails too.
    //
    // After a false return with quiesced() false, the device could not be
    // reset and may still write to dest_phys: the caller must not free or
    // reuse that memory.
    bool read(u64 sector, u32 sectors, u64 dest_phys);

    // Writes `sectors` sectors from physical memory at src_phys to the
    // drive from `sector` on, failing as read does, and always on a
    // read-only drive. The data may sit in the device's cache until flush.
    bool write(u64 sector, u32 sectors, u64 src_phys);

    // Asks the device to put every write it has taken on the medium. True
    // at once on a device without a cache to flush.
    bool flush();

    // True when the device refuses writes.
    bool read_only() const { return read_only_; }

    // False once a reset the driver asked for did not complete: the device
    // may still write to memory it was given.
    bool quiesced() const { return !wedged_; }

    // Resets a device that init reached and turns its bus mastering off, so
    // it touches no memory from then on, for a warm restart: the next
    // kernel's init sets the device up again. Does nothing for one init
    // never reached. False when the reset did not complete.
    bool quiesce();

private:
    bool transfer(u32 type, u64 sector, u32 sectors, u64 phys);
    bool transfer_chunk(u32 type, u64 sector, u32 sectors, u64 phys);
    bool complete(u16 head);
    bool fail(PhysAllocator& pages);
    bool stop();

    PciAddress address_{0, 0, 0};
    volatile VirtioPciCommonCfg* common_ = nullptr;
    volatile u16* notify_ = nullptr;
    VirtqRing ring_{};
    u64 ring_phys_ = 0;
    u8* request_ = nullptr;  // the request header, then the status byte
    u64 request_phys_ = 0;
    u64 capacity_ = 0;
    volatile u32* config_ = nullptr;
    bool ready_ = false;
    bool wedged_ = false;
    bool read_only_ = false;
    bool has_flush_ = false;
};

// Finds the first virtio-blk function on the PCI buses: vendor 0x1AF4 with
// device 0x1042 (modern) or 0x1001 (transitional).
bool virtio_blk_find(PciAddress& found);

// Finds every virtio-blk function, in the order the PCI scan meets them,
// and stores at most max of their addresses in found. Returns how many it
// stored.
u32 virtio_blk_find_all(PciAddress* found, u32 max);

}
