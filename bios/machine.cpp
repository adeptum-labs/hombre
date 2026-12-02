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


#include "machine.hpp"

#include "../common/port_io.hpp"
#include "bios_call.hpp"
#include "log.hpp"

namespace hombre {

namespace {

constexpr u32 cr4_de = 1u << 3;
constexpr u32 cr4_mce = 1u << 6;
constexpr u32 cr4_osfxsr = 1u << 9;
constexpr u32 cr4_osxmmexcpt = 1u << 10;

void cpuid(u32 leaf, u32& eax, u32& ebx, u32& ecx, u32& edx) {
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(leaf), "c"(0));
}

// A processor has CPUID when software can flip EFLAGS.ID.
bool has_cpuid() {
    u32 before = 0;
    u32 after = 0;
    asm volatile(
        "pushfl\n\t"
        "popl %0\n\t"
        "movl %0, %1\n\t"
        "xorl $0x200000, %1\n\t"
        "pushl %1\n\t"
        "popfl\n\t"
        "pushfl\n\t"
        "popl %1\n\t"
        "pushl %0\n\t"
        "popfl"
        : "=&r"(before), "=&r"(after));
    return ((before ^ after) & 0x200000) != 0;
}

// Writes different values to 0x500 and to 0x100500, which are one place
// while A20 is off, and sees whether the first kept its value.
bool a20_on() {
    volatile u32* low = reinterpret_cast<volatile u32*>(0x500);
    volatile u32* high = reinterpret_cast<volatile u32*>(0x100500);
    const u32 saved_low = *low;
    const u32 saved_high = *high;
    *low = 0x12345678;
    *high = 0xEDCBA987;
    const bool on = *low == 0x12345678;
    *high = saved_high;
    *low = saved_low;
    return on;
}

// A20 can take a moment to follow the command that switched it.
bool a20_settles() {
    for (u32 i = 0; i < 100000; ++i) {
        if (a20_on()) {
            return true;
        }
        inb(0x80);
    }
    return false;
}

bool keyboard_controller_ready() {
    for (u32 i = 0; i < 100000; ++i) {
        if ((inb(0x64) & 2) == 0) {
            return true;
        }
        inb(0x80);
    }
    return false;
}

void log_entry(const E820Entry& e) {
    bios_log::detail_begin();
    bios_log::write("memory ");
    bios_log::write_hex(e.base);
    bios_log::write(" length ");
    bios_log::write_hex(e.length);
    bios_log::write(" type ");
    bios_log::write_dec(e.type);
    if ((e.attributes & 1) == 0) {
        bios_log::write(" ignored");
    }
    bios_log::detail_end();
}

bool read_e820(BiosMemory& memory) {
    alignas(8) static E820Entry entry;
    u32 continuation = 0;
    for (u32 call = 0; call < BiosMemory::kMaxEntries; ++call) {
        entry = E820Entry{0, 0, 0, 1};
        BiosRegs regs{};
        regs.eax = 0xE820;
        regs.edx = 0x534D4150;  // "SMAP"
        regs.ebx = continuation;
        regs.ecx = sizeof(E820Entry);
        regs.es = real_segment(&entry);
        regs.edi = real_offset(&entry);
        bios_call(0x15, &regs);
        // A carry ends the list; on the first call it means no E820.
        if ((regs.eflags & kFlagCarry) != 0 || regs.eax != 0x534D4150) {
            return call > 0;
        }
        if (regs.ecx < 24) {
            entry.attributes = 1;
        }
        log_entry(entry);
        if (!memory.add(entry)) {
            bios_log::fatal("the memory map has too many entries");
        }
        continuation = regs.ebx;
        if (continuation == 0) {
            return true;
        }
    }
    return true;
}

// E801 counts the KiB from 1 MiB to 16 MiB and the 64 KiB blocks above
// 16 MiB; INT 12h counts the KiB below 640 KiB. What these leave out up to
// 4 GiB is taken as reserved, so the ACPI tables in it are mapped.
bool read_e801(BiosMemory& memory) {
    BiosRegs regs{};
    regs.eax = 0xE801;
    bios_call(0x15, &regs);
    if ((regs.eflags & kFlagCarry) != 0) {
        return false;
    }
    u64 low_kib = regs.ecx & 0xFFFF;
    u64 high_blocks = regs.edx & 0xFFFF;
    if (low_kib == 0 && high_blocks == 0) {
        low_kib = regs.eax & 0xFFFF;
        high_blocks = regs.ebx & 0xFFFF;
    }
    BiosRegs conventional{};
    bios_call(0x12, &conventional);
    const u64 base_kib = conventional.eax & 0xFFFF;

    const u64 top = high_blocks != 0 ? (16ull << 20) + high_blocks * 0x10000
                                     : (1ull << 20) + low_kib * 1024;
    const E820Entry entries[] = {
        {0, base_kib * 1024, 1, 1},
        {1ull << 20, low_kib * 1024, 1, 1},
        {16ull << 20, high_blocks * 0x10000, 1, 1},
        {top, (4ull << 30) - top, 2, 1},
    };
    for (const E820Entry& e : entries) {
        if (e.length != 0) {
            log_entry(e);
            memory.add(e);
        }
    }
    return true;
}

}

u32 check_processor() {
    if (!has_cpuid()) {
        bios_log::fatal("CPU has no CPUID instruction");
    }
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    cpuid(0x80000000, eax, ebx, ecx, edx);
    const u32 max_extended = eax;
    if (max_extended < 0x80000001) {
        bios_log::fatal("CPU has no 64-bit mode");
    }
    cpuid(0x80000001, eax, ebx, ecx, edx);
    if ((edx & (1u << 29)) == 0) {
        bios_log::fatal("CPU has no 64-bit mode");
    }
    cpuid(1, eax, ebx, ecx, edx);
    u32 cr4 = 0;
    if ((edx & (1u << 2)) != 0) {
        cr4 |= cr4_de;
    }
    if ((edx & (1u << 7)) != 0) {
        cr4 |= cr4_mce;
    }
    // FXSR and SSE.
    if ((edx & (1u << 24)) != 0 && (edx & (1u << 25)) != 0) {
        cr4 |= cr4_osfxsr | cr4_osxmmexcpt;
    }
    return cr4;
}

void enable_a20() {
    if (a20_on()) {
        bios_log::write("bios: a20 already on\n");
        return;
    }
    BiosRegs regs{};
    regs.eax = 0x2401;
    bios_call(0x15, &regs);
    if (a20_settles()) {
        bios_log::write("bios: a20 on through int 15h\n");
        return;
    }
    // The fast gate: bit 1 of port 0x92, with bit 0, which resets the
    // machine, kept clear.
    const u8 fast = inb(0x92);
    if ((fast & 2) == 0) {
        outb(0x92, static_cast<u8>((fast | 2) & ~1));
    }
    if (a20_settles()) {
        bios_log::write("bios: a20 on through port 0x92\n");
        return;
    }
    // The keyboard controller's output port.
    if (keyboard_controller_ready()) {
        outb(0x64, 0xD1);
        if (keyboard_controller_ready()) {
            outb(0x60, 0xDF);
            keyboard_controller_ready();
        }
    }
    if (a20_settles()) {
        bios_log::write("bios: a20 on through the keyboard controller\n");
        return;
    }
    bios_log::fatal("cannot enable the A20 line");
}

void read_memory_map(BiosMemory& memory) {
    if (read_e820(memory)) {
        bios_log::write("bios: memory map from e820, ");
    } else if (read_e801(memory)) {
        bios_log::write("bios: no e820, memory map from e801, ");
    } else {
        bios_log::fatal("the BIOS reports no memory map (E820 and E801 failed)");
    }
    bios_log::write_dec(memory.entry_count());
    bios_log::write(" entries\n");
}

}
