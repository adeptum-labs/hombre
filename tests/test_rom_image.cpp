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


#include "hardware/rom_image.hpp"

#include "check.hpp"
#include "test_guest.hpp"
#include "hardware/address_map.hpp"

#include <cstring>
#include <vector>

using namespace hombre;

namespace {

void the_rom_image_holds_a_header_and_the_id_string() {
    std::vector<u8> memory(kTestGuestBytes);
    m68k::GuestMemory mem{memory.data(), kTestGuestBytes};
    constexpr u32 kExec = 0x20000;
    constexpr u32 kString = 0x20100;
    std::memcpy(memory.data() + kString, "exec 60.0 (test)", 17);
    mem.write32(kExec + 24, kString);

    CHECK(install_rom_image(mem, kExec, 60, 0));
    u32 value = 0;
    CHECK(mem.read32(kRomStart, value));
    CHECK_EQ(value, 0x11144EF9u);  // the tag of a 512 KiB ROM
    CHECK(mem.read16(kRomStart + 12, value));
    CHECK_EQ(value, 60u);
    CHECK(mem.read16(kRomStart + 14, value));
    CHECK_EQ(value, 0u);
    CHECK(mem.read32(kExec + 24, value));
    CHECK(value >= kRomStart && value < kHardwareEnd);
    CHECK(std::strcmp(reinterpret_cast<const char*>(memory.data() + value), "exec 60.0 (test)") == 0);
}

void a_guest_without_the_range_gets_no_rom_image() {
    std::vector<u8> memory(1u << 20);
    m68k::GuestMemory mem{memory.data(), 1u << 20};
    mem.write32(0x2018, 0x3000);
    CHECK(!install_rom_image(mem, 0x2000, 60, 0));
}

}  // namespace

int main() {
    the_rom_image_holds_a_header_and_the_id_string();
    a_guest_without_the_range_gets_no_rom_image();
    return check::finish("test_rom_image");
}
