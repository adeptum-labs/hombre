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

#include "../common/port_io.hpp"
#include "../common/types.hpp"

namespace hombre {

inline constexpr u16 kPciConfigAddressPort = 0xCF8;
inline constexpr u16 kPciConfigDataPort = 0xCFC;

inline constexpr u8 kPciVendorOffset = 0x00;
inline constexpr u8 kPciCommandOffset = 0x04;
inline constexpr u8 kPciHeaderTypeOffset = 0x0C;

inline constexpr u32 kPciCommandMemorySpace = 1u << 1;
inline constexpr u32 kPciCommandBusMaster = 1u << 2;
inline constexpr u32 kPciCommandInterruptDisable = 1u << 10;

inline constexpr u8 kCapPowerManagement = 0x01;
inline constexpr u8 kCapMsi = 0x05;
inline constexpr u8 kCapPciExpress = 0x10;
inline constexpr u8 kCapMsix = 0x11;

// The power management control and status register within its capability.
inline constexpr u8 kPmControl = 0x04;

struct PciAddress {
    u8 bus;
    u8 device;
    u8 function;
};

// Value for the 0xCF8 address port. The two low offset bits select nothing
// within a dword and are dropped.
constexpr u32 pci_config_address(PciAddress a, u8 offset) {
    return 0x80000000u | (static_cast<u32>(a.bus) << 16) | (static_cast<u32>(a.device) << 11) |
           (static_cast<u32>(a.function) << 8) | (offset & 0xFCu);
}

// Configuration mechanism 1. Not reentrant: the address and data ports are a
// pair, so callers must not interleave accesses from several CPUs.
inline u32 pci_read32(PciAddress a, u8 offset) {
    outl(kPciConfigAddressPort, pci_config_address(a, offset));
    return inl(kPciConfigDataPort);
}

inline void pci_write32(PciAddress a, u8 offset, u32 value) {
    outl(kPciConfigAddressPort, pci_config_address(a, offset));
    outl(kPciConfigDataPort, value);
}

inline u16 pci_read16(PciAddress a, u8 offset) {
    return static_cast<u16>(pci_read32(a, offset) >> ((offset & 2u) * 8));
}

inline u8 pci_read8(PciAddress a, u8 offset) {
    return static_cast<u8>(pci_read32(a, offset) >> ((offset & 3u) * 8));
}

// Sets and clears bits in the PCI command register. The status register
// shares the dword and its bits clear when written as 1, so the upper half
// is written as 0.
void pci_set_command(PciAddress address, u32 set, u32 clear);

// The configuration space offset of the capability `id`, 0 when the device
// has none. The walk is bounded, as a broken list may loop.
u8 pci_find_capability(PciAddress address, u8 id);

// Moves a device in a low power state to D0, keeping BAR0 across the move.
// Returns the D state it was in, 0 when there was nothing to do.
u32 pci_power_up(PciAddress address);

// Clears the MSI and MSI-X enable bits for whichever capabilities exist.
void pci_disable_msi(PciAddress address);

// Clears Enable Relaxed Ordering and Enable No Snoop in the PCI Express
// Device Control register, so DMA stays coherent and ordered.
void pcie_clear_no_snoop(PciAddress address);

// The PCI Express Link Control and Device Control 2 words, 0 without the
// capability or when the register lies past the first 256 bytes.
u16 pcie_link_control(PciAddress address);
u16 pcie_device_control2(PciAddress address);

struct PciBar {
    u64 phys;
    bool is_io;
    bool is_64bit;
};

// Decodes a base address register from its dword and, for a 64-bit memory
// BAR, the dword after it. The size is not probed: firmware has already
// assigned the address.
constexpr PciBar pci_decode_bar(u32 low, u32 high) {
    if ((low & 1u) != 0) {
        return PciBar{low & ~3u, true, false};
    }
    const bool wide = ((low >> 1) & 3u) == 2;
    u64 phys = low & ~0xFu;
    if (wide) {
        phys |= static_cast<u64>(high) << 32;
    }
    return PciBar{phys, false, wide};
}

// The size a memory BAR reports from the mask read back after all ones are
// written: the lowest address bit the BAR decodes. 0 for an I/O BAR, a mask
// without a size, or a 32-bit BAR whose size would not fit its own dword.
constexpr u64 pci_bar_size(u32 low, u32 high, bool is_64bit) {
    if ((low & 1u) != 0) {
        return 0;
    }
    u64 mask = low & ~0xFu;
    if (is_64bit) {
        mask |= static_cast<u64>(high) << 32;
    }
    if (mask == 0) {
        return 0;
    }
    // A 32-bit BAR's mask is negated within its own dword.
    return is_64bit ? ~mask + 1 : static_cast<u32>(~mask + 1);
}

// Probes the memory BAR at offset by writing all ones to its address
// dwords, reading the mask back and restoring them, with the device's memory
// decoding off so that it answers at no stray address meanwhile. Must not
// run while the device's memory is in use.
inline u64 pci_probe_bar_size(PciAddress a, u8 offset) {
    const u32 low = pci_read32(a, offset);
    if ((low & 1u) != 0) {
        return 0;
    }
    const bool is_64bit = ((low >> 1) & 3u) == 2;
    const u32 high = is_64bit ? pci_read32(a, offset + 4) : 0;
    // The status half is write-one-to-clear: zeroes leave it as it is.
    const u32 command = pci_read32(a, kPciCommandOffset) & 0xFFFFu;
    pci_write32(a, kPciCommandOffset, command & ~kPciCommandMemorySpace);
    pci_write32(a, offset, 0xFFFFFFFFu);
    if (is_64bit) {
        pci_write32(a, offset + 4, 0xFFFFFFFFu);
    }
    const u32 mask_low = pci_read32(a, offset);
    const u32 mask_high = is_64bit ? pci_read32(a, offset + 4) : 0;
    pci_write32(a, offset, low);
    if (is_64bit) {
        pci_write32(a, offset + 4, high);
    }
    pci_write32(a, kPciCommandOffset, command);
    return pci_bar_size(mask_low, mask_high, is_64bit);
}

// Called for every function found. Return true to stop the scan.
using PciVisitor = bool (*)(void* ctx, PciAddress address, u16 vendor, u16 device);

// Walks buses 0 to 255 and devices 0 to 31. Functions 1 to 7 are probed only
// when function 0 flags a multi-function device. Returns early when the
// visitor asks for it.
inline void pci_scan(PciVisitor visitor, void* ctx) {
    for (u32 bus = 0; bus < 256; ++bus) {
        for (u32 device = 0; device < 32; ++device) {
            const PciAddress first{static_cast<u8>(bus), static_cast<u8>(device), 0};
            if (pci_read16(first, kPciVendorOffset) == 0xFFFF) {
                continue;
            }
            const bool multi_function = (pci_read8(first, kPciHeaderTypeOffset + 2) & 0x80u) != 0;
            const u32 functions = multi_function ? 8 : 1;
            for (u32 function = 0; function < functions; ++function) {
                const PciAddress address{first.bus, first.device, static_cast<u8>(function)};
                const u32 ids = pci_read32(address, kPciVendorOffset);
                const u16 vendor = static_cast<u16>(ids);
                if (vendor == 0xFFFF) {
                    continue;
                }
                if (visitor(ctx, address, vendor, static_cast<u16>(ids >> 16))) {
                    return;
                }
            }
        }
    }
}

}
