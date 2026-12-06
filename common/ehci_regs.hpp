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

#include "ehci_qtd.hpp"
#include "types.hpp"

// EHCI 1.0 registers and the decisions a polled driver takes from them: the
// capability and operational register layout, the PORTSC bits and what a
// port's state asks for, the link pointers and queue head words of the
// asynchronous schedule, and how far a qTD chain got. Plain data, so it can
// be checked without a controller.

namespace hombre::ehci {

// Capability registers, at the start of BAR0.
inline constexpr u32 kCapLength = 0x00;
inline constexpr u32 kHcsParams = 0x04;
inline constexpr u32 kHccParams = 0x08;

inline constexpr u32 kHcsPortCountMask = 0xFu;
inline constexpr u32 kHcsPortPowerControl = 1u << 4;
inline constexpr u32 kHccAddressing64 = 1u << 0;
inline constexpr u32 kHccEecpShift = 8;
inline constexpr u32 kHccEecpMask = 0xFFu;

// Operational registers, at CAPLENGTH.
inline constexpr u32 kUsbCmd = 0x00;
inline constexpr u32 kUsbSts = 0x04;
inline constexpr u32 kUsbIntr = 0x08;
inline constexpr u32 kCtrlDsSegment = 0x10;
inline constexpr u32 kPeriodicListBase = 0x14;
inline constexpr u32 kAsyncListAddr = 0x18;
inline constexpr u32 kConfigFlag = 0x40;
inline constexpr u32 kPortSc = 0x44;

inline constexpr u32 kCmdRun = 1u << 0;
inline constexpr u32 kCmdReset = 1u << 1;
inline constexpr u32 kCmdPeriodicEnable = 1u << 4;
inline constexpr u32 kCmdAsyncEnable = 1u << 5;
inline constexpr u32 kCmdAsyncDoorbell = 1u << 6;
// Eight micro-frames between interrupts, the value the specification
// recommends; no interrupt is enabled, but the field must hold a legal one.
inline constexpr u32 kCmdThreshold8 = 0x08u << 16;

inline constexpr u32 kStsAsyncAdvance = 1u << 5;
inline constexpr u32 kStsHostSystemError = 1u << 4;
inline constexpr u32 kStsHalted = 1u << 12;
inline constexpr u32 kStsAsyncRunning = 1u << 15;
// The write-one-to-clear status bits 0 to 5.
inline constexpr u32 kStsChanges = 0x3Fu;

// USB legacy support, in PCI configuration space at EECP.
inline constexpr u32 kLegacyCapabilityId = 1;
inline constexpr u32 kLegacyBiosOwned = 1u << 16;
inline constexpr u32 kLegacyOsOwned = 1u << 24;
// USBLEGCTLSTS: SMI enables in bits 15:0, read-only status in 21:16 and
// write-one-to-clear status in 31:29.
inline constexpr u32 kLegacyControlClear = 0xE0000000u;

// PORTSC.
inline constexpr u32 kPortConnected = 1u << 0;
inline constexpr u32 kPortConnectChange = 1u << 1;
inline constexpr u32 kPortEnabled = 1u << 2;
inline constexpr u32 kPortEnableChange = 1u << 3;
inline constexpr u32 kPortOverCurrent = 1u << 4;
inline constexpr u32 kPortOverCurrentChange = 1u << 5;
inline constexpr u32 kPortReset = 1u << 8;
inline constexpr u32 kPortLineShift = 10;
inline constexpr u32 kPortLineMask = 0x3u;
inline constexpr u32 kPortPower = 1u << 12;
inline constexpr u32 kPortOwner = 1u << 13;
// The write-one-to-clear change bits; a write that means to keep them must
// hold zeros there.
inline constexpr u32 kPortChanges = kPortConnectChange | kPortEnableChange |
                                    kPortOverCurrentChange;
// Line status K: D- high, D+ low, which only a low speed device drives.
inline constexpr u32 kLineK = 0x1u;

constexpr u32 port_offset(u32 port) {
    return kPortSc + 4 * port;
}

constexpr u32 port_count(u32 hcsparams) {
    return hcsparams & kHcsPortCountMask;
}

// The PCI configuration offset of the first extended capability; 0 when
// there is none. Offsets below 0x40 lie in the standard header and are
// not capabilities.
constexpr u32 eecp_offset(u32 hccparams) {
    const u32 offset = (hccparams >> kHccEecpShift) & kHccEecpMask;
    return offset >= 0x40 ? offset : 0;
}

constexpr u32 next_capability(u32 header) {
    const u32 next = (header >> 8) & 0xFFu;
    return next >= 0x40 ? next : 0;
}

// The value to write to PORTSC to keep everything as it is but for the bits
// in `set` and `clear`: the change bits are written as zeros, so none of
// them is cleared by accident, and Port Enabled is written back as read,
// since only a zero there does anything.
constexpr u32 port_write(u32 status, u32 set, u32 clear) {
    return ((status & ~kPortChanges) | set) & ~clear;
}

// What a port asks for before any reset.
enum class PortAction : u8 {
    Empty,     // nothing connected
    Companion, // a low speed device: its companion controller drives it
    Reset      // something else: reset it to learn whether it is high speed
};

constexpr PortAction port_action(u32 status) {
    if ((status & kPortConnected) == 0) {
        return PortAction::Empty;
    }
    if (((status >> kPortLineShift) & kPortLineMask) == kLineK) {
        return PortAction::Companion;
    }
    return PortAction::Reset;
}

// What a port is once its reset is over.
enum class PortAfterReset : u8 {
    Gone,      // the device went away during the reset
    Stuck,     // the controller did not end the reset
    HighSpeed, // enabled: the device chirped and is ours
    Companion  // connected but not enabled: a full speed device
};

constexpr PortAfterReset port_after_reset(u32 status) {
    if ((status & kPortReset) != 0) {
        return PortAfterReset::Stuck;
    }
    if ((status & kPortConnected) == 0) {
        return PortAfterReset::Gone;
    }
    if ((status & kPortEnabled) != 0) {
        return PortAfterReset::HighSpeed;
    }
    return PortAfterReset::Companion;
}

// Link pointers. A horizontal link names a queue head with type 1 in bits
// 2:1; a qTD pointer carries no type. Bit 0 ends a list.
inline constexpr u32 kLinkTerminate = 1u;
inline constexpr u32 kLinkQueueHead = 1u << 1;

constexpr u32 qh_link(u32 phys) {
    return (phys & ~0x1Fu) | kLinkQueueHead;
}

constexpr u32 qtd_link(u32 phys) {
    return phys & ~0x1Fu;
}

constexpr bool link_terminates(u32 link) {
    return (link & kLinkTerminate) != 0;
}

// Queue head endpoint characteristics, dword 1.
inline constexpr u32 kQhSpeedHigh = 2;
inline constexpr u32 kQhToggleFromQtd = 1u << 14;
inline constexpr u32 kQhHead = 1u << 15;
// The NAK count reload: a nonzero value lets the controller move on to
// other queue heads while an endpoint answers NAK.
inline constexpr u32 kQhNakReload = 4;
// Dword 2: one transaction per micro-frame, as every high speed queue head
// must say.
inline constexpr u32 kQhMultOne = 1u << 30;

constexpr u32 qh_characteristics(u8 address, u8 endpoint, u16 max_packet, bool toggle_from_qtd,
                                 bool head) {
    return (static_cast<u32>(address) & 0x7Fu) | ((static_cast<u32>(endpoint) & 0xFu) << 8) |
           (kQhSpeedHigh << 12) | (toggle_from_qtd ? kQhToggleFromQtd : 0) |
           (head ? kQhHead : 0) | ((static_cast<u32>(max_packet) & 0x7FFu) << 16) |
           (kQhNakReload << 28);
}

constexpr u32 qh_address(u32 characteristics) {
    return characteristics & 0x7Fu;
}

constexpr u32 qh_with_address(u32 characteristics, u8 address) {
    return (characteristics & ~0x7Fu) | (static_cast<u32>(address) & 0x7Fu);
}

// A controller with 64-bit addressing reads 64-bit qTDs and queue heads: the
// 32-bit layout followed by the upper halves of the five buffer pointers.
// Every element sits in a slot that has room for them, kept zero, so one
// layout serves both kinds; nothing ever lies above 4 GiB.
struct alignas(32) QtdSlot {
    Qtd qtd;
    u32 buffer_high[5];
    u32 reserved[3];
};

static_assert(sizeof(QtdSlot) == 64);
static_assert(__builtin_offsetof(QtdSlot, buffer_high) == 32);

struct alignas(32) QhSlot {
    Qh qh;
    u32 buffer_high[5];
    u32 reserved[3];
};

static_assert(sizeof(QhSlot) == 96);
static_assert(__builtin_offsetof(QhSlot, buffer_high) == 48);

// The overlay token that leaves a queue head idle: nothing active, nothing
// halted, the bytes zero. A bulk queue head keeps its data toggle there and,
// for OUT, the ping state in bit 0.
constexpr u32 idle_overlay_token(u32 token) {
    return token & (kQtdDataToggle | 1u);
}

// How far a chain of qTDs got, read from their tokens in order.
enum class ChainState : u8 {
    Busy,  // a qTD is still active
    Done,  // every qTD retired, or a short packet ended the transfer
    Halted // a qTD halted: a STALL or an error the controller gave up on
};

struct ChainStatus {
    ChainState state = ChainState::Busy;
    // The qTD that ended the walk: the last one, the short one or the halted
    // one; for Busy, the active one.
    usize stop = 0;
    // The bytes the retired qTDs moved, the halted one included.
    u32 bytes = 0;
    // The halted qTD's token.
    u32 token = 0;
};

// Walks the tokens of a chain whose qTD i was given lengths[i] bytes. With
// `short_ends` a short packet ends the transfer, as it does for a bulk IN
// chain whose alternate pointers lead out of the chain; without it the
// walk goes on, as for a control transfer whose data stage leads to its
// status stage either way.
constexpr ChainStatus chain_status(const u32* tokens, const u32* lengths, usize count,
                                   bool short_ends) {
    ChainStatus status;
    for (usize i = 0; i < count; ++i) {
        const u32 token = tokens[i];
        status.stop = i;
        if (qtd_active(token)) {
            status.state = ChainState::Busy;
            return status;
        }
        const u32 left = qtd_total_bytes(token);
        status.bytes += left < lengths[i] ? lengths[i] - left : 0;
        if (qtd_halted(token)) {
            status.state = ChainState::Halted;
            status.token = token;
            return status;
        }
        if (left != 0 && short_ends) {
            status.state = ChainState::Done;
            return status;
        }
    }
    status.state = ChainState::Done;
    return status;
}

// A halted qTD with no error bit set halted on a STALL.
constexpr bool halt_is_stall(u32 token) {
    return qtd_halted(token) &&
           (token & (kQtdDataBufferError | kQtdBabble | kQtdTransactionError)) == 0;
}

// The five buffer pointers of a qTD for `bytes` at `phys`: the first keeps
// the offset into its page, the others are the pages that follow.
constexpr void fill_qtd_buffers(Qtd& qtd, u32 phys) {
    qtd.buffer[0] = phys;
    const u32 page = phys & ~(kQtdPageBytes - 1);
    for (u32 i = 1; i < 5; ++i) {
        qtd.buffer[i] = page + i * kQtdPageBytes;
    }
}

}
