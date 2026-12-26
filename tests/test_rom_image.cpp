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
#include "address_map.hpp"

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

void the_vectors_a_program_leaves_point_at_the_system_handler() {
    std::vector<u8> memory(kTestGuestBytes);
    m68k::GuestMemory mem{memory.data(), kTestGuestBytes};
    CHECK(mem.write32(0x04, 0x12345678));  // ExecBase
    CHECK(install_system_vectors(mem));

    u32 word = 0;
    CHECK(mem.read16(kSystemHandler, word));
    CHECK_EQ(word, 0x4E73u);  // RTE: exec never executes it
    for (u32 vector = 0x08; vector <= 0xBC; vector += 4) {
        u32 handler = 0;
        CHECK(mem.read32(vector, handler));
        if (vector >= 0x64 && vector <= 0x7C) {
            CHECK(handler != kSystemHandler);
        } else {
            CHECK_EQ(handler, kSystemHandler);
        }
    }
    // Only a 68040 has the vectors of a floating-point unit.
    CHECK(mem.read32(0xC0, word));
    CHECK_EQ(word, 0u);
    CHECK(install_system_vectors(mem, m68k::CpuModel::M68040));
    for (u32 vector = 0xBC; vector <= 0xD8; vector += 4) {
        CHECK(mem.read32(vector, word));
        CHECK_EQ(word, kSystemHandler);
    }
    CHECK(mem.read32(0xDC, word));
    CHECK_EQ(word, 0u);
    // The header goes in after the handlers and leaves them alone.
    CHECK(install_rom_image(mem, 0x20000, 60, 0));
    CHECK(mem.read16(kSystemHandler, word));
    CHECK_EQ(word, 0x4E73u);
    u32 exec_base = 0;
    CHECK(mem.read32(0x04, exec_base));
    CHECK_EQ(exec_base, 0x12345678u);
}

void the_autovector_stubs_acknowledge_their_level() {
    std::vector<u8> memory(kTestGuestBytes);
    m68k::GuestMemory mem{memory.data(), kTestGuestBytes};
    CHECK(install_system_vectors(mem));
    const struct {
        u16 ack;
        u32 cia_icr;
    } levels[] = {
        {0x0007, 0}, {0x0008, 0x00BFED01}, {0x0070, 0}, {0x0780, 0},
        {0x1800, 0}, {0x2000, 0x00BFDD00}, {0, 0},
    };
    for (u32 level = 1; level <= 7; ++level) {
        u32 stub = 0;
        u32 word = 0;
        CHECK(mem.read32(0x60 + level * 4, stub));
        CHECK(mem.read16(stub, word));
        if (level == 7) {
            CHECK_EQ(word, 0x4E73u);  // RTE only
            continue;
        }
        CHECK_EQ(word, 0x33FCu);  // MOVE.W #ack,$DFF09C
        CHECK(mem.read16(stub + 2, word));
        CHECK_EQ(word, levels[level - 1].ack);
        u32 address = 0;
        CHECK(mem.read32(stub + 4, address));
        CHECK_EQ(address, 0x00DFF09Cu);
        u32 rte_at = stub + 8;
        if (levels[level - 1].cia_icr != 0) {
            CHECK(mem.read16(rte_at, word));
            CHECK_EQ(word, 0x4A39u);  // TST.B (icr).L
            CHECK(mem.read32(rte_at + 2, address));
            CHECK_EQ(address, levels[level - 1].cia_icr);
            rte_at += 6;
        }
        CHECK(mem.read16(rte_at, word));
        CHECK_EQ(word, 0x4E73u);
    }
}

void installing_the_system_vectors_again_restores_them() {
    std::vector<u8> memory(kTestGuestBytes);
    m68k::GuestMemory mem{memory.data(), kTestGuestBytes};
    CHECK(install_system_vectors(mem));
    CHECK(mem.write32(0x10, 0x12345678));
    CHECK(mem.write32(0x6C, 0x12345678));
    CHECK(install_system_vectors(mem));
    u32 value = 0;
    CHECK(mem.read32(0x10, value));
    CHECK_EQ(value, kSystemHandler);
    CHECK(mem.read32(0x6C, value));
    CHECK(value != kSystemHandler);
    const u32 stub = value;
    CHECK(mem.read16(stub, value));
    CHECK_EQ(value, 0x33FCu);
}

void a_guest_without_the_rom_range_gets_no_system_vectors() {
    std::vector<u8> memory(1u << 20);
    m68k::GuestMemory mem{memory.data(), 1u << 20};
    CHECK(!install_system_vectors(mem));
    CHECK_EQ(memory[0x80], 0u);
}

}  // namespace

int main() {
    the_rom_image_holds_a_header_and_the_id_string();
    a_guest_without_the_range_gets_no_rom_image();
    the_vectors_a_program_leaves_point_at_the_system_handler();
    the_autovector_stubs_acknowledge_their_level();
    installing_the_system_vectors_again_restores_them();
    a_guest_without_the_rom_range_gets_no_system_vectors();
    return check::finish("test_rom_image");
}
