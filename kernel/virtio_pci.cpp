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

#include "virtio_pci.hpp"
#include "io_wait.hpp"

namespace hombre {

namespace {

// Device status changes, such as the read-back after a reset, are quick.
constexpr u64 kResetStatusTimeoutUs = 100000;

}

u32 virtio_config_read32(void* ctx, u8 offset) {
    return pci_read32(*static_cast<const PciAddress*>(ctx), offset);
}

volatile u8* virtio_map_region(PciAddress address, const VirtioCapRegion& region, u32 min_length,
                               MmioMapper& mmio) {
    if (!region.present || region.length < min_length) {
        return nullptr;
    }
    const u8 bar_offset = static_cast<u8>(kPciBar0Offset + 4 * region.bar);
    const u32 low = pci_read32(address, bar_offset);
    u32 high = 0;
    if ((low & 1u) == 0 && ((low >> 1) & 3u) == 2) {
        if (region.bar > 4) {
            return nullptr;
        }
        high = pci_read32(address, static_cast<u8>(bar_offset + 4));
    }
    const PciBar bar = pci_decode_bar(low, high);
    if (bar.is_io || bar.phys == 0 || region.offset > ~bar.phys) {
        return nullptr;
    }
    return static_cast<volatile u8*>(mmio.map(bar.phys + region.offset, region.length));
}

void pci_set_command(PciAddress address, u32 set, u32 clear) {
    const u32 command = pci_read32(address, kPciCommandOffset) & 0xFFFFu;
    pci_write32(address, kPciCommandOffset, (command & ~clear) | set);
}

void virtio_write_queue_address(volatile u32& lo, volatile u32& hi, u64 phys) {
    lo = static_cast<u32>(phys);
    hi = static_cast<u32>(phys >> 32);
}

bool virtio_reset_device(volatile VirtioPciCommonCfg* common) {
    common->device_status = 0;
    return io_wait([&] { return common->device_status == 0; }, kResetStatusTimeoutUs);
}

}
