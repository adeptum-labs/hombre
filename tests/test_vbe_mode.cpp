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
#include "vbe_mode.hpp"

#include <cstring>

using namespace hombre;

namespace {

struct ModeInfo {
    u8 bytes[kVbeModeInfoBytes]{};

    ModeInfo(u32 width, u32 height, u32 bpp = 32, bool bgr = true) {
        put16(0, 0x9B);  // supported, colour, graphics, linear
        put16(16, width * bpp / 8);
        put16(18, width);
        put16(20, height);
        bytes[25] = static_cast<u8>(bpp);
        bytes[27] = 6;
        bytes[31] = 8;
        bytes[32] = bgr ? 16 : 0;
        bytes[33] = 8;
        bytes[34] = 8;
        bytes[35] = 8;
        bytes[36] = bgr ? 0 : 16;
        put32(40, 0xFD000000);
        put16(50, width * bpp / 8 + 64);
    }

    void put16(u32 at, u32 v) {
        bytes[at] = static_cast<u8>(v);
        bytes[at + 1] = static_cast<u8>(v >> 8);
    }

    void put32(u32 at, u32 v) {
        put16(at, v);
        put16(at + 2, v >> 16);
    }
};

void parses_a_32_bit_linear_mode() {
    ModeInfo info(1280, 1024);
    VbeMode mode;
    CHECK(parse_vbe_mode(0x11B, info.bytes, 0x200, mode));
    CHECK_EQ(mode.number, 0x11B);
    CHECK_EQ(mode.width, 1280u);
    CHECK_EQ(mode.height, 1024u);
    CHECK_EQ(mode.pitch_bytes, 5120u);
    CHECK_EQ(mode.phys, 0xFD000000u);
    CHECK_EQ(mode.format, kFramebufferBgrx8);
    // VBE 3.0 has a pitch of its own for linear modes.
    CHECK(parse_vbe_mode(0x11B, info.bytes, 0x300, mode));
    CHECK_EQ(mode.pitch_bytes, 5184u);

    ModeInfo rgb(800, 600, 32, false);
    CHECK(parse_vbe_mode(0x115, rgb.bytes, 0x200, mode));
    CHECK_EQ(mode.format, kFramebufferRgbx8);
}

void refuses_modes_the_kernel_cannot_use() {
    VbeMode mode;
    ModeInfo sixteen(1024, 768, 16);
    CHECK(!parse_vbe_mode(0x117, sixteen.bytes, 0x200, mode));
    ModeInfo text(1024, 768);
    text.put16(0, 0x83);  // no graphics bit
    CHECK(!parse_vbe_mode(0x118, text.bytes, 0x200, mode));
    ModeInfo banked(1024, 768);
    banked.put16(0, 0x1B);  // no linear framebuffer
    CHECK(!parse_vbe_mode(0x118, banked.bytes, 0x200, mode));
    ModeInfo odd(1024, 768);
    odd.bytes[32] = 10;  // ten-bit fields
    CHECK(!parse_vbe_mode(0x118, odd.bytes, 0x200, mode));
    ModeInfo no_base(1024, 768);
    no_base.put32(40, 0);
    CHECK(!parse_vbe_mode(0x118, no_base.bytes, 0x200, mode));
    ModeInfo packed(1024, 768);
    packed.bytes[27] = 4;
    CHECK(!parse_vbe_mode(0x118, packed.bytes, 0x200, mode));
}

u8 edid_sum(const u8* edid) {
    u8 sum = 0;
    for (u32 i = 0; i < 127; ++i) {
        sum = static_cast<u8>(sum + edid[i]);
    }
    return static_cast<u8>(-sum);
}

void reads_the_preferred_size_from_edid() {
    u8 edid[kEdidBytes]{};
    const u8 header[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    std::memcpy(edid, header, 8);
    // 1680x1050: 0x690 wide, 0x41A high.
    edid[54] = 0x21;
    edid[55] = 0x39;
    edid[56] = 0x90;
    edid[58] = 0x60;
    edid[59] = 0x1A;
    edid[61] = 0x40;
    edid[127] = edid_sum(edid);
    u32 width = 0;
    u32 height = 0;
    CHECK(edid_preferred_size(edid, width, height));
    CHECK_EQ(width, 1680u);
    CHECK_EQ(height, 1050u);

    edid[127] ^= 1;
    CHECK(!edid_preferred_size(edid, width, height));
    edid[127] ^= 1;
    edid[1] = 0;
    edid[127] = edid_sum(edid);
    CHECK(!edid_preferred_size(edid, width, height));
    edid[1] = 0xFF;
    edid[54] = edid[55] = 0;  // a display descriptor, not a timing
    edid[127] = edid_sum(edid);
    CHECK(!edid_preferred_size(edid, width, height));
}

VbeMode mode(u16 number, u32 width, u32 height) {
    VbeMode m;
    m.number = number;
    m.width = width;
    m.height = height;
    m.pitch_bytes = width * 4;
    m.phys = 0xE0000000;
    return m;
}

void chooses_the_preferred_size_then_the_largest() {
    const VbeMode modes[] = {
        mode(0x112, 640, 480),   mode(0x115, 800, 600),   mode(0x118, 1024, 768),
        mode(0x11B, 1280, 1024), mode(0x140, 1920, 1200), mode(0x141, 2560, 1600),
        mode(0x142, 1680, 1050),
    };
    const u32 count = 7;
    CHECK_EQ(choose_vbe_mode(modes, count, 1680, 1050, 0), 6u);
    // A monitor whose native size is above the limit still gets it.
    CHECK_EQ(choose_vbe_mode(modes, count, 2560, 1600, 0), 5u);
    // No EDID, or a size no mode has: the largest up to 1920x1200.
    CHECK_EQ(choose_vbe_mode(modes, count, 0, 0, 0), 4u);
    CHECK_EQ(choose_vbe_mode(modes, count, 1366, 768, 0), 4u);
    // What does not fit in video memory is left out.
    CHECK_EQ(choose_vbe_mode(modes, count, 0, 0, 8 << 20), 6u);
    CHECK_EQ(choose_vbe_mode(modes, count, 1920, 1200, 4 << 20), 2u);
    CHECK_EQ(choose_vbe_mode(modes, 0, 0, 0, 0), 0u);
    const VbeMode huge[] = {mode(0x150, 3840, 2160)};
    CHECK_EQ(choose_vbe_mode(huge, 1, 0, 0, 0), 1u);
}

}

int main() {
    parses_a_32_bit_linear_mode();
    refuses_modes_the_kernel_cannot_use();
    reads_the_preferred_size_from_edid();
    chooses_the_preferred_size_then_the_largest();
    return check::finish("test_vbe_mode");
}
