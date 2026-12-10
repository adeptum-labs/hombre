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

#include "../common/types.hpp"
#include "../common/virtio_ring.hpp"
#include "mmio.hpp"
#include "pci.hpp"

// The parts of a virtio PCI device that touch hardware: the BAR mapping,
// the command register and the device reset. The ring logic is in
// common/virtio_ring.hpp; the bodies here are in virtio_pci.cpp and are
// kernel only.

namespace hombre {

inline constexpr u8 kPciBar0Offset = 0x10;
inline constexpr u32 kPciCommandInterruptDisable = 1u << 10;

// mfence: ring writes before the doorbell.
inline void virtio_mmio_fence() {
    asm volatile("mfence" : : : "memory");
}

// Reads the configuration space dword at `offset`; ctx is a const
// PciAddress*.
u32 virtio_config_read32(void* ctx, u8 offset);

// Maps the structure a capability describes. The BAR must be a memory BAR
// that firmware has placed; a 64-bit BAR takes the next slot as its high
// half. Returns nullptr when the region cannot be used.
volatile u8* virtio_map_region(PciAddress address, const VirtioCapRegion& region,
                               u32 min_length, MmioMapper& mmio);

// Sets and clears bits in the PCI command register. The status register
// shares the dword and its bits clear when written as 1, so the upper half
// is written as 0.
void pci_set_command(PciAddress address, u32 set, u32 clear);

void virtio_write_queue_address(volatile u32& lo, volatile u32& hi, u64 phys);

// Writes 0 to the status and waits for the device to read back 0, which
// tells that the reset is complete.
bool virtio_reset_device(volatile VirtioPciCommonCfg* common);

}
