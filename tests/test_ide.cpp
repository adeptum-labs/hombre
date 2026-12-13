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

#include "check.hpp"
#include "ide.hpp"

using namespace hombre;

namespace {

void expect_ports(const IdeChannelPorts& ports, u16 command, u16 control, bool native,
                  bool usable) {
    CHECK_EQ(ports.command, command);
    CHECK_EQ(ports.control, control);
    CHECK_EQ(ports.native, native);
    CHECK_EQ(ports.usable, usable);
}

void class_codes() {
    CHECK(ide_class(0x01018A00));
    CHECK(ide_class(0x01018F02));
    CHECK(ide_class(0x01018000));
    CHECK(!ide_class(0x01060100));
    CHECK(!ide_class(0x01000000));
}

void ich8m_pata_compatibility() {
    const u32 bars[5] = {0, 0, 0, 0, 0x18A1};
    expect_ports(ide_channel_ports(0x8A, 0, bars), 0x1F0, 0x3F6, false, true);
    expect_ports(ide_channel_ports(0x8A, 1, bars), 0x170, 0x376, false, true);
    CHECK_EQ(ide_bus_master_ports(0x8A, 0x18A1, 0), 0x18A0u);
    CHECK_EQ(ide_bus_master_ports(0x8A, 0x18A1, 1), 0x18A8u);
}

void ich8m_sata_native() {
    const u32 bars[5] = {0x18F9, 0x18CD, 0x18F1, 0x18C9, 0x18E1};
    expect_ports(ide_channel_ports(0x8F, 0, bars), 0x18F8, 0x18CE, true, true);
    expect_ports(ide_channel_ports(0x8F, 1, bars), 0x18F0, 0x18CA, true, true);
    CHECK_EQ(ide_bus_master_ports(0x8F, 0x18E1, 0), 0x18E0u);
    CHECK_EQ(ide_bus_master_ports(0x8F, 0x18E1, 1), 0x18E8u);
}

void mixed_modes() {
    const u32 bars[5] = {0, 0, 0xC001, 0xC405};
    expect_ports(ide_channel_ports(0x8E, 0, bars), 0x1F0, 0x3F6, false, true);
    expect_ports(ide_channel_ports(0x8E, 1, bars), 0xC000, 0xC406, true, true);
}

void unusable_native_channels() {
    // Both BARs unset, a memory BAR where the command block should sit, and
    // a command port past 64 KiB.
    const u32 unset[5] = {0, 0, 0, 0, 0};
    expect_ports(ide_channel_ports(0x85, 0, unset), 0, 0, true, false);

    const u32 memory[5] = {0x18F8, 0x18CD, 0, 0, 0};
    expect_ports(ide_channel_ports(0x85, 0, memory), 0, 0, true, false);

    const u32 high[5] = {0x10001, 0x18CD, 0, 0, 0};
    expect_ports(ide_channel_ports(0x85, 0, high), 0, 0, true, false);
}

void no_bus_master() {
    CHECK_EQ(ide_bus_master_ports(0x0A, 0x18A1, 0), 0u);
    CHECK_EQ(ide_bus_master_ports(0x8A, 0xF0000000, 0), 0u);
    CHECK_EQ(ide_bus_master_ports(0x8A, 0, 0), 0u);
}

void io_bar_base() {
    CHECK_EQ(ide_io_bar_base(0x18F9), 0x18F8u);
    CHECK_EQ(ide_io_bar_base(0x18F8), 0u);
    CHECK_EQ(ide_io_bar_base(0x1FFFD), 0u);
}

}

int main() {
    class_codes();
    ich8m_pata_compatibility();
    ich8m_sata_native();
    mixed_modes();
    unusable_native_channels();
    no_bus_master();
    io_bar_base();
    return check::finish("test_ide");
}
