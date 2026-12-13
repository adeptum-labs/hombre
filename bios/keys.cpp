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

#include "keys.hpp"

#include "../common/port_io.hpp"
#include "bios_call.hpp"
#include "display.hpp"

namespace hombre {

namespace {

constexpr usize tick_count = 0x46C;
constexpr u32 flag_zero = 0x40;

}

u32 ticks() {
    return *reinterpret_cast<volatile u32*>(tick_count);
}

// Lets the BIOS timer run while the key is awaited, so the tick count
// follows the clock. A BIOS without the wait gets a bounded spin.
void wait_10ms() {
    BiosRegs regs{};
    regs.eax = 0x8600;
    regs.edx = 10000;
    bios_call(0x15, &regs);
    if ((regs.eflags & kFlagCarry) == 0) {
        return;
    }
    for (u32 i = 0; i < 100000; ++i) {
        inb(0x80);
    }
}

bool key_ready() {
    BiosRegs regs{};
    regs.eax = 0x0100;
    bios_call(0x16, &regs);
    return (regs.eflags & flag_zero) == 0;
}

u16 key_read() {
    BiosRegs regs{};
    bios_call(0x16, &regs);
    return static_cast<u16>(regs.eax);
}

void drain_keys() {
    while (key_ready()) {
        key_read();
    }
}

bool boot_shift_held() {
    BiosRegs regs{};
    regs.eax = 0x0200;
    bios_call(0x16, &regs);
    return boot_shift_in(regs.eax & 0xFF);
}

}
