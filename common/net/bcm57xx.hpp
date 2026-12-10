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

#include "net_device.hpp"

// Registers and shared structures of Broadcom's NetXtreme Ethernet
// controllers of the BCM5755 generation, for a little-endian host that sets
// the word swap bits below. Source: BCM5761 Programmer's Reference Guide,
// 5761-PG100-R ("PG" with the table number), and for the order of
// initialization IBM's BSD licensed driver in SLOF, lib/libbcm/bcm57xx.c.

namespace hombre::net::bcm {

inline constexpr u16 kVendor = 0x14E4;
inline constexpr u16 kDevice5787M = 0x1693;

// PCI configuration space (PG tables 86, 93, 95, 98, 100).
inline constexpr u8 kCfgPowerControl = 0x4C;
inline constexpr u32 kPowerStateMask = 0x3;
inline constexpr u8 kCfgMiscHostControl = 0x68;
inline constexpr u32 kHostMaskInterrupt = 1u << 1;
inline constexpr u32 kHostWordSwap = 1u << 3;
inline constexpr u32 kHostPciStateWritable = 1u << 4;
inline constexpr u32 kHostIndirectAccess = 1u << 7;
inline constexpr u32 kHostControl =
    kHostMaskInterrupt | kHostWordSwap | kHostPciStateWritable | kHostIndirectAccess;
inline constexpr u8 kCfgDmaControl = 0x6C;
// The PCI command codes and the water marks for a PCI Express part.
inline constexpr u32 kDmaControlPcie = 0x76180000;
// On-chip memory through configuration space: set the base, use the data.
inline constexpr u8 kCfgMemoryBase = 0x7C;
inline constexpr u8 kCfgMemoryData = 0x84;

// On-chip memory (PG tables 3 and 58). The boot code answers the magic number
// in its mailbox with its complement when it has finished.
inline constexpr u32 kMemSendRcb = 0x0100;
inline constexpr u32 kMemReturnRcb = 0x0200;
inline constexpr u32 kReturnRcbs = 4;
inline constexpr u32 kMemFirmwareMailbox = 0x0B50;
inline constexpr u32 kFirmwareMagic = 0x4B657654;
inline constexpr u32 kMemDriverState = 0x0C04;
inline constexpr u32 kDriverStarted = 0x00000001;
inline constexpr u32 kMemMacHigh = 0x0C14;
inline constexpr u32 kMemMacLow = 0x0C18;
// The high word of kMemMacHigh when the address there is meant ("HK").
inline constexpr u32 kMacMailboxValid = 0x484B;
inline constexpr u32 kNicReceiveDescriptors = 0x6000;

// A ring control block: host address high and low, length and flags, and the
// descriptors' place on the chip (PG tables 3 and 4).
inline constexpr u32 kRcbBytes = 16;
inline constexpr u32 kRcbRingDisabled = 1u << 1;
inline constexpr u32 rcb_length(u32 entries) {
    return entries << 16;
}

// Mailboxes, the low word of each (PG tables 105 to 108, at their addresses in
// memory space).
inline constexpr u32 kMailboxInterrupt = 0x0204;
inline constexpr u32 kMailboxReceiveProducer = 0x026C;
inline constexpr u32 kMailboxReturnConsumer = 0x0284;
inline constexpr u32 kMailboxSendProducer = 0x0304;

// The Ethernet MAC (PG tables 172 to 207).
inline constexpr u32 kMacMode = 0x0400;
inline constexpr u32 kMacModeHalfDuplex = 1u << 1;
inline constexpr u32 kMacModePortMii = 1u << 2;
inline constexpr u32 kMacModePortGmii = 2u << 2;
inline constexpr u32 kMacModeEnableTransmitDma = 1u << 21;
inline constexpr u32 kMacModeEnableReceiveDma = 1u << 22;
inline constexpr u32 kMacModeEnableHeaderDma = 1u << 23;
inline constexpr u32 kMacModeEngines =
    kMacModeEnableTransmitDma | kMacModeEnableReceiveDma | kMacModeEnableHeaderDma;
inline constexpr u32 kMacAddressHigh = 0x0410;
inline constexpr u32 kMacAddressLow = 0x0414;
inline constexpr u32 kMacAddresses = 4;
inline constexpr u32 kBackoffSeed = 0x0438;
inline constexpr u32 kBackoffSeedMask = 0x03FF;
inline constexpr u32 kReceiveMtu = 0x043C;
inline constexpr u32 kMiCommand = 0x044C;
inline constexpr u32 kMiBusy = 1u << 29;
inline constexpr u32 kMiReadFailed = 1u << 28;
inline constexpr u32 kMiRead = 2u << 26;
inline constexpr u32 kMiWrite = 1u << 26;
inline constexpr u32 kMiMode = 0x0454;
inline constexpr u32 kMiModeAutoPoll = 1u << 4;
inline constexpr u32 kPhyAddress = 1;
inline constexpr u32 kTransmitMacMode = 0x045C;
inline constexpr u32 kTransmitMacLengths = 0x0464;
inline constexpr u32 kLengthsUsual = 0x2620;
// A half duplex gigabit link needs the longer slot time.
inline constexpr u32 kLengthsGigabitHalf = 0x26FF;
inline constexpr u32 kReceiveMacMode = 0x0468;
inline constexpr u32 kMacEnable = 1u << 1;
inline constexpr u32 kMacHash = 0x0470;
inline constexpr u32 kReceiveRules = 0x0480;
inline constexpr u32 kReceiveRuleCount = 16;
inline constexpr u32 kReceiveRulesConfig = 0x0500;
inline constexpr u32 kReceiveRulesDefault = 0x00000008;
inline constexpr u32 kLowWatermarkFrames = 0x0504;
inline constexpr u32 kLowWatermarkFramesValue = 2;

// The data path blocks (PG tables 230 to 272); bit 1 enables each, bit 2 its
// attention.
inline constexpr u32 kSendDataInitiator = 0x0C00;
inline constexpr u32 kSendDataCompletion = 0x1000;
inline constexpr u32 kSendRingSelector = 0x1400;
inline constexpr u32 kSendBdInitiator = 0x1800;
inline constexpr u32 kSendBdCompletion = 0x1C00;
inline constexpr u32 kReceiveListPlacement = 0x2000;
inline constexpr u32 kReceiveListConfig = 0x2010;
inline constexpr u32 kReceiveListConfigValue = 0x00000109;
inline constexpr u32 kReceiveDataInitiator = 0x2400;
inline constexpr u32 kReceiveRingRcb = 0x2450;
inline constexpr u32 kReceiveDataCompletion = 0x2800;
inline constexpr u32 kReceiveBdInitiator = 0x2C00;
inline constexpr u32 kReceiveReplenishThreshold = 0x2C18;
inline constexpr u32 kReceiveBdCompletion = 0x3000;
inline constexpr u32 kBlockEnable = 1u << 1;
inline constexpr u32 kBlockAttention = 1u << 2;
inline constexpr u32 kSendDataInitiatorStatistics = 1u << 3;

// Host coalescing (PG table 273): when the status block is written.
inline constexpr u32 kCoalescingMode = 0x3C00;
inline constexpr u32 kReceiveCoalescingTicks = 0x3C08;
inline constexpr u32 kSendCoalescingTicks = 0x3C0C;
inline constexpr u32 kReceiveCoalescingFrames = 0x3C10;
inline constexpr u32 kSendCoalescingFrames = 0x3C14;
inline constexpr u32 kStatusAddressHigh = 0x3C38;
inline constexpr u32 kStatusAddressLow = 0x3C3C;
// The indices as the chip holds them now (PG tables 276 and 280). The status
// block follows them only when coalescing writes it.
inline constexpr u32 kReturnProducer = 0x3C80;
inline constexpr u32 kSendConsumer = 0x3CC0;

// Memory arbiter, buffer manager, DMA engines (PG tables 281 to 297).
inline constexpr u32 kMemoryArbiter = 0x4000;
inline constexpr u32 kBufferManager = 0x4400;
inline constexpr u32 kReadDmaLowWatermark = 0x4410;
inline constexpr u32 kMacReceiveLowWatermark = 0x4414;
inline constexpr u32 kBufferHighWatermark = 0x4418;
inline constexpr u32 kReadDmaMode = 0x4800;
inline constexpr u32 kReadDmaModeValue = 0x000007FE;  // enable and every attention
inline constexpr u32 kWriteDmaMode = 0x4C00;
inline constexpr u32 kWriteDmaModeValue = 0x000003FE;
inline constexpr u32 kQueueReset = 0x5C00;

// General control (PG tables 308 and 309).
inline constexpr u32 kModeControl = 0x6800;
inline constexpr u32 kModeSwapDescriptorWords = 1u << 2;
inline constexpr u32 kModeSwapDataBytes = 1u << 4;
inline constexpr u32 kModeSwapDataWords = 1u << 5;
inline constexpr u32 kModeHostStackUp = 1u << 16;
inline constexpr u32 kModeHostSendRings = 1u << 17;
inline constexpr u32 kModeNoSendPseudoHeader = 1u << 20;
inline constexpr u32 kModeNoReceivePseudoHeader = 1u << 23;
inline constexpr u32 kModeValue = kModeSwapDescriptorWords | kModeSwapDataBytes |
                                  kModeSwapDataWords | kModeHostStackUp |
                                  kModeHostSendRings | kModeNoSendPseudoHeader |
                                  kModeNoReceivePseudoHeader;
inline constexpr u32 kMiscConfig = 0x6804;
inline constexpr u32 kMiscCoreReset = 1u << 0;
inline constexpr u32 kMiscPrescalerMask = 0x7Fu << 1;
inline constexpr u32 kMiscPrescaler = 65u << 1;  // a 66 MHz core clock
inline constexpr u32 kMiscKeepPhyPowered = 1u << 26;
inline constexpr u32 kMiscKeepPciExpress = 1u << 29;

// Descriptors, as they land in memory with the descriptor words swapped (PG
// tables 6, 8, 9 and 51).
struct SendBd {
    u32 address_high;
    u32 address_low;
    u32 length_flags;  // length in the high half
    u32 vlan;
};

inline constexpr u32 kSendBdPacketEnd = 1u << 2;

struct RxBd {
    u32 address_high;
    u32 address_low;
    u32 index_length;  // index in the high half
    u32 type_flags;    // flags in the low half
    u32 checksums;
    u32 error_vlan;
    u32 rss_hash;
    u32 opaque;
};

inline constexpr u32 kRxBdPacketEnd = 1u << 2;
inline constexpr u32 kRxBdError = 1u << 10;

// PG table 11.
struct StatusBlock {
    u32 status;
    u32 tag;
    u32 receive_consumer;
    u32 reserved;
    u32 send_consumer_return_producer;
};

inline constexpr u32 send_consumer(const StatusBlock& block) {
    return block.send_consumer_return_producer >> 16;
}

inline constexpr u32 return_producer(const StatusBlock& block) {
    return block.send_consumer_return_producer & 0xFFFF;
}

// entries is a power of two.
inline constexpr u32 ring_next(u32 index, u32 entries) {
    return (index + 1) & (entries - 1);
}

// One entry always stays empty, so a full ring differs from an empty one.
inline constexpr u32 ring_free(u32 producer, u32 consumer, u32 entries) {
    return (consumer - producer - 1) & (entries - 1);
}

inline constexpr SendBd send_bd(u64 phys, u16 bytes) {
    return SendBd{static_cast<u32>(phys >> 32), static_cast<u32>(phys),
                  static_cast<u32>(bytes) << 16 | kSendBdPacketEnd, 0};
}

// What a returned descriptor holds: which buffer, and the frame's length
// without its check sequence. The index is given even for a frame that is
// refused, so its buffer can be posted again.
inline constexpr bool rx_frame(const RxBd& bd, u32& buffer_index, u32& frame_bytes) {
    constexpr u32 kCheckSequence = 4;
    constexpr u32 kHeader = 14;
    buffer_index = bd.index_length >> 16;
    const u32 length = bd.index_length & 0xFFFF;
    if ((bd.type_flags & kRxBdError) != 0 || length < kHeader + kCheckSequence ||
        length > kMaxFrameBytes + kCheckSequence) {
        return false;
    }
    frame_bytes = length - kCheckSequence;
    return true;
}

inline constexpr u32 mi_read_command(u32 phy, u32 reg) {
    return kMiBusy | kMiRead | phy << 21 | reg << 16;
}

inline constexpr u32 mi_write_command(u32 phy, u32 reg, u16 value) {
    return kMiBusy | kMiWrite | phy << 21 | reg << 16 | value;
}

// Only chips this driver has been run on are named.
inline constexpr const char* chip_name(u16 device) {
    return device == kDevice5787M ? "BCM5787M" : nullptr;
}

// The chip's revision, from the top of the miscellaneous host control
// register.
inline constexpr u32 asic_rev(u32 misc_host_ctrl) {
    return misc_host_ctrl >> 16;
}

}
