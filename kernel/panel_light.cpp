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
#include "panel_light.hpp"

#include "../common/panel_light.hpp"
#include "../common/port_io.hpp"
#include "../common/serial.hpp"
#include "acpi.hpp"
#include "clock.hpp"
#include "monitor.hpp"

namespace hombre {

namespace {

// Firmware memory lies in the direct map like all physical memory.
struct Machine {
    u64 direct_map_base = 0;

    u8 in8(u16 port) { return inb(port); }
    u16 in16(u16 port) { return inw(port); }
    void out8(u16 port, u8 value) { outb(port, value); }
    u8 peek(u64 phys) { return *reinterpret_cast<volatile u8*>(direct_map_base + phys); }
    void poke(u64 phys, u8 value) {
        *reinterpret_cast<volatile u8*>(direct_map_base + phys) = value;
    }
};

constinit Machine machine{};
constinit PanelLight<Machine> light{};

}

void panel_light_init(const BootInfo& info) {
    const PanelLightMap map = acpi_read_panel_light(info.rsdp_phys, acpi_reader());
    if (!map.present) {
        return;
    }
    machine.direct_map_base = info.direct_map_base;
    light.start(map);
    serial::write("acpi: panel light in register 0x");
    serial::write_hex(map.light);
    serial::write(" of the embedded controller\n");
}

void panel_light_tick() {
    u32 level = 0;
    if (light.running() && light.tick(machine, clock_us(), level)) {
        monitor_show_light(level * 100 / kFullPanelLight);
    }
}

}
