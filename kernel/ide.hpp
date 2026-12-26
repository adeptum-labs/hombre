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

#include "disk.hpp"
#include "page_alloc.hpp"

// IDE controllers and the ATA disks behind them, read and written by
// programmed I/O (common/ata_pio.hpp), and read by DMA where sectors in a row
// are asked for (common/ata_dma.hpp). This header holds what is worked out
// from a controller's PCI registers without touching it; the parts that talk
// to the controllers are in ide.cpp and are kernel only.

namespace hombre {

// Class 0x01 (storage) and subclass 0x01 (IDE), above the programming
// interface and the revision.
inline constexpr u32 kIdeClassCode = 0x0101;

constexpr bool ide_class(u32 class_register) {
    return (class_register >> 16) == kIdeClassCode;
}

// Programming interface: a channel in native PCI mode, bit 0 for the
// primary and bit 2 for the secondary, and bus master registers, bit 7.
inline constexpr u8 kIdeProgIfPrimaryNative = 1u << 0;
inline constexpr u8 kIdeProgIfSecondaryNative = 1u << 2;
inline constexpr u8 kIdeProgIfBusMaster = 1u << 7;

// A channel in compatibility mode sits at the ports PC/AT disks had.
inline constexpr u16 kIdeLegacyCommand[2] = {0x1F0, 0x170};
inline constexpr u16 kIdeLegacyControl[2] = {0x3F6, 0x376};
// In native mode the control block BAR's register is 2 bytes in.
inline constexpr u16 kIdeNativeControlOffset = 2;
inline constexpr u16 kIdeBusMasterChannelBytes = 8;

// An I/O BAR's port, 0 for a memory BAR, an unset one or one past 64 KiB.
constexpr u16 ide_io_bar_base(u32 bar) {
    if ((bar & 1u) == 0) {
        return 0;
    }
    const u32 base = bar & ~3u;
    return base > 0xFFFFu ? 0 : static_cast<u16>(base);
}

struct IdeChannelPorts {
    u16 command;  // the command block, the data register first
    u16 control;  // alternate status and device control
    bool native;
    bool usable;  // false for a native channel whose BARs hold no ports
};

// Channel 0 or 1 of a controller with programming interface `prog_if`;
// bars holds BAR0 to BAR3 as configuration space has them.
constexpr IdeChannelPorts ide_channel_ports(u8 prog_if, u32 channel, const u32* bars) {
    const u8 native_bit = channel == 0 ? kIdeProgIfPrimaryNative : kIdeProgIfSecondaryNative;
    if ((prog_if & native_bit) == 0) {
        return IdeChannelPorts{kIdeLegacyCommand[channel], kIdeLegacyControl[channel], false,
                               true};
    }
    const u16 command = ide_io_bar_base(bars[channel * 2]);
    const u16 control = ide_io_bar_base(bars[channel * 2 + 1]);
    if (command == 0 || control == 0) {
        return IdeChannelPorts{0, 0, true, false};
    }
    return IdeChannelPorts{command, static_cast<u16>(control + kIdeNativeControlOffset), true,
                           true};
}

// A channel's bus master registers from BAR4, 0 when the controller has none.
constexpr u16 ide_bus_master_ports(u8 prog_if, u32 bar4, u32 channel) {
    const u16 base = ide_io_bar_base(bar4);
    if ((prog_if & kIdeProgIfBusMaster) == 0 || base == 0) {
        return 0;
    }
    return static_cast<u16>(base + channel * kIdeBusMasterChannelBytes);
}

// Finds every IDE controller and opens each ATA disk behind it as a Disk,
// storing at most `max` in `out` and returning how many were stored. ATAPI
// devices are passed over. The controllers' interrupts stay off. The memory
// for DMA comes from `pages` and is kept. Normal context, once, at boot.
u32 ide_open_disks(PhysAllocator& pages, Disk* out, u32 max);

// Turns bus mastering off and stops the bus master engines of every
// controller ide_open_disks took over, for a warm restart, so none moves
// memory any more; a command cut short
// leaves its device holding DRQ, which the next kernel's probe resets.
// Always true.
bool ide_quiesce();

}
