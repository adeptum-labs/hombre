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

#include "acpi.hpp"

#include "../common/serial.hpp"

namespace hombre {

namespace {

constinit u64 direct_map_base = 0;
constinit AcpiProcessorList processors{};
constinit AcpiTimers timers{};

// The tables are physical; the direct map makes all of physical memory
// readable, so this only has to refuse a range that wraps.
const u8* read_phys(u64 phys, u32 bytes) {
    if (bytes == 0 || direct_map_base == 0 || bytes - 1 > ~phys) {
        return nullptr;
    }
    return reinterpret_cast<const u8*>(direct_map_base + phys);
}

}

void acpi_init(const BootInfo& info) {
    direct_map_base = info.direct_map_base;
    const AcpiProcessorCounts cpus = acpi_count_processors(info.rsdp_phys, &read_phys);
    timers = acpi_read_timers(info.rsdp_phys, &read_phys);
    serial::write("acpi: ");
    serial::write_dec(cpus.total);
    serial::write(" cpus, ");
    serial::write_dec(cpus.enabled);
    serial::write(" enabled\n");
    if (timers.hpet_base != 0) {
        serial::write("acpi: hpet at 0x");
        serial::write_hex(timers.hpet_base);
        serial::write_char('\n');
    } else {
        serial::write("acpi: no hpet\n");
    }
    if (timers.pm_timer_port != 0) {
        serial::write("acpi: pm timer at port 0x");
        serial::write_hex(timers.pm_timer_port);
        serial::write(timers.pm_timer_32bit ? ", 32-bit\n" : ", 24-bit\n");
    } else {
        serial::write("acpi: no pm timer\n");
    }
}

void acpi_list_processors(const BootInfo& info) {
    processors = acpi_read_processors(info.rsdp_phys, &read_phys);
    if (processors.lost != 0) {
        serial::write("acpi: no memory to list ");
        serial::write_dec(processors.lost);
        serial::write(" cpus\n");
    }
}

AcpiRead acpi_reader() {
    return &read_phys;
}

const AcpiProcessorList& acpi_processors() {
    return processors;
}

const AcpiTimers& acpi_timers() {
    return timers;
}

}
