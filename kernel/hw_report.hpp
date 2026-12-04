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

#include "../common/boot_info.hpp"
#include "../common/types.hpp"

namespace hombre {

// The name the hardware report prints for a region type.
constexpr const char* memory_type_name(MemType type) {
    switch (type) {
    case MemType::Usable: return "usable";
    case MemType::Reserved: return "reserved";
    case MemType::AcpiReclaimable: return "acpi-reclaimable";
    case MemType::AcpiNvs: return "acpi-nvs";
    case MemType::Mmio: return "mmio";
    case MemType::Loader: return "loader";
    }
    return "unknown";
}

// How many base address registers a function of this header type has: a
// normal function six, a bridge two, a CardBus bridge one.
constexpr u32 pci_bar_count(u8 header_type) {
    switch (header_type & 0x7Fu) {
    case 0: return 6;
    case 1: return 2;
    case 2: return 1;
    default: return 0;
    }
}

// Writes one block of "hw:", "pci:" and "hda:" lines: every PCI function
// with its ids, class and BARs, the memory totals and regions, the
// framebuffer mode, and every HDA codec with its function groups and pins.
// Call it once, before the first disk is mounted and after hda_init.
void log_hardware_report(const BootInfo& info);

}
