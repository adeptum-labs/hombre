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

#include "vram_window.hpp"

#include "../common/gfx/vram_window.hpp"
#include "../common/serial.hpp"
#include "bochs_vga.hpp"
#include "fw_cfg.hpp"
#include "guest_map.hpp"

namespace hombre {

namespace {

constexpr char kSwitchFile[] = "opt/hombre/vram";
constexpr char kForce[] = "force";
constexpr u32 kForceBytes = sizeof kForce - 1;
constexpr u32 kStartPattern = 0xC0DE5A17;
constexpr u32 kEndPattern = 0x5A17C0DE;

bool window_forced() {
    char value[sizeof kForce]{};
    u32 bytes = 0;
    if (!fw_cfg_file(kSwitchFile, reinterpret_cast<u8*>(value), sizeof value, bytes) ||
        bytes < kForceBytes || __builtin_memcmp(value, kForce, kForceBytes) != 0) {
        return false;
    }
    // QEMU's string values carry their terminator; anything after the word
    // makes the value something else.
    return bytes == kForceBytes || (bytes == sizeof kForce && value[kForceBytes] == '\0');
}

void log_failed() {
    serial::write("vram: window failed\n");
}

// Writes a pattern through the guest's window at its start and end and reads
// it through the adapter's own mapping, which has to see the same memory.
bool window_reads_back(u8* window, volatile u8* vram, u64 reserve, u64 bytes) {
    auto* const guest = reinterpret_cast<volatile u32*>(window);
    auto* const adapter = reinterpret_cast<volatile u32*>(vram + reserve);
    guest[0] = kStartPattern;
    guest[bytes / 4 - 1] = kEndPattern;
    // Write-combining stores may wait in the buffers; the read has to find
    // them in memory.
    asm volatile("sfence" : : : "memory");
    return adapter[0] == kStartPattern && adapter[bytes / 4 - 1] == kEndPattern;
}

}

void vram_window_open(m68k::Machine& machine, m68k::Jit& jit, PhysAllocator& pages,
                      u32 ram_bytes, bool ram_at_guest_base) {
    if (!window_forced()) {
        return;
    }
    if (!ram_at_guest_base || !bochs_vga_present()) {
        log_failed();
        return;
    }
    const BochsVram vram = bochs_vga_vram();
    const u64 reserve = gfx::screen_reserve(vram.bytes, vram.max_mode_bytes);
    const u64 bytes = gfx::window_bytes(vram.bytes, reserve);
    if (bytes == 0 || static_cast<u64>(ram_bytes) + bytes > 0xFFFFFFFFu ||
        !guest_map_vram(pages, ram_bytes, vram.phys + reserve, bytes)) {
        log_failed();
        return;
    }
    machine.mem.size = ram_bytes + static_cast<u32>(bytes);
    if (!window_reads_back(machine.mem.base + ram_bytes, vram.base, reserve, bytes)) {
        machine.mem.size = ram_bytes;
        log_failed();
        return;
    }
    jit.set_code_limit(ram_bytes);
    serial::write("vram: window ");
    serial::write_dec(bytes >> 20);
    serial::write(" MiB at 0x");
    serial::write_hex(reinterpret_cast<u64>(machine.mem.base + ram_bytes));
    serial::write("\n");
}

}
