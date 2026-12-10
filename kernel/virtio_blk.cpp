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

#include "virtio_blk.hpp"
#include "io_wait.hpp"

namespace hombre {

namespace {

// Ten seconds is far beyond any request a working device needs, and short
// enough that a dead one does not hang the boot for good.
constexpr u64 kRequestTimeoutUs = 10000000;
// Rereads of the device configuration while it keeps changing under us.
constexpr u32 kConfigReadAttempts = 8;

constexpr u32 kRequestStatusOffset = sizeof(VirtioBlkRequestHeader);

static_assert(virtq_layout(kVirtqMaxSize).bytes <= 4096);

struct FindState {
    PciAddress address;
    bool found;
};

bool match_block_device(void* ctx, PciAddress address, u16 vendor, u16 device) {
    if (vendor != kVirtioVendor ||
        (device != kVirtioBlkModernDevice && device != kVirtioBlkTransitionalDevice)) {
        return false;
    }
    FindState* state = static_cast<FindState*>(ctx);
    state->address = address;
    state->found = true;
    return true;
}

}

bool VirtioBlk::init(PciAddress address, MmioMapper& mmio, PhysAllocator& pages) {
    *this = VirtioBlk{};

    const VirtioPciCaps caps = virtio_find_caps(&virtio_config_read32, &address);

    // Memory decoding on, so the registers can be reached, but bus mastering
    // off: the device must not DMA before it has been reset and given rings.
    // The driver polls, so the legacy interrupt line stays quiet too.
    address_ = address;
    pci_set_command(address, kPciCommandMemorySpace | kPciCommandInterruptDisable,
                    kPciCommandBusMaster);

    common_ = reinterpret_cast<volatile VirtioPciCommonCfg*>(
        virtio_map_region(address, caps.common, sizeof(VirtioPciCommonCfg), mmio));
    volatile u8* notify_base = virtio_map_region(address, caps.notify, 2, mmio);
    volatile u8* device = virtio_map_region(address, caps.device, sizeof(u64), mmio);
    if (common_ == nullptr || notify_base == nullptr || device == nullptr) {
        common_ = nullptr;
        return false;
    }

    if (!virtio_reset_device(common_)) {
        return fail(pages);
    }
    common_->device_status = kVirtioStatusAcknowledge;
    common_->device_status = kVirtioStatusAcknowledge | kVirtioStatusDriver;

    common_->device_feature_select = 0;
    u64 offered = common_->device_feature;
    common_->device_feature_select = 1;
    offered |= static_cast<u64>(common_->device_feature) << 32;
    if ((offered & kVirtioFeatureVersion1) == 0) {
        return fail(pages);
    }
    const u64 wanted =
        kVirtioFeatureVersion1 | (offered & (kVirtioBlkFeatureRo | kVirtioBlkFeatureFlush));
    common_->driver_feature_select = 0;
    common_->driver_feature = static_cast<u32>(wanted);
    common_->driver_feature_select = 1;
    common_->driver_feature = static_cast<u32>(wanted >> 32);

    u8 status = kVirtioStatusAcknowledge | kVirtioStatusDriver | kVirtioStatusFeaturesOk;
    common_->device_status = status;
    if ((common_->device_status & kVirtioStatusFeaturesOk) == 0) {
        return fail(pages);
    }

    // One read takes three descriptors, so a queue of 1 or 2 is no use.
    common_->queue_select = 0;
    const u16 size = virtq_queue_size(common_->queue_size, kVirtqMaxSize);
    if (size < 4) {
        return fail(pages);
    }
    common_->queue_size = size;

    ring_phys_ = pages.alloc_pages(1);
    request_phys_ = pages.alloc_pages(1);
    u8* ring_memory = ring_phys_ != 0 ? pages.to_ptr(ring_phys_) : nullptr;
    request_ = request_phys_ != 0 ? pages.to_ptr(request_phys_) : nullptr;
    if (ring_memory == nullptr || request_ == nullptr) {
        return fail(pages);
    }
    virtq_ring_init(ring_, ring_memory, size);
    const VirtqLayout layout = virtq_layout(size);
    virtio_write_queue_address(common_->queue_desc_lo, common_->queue_desc_hi,
                               ring_phys_ + layout.desc_offset);
    virtio_write_queue_address(common_->queue_driver_lo, common_->queue_driver_hi,
                               ring_phys_ + layout.avail_offset);
    virtio_write_queue_address(common_->queue_device_lo, common_->queue_device_hi,
                               ring_phys_ + layout.used_offset);

    const u64 notify_offset =
        static_cast<u64>(common_->queue_notify_off) * caps.notify_off_multiplier;
    if (notify_offset + 2 > caps.notify.length) {
        return fail(pages);
    }
    notify_ = reinterpret_cast<volatile u16*>(notify_base + notify_offset);

    // Everything the driver can check up front has passed: let the device
    // reach the rings.
    pci_set_command(address, kPciCommandBusMaster, 0);
    common_->queue_enable = 1;
    virtio_mmio_fence();
    status |= kVirtioStatusDriverOk;
    common_->device_status = status;
    if ((common_->device_status & (kVirtioStatusFailed | kVirtioStatusNeedsReset)) != 0) {
        return fail(pages);
    }

    // The capacity is 64 bits wide but read as two halves, so it is read
    // again whenever the configuration generation moves in between.
    config_ = reinterpret_cast<volatile u32*>(device);
    if (!refresh_capacity()) {
        return fail(pages);
    }

    read_only_ = (wanted & kVirtioBlkFeatureRo) != 0;
    has_flush_ = (wanted & kVirtioBlkFeatureFlush) != 0;
    ready_ = true;
    return true;
}

bool VirtioBlk::refresh_capacity() {
    if (config_ == nullptr) {
        return false;
    }
    bool stable = false;
    for (u32 attempt = 0; attempt < kConfigReadAttempts && !stable; ++attempt) {
        const u8 generation = common_->config_generation;
        const u32 lo = config_[0];
        const u32 hi = config_[1];
        stable = generation == common_->config_generation;
        if (stable) {
            capacity_ = (static_cast<u64>(hi) << 32) | lo;
        }
    }
    return stable;
}

// Tells the device it failed, resets it so it stops using the queue, turns
// bus mastering off and gives the pages back. Returns false for the caller
// to pass on.
bool VirtioBlk::fail(PhysAllocator& pages) {
    common_->device_status = common_->device_status | kVirtioStatusFailed;
    const bool quiet = virtio_reset_device(common_);
    pci_set_command(address_, 0, kPciCommandBusMaster);
    // A device that does not finish its reset may still write to the
    // rings, so their pages are then never handed out again.
    if (quiet) {
        if (ring_phys_ != 0) {
            pages.free_pages(ring_phys_, 1);
        }
        if (request_phys_ != 0) {
            pages.free_pages(request_phys_, 1);
        }
    }
    *this = VirtioBlk{};
    wedged_ = !quiet;
    return false;
}

bool VirtioBlk::read(u64 sector, u32 sectors, u64 dest_phys) {
    return transfer(kVirtioBlkTypeIn, sector, sectors, dest_phys);
}

bool VirtioBlk::write(u64 sector, u32 sectors, u64 src_phys) {
    return !read_only_ && transfer(kVirtioBlkTypeOut, sector, sectors, src_phys);
}

bool VirtioBlk::flush() {
    if (!ready_) {
        return false;
    }
    if (!has_flush_) {
        return true;
    }
    VirtioBlkRequestHeader* header = reinterpret_cast<VirtioBlkRequestHeader*>(request_);
    header->type = kVirtioBlkTypeFlush;
    header->reserved = 0;
    header->sector = 0;
    request_[kRequestStatusOffset] = 0xFF;
    return complete(virtio_build_flush_chain(ring_.desc, request_phys_,
                                             request_phys_ + kRequestStatusOffset));
}

bool VirtioBlk::transfer(u32 type, u64 sector, u32 sectors, u64 phys) {
    if (!ready_ || !virtio_blk_range_ok(sector, sectors, capacity_) ||
        !virtio_blk_dest_ok(phys, sectors)) {
        return false;
    }
    while (sectors != 0) {
        const u32 chunk = virtio_blk_chunk_sectors(sectors);
        if (!transfer_chunk(type, sector, chunk, phys)) {
            return false;
        }
        sector += chunk;
        sectors -= chunk;
        phys += static_cast<u64>(chunk) * kVirtioBlkSectorSize;
    }
    return true;
}

bool VirtioBlk::transfer_chunk(u32 type, u64 sector, u32 sectors, u64 phys) {
    VirtioBlkRequestHeader* header = reinterpret_cast<VirtioBlkRequestHeader*>(request_);
    header->type = type;
    header->reserved = 0;
    header->sector = sector;
    // Any value but OK: a device that never writes the status fails the request.
    request_[kRequestStatusOffset] = 0xFF;
    return complete(virtio_build_data_chain(ring_.desc, request_phys_, phys,
                                            sectors * kVirtioBlkSectorSize,
                                            request_phys_ + kRequestStatusOffset,
                                            type == kVirtioBlkTypeIn));
}

// Hands the chain at `head` to the device and waits for it to come back.
bool VirtioBlk::complete(u16 head) {
    volatile u8* status = request_ + kRequestStatusOffset;
    virtq_publish(ring_, head);
    virtio_mmio_fence();
    *notify_ = 0;  // the queue index

    VirtqUsedElem used{};
    if (!io_wait([&] { return virtq_poll_used(ring_, used); }, kRequestTimeoutUs)) {
        return stop();
    }
    if (used.id != head) {
        return stop();
    }
    return *status == kVirtioBlkStatusOk;
}

// The queue is out of step with the device. Resetting the device keeps a
// late completion from writing into a buffer the caller has moved on from;
// when the reset does not complete, the driver is wedged and quiesced()
// tells the caller to keep the buffer. Bus mastering goes off either way.
// The ring pages stay allocated, as the device may still use them.
bool VirtioBlk::stop() {
    ready_ = false;
    wedged_ = !virtio_reset_device(common_);
    pci_set_command(address_, 0, kPciCommandBusMaster);
    return false;
}

bool VirtioBlk::quiesce() {
    if (common_ != nullptr) {
        stop();
    }
    return quiesced();
}

namespace {

struct FindAllState {
    PciAddress* out;
    u32 max;
    u32 count;
};

bool collect_block_device(void* ctx, PciAddress address, u16 vendor, u16 device) {
    FindState one{{0, 0, 0}, false};
    if (!match_block_device(&one, address, vendor, device)) {
        return false;
    }
    FindAllState* state = static_cast<FindAllState*>(ctx);
    if (state->count < state->max) {
        state->out[state->count] = address;
    }
    ++state->count;
    return false;
}

}

u32 virtio_blk_find_all(PciAddress* found, u32 max) {
    FindAllState state{found, max, 0};
    pci_scan(&collect_block_device, &state);
    return state.count < max ? state.count : max;
}

bool virtio_blk_find(PciAddress& found) {
    FindState state{{0, 0, 0}, false};
    pci_scan(&match_block_device, &state);
    if (state.found) {
        found = state.address;
    }
    return state.found;
}

}
