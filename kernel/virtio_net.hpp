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

#include "../common/net/net_device.hpp"
#include "../common/virtio_ring.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "pci.hpp"
#include "virtio_pci.hpp"

// A polled virtio-net driver for modern (1.x) virtio over PCI. This header
// holds the driver's ring and buffer state; the parts that touch the device
// are in virtio_net.cpp.

namespace hombre {

// One virtio-net device driven through queues 0 and 1 without interrupts.
// Its transmit, receive and service entry points are polled from the timer
// interrupt: they never wait, never allocate and take no lock.
class VirtioNet {
public:
    // Brings the device up: maps its common, notify and device regions,
    // negotiates VIRTIO_F_VERSION_1 and the MAC and status features when
    // the device offers them, sets up queues 0 and 1 in pages from `pages`
    // and posts every receive buffer. Returns false, with the device reset
    // and the pages given back, when a region is missing or the device
    // refuses a step.
    bool init(PciAddress address, MmioMapper& mmio, PhysAllocator& pages);

    // The card as the network stack sees it: name "virtio-net", ctx this.
    net::NetDevice device();

    // Resets a device that init reached and turns its bus mastering off, so
    // it touches no memory from then on, for a warm restart: the next
    // kernel's init sets the device up again. Does nothing for one init
    // never reached. False when the reset did not complete.
    bool quiesce();

private:
    struct Queue {
        VirtqRing ring{};
        u64 ring_phys = 0;
        volatile u16* notify = nullptr;
        u8* buffers = nullptr;
        u64 buffers_phys = 0;
        u32 buffer_pages = 0;
    };

    static bool transmit_entry(void* ctx, const u8* frame, u32 bytes);
    static u32 receive_entry(void* ctx, u8* out, u32 capacity);
    static net::LinkStatus service_entry(void* ctx);

    bool transmit(const u8* frame, u32 bytes);
    u32 receive(u8* out, u32 capacity);
    net::LinkStatus service();
    void take_back_transmit();
    u32 free_transmit_buffer() const;
    bool setup_queue(u16 index, Queue& queue, volatile u8* notify_base,
                     const VirtioPciCaps& caps, PhysAllocator& pages);
    bool setup_buffers(Queue& queue, PhysAllocator& pages);
    bool read_config(u32& low, u32& high);
    void make_local_mac();
    bool fail(PhysAllocator& pages, const char* step);
    void release(PhysAllocator& pages);

    PciAddress address_{};
    volatile VirtioPciCommonCfg* common_ = nullptr;
    volatile u32* config_ = nullptr;
    Queue rx_{};
    Queue tx_{};
    u64 tx_busy_ = 0;
    u8 mac_[net::kMacBytes]{};
    bool ready_ = false;
    bool wedged_ = false;
    bool has_status_ = false;
    bool link_up_ = false;
    bool link_checked_ = false;
    u64 link_checked_us_ = 0;
};

// Finds the first virtio-net function on the PCI buses: vendor 0x1AF4 with
// device 0x1041 (modern) or 0x1000 (transitional).
bool virtio_net_find(PciAddress& found);

}