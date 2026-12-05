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


#include "display.hpp"

#include "../common/vbe_mode.hpp"
#include "bios_call.hpp"
#include "log.hpp"

namespace hombre {

namespace {

constexpr u32 max_modes = 128;
constexpr u32 vbe_ok = 0x004F;

alignas(16) constinit u8 vbe_info[512]{};
alignas(16) constinit u8 mode_info[kVbeModeInfoBytes]{};
alignas(16) constinit u8 edid[kEdidBytes]{};
constinit u16 mode_numbers[max_modes]{};
constinit VbeMode modes[max_modes]{};

bool vbe_call(BiosRegs& regs) {
    bios_call(0x10, &regs);
    return (regs.eax & 0xFFFF) == vbe_ok;
}

bool read_edid(u32& width, u32& height) {
    BiosRegs regs{};
    regs.eax = 0x4F15;
    regs.ebx = 0x0001;
    regs.es = real_segment(edid);
    regs.edi = real_offset(edid);
    return vbe_call(regs) && edid_preferred_size(edid, width, height);
}

}

DisplayChoice choose_display() {
    DisplayChoice choice;
    BiosRegs keyboard{};
    keyboard.eax = 0x0200;
    bios_call(0x16, &keyboard);
    const u32 keys = boot_key_flags(keyboard.eax & 0xFF);
    if ((keys & kBootFlagForceVesa) != 0) {
        choice.force_vesa = true;
        bios_log::write("bios: Alt held, no GPU driver\n");
    }
    if ((keys & kBootFlagCareful) != 0) {
        choice.careful = true;
        bios_log::write("bios: Ctrl held, careful boot\n");
    }
    __builtin_memcpy(vbe_info, "VBE2", 4);
    BiosRegs regs{};
    regs.eax = 0x4F00;
    regs.es = real_segment(vbe_info);
    regs.edi = real_offset(vbe_info);
    if (!vbe_call(regs) || __builtin_memcmp(vbe_info, "VESA", 4) != 0) {
        bios_log::write("bios: no VBE, no framebuffer\n");
        return choice;
    }
    const u32 version = static_cast<u32>(vbe_info[4] | vbe_info[5] << 8);
    const u64 vram = u64{static_cast<u32>(vbe_info[18] | vbe_info[19] << 8)} * 0x10000;
    bios_log::write("bios: VBE ");
    bios_log::write_dec(version >> 8);
    bios_log::write(".");
    bios_log::write_dec(version & 0xFF);
    bios_log::write(", ");
    bios_log::write_dec(vram >> 20);
    bios_log::write(" MiB of video memory\n");
    if (version < 0x200) {
        bios_log::write("bios: VBE before 2.0 has no linear framebuffer\n");
        return choice;
    }

    // The mode list may lie in the info block itself, which the calls below
    // do not touch, or in ROM; it is copied first either way.
    const u32 list_offset = static_cast<u32>(vbe_info[14] | vbe_info[15] << 8);
    const u32 list_segment = static_cast<u32>(vbe_info[16] | vbe_info[17] << 8);
    const volatile u16* list =
        reinterpret_cast<const volatile u16*>(static_cast<usize>(list_segment * 16 + list_offset));
    u32 listed = 0;
    for (; listed < max_modes && list[listed] != 0xFFFF; ++listed) {
        mode_numbers[listed] = list[listed];
    }

    u32 usable = 0;
    for (u32 i = 0; i < listed; ++i) {
        __builtin_memset(mode_info, 0, sizeof(mode_info));
        regs = BiosRegs{};
        regs.eax = 0x4F01;
        regs.ecx = mode_numbers[i];
        regs.es = real_segment(mode_info);
        regs.edi = real_offset(mode_info);
        if (!vbe_call(regs) || !parse_vbe_mode(mode_numbers[i], mode_info, version, modes[usable])) {
            continue;
        }
        const VbeMode& m = modes[usable];
        bios_log::detail_begin();
        bios_log::write("vbe mode ");
        bios_log::write_hex(m.number);
        bios_log::write(" ");
        bios_log::write_dec(m.width);
        bios_log::write("x");
        bios_log::write_dec(m.height);
        bios_log::write(" pitch ");
        bios_log::write_dec(m.pitch_bytes);
        bios_log::write(" at ");
        bios_log::write_hex(m.phys);
        bios_log::detail_end();
        ++usable;
    }

    u32 preferred_width = 0;
    u32 preferred_height = 0;
    if (read_edid(preferred_width, preferred_height)) {
        choice.edid_bytes = kEdidBytes;
        __builtin_memcpy(choice.edid, edid, kEdidBytes);
        bios_log::write("bios: the monitor prefers ");
        bios_log::write_dec(preferred_width);
        bios_log::write("x");
        bios_log::write_dec(preferred_height);
        bios_log::write("\n");
    } else {
        bios_log::write("bios: no EDID from the monitor\n");
    }

    const u32 index = choose_vbe_mode(modes, usable, preferred_width, preferred_height, vram);
    if (index == usable) {
        bios_log::write("bios: no 32-bit linear mode among ");
        bios_log::write_dec(listed);
        bios_log::write(" modes, no framebuffer\n");
        return choice;
    }
    const VbeMode& m = modes[index];
    choice.found = true;
    choice.mode = m.number;
    choice.fb.phys = m.phys;
    choice.fb.width = m.width;
    choice.fb.height = m.height;
    choice.fb.pitch_bytes = m.pitch_bytes;
    choice.fb.format = m.format;
    choice.bytes = u64{m.pitch_bytes} * m.height;
    bios_log::write("bios: display mode ");
    bios_log::write_hex(m.number);
    bios_log::write(": ");
    bios_log::write_dec(m.width);
    bios_log::write("x");
    bios_log::write_dec(m.height);
    bios_log::write(", 32 bits, framebuffer at ");
    bios_log::write_hex(m.phys);
    bios_log::write("\n");
    return choice;
}

bool set_display(const DisplayChoice& choice) {
    BiosRegs regs{};
    regs.eax = 0x4F02;
    // Bit 14: the linear framebuffer.
    regs.ebx = static_cast<u32>(choice.mode) | 0x4000;
    return vbe_call(regs);
}

}
