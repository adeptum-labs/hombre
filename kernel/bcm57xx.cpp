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

// The order of the steps follows IBM's BSD licensed driver in SLOF,
// lib/libbcm/bcm57xx.c, which follows the programmer's guide.

#include "bcm57xx.hpp"

#include "../common/net/mii.hpp"
#include "../common/serial.hpp"
#include "clock.hpp"
#include "io_wait.hpp"
#include "virtio_pci.hpp"

namespace hombre {

namespace {

namespace bcm = net::bcm;
namespace mii = net::mii;

constexpr u64 kPageBytes = 4096;
constexpr u64 kRegisterBytes = 0x10000;
constexpr u8 kBar0 = 0x10;
constexpr u8 kBar1 = 0x14;

constexpr u64 kResetSettleUs = 20000;
constexpr u64 kBootCodeUs = 1000000;
constexpr u64 kBlockUs = 10000;
constexpr u64 kPhyAccessUs = 5000;
constexpr u64 kPhyResetUs = 500000;
constexpr u64 kLinkIntervalUs = 250000;

constexpr u32 kShortestFrame = 60;
constexpr u32 kLargestReceive = 1522;
constexpr u32 kReceiveRingPages = 4;
constexpr u32 kSendRingPages = 2;

void pause_for(u64 us) {
    io_wait([] { return false; }, us);
}

void log_value(const char* name, u32 value) {
    serial::write(name);
    serial::write(" 0x");
    serial::write_hex(value);
}

bool match_device(void* ctx, PciAddress address, u16 vendor, u16 device) {
    if (vendor != bcm::kVendor || bcm::chip_name(device) == nullptr) {
        return false;
    }
    *static_cast<PciAddress*>(ctx) = address;
    return true;
}

void barrier() {
    asm volatile("" ::: "memory");
}

}

bool bcm57xx_find(PciAddress& found) {
    PciAddress address{0xFF, 0xFF, 0xFF};
    pci_scan(&match_device, &address);
    if (address.device == 0xFF) {
        return false;
    }
    found = address;
    return true;
}

u32 Bcm57xx::read(u32 reg) const {
    return *reinterpret_cast<volatile u32*>(regs_ + reg);
}

void Bcm57xx::write(u32 reg, u32 value) {
    *reinterpret_cast<volatile u32*>(regs_ + reg) = value;
}

void Bcm57xx::set_bits(u32 reg, u32 bits) {
    write(reg, read(reg) | bits);
}

// Through configuration space, so only from init and quiesce.
u32 Bcm57xx::mem_read(u32 offset) const {
    pci_write32(address_, bcm::kCfgMemoryBase, offset);
    const u32 value = pci_read32(address_, bcm::kCfgMemoryData);
    pci_write32(address_, bcm::kCfgMemoryBase, 0);
    return value;
}

void Bcm57xx::mem_write(u32 offset, u32 value) {
    pci_write32(address_, bcm::kCfgMemoryBase, offset);
    pci_write32(address_, bcm::kCfgMemoryData, value);
    pci_write32(address_, bcm::kCfgMemoryBase, 0);
}

bool Bcm57xx::init(PciAddress address, MmioMapper& mmio, PhysAllocator& pages) {
    *this = Bcm57xx{};
    address_ = address;

    const u32 power = pci_read32(address, bcm::kCfgPowerControl);
    if ((power & bcm::kPowerStateMask) != 0) {
        pci_write32(address, bcm::kCfgPowerControl, power & ~bcm::kPowerStateMask);
        pause_for(kBlockUs);
    }
    pci_set_command(address, kPciCommandMemorySpace | kPciCommandInterruptDisable,
                    kPciCommandBusMaster);
    const PciBar bar = pci_decode_bar(pci_read32(address, kBar0), pci_read32(address, kBar1));
    if (bar.is_io || bar.phys == 0) {
        return fail(pages, "registers");
    }
    regs_ = static_cast<volatile u8*>(mmio.map(bar.phys, kRegisterBytes));
    if (regs_ == nullptr) {
        return fail(pages, "registers");
    }
    serial::write("bcm57xx: 14e4:1693 at ");
    serial::write_dec(address.bus);
    serial::write(":");
    serial::write_dec(address.device);
    serial::write(".");
    serial::write_dec(address.function);
    log_value(", ASIC rev", bcm::asic_rev(pci_read32(address, bcm::kCfgMiscHostControl)));
    serial::write("\n");

    pci_write32(address, bcm::kCfgMiscHostControl, bcm::kHostControl);
    // The address in force now, in case the boot code does not load it again.
    read_mac();
    if (!reset()) {
        return fail(pages, "reset");
    }
    if (!read_mac()) {
        return fail(pages, "MAC address");
    }
    if (!allocate_rings(pages)) {
        return fail(pages, "rings");
    }
    if (!start_engines()) {
        return fail(pages, "engines");
    }
    if (!start_phy()) {
        return fail(pages, "PHY");
    }
    ready_ = true;
    serial::write("bcm57xx: ready, MAC ");
    for (u32 i = 0; i < net::kMacBytes; ++i) {
        constexpr char kDigits[] = "0123456789abcdef";
        const char byte[4] = {i == 0 ? '\0' : ':', kDigits[mac_[i] >> 4], kDigits[mac_[i] & 0xF],
                              '\0'};
        serial::write(i == 0 ? byte + 1 : byte);
    }
    serial::write("\n");
    return true;
}

// Resets the core. The magic number in the boot code's mailbox keeps it from
// resetting the PHY, and it answers with the complement when it is done.
bool Bcm57xx::reset() {
    set_bits(bcm::kMemoryArbiter, bcm::kBlockEnable);
    mem_write(bcm::kMemFirmwareMailbox, bcm::kFirmwareMagic);

    const u32 command = pci_read32(address_, kPciCommandOffset) & 0xFFFFu;
    const u32 low = pci_read32(address_, kBar0);
    const u32 high = pci_read32(address_, kBar1);
    // A PCI Express part is told to keep its bus interface before the reset,
    // not only along with it.
    write(bcm::kMiscConfig, bcm::kMiscKeepPciExpress);
    write(bcm::kMiscConfig,
          bcm::kMiscCoreReset | bcm::kMiscKeepPhyPowered | bcm::kMiscKeepPciExpress);
    // The registers must not be read while the core resets.
    pause_for(kResetSettleUs);
    pci_write32(address_, kBar0, low);
    pci_write32(address_, kBar1, high);
    pci_write32(address_, kPciCommandOffset, command);
    pci_write32(address_, bcm::kCfgMiscHostControl, bcm::kHostControl);

    if (read(bcm::kMiscConfig) == 0xFFFFFFFFu) {
        return false;
    }
    set_bits(bcm::kMemoryArbiter, bcm::kBlockEnable);
    write(bcm::kModeControl, bcm::kModeValue);
    // The reset puts the timer prescaler back to its largest value.
    write(bcm::kMiscConfig,
          (read(bcm::kMiscConfig) & ~(bcm::kMiscPrescalerMask | bcm::kMiscCoreReset)) |
              bcm::kMiscPrescaler);

    const u64 from = clock_us();
    const bool answered = io_wait(
        [this] { return mem_read(bcm::kMemFirmwareMailbox) == ~bcm::kFirmwareMagic; },
        kBootCodeUs);
    // A board without boot code never answers and works all the same.
    serial::write(answered ? "bcm57xx: boot code ready after "
                           : "bcm57xx: no answer from the boot code after ");
    serial::write_dec((clock_us() - from) / 1000);
    serial::write(" ms\n");
    return true;
}

// From the MAC address registers, else the boot code's mailbox. Leaves the
// address held before when neither has one.
bool Bcm57xx::read_mac() {
    u32 high = read(bcm::kMacAddressHigh) & 0xFFFF;
    u32 low = read(bcm::kMacAddressLow);
    if (high == 0 && low == 0) {
        const u32 mailbox = mem_read(bcm::kMemMacHigh);
        if ((mailbox >> 16) == bcm::kMacMailboxValid) {
            high = mailbox & 0xFFFF;
            low = mem_read(bcm::kMemMacLow);
        }
    }
    // Zero, all ones and group addresses are no station's own.
    if ((high != 0 || low != 0) && (high >> 8 & 1) == 0) {
        mac_[0] = static_cast<u8>(high >> 8);
        mac_[1] = static_cast<u8>(high);
        for (u32 i = 0; i < 4; ++i) {
            mac_[2 + i] = static_cast<u8>(low >> (24 - 8 * i));
        }
    }
    for (u32 i = 0; i < net::kMacBytes; ++i) {
        if (mac_[i] != 0) {
            return true;
        }
    }
    return false;
}

bool Bcm57xx::allocate_rings(PhysAllocator& pages) {
    constexpr u32 kReceiveBufferPages =
        (kReceiveBuffers * kBufferBytes + kPageBytes - 1) / kPageBytes;
    constexpr u32 kSendBufferPages = (kSendBuffers * kBufferBytes + kPageBytes - 1) / kPageBytes;
    constexpr u32 kPages =
        2 * kReceiveRingPages + kSendRingPages + 1 + kReceiveBufferPages + kSendBufferPages;
    static_assert(kReceiveEntries * sizeof(bcm::RxBd) == kReceiveRingPages * kPageBytes);
    static_assert(kReturnEntries * sizeof(bcm::RxBd) == kReceiveRingPages * kPageBytes);
    static_assert(kSendEntries * sizeof(bcm::SendBd) == kSendRingPages * kPageBytes);

    const u64 phys = pages.alloc_pages(kPages);
    if (phys == 0) {
        return false;
    }
    if (phys + kPages * kPageBytes > (u64{1} << 32)) {
        serial::write("bcm57xx: no memory below 4 GiB\n");
        pages.free_pages(phys, kPages);
        return false;
    }
    pages_phys_ = phys;
    receive_ring_phys_ = phys;
    return_ring_phys_ = receive_ring_phys_ + kReceiveRingPages * kPageBytes;
    send_ring_phys_ = return_ring_phys_ + kReceiveRingPages * kPageBytes;
    status_phys_ = send_ring_phys_ + kSendRingPages * kPageBytes;
    receive_buffers_phys_ = status_phys_ + kPageBytes;
    send_buffers_phys_ = receive_buffers_phys_ + kReceiveBufferPages * kPageBytes;

    receive_ring_ = reinterpret_cast<bcm::RxBd*>(pages.to_ptr(receive_ring_phys_));
    return_ring_ = reinterpret_cast<bcm::RxBd*>(pages.to_ptr(return_ring_phys_));
    send_ring_ = reinterpret_cast<bcm::SendBd*>(pages.to_ptr(send_ring_phys_));
    status_ = reinterpret_cast<bcm::StatusBlock*>(pages.to_ptr(status_phys_));
    receive_buffers_ = pages.to_ptr(receive_buffers_phys_);
    send_buffers_ = pages.to_ptr(send_buffers_phys_);
    return true;
}

// A ring control block in the controller's own memory.
void Bcm57xx::set_rcb(u32 offset, u64 phys, u32 length_flags, u32 nic_address) {
    mem_write(offset, static_cast<u32>(phys >> 32));
    mem_write(offset + 4, static_cast<u32>(phys));
    mem_write(offset + 8, length_flags);
    mem_write(offset + 12, nic_address);
}

bool Bcm57xx::start_engines() {
    pci_set_command(address_, kPciCommandBusMaster, 0);
    pci_write32(address_, bcm::kCfgDmaControl, bcm::kDmaControlPcie);
    mem_write(bcm::kMemDriverState, bcm::kDriverStarted);

    write(bcm::kReadDmaLowWatermark, 0x00);
    write(bcm::kMacReceiveLowWatermark, 0x10);
    write(bcm::kBufferHighWatermark, 0x60);
    write(bcm::kLowWatermarkFrames, bcm::kLowWatermarkFramesValue);
    write(bcm::kBufferManager, bcm::kBlockEnable | bcm::kBlockAttention);
    if (!io_wait([this] { return (read(bcm::kBufferManager) & bcm::kBlockEnable) != 0; },
                 kBlockUs)) {
        return false;
    }
    write(bcm::kQueueReset, 0xFFFFFFFFu);
    write(bcm::kQueueReset, 0);

    write(bcm::kReceiveRingRcb, static_cast<u32>(receive_ring_phys_ >> 32));
    write(bcm::kReceiveRingRcb + 4, static_cast<u32>(receive_ring_phys_));
    write(bcm::kReceiveRingRcb + 8, bcm::rcb_length(kReceiveEntries));
    write(bcm::kReceiveRingRcb + 12, bcm::kNicReceiveDescriptors);
    write(bcm::kReceiveReplenishThreshold, kReceiveBuffers / 8);

    write(bcm::kMailboxInterrupt, 1);
    write(bcm::kMailboxSendProducer, 0);
    write(bcm::kMailboxReturnConsumer, 0);
    write(bcm::kMailboxReceiveProducer, 0);
    set_rcb(bcm::kMemSendRcb, send_ring_phys_, bcm::rcb_length(kSendEntries), 0x4000);
    set_rcb(bcm::kMemReturnRcb, return_ring_phys_, bcm::rcb_length(kReturnEntries), 0);
    for (u32 i = 1; i < bcm::kReturnRcbs; ++i) {
        set_rcb(bcm::kMemReturnRcb + i * bcm::kRcbBytes, 0, bcm::kRcbRingDisabled, 0);
    }

    const u32 high = static_cast<u32>(mac_[0]) << 8 | mac_[1];
    const u32 low = static_cast<u32>(mac_[2]) << 24 | static_cast<u32>(mac_[3]) << 16 |
                    static_cast<u32>(mac_[4]) << 8 | mac_[5];
    for (u32 i = 0; i < bcm::kMacAddresses; ++i) {
        write(bcm::kMacAddressHigh + 8 * i, high);
        write(bcm::kMacAddressLow + 8 * i, low);
    }
    u32 sum = 0;
    for (u32 i = 0; i < net::kMacBytes; ++i) {
        sum += mac_[i];
    }
    write(bcm::kBackoffSeed, sum & bcm::kBackoffSeedMask);
    write(bcm::kReceiveMtu, kLargestReceive);
    write(bcm::kTransmitMacLengths, bcm::kLengthsUsual);
    write(bcm::kReceiveRulesConfig, bcm::kReceiveRulesDefault);
    write(bcm::kReceiveListConfig, bcm::kReceiveListConfigValue);
    for (u32 i = 0; i < bcm::kReceiveRuleCount; ++i) {
        write(bcm::kReceiveRules + 8 * i, 0);
        write(bcm::kReceiveRules + 8 * i + 4, 0);
    }

    if (!stop_block(bcm::kCoalescingMode)) {
        return false;
    }
    // The status block is written after every frame.
    write(bcm::kReceiveCoalescingTicks, 20);
    write(bcm::kSendCoalescingTicks, 20);
    write(bcm::kReceiveCoalescingFrames, 1);
    write(bcm::kSendCoalescingFrames, 1);
    write(bcm::kStatusAddressHigh, static_cast<u32>(status_phys_ >> 32));
    write(bcm::kStatusAddressLow, static_cast<u32>(status_phys_));
    write(bcm::kCoalescingMode, bcm::kBlockEnable);

    constexpr u32 kBoth = bcm::kBlockEnable | bcm::kBlockAttention;
    write(bcm::kReceiveBdCompletion, kBoth);
    write(bcm::kReceiveListPlacement, bcm::kBlockEnable);
    mac_mode_ = bcm::kMacModeEngines | bcm::kMacModePortGmii;
    write(bcm::kMacMode, mac_mode_);
    write(bcm::kReadDmaMode, bcm::kReadDmaModeValue);
    write(bcm::kWriteDmaMode, bcm::kWriteDmaModeValue);
    pause_for(100);
    write(bcm::kReceiveDataCompletion, kBoth);
    write(bcm::kSendDataCompletion, bcm::kBlockEnable);
    write(bcm::kSendBdCompletion, kBoth);
    write(bcm::kReceiveBdInitiator, kBoth);
    write(bcm::kReceiveDataInitiator, bcm::kBlockEnable);
    write(bcm::kSendDataInitiator, bcm::kBlockEnable | bcm::kSendDataInitiatorStatistics);
    write(bcm::kSendBdInitiator, kBoth);
    write(bcm::kSendRingSelector, kBoth);
    write(bcm::kTransmitMacMode, bcm::kMacEnable);
    // Unicast to this station and broadcast; no multicast, no promiscuity.
    for (u32 i = 0; i < 4; ++i) {
        write(bcm::kMacHash + 4 * i, 0);
    }
    write(bcm::kReceiveMacMode, bcm::kMacEnable);

    for (u32 i = 0; i < kReceiveBuffers; ++i) {
        post_receive_buffer(i);
    }
    return true;
}

void Bcm57xx::post_receive_buffer(u32 buffer) {
    const u64 phys = receive_buffers_phys_ + static_cast<u64>(buffer) * kBufferBytes;
    bcm::RxBd bd{};
    bd.address_high = static_cast<u32>(phys >> 32);
    bd.address_low = static_cast<u32>(phys);
    bd.index_length = buffer << 16 | kBufferBytes;
    bd.type_flags = bcm::kRxBdPacketEnd;
    receive_ring_[receive_producer_] = bd;
    receive_producer_ = bcm::ring_next(receive_producer_, kReceiveEntries);
    barrier();
    write(bcm::kMailboxReceiveProducer, receive_producer_);
}

bool Bcm57xx::phy_read(u32 reg, u16& value) {
    write(bcm::kMiCommand, bcm::mi_read_command(bcm::kPhyAddress, reg));
    if (!io_wait([this] { return (read(bcm::kMiCommand) & bcm::kMiBusy) == 0; }, kPhyAccessUs)) {
        return false;
    }
    const u32 result = read(bcm::kMiCommand);
    value = static_cast<u16>(result);
    return (result & bcm::kMiReadFailed) == 0;
}

bool Bcm57xx::phy_write(u32 reg, u16 value) {
    write(bcm::kMiCommand, bcm::mi_write_command(bcm::kPhyAddress, reg, value));
    return io_wait([this] { return (read(bcm::kMiCommand) & bcm::kMiBusy) == 0; }, kPhyAccessUs);
}

bool Bcm57xx::start_phy() {
    // The controller's own polling would collide with the driver's accesses.
    write(bcm::kMiMode, read(bcm::kMiMode) & ~bcm::kMiModeAutoPoll);
    pause_for(100);
    u16 id1 = 0;
    u16 id2 = 0;
    if (!phy_read(mii::kPhyId1, id1) || !phy_read(mii::kPhyId2, id2)) {
        return false;
    }
    log_value("bcm57xx: PHY id", static_cast<u32>(id1) << 16 | id2);
    serial::write("\n");
    if (!phy_write(mii::kBmcr, mii::kBmcrReset)) {
        return false;
    }
    const bool reset_done = io_wait(
        [this] {
            u16 control = 0;
            return phy_read(mii::kBmcr, control) && (control & mii::kBmcrReset) == 0;
        },
        kPhyResetUs);
    return reset_done && phy_write(mii::kAdvertise, mii::advertise_all()) &&
           phy_write(mii::kCtrl1000, mii::kCtrl1000Full | mii::kCtrl1000Half) &&
           phy_write(mii::kBmcr, mii::kBmcrAnEnable | mii::kBmcrAnRestart);
}

bool Bcm57xx::fail(PhysAllocator& pages, const char* step) {
    serial::write("bcm57xx: init failed: ");
    serial::write(step);
    if (regs_ != nullptr) {
        log_value(", misc config", read(bcm::kMiscConfig));
        log_value(", mode", read(bcm::kModeControl));
        log_value(", MAC mode", read(bcm::kMacMode));
    }
    serial::write("\n");
    const bool quiet = quiesce();
    pci_set_command(address_, 0, kPciCommandBusMaster);
    // An engine that would not stop may still write to the pages.
    if (quiet && pages_phys_ != 0) {
        const u64 end =
            send_buffers_phys_ + (kSendBuffers * kBufferBytes + kPageBytes - 1) / kPageBytes *
                                     kPageBytes;
        pages.free_pages(pages_phys_, (end - pages_phys_) / kPageBytes);
    }
    *this = Bcm57xx{};
    wedged_ = !quiet;
    return false;
}

// Clears a block's enable bit and waits for it to read back clear, which it
// does once the block has finished what it was doing.
bool Bcm57xx::stop_block(u32 reg) {
    write(reg, read(reg) & ~bcm::kBlockEnable);
    return io_wait([this, reg] { return (read(reg) & bcm::kBlockEnable) == 0; }, kBlockUs);
}

bool Bcm57xx::quiesce() {
    if (regs_ == nullptr || wedged_) {
        return !wedged_;
    }
    ready_ = false;
    // Reception first, then sending, then what moves data to and from memory.
    constexpr u32 kFirst[] = {bcm::kReceiveMacMode,        bcm::kReceiveListPlacement,
                              bcm::kReceiveBdInitiator,    bcm::kReceiveDataInitiator,
                              bcm::kReceiveDataCompletion, bcm::kReceiveBdCompletion,
                              bcm::kSendRingSelector,      bcm::kSendBdInitiator,
                              bcm::kSendDataInitiator};
    for (const u32 reg : kFirst) {
        stop_block(reg);
    }
    const bool read_stopped = stop_block(bcm::kReadDmaMode);
    stop_block(bcm::kSendDataCompletion);
    stop_block(bcm::kSendBdCompletion);
    write(bcm::kMacMode, read(bcm::kMacMode) & ~bcm::kMacModeEngines);
    stop_block(bcm::kTransmitMacMode);
    stop_block(bcm::kCoalescingMode);
    const bool write_stopped = stop_block(bcm::kWriteDmaMode);
    stop_block(bcm::kBufferManager);
    const bool core_reset = reset();
    pci_set_command(address_, 0, kPciCommandBusMaster);
    // A core that has been reset has no engine left running.
    wedged_ = !core_reset && !(read_stopped && write_stopped);
    return !wedged_;
}

net::NetDevice Bcm57xx::device() {
    net::NetDevice out;
    out.ctx = this;
    out.kind = net::LinkKind::Wired;
    out.name = bcm::chip_name(bcm::kDevice5787M);
    for (u32 i = 0; i < net::kMacBytes; ++i) {
        out.mac[i] = mac_[i];
    }
    out.transmit = &Bcm57xx::transmit_entry;
    out.receive = &Bcm57xx::receive_entry;
    out.service = &Bcm57xx::service_entry;
    return out;
}

bool Bcm57xx::transmit_entry(void* ctx, const u8* frame, u32 bytes) {
    return static_cast<Bcm57xx*>(ctx)->transmit(frame, bytes);
}

u32 Bcm57xx::receive_entry(void* ctx, u8* out, u32 capacity) {
    return static_cast<Bcm57xx*>(ctx)->receive(out, capacity);
}

net::LinkStatus Bcm57xx::service_entry(void* ctx) {
    return static_cast<Bcm57xx*>(ctx)->service();
}

bool Bcm57xx::transmit(const u8* frame, u32 bytes) {
    if (!ready_ || frame == nullptr || bytes == 0 || bytes > net::kMaxFrameBytes) {
        return false;
    }
    // The controller is done with a buffer once its consumer index has
    // passed the descriptor.
    const u32 consumer = read(bcm::kSendConsumer) & (kSendEntries - 1);
    if (((send_producer_ - consumer) & (kSendEntries - 1)) >= kSendBuffers) {
        return false;
    }
    const u32 slot = send_producer_ % kSendBuffers;
    u8* buffer = send_buffers_ + static_cast<u64>(slot) * kBufferBytes;
    __builtin_memcpy(buffer, frame, bytes);
    u32 length = bytes;
    if (length < kShortestFrame) {
        __builtin_memset(buffer + length, 0, kShortestFrame - length);
        length = kShortestFrame;
    }
    send_ring_[send_producer_] =
        bcm::send_bd(send_buffers_phys_ + static_cast<u64>(slot) * kBufferBytes,
                     static_cast<u16>(length));
    send_producer_ = bcm::ring_next(send_producer_, kSendEntries);
    barrier();
    write(bcm::kMailboxSendProducer, send_producer_);
    return true;
}

u32 Bcm57xx::receive(u8* out, u32 capacity) {
    if (!ready_) {
        return 0;
    }
    const u32 producer = read(bcm::kReturnProducer) & (kReturnEntries - 1);
    barrier();
    while (return_consumer_ != producer) {
        const bcm::RxBd bd = return_ring_[return_consumer_];
        u32 buffer = 0;
        u32 bytes = 0;
        const bool good = bcm::rx_frame(bd, buffer, bytes);
        const bool deliver = good && out != nullptr && bytes <= capacity && buffer < kReceiveBuffers;
        if (deliver) {
            __builtin_memcpy(out, receive_buffers_ + static_cast<u64>(buffer) * kBufferBytes,
                             bytes);
        }
        return_consumer_ = bcm::ring_next(return_consumer_, kReturnEntries);
        barrier();
        write(bcm::kMailboxReturnConsumer, return_consumer_);
        if (buffer < kReceiveBuffers) {
            post_receive_buffer(buffer);
        }
        if (deliver) {
            return bytes;
        }
    }
    return 0;
}

// The MAC follows the speed and duplex the PHY negotiated.
void Bcm57xx::apply_link(const net::LinkStatus& link) {
    if (link.up && (!link_.up || link.mbps != link_.mbps ||
                    link.full_duplex != link_.full_duplex)) {
        mac_mode_ &= ~(bcm::kMacModePortMii | bcm::kMacModePortGmii | bcm::kMacModeHalfDuplex);
        mac_mode_ |= link.mbps == 1000 ? bcm::kMacModePortGmii : bcm::kMacModePortMii;
        if (!link.full_duplex) {
            mac_mode_ |= bcm::kMacModeHalfDuplex;
        }
        write(bcm::kTransmitMacLengths, link.mbps == 1000 && !link.full_duplex
                                            ? bcm::kLengthsGigabitHalf
                                            : bcm::kLengthsUsual);
        write(bcm::kMacMode, mac_mode_);
    }
    link_ = link;
}

net::LinkStatus Bcm57xx::service() {
    if (!ready_) {
        return net::LinkStatus{};
    }
    constexpr u16 kRegisters[kLinkRegisters] = {mii::kBmsr, mii::kBmsr, mii::kLpa, mii::kCtrl1000,
                                                mii::kStat1000};
    if (!link_reading_) {
        const u64 now = clock_us();
        if (link_checked_us_ != 0 && now - link_checked_us_ < kLinkIntervalUs) {
            return link_;
        }
        link_checked_us_ = now;
        link_reading_ = true;
        link_step_ = 0;
        write(bcm::kMiCommand, bcm::mi_read_command(bcm::kPhyAddress, kRegisters[0]));
        return link_;
    }
    const u32 result = read(bcm::kMiCommand);
    if ((result & bcm::kMiBusy) != 0) {
        return link_;
    }
    link_values_[link_step_] =
        (result & bcm::kMiReadFailed) != 0 ? 0 : static_cast<u16>(result);
    if (++link_step_ < kLinkRegisters) {
        write(bcm::kMiCommand, bcm::mi_read_command(bcm::kPhyAddress, kRegisters[link_step_]));
        return link_;
    }
    link_reading_ = false;
    apply_link(mii::resolve(link_values_[1], mii::advertise_all(), link_values_[2],
                            link_values_[3], link_values_[4]));
    return link_;
}

}
