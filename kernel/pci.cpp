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

#include "pci.hpp"

#include "io_wait.hpp"

namespace hombre {

namespace {

constexpr u8 kPciStatusOffset = 0x06;
constexpr u16 kPciStatusCapabilities = 1u << 4;
constexpr u8 kPciCapabilityPointer = 0x34;
constexpr u32 kMaxCapabilities = 48;
constexpr u8 kPciBar0 = 0x10;

constexpr u32 kPmStateMask = 3;
// A device leaving D3hot needs 10 ms before it answers again.
constexpr u64 kWakeUs = 10000;

// Message control is the upper half of the capability's first dword.
constexpr u32 kMsiEnable = 1u << 16;
constexpr u32 kMsixEnable = 1u << 31;

constexpr u8 kPcieDeviceControl = 0x08;
constexpr u8 kPcieLinkControl = 0x10;
constexpr u8 kPcieDeviceControl2 = 0x28;
constexpr u32 kPcieDeviceControlRelaxedOrdering = 1u << 4;
constexpr u32 kPcieDeviceControlNoSnoop = 1u << 11;

bool register_fits(u8 capability, u8 offset, u8 bytes) {
    return capability != 0 &&
           static_cast<u32>(capability) + offset + bytes - 1 <= 0xFFu;
}

void clear_capability_bit(PciAddress address, u8 capability, u32 bit) {
    if (!register_fits(capability, 0, 4)) {
        return;
    }
    const u32 word = pci_read32(address, capability);
    if ((word & bit) != 0) {
        pci_write32(address, capability, word & ~bit);
    }
}

}

void pci_set_command(PciAddress address, u32 set, u32 clear) {
    const u32 command = pci_read32(address, kPciCommandOffset) & 0xFFFFu;
    pci_write32(address, kPciCommandOffset, (command & ~clear) | set);
}

u8 pci_find_capability(PciAddress address, u8 id) {
    if ((pci_read16(address, kPciStatusOffset) & kPciStatusCapabilities) == 0) {
        return 0;
    }
    u8 at = pci_read8(address, kPciCapabilityPointer) & 0xFC;
    for (u32 n = 0; n < kMaxCapabilities && at >= 0x40; ++n) {
        const u32 header = pci_read32(address, at);
        if ((header & 0xFF) == id) {
            return at;
        }
        at = static_cast<u8>(header >> 8) & 0xFC;
    }
    return 0;
}

u32 pci_power_up(PciAddress address) {
    const u8 pm = pci_find_capability(address, kCapPowerManagement);
    if (!register_fits(pm, kPmControl, 4)) {
        return 0;
    }
    const u8 control_offset = static_cast<u8>(pm + kPmControl);
    const u32 control = pci_read32(address, control_offset);
    if ((control & kPmStateMask) == 0) {
        return 0;
    }
    const u32 low = pci_read32(address, kPciBar0);
    const u32 high = pci_read32(address, static_cast<u8>(kPciBar0 + 4));
    pci_write32(address, control_offset, control & ~kPmStateMask);
    io_wait([] { return 0; }, kWakeUs);
    pci_write32(address, kPciBar0, low);
    pci_write32(address, static_cast<u8>(kPciBar0 + 4), high);
    return control & kPmStateMask;
}

void pci_disable_msi(PciAddress address) {
    clear_capability_bit(address, pci_find_capability(address, kCapMsi), kMsiEnable);
    clear_capability_bit(address, pci_find_capability(address, kCapMsix), kMsixEnable);
}

void pcie_clear_no_snoop(PciAddress address) {
    const u8 pcie = pci_find_capability(address, kCapPciExpress);
    if (!register_fits(pcie, kPcieDeviceControl, 4)) {
        return;
    }
    const u8 offset = static_cast<u8>(pcie + kPcieDeviceControl);
    const u32 control = pci_read32(address, offset) & 0xFFFFu;
    const u32 cleared =
        control & ~(kPcieDeviceControlRelaxedOrdering | kPcieDeviceControlNoSnoop);
    if (cleared != control) {
        pci_write32(address, offset, cleared);
    }
}

u16 pcie_link_control(PciAddress address) {
    const u8 pcie = pci_find_capability(address, kCapPciExpress);
    if (!register_fits(pcie, kPcieLinkControl, 2)) {
        return 0;
    }
    return pci_read16(address, static_cast<u8>(pcie + kPcieLinkControl));
}

u16 pcie_device_control2(PciAddress address) {
    const u8 pcie = pci_find_capability(address, kCapPciExpress);
    if (!register_fits(pcie, kPcieDeviceControl2, 2)) {
        return 0;
    }
    return pci_read16(address, static_cast<u8>(pcie + kPcieDeviceControl2));
}

}
