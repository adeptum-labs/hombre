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

#include "virtio_net.hpp"
#include "../common/net/virtio_net.hpp"
#include "clock.hpp"
#include "../common/serial.hpp"

namespace hombre {

namespace {

// Rereads of the device configuration while it keeps changing under us.
constexpr u32 kConfigReadAttempts = 8;
// The link is looked at again no sooner than this.
constexpr u64 kLinkIntervalUs = 100000;
// The allocator hands out 4 KiB pages.
constexpr u64 kPageBytes = 4096;
// Knuth's LCG: the clock seeds a locally administered address for a device
// that has none of its own.
constexpr u64 kMacSeedMultiplier = 6364136223846793005ull;
constexpr u64 kMacSeedIncrement = 1442695040888963407ull;

static_assert(virtq_layout(net::kVirtioNetQueueLimit).bytes <= kPageBytes);
// The transmit busy bitmap is one u64.
static_assert(net::kVirtioNetQueueLimit <= 64);

struct FindState {
    PciAddress address;
    bool found;
};

bool match_network_device(void* ctx, PciAddress address, u16 vendor, u16 device) {
    if (vendor != kVirtioVendor || (device != net::kVirtioNetModernDevice &&
                                    device != net::kVirtioNetTransitionalDevice)) {
        return false;
    }
    FindState* state = static_cast<FindState*>(ctx);
    state->address = address;
    state->found = true;
    return true;
}

// The link status sits at offset 6, in the top half of the second dword of
// the configuration.
constexpr u16 config_link_status(u32 second) {
    static_assert(net::kVirtioNetConfigStatus >= 4 && net::kVirtioNetConfigStatus < 8);
    return static_cast<u16>(second >> (8 * (net::kVirtioNetConfigStatus - 4)));
}

}

bool VirtioNet::init(PciAddress address, MmioMapper& mmio, PhysAllocator& pages) {
    *this = VirtioNet{};
    address_ = address;

    const VirtioPciCaps caps = virtio_find_caps(&virtio_config_read32, &address);
    if (!caps.common.present || !caps.notify.present || !caps.device.present) {
        return fail(pages, "capabilities");
    }

    // Memory decoding on, so the registers can be reached, but bus mastering
    // off: the device must not DMA before it has been reset and given rings.
    // The driver polls, so the legacy interrupt line stays quiet too.
    pci_set_command(address, kPciCommandMemorySpace | kPciCommandInterruptDisable,
                    kPciCommandBusMaster);

    common_ = reinterpret_cast<volatile VirtioPciCommonCfg*>(
        virtio_map_region(address, caps.common, sizeof(VirtioPciCommonCfg), mmio));
    volatile u8* notify_base = virtio_map_region(address, caps.notify, sizeof(u16), mmio);
    volatile u8* device = virtio_map_region(address, caps.device, 2 * sizeof(u32), mmio);
    if (common_ == nullptr || notify_base == nullptr || device == nullptr) {
        return fail(pages, "regions");
    }

    if (!virtio_reset_device(common_)) {
        return fail(pages, "reset");
    }
    common_->device_status = kVirtioStatusAcknowledge;
    common_->device_status = kVirtioStatusAcknowledge | kVirtioStatusDriver;

    common_->device_feature_select = 0;
    u64 offered = common_->device_feature;
    common_->device_feature_select = 1;
    offered |= static_cast<u64>(common_->device_feature) << 32;
    if ((offered & kVirtioFeatureVersion1) == 0) {
        return fail(pages, "features");
    }
    const u64 wanted =
        kVirtioFeatureVersion1 |
        (offered & (net::kVirtioNetFeatureMac | net::kVirtioNetFeatureStatus));
    common_->driver_feature_select = 0;
    common_->driver_feature = static_cast<u32>(wanted);
    common_->driver_feature_select = 1;
    common_->driver_feature = static_cast<u32>(wanted >> 32);

    u8 status = kVirtioStatusAcknowledge | kVirtioStatusDriver | kVirtioStatusFeaturesOk;
    common_->device_status = status;
    if ((common_->device_status & kVirtioStatusFeaturesOk) == 0) {
        return fail(pages, "features");
    }

    if (!setup_queue(net::kVirtioNetRxQueue, rx_, notify_base, caps, pages) ||
        !setup_queue(net::kVirtioNetTxQueue, tx_, notify_base, caps, pages)) {
        return fail(pages, "queues");
    }
    if (!setup_buffers(rx_, pages) || !setup_buffers(tx_, pages)) {
        return fail(pages, "buffers");
    }

    for (u32 i = 0; i < static_cast<u32>(rx_.ring.size); ++i) {
        rx_.ring.desc[i] =
            VirtqDesc{rx_.buffers_phys + static_cast<u64>(i) * net::kVirtioNetBufferBytes,
                      net::kVirtioNetBufferBytes, kVirtqDescWrite, 0};
        virtq_publish(rx_.ring, static_cast<u16>(i));
    }
    for (u32 i = 0; i < static_cast<u32>(tx_.ring.size); ++i) {
        tx_.ring.desc[i] =
            VirtqDesc{tx_.buffers_phys + static_cast<u64>(i) * net::kVirtioNetBufferBytes, 0, 0,
                      0};
    }

    // Everything the driver can check up front has passed: let the device
    // reach the rings.
    pci_set_command(address, kPciCommandBusMaster, 0);
    common_->queue_select = net::kVirtioNetRxQueue;
    common_->queue_enable = 1;
    common_->queue_select = net::kVirtioNetTxQueue;
    common_->queue_enable = 1;
    virtio_mmio_fence();
    status |= kVirtioStatusDriverOk;
    common_->device_status = status;
    if ((common_->device_status & (kVirtioStatusFailed | kVirtioStatusNeedsReset)) != 0) {
        return fail(pages, "driver");
    }

    config_ = reinterpret_cast<volatile u32*>(device);
    has_status_ = (wanted & net::kVirtioNetFeatureStatus) != 0;
    if ((wanted & net::kVirtioNetFeatureMac) == 0) {
        make_local_mac();
    } else {
        u32 low = 0;
        u32 high = 0;
        if (!read_config(low, high)) {
            return fail(pages, "mac");
        }
        for (u32 i = 0; i < net::kMacBytes; ++i) {
            mac_[i] = static_cast<u8>((i < 4 ? low : high) >> (8 * (i & 3)));
        }
    }

    ready_ = true;
    serial::write("virtio-net: ready, ");
    serial::write_dec(rx_.ring.size);
    serial::write(" receive and ");
    serial::write_dec(tx_.ring.size);
    serial::write(" transmit buffers\n");
    return true;
}

bool VirtioNet::setup_queue(u16 index, Queue& queue, volatile u8* notify_base,
                            const VirtioPciCaps& caps, PhysAllocator& pages) {
    common_->queue_select = index;
    const u16 size = virtq_queue_size(common_->queue_size, net::kVirtioNetQueueLimit);
    if (size < 8) {
        return false;
    }
    common_->queue_size = size;

    queue.ring_phys = pages.alloc_pages(1);
    if (queue.ring_phys == 0) {
        return false;
    }
    u8* ring_memory = pages.to_ptr(queue.ring_phys);
    if (ring_memory == nullptr) {
        return false;
    }
    virtq_ring_init(queue.ring, ring_memory, size);
    const VirtqLayout layout = virtq_layout(size);
    virtio_write_queue_address(common_->queue_desc_lo, common_->queue_desc_hi,
                               queue.ring_phys + layout.desc_offset);
    virtio_write_queue_address(common_->queue_driver_lo, common_->queue_driver_hi,
                               queue.ring_phys + layout.avail_offset);
    virtio_write_queue_address(common_->queue_device_lo, common_->queue_device_hi,
                               queue.ring_phys + layout.used_offset);

    const u64 notify_offset =
        static_cast<u64>(common_->queue_notify_off) * caps.notify_off_multiplier;
    if (notify_offset + 2 > caps.notify.length) {
        return false;
    }
    queue.notify = reinterpret_cast<volatile u16*>(notify_base + notify_offset);
    return true;
}

bool VirtioNet::setup_buffers(Queue& queue, PhysAllocator& pages) {
    const u64 bytes = static_cast<u64>(queue.ring.size) * net::kVirtioNetBufferBytes;
    queue.buffer_pages = static_cast<u32>((bytes + kPageBytes - 1) / kPageBytes);
    queue.buffers_phys = pages.alloc_pages(queue.buffer_pages);
    if (queue.buffers_phys == 0) {
        return false;
    }
    queue.buffers = pages.to_ptr(queue.buffers_phys);
    return queue.buffers != nullptr;
}

bool VirtioNet::read_config(u32& low, u32& high) {
    if (config_ == nullptr || common_ == nullptr) {
        return false;
    }
    for (u32 attempt = 0; attempt < kConfigReadAttempts; ++attempt) {
        const u8 generation = common_->config_generation;
        const u32 first = config_[0];
        const u32 second = config_[1];
        if (generation == common_->config_generation) {
            low = first;
            high = second;
            return true;
        }
    }
    return false;
}

// The locally administered address 02:48:4f, told apart between boots by
// bytes from the clock: a bare machine has no other source.
void VirtioNet::make_local_mac() {
    mac_[0] = 0x02;
    mac_[1] = 0x48;
    mac_[2] = 0x4F;
    u64 seed = clock_us();
    for (u32 i = 3; i < net::kMacBytes; ++i) {
        seed = seed * kMacSeedMultiplier + kMacSeedIncrement;
        mac_[i] = static_cast<u8>(seed >> 56);
    }
}

// Tells the device it failed, resets it so it stops using the queues, turns
// bus mastering off and gives the pages back. Returns false for the caller
// to pass on.
bool VirtioNet::fail(PhysAllocator& pages, const char* step) {
    serial::write("virtio-net: init failed: ");
    serial::write(step);
    serial::write("\n");
    bool quiet = true;
    if (common_ != nullptr) {
        common_->device_status = common_->device_status | kVirtioStatusFailed;
        quiet = virtio_reset_device(common_);
    }
    pci_set_command(address_, 0, kPciCommandBusMaster);
    // A device that does not finish its reset may still write to the
    // rings, so their pages are then never handed out again.
    if (quiet) {
        release(pages);
    }
    *this = VirtioNet{};
    wedged_ = !quiet;
    return false;
}

void VirtioNet::release(PhysAllocator& pages) {
    if (rx_.ring_phys != 0) {
        pages.free_pages(rx_.ring_phys, 1);
    }
    if (rx_.buffers_phys != 0) {
        pages.free_pages(rx_.buffers_phys, rx_.buffer_pages);
    }
    if (tx_.ring_phys != 0) {
        pages.free_pages(tx_.ring_phys, 1);
    }
    if (tx_.buffers_phys != 0) {
        pages.free_pages(tx_.buffers_phys, tx_.buffer_pages);
    }
}

net::NetDevice VirtioNet::device() {
    net::NetDevice out;
    out.ctx = this;
    out.kind = net::LinkKind::Wired;
    out.name = "virtio-net";
    for (u32 i = 0; i < net::kMacBytes; ++i) {
        out.mac[i] = mac_[i];
    }
    out.transmit = &VirtioNet::transmit_entry;
    out.receive = &VirtioNet::receive_entry;
    out.service = &VirtioNet::service_entry;
    return out;
}

bool VirtioNet::transmit_entry(void* ctx, const u8* frame, u32 bytes) {
    return static_cast<VirtioNet*>(ctx)->transmit(frame, bytes);
}

u32 VirtioNet::receive_entry(void* ctx, u8* out, u32 capacity) {
    return static_cast<VirtioNet*>(ctx)->receive(out, capacity);
}

net::LinkStatus VirtioNet::service_entry(void* ctx) {
    return static_cast<VirtioNet*>(ctx)->service();
}

bool VirtioNet::transmit(const u8* frame, u32 bytes) {
    if (!ready_ || frame == nullptr || bytes > net::kMaxFrameBytes) {
        return false;
    }
    take_back_transmit();
    const u32 slot = free_transmit_buffer();
    if (slot >= static_cast<u32>(tx_.ring.size)) {
        return false;
    }
    u8* buffer = tx_.buffers + static_cast<u64>(slot) * net::kVirtioNetBufferBytes;
    const net::VirtioNetHeader header{};
    __builtin_memcpy(buffer, &header, sizeof header);
    __builtin_memcpy(buffer + sizeof header, frame, bytes);
    tx_.ring.desc[slot].len = static_cast<u32>(sizeof header) + bytes;
    tx_busy_ |= 1ull << slot;
    virtq_publish(tx_.ring, static_cast<u16>(slot));
    virtio_mmio_fence();
    *tx_.notify = net::kVirtioNetTxQueue;
    return true;
}

u32 VirtioNet::receive(u8* out, u32 capacity) {
    if (!ready_) {
        return 0;
    }
    VirtqUsedElem used{};
    while (virtq_poll_used(rx_.ring, used)) {
        if (used.id >= static_cast<u32>(rx_.ring.size)) {
            continue;
        }
        const u8* buffer =
            rx_.buffers + static_cast<u64>(used.id) * net::kVirtioNetBufferBytes;
        u32 frame_bytes = 0;
        bool delivered = false;
        if (out != nullptr && net::virtio_net_rx_frame(used.len, frame_bytes) &&
            frame_bytes <= capacity) {
            __builtin_memcpy(out, buffer + sizeof(net::VirtioNetHeader), frame_bytes);
            delivered = true;
        }
        virtq_publish(rx_.ring, static_cast<u16>(used.id));
        virtio_mmio_fence();
        *rx_.notify = net::kVirtioNetRxQueue;
        if (delivered) {
            return frame_bytes;
        }
    }
    return 0;
}

net::LinkStatus VirtioNet::service() {
    if (!ready_) {
        return net::LinkStatus{};
    }
    take_back_transmit();
    net::LinkStatus status;
    if (!has_status_) {
        status.up = true;
        return status;
    }
    const u64 now = clock_us();
    if (!link_checked_ || now - link_checked_us_ >= kLinkIntervalUs) {
        link_checked_ = true;
        link_checked_us_ = now;
        u32 low = 0;
        u32 high = 0;
        if (read_config(low, high)) {
            link_up_ = (config_link_status(high) & net::kVirtioNetStatusLinkUp) != 0;
        }
    }
    status.up = link_up_;
    return status;
}

void VirtioNet::take_back_transmit() {
    VirtqUsedElem used{};
    while (virtq_poll_used(tx_.ring, used)) {
        if (used.id < static_cast<u32>(tx_.ring.size)) {
            tx_busy_ &= ~(1ull << used.id);
        }
    }
}

u32 VirtioNet::free_transmit_buffer() const {
    const u32 size = tx_.ring.size;
    for (u32 i = 0; i < size; ++i) {
        if ((tx_busy_ & (1ull << i)) == 0) {
            return i;
        }
    }
    return size;
}

bool VirtioNet::quiesce() {
    if (common_ != nullptr) {
        ready_ = false;
        wedged_ = !virtio_reset_device(common_);
        pci_set_command(address_, 0, kPciCommandBusMaster);
    }
    return !wedged_;
}

bool virtio_net_find(PciAddress& found) {
    FindState state{{0, 0, 0}, false};
    pci_scan(&match_network_device, &state);
    if (state.found) {
        found = state.address;
    }
    return state.found;
}

}