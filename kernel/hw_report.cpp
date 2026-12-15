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

#include "hw_report.hpp"

#include "../common/serial.hpp"
#include "hda.hpp"
#include "pci.hpp"

namespace hombre {

namespace {

constexpr u8 kPciClassOffset = 0x08;
constexpr u8 kPciStatusOffset = 0x06;
constexpr u16 kPciStatusCapabilities = 1u << 4;
constexpr u8 kPciBar0Offset = 0x10;
constexpr u8 kPciSubsystemOffset = 0x2C;
constexpr u8 kPciCapabilityPointer = 0x34;
constexpr u32 kMaxPciFunctions = 128;
constexpr u32 kMaxCapabilities = 48;
constexpr u64 kPageBytes = 4096;

struct PciFunction {
    PciAddress address;
    u16 vendor;
    u16 device;
    u16 subsystem_vendor;
    u16 subsystem;
    u8 class_code;
    u8 subclass;
    u8 prog_if;
    u8 header_type;
    u32 bars[6];
};

constinit PciFunction functions[kMaxPciFunctions]{};
constinit u32 function_count = 0;

bool collect_function(void*, PciAddress address, u16 vendor, u16 device) {
    if (function_count == kMaxPciFunctions) {
        return true;
    }
    PciFunction& function = functions[function_count++];
    function = PciFunction{};
    function.address = address;
    function.vendor = vendor;
    function.device = device;
    const u32 class_value = pci_read32(address, kPciClassOffset);
    function.class_code = static_cast<u8>(class_value >> 24);
    function.subclass = static_cast<u8>(class_value >> 16);
    function.prog_if = static_cast<u8>(class_value >> 8);
    const u32 subsystem = pci_read32(address, kPciSubsystemOffset);
    function.subsystem_vendor = static_cast<u16>(subsystem);
    function.subsystem = static_cast<u16>(subsystem >> 16);
    function.header_type = pci_read8(address, kPciHeaderTypeOffset + 2);
    const u32 bars = pci_bar_count(function.header_type);
    for (u32 i = 0; i < 6; ++i) {
        function.bars[i] =
            i < bars ? pci_read32(address, static_cast<u8>(kPciBar0Offset + 4 * i)) : 0;
    }
    return false;
}

void write_hex_digits(u32 value, u32 digits) {
    constexpr char kDigits[] = "0123456789abcdef";
    while (digits-- > 0) {
        serial::write_char(kDigits[(value >> (digits * 4)) & 0xFu]);
    }
}

void write_bars(const PciFunction& function, u32 count) {
    bool any = false;
    for (u32 i = 0; i < count; ++i) {
        const u32 low = function.bars[i];
        if (low == 0) {
            continue;
        }
        any = true;
        serial::write(" bar");
        serial::write_dec(i);
        if ((low & 1u) != 0) {
            serial::write(" io 0x");
            serial::write_hex(low & ~3u);
        } else if (((low >> 1) & 3u) == 2u) {
            u64 address = low & ~0xFull;
            if (i + 1 < count) {
                address |= static_cast<u64>(function.bars[i + 1]) << 32;
                ++i;
            }
            serial::write(" mem64 0x");
            serial::write_hex(address);
        } else {
            serial::write(" mem 0x");
            serial::write_hex(low & ~0xFull);
        }
    }
    if (!any) {
        serial::write(" bars none");
    }
}

void write_pci_function(const PciFunction& function) {
    serial::write("pci: ");
    write_hex_digits(function.address.bus, 2);
    serial::write_char(':');
    write_hex_digits(function.address.device, 2);
    serial::write_char('.');
    write_hex_digits(function.address.function, 1);
    serial::write_char(' ');
    write_hex_digits(function.vendor, 4);
    serial::write_char(':');
    write_hex_digits(function.device, 4);
    serial::write(" subsys ");
    write_hex_digits(function.subsystem_vendor, 4);
    serial::write_char(':');
    write_hex_digits(function.subsystem, 4);
    serial::write(" class ");
    write_hex_digits(function.class_code, 2);
    serial::write_char('/');
    write_hex_digits(function.subclass, 2);
    serial::write_char('/');
    write_hex_digits(function.prog_if, 2);
    write_bars(function, pci_bar_count(function.header_type));
    serial::write_char('\n');
}

void write_capabilities(const PciFunction& function) {
    if ((pci_read16(function.address, kPciStatusOffset) & kPciStatusCapabilities) == 0) {
        return;
    }
    u8 at = pci_read8(function.address, kPciCapabilityPointer) & 0xFC;
    if (at < 0x40) {
        return;
    }
    serial::write("pci:   caps");
    for (u32 n = 0; n < kMaxCapabilities && at >= 0x40; ++n) {
        const u32 header = pci_read32(function.address, at);
        const u8 id = static_cast<u8>(header);
        serial::write_char(' ');
        write_hex_digits(id, 2);
        serial::write_char('@');
        write_hex_digits(at, 2);
        const bool enabled = (id == kCapMsi && (header & (1u << 16)) != 0) ||
                             (id == kCapMsix && (header & (1u << 31)) != 0);
        if (enabled) {
            serial::write_char('+');
        }
        at = static_cast<u8>(header >> 8) & 0xFC;
    }
    serial::write_char('\n');
}

void write_pci() {
    function_count = 0;
    pci_scan(&collect_function, nullptr);
    for (u32 i = 0; i < function_count; ++i) {
        write_pci_function(functions[i]);
        write_capabilities(functions[i]);
    }
}

void write_memory(const BootInfo& info) {
    u64 total_pages = 0;
    u64 usable_pages = 0;
    for (u32 i = 0; i < info.region_count; ++i) {
        // Device windows are address space, not memory, and what a warm
        // restart kept lies in a Usable region that is counted already.
        if (info.regions[i].type != MemType::Mmio &&
            info.regions[i].reserved != kRegionKeptByRestart) {
            total_pages += info.regions[i].pages;
        }
        if (info.regions[i].type == MemType::Usable) {
            usable_pages += info.regions[i].pages;
        }
    }
    serial::write("hw: memory usable ");
    serial::write_dec(usable_pages / 256);
    serial::write(" MiB, total ");
    serial::write_dec(total_pages / 256);
    serial::write(" MiB, regions ");
    serial::write_dec(info.region_count);
    serial::write_char('\n');
    for (u32 i = 0; i < info.region_count; ++i) {
        const MemoryRegion& region = info.regions[i];
        const u64 bytes = region.pages * kPageBytes;
        serial::write("hw: region 0x");
        serial::write_hex(region.phys);
        serial::write("-0x");
        serial::write_hex(bytes != 0 ? region.phys + bytes - 1 : region.phys);
        serial::write_char(' ');
        serial::write(memory_type_name(region.type));
        if (region.reserved == kRegionKeptByRestart) {
            serial::write(" (kept by a restart)");
        }
        serial::write_char('\n');
    }
}

void write_framebuffer(const FramebufferInfo& fb) {
    serial::write("hw: framebuffer ");
    if (fb.phys == 0) {
        serial::write("none\n");
        return;
    }
    serial::write_dec(fb.width);
    serial::write_char('x');
    serial::write_dec(fb.height);
    serial::write(fb.format == kFramebufferRgbx8 ? " rgbx" : " bgrx");
    serial::write(" pitch ");
    serial::write_dec(fb.pitch_bytes);
    serial::write(" at 0x");
    serial::write_hex(fb.phys);
    serial::write_char('\n');
}

}

void log_hardware_report(const BootInfo& info) {
    write_pci();
    write_memory(info);
    write_framebuffer(info.fb);
    hda_log_codecs();
}

}
