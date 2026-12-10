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

#include "../common/net/bcm57xx.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "pci.hpp"

// A polled driver for Broadcom's BCM5787M gigabit Ethernet controller. Its
// interrupt stays masked.

namespace hombre {

class Bcm57xx {
public:
    // Resets the controller, sets up its rings in pages from `pages` and
    // starts the PHY negotiating. Returns false, logged, with bus mastering
    // off, when a step fails. Normal context.
    bool init(PciAddress address, MmioMapper& mmio, PhysAllocator& pages);

    // The card as the network stack sees it: name "BCM5787M", ctx this.
    net::NetDevice device();

    // Stops the MAC and DMA engines, resets the controller and turns bus
    // mastering off, so it touches no memory from then on. Does nothing for
    // one init never reached. False when a DMA engine did not stop.
    bool quiesce();

private:
    static constexpr u32 kReceiveEntries = 512;
    static constexpr u32 kReturnEntries = 512;
    static constexpr u32 kSendEntries = 512;
    static constexpr u32 kReceiveBuffers = 128;
    static constexpr u32 kSendBuffers = 64;
    static constexpr u32 kBufferBytes = 1536;
    // BMSR twice, as its link bit holds a loss until it is read, then what
    // the two ends advertise.
    static constexpr u32 kLinkRegisters = 5;

    static bool transmit_entry(void* ctx, const u8* frame, u32 bytes);
    static u32 receive_entry(void* ctx, u8* out, u32 capacity);
    static net::LinkStatus service_entry(void* ctx);

    bool transmit(const u8* frame, u32 bytes);
    u32 receive(u8* out, u32 capacity);
    net::LinkStatus service();

    u32 read(u32 reg) const;
    void write(u32 reg, u32 value);
    void set_bits(u32 reg, u32 bits);
    u32 mem_read(u32 offset) const;
    void mem_write(u32 offset, u32 value);

    bool reset();
    bool read_mac();
    bool allocate_rings(PhysAllocator& pages);
    bool start_engines();
    void set_rcb(u32 offset, u64 phys, u32 length_flags, u32 nic_address);
    void post_receive_buffer(u32 buffer);
    bool stop_block(u32 reg);
    bool start_phy();
    bool phy_read(u32 reg, u16& value);
    bool phy_write(u32 reg, u16 value);
    void apply_link(const net::LinkStatus& link);
    bool fail(PhysAllocator& pages, const char* step);

    PciAddress address_{};
    volatile u8* regs_ = nullptr;
    u8 mac_[net::kMacBytes]{};

    u64 pages_phys_ = 0;
    u64 receive_ring_phys_ = 0;
    u64 return_ring_phys_ = 0;
    u64 send_ring_phys_ = 0;
    u64 status_phys_ = 0;
    u64 receive_buffers_phys_ = 0;
    u64 send_buffers_phys_ = 0;
    net::bcm::RxBd* receive_ring_ = nullptr;
    net::bcm::RxBd* return_ring_ = nullptr;
    net::bcm::SendBd* send_ring_ = nullptr;
    net::bcm::StatusBlock* status_ = nullptr;
    u8* receive_buffers_ = nullptr;
    u8* send_buffers_ = nullptr;

    u32 receive_producer_ = 0;
    u32 return_consumer_ = 0;
    u32 send_producer_ = 0;
    u32 mac_mode_ = 0;
    bool ready_ = false;
    bool wedged_ = false;

    // The look at the PHY in progress: one register read at a time, so no
    // call waits for the management interface.
    bool link_reading_ = false;
    u32 link_step_ = 0;
    u16 link_values_[kLinkRegisters]{};
    u64 link_checked_us_ = 0;
    net::LinkStatus link_{};
};

// Finds the first BCM5787M on the PCI buses.
bool bcm57xx_find(PciAddress& found);

}
