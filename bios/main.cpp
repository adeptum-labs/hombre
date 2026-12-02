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


// Stage 2 of the BIOS loader, in 32-bit protected mode. It does what the
// UEFI loader does: reads KERNEL.ELF from the boot partition, places its
// segments, collects the memory map, the framebuffer and the ACPI RSDP into
// a BootInfo, builds the same page tables and enters the kernel in long
// mode. Every step is logged on the screen and COM1.

#include "../common/bios_memory.hpp"
#include "bios_call.hpp"
#include "log.hpp"
#include "machine.hpp"

using namespace hombre;

namespace {

constinit BiosMemory memory;

u64 usable_mib(const MemoryRegion* regions, u32 count) {
    u64 pages = 0;
    for (u32 i = 0; i < count; ++i) {
        if (regions[i].type == MemType::Usable) {
            pages += regions[i].pages;
        }
    }
    return pages / 256;
}

constinit MemoryRegion region_scratch[BiosMemory::kMaxRegions];

}

extern "C" [[noreturn]] void stage2_main(u32 drive) {
    bios_log::init();
    bios_log::write("\nHombre loader (BIOS)\n");
    bios_log::write("bios: boot drive ");
    bios_log::write_hex(drive);
    bios_log::write("\n");

    bios_log::step("checking the processor");
    check_processor();

    bios_log::step("enabling the A20 line");
    enable_a20();

    bios_log::step("reading the memory map");
    read_memory_map(memory);
    const u32 count = memory.build(region_scratch, BiosMemory::kMaxRegions);
    bios_log::write("bios: ");
    bios_log::write_dec(usable_mib(region_scratch, count));
    bios_log::write(" MiB usable\n");

    bios_log::write("bios: stage 2 ready\n");
    bios_halt();
}
