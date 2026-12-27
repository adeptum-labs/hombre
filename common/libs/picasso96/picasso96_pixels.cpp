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

#include "picasso96_internal.hpp"

#include "../rtg/pixel_ops.hpp"

namespace hombre {

using m68k::Machine;
using native::Bus;

using namespace p96;

namespace {

// Alpha arrives and is read as it is, planar and CLUT bitmaps are drawn on by
// single pixels too, and those are read as pens.
constexpr rtg::Rules kRules{rtg::Alpha::Kept, true, true, true};

// The low word of a register, all that a UWORD argument is. A place in a
// RastPort may also lie before its first pixel.
u32 word(u32 value) { return value & 0xFFFF; }
i32 place(u32 value) { return static_cast<__INT16_TYPE__>(value & 0xFFFF); }

// The registers of the functions between an array and a RastPort: what
// describes the array A0 and a place in it D0 and D1, the RastPort A1, the
// place there D2 and D3 and the size D4 and D5.
rtg::PixelArray array_of(Bus& b, const Machine& m) {
    const u32 info = m.cpu.a[0];
    return {b.r32(info + gri_Memory), b.r16(info + gri_BytesPerRow), word(m.cpu.d[0]),
            word(m.cpu.d[1]), rtg::from_rgbfb(b.r32(info + gri_RGBFormat))};
}

rtg::ComponentArray components_of(Bus& b, const Machine& m) {
    const u32 info = m.cpu.a[0];
    return {{b.r32(info + tci_RedData), b.r32(info + tci_GreenData), b.r32(info + tci_BlueData)},
            b.r32(info + tci_PixelDistance),
            b.r32(info + tci_BytesPerRow),
            word(m.cpu.d[0]),
            word(m.cpu.d[1])};
}

rtg::Target target_of(const Machine& m) {
    return {m.cpu.a[1], place(m.cpu.d[2]), place(m.cpu.d[3]), word(m.cpu.d[4]), word(m.cpu.d[5])};
}

}

// p96WritePixelArray(info A0, x D0, y D1, rp A1, x D2, y D3, width D4, height
// D5).
void Picasso96Natives::write_pixel_array(void* ctx, Machine& m) {
    Bus b(m);
    rtg::write_array(*of(ctx).graphics_, b, kRules, array_of(b, m), target_of(m));
    native::set_result(m, 0);
}

// p96ReadPixelArray(info A0, x D0, y D1, rp A1, x D2, y D3, width D4, height
// D5).
void Picasso96Natives::read_pixel_array(void*, Machine& m) {
    Bus b(m);
    rtg::read_array(b, kRules, array_of(b, m), target_of(m));
    native::set_result(m, 0);
}

// p96WritePixel(rp A1, x D0, y D1, colour D2): always 0.
void Picasso96Natives::write_pixel(void* ctx, Machine& m) {
    Bus b(m);
    rtg::write_pixel(*of(ctx).graphics_, b, kRules, m.cpu.a[1], place(m.cpu.d[0]),
                     place(m.cpu.d[1]), m.cpu.d[2]);
    native::set_result(m, 0);
}

// p96ReadPixel(rp A1, x D0, y D1): all ones outside the RastPort.
void Picasso96Natives::read_pixel(void*, Machine& m) {
    Bus b(m);
    native::set_result(
        m, rtg::read_pixel(b, kRules, m.cpu.a[1], place(m.cpu.d[0]), place(m.cpu.d[1])));
}

// p96RectFill(rp A1, left D0, top D1, right D2, bottom D3, colour D4).
void Picasso96Natives::rect_fill(void* ctx, Machine& m) {
    Bus b(m);
    const i32 left = place(m.cpu.d[0]);
    const i32 top = place(m.cpu.d[1]);
    const i32 right = place(m.cpu.d[2]);
    const i32 bottom = place(m.cpu.d[3]);
    if (left <= right && top <= bottom) {
        const rtg::Target area{m.cpu.a[1], left, top, static_cast<u32>(right - left) + 1,
                               static_cast<u32>(bottom - top) + 1};
        rtg::fill(*of(ctx).graphics_, b, kRules, area, m.cpu.d[4]);
    }
    native::set_result(m, 0);
}

// p96WriteTrueColorData(info A0, x D0, y D1, rp A1, x D2, y D3, width D4,
// height D5): each component has as many bits, in the low end of its byte, as
// the bitmap has for it. Nothing is drawn where there are pens.
void Picasso96Natives::write_true_color_data(void* ctx, Machine& m) {
    Bus b(m);
    rtg::write_components(*of(ctx).graphics_, b, kRules, components_of(b, m), target_of(m));
    native::set_result(m, 0);
}

// p96ReadTrueColorData(info A0, x D0, y D1, rp A1, x D2, y D3, width D4,
// height D5): the other way round.
void Picasso96Natives::read_true_color_data(void*, Machine& m) {
    Bus b(m);
    rtg::read_components(b, kRules, components_of(b, m), target_of(m));
    native::set_result(m, 0);
}

// p96BltBitMapTransparentRastPort(source A0, x D0, y D1, rp A1, x D2, y D3,
// width D4, height D5, pen D6): a blit that leaves out the pixels in the
// pen's colour. True when it could be done.
void Picasso96Natives::blt_transparent(void* ctx, Machine& m) {
    Bus b(m);
    const bool done =
        rtg::copy_transparent(*of(ctx).graphics_, b, kRules, m.cpu.a[0], place(m.cpu.d[0]),
                              place(m.cpu.d[1]), m.cpu.d[6] & 0xFF, target_of(m));
    native::set_result(m, done ? 1 : 0);
}

}
