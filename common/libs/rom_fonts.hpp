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

#pragma once

#include "../types.hpp"

// The bitmap fonts kept in the ROM beside the built-in topaz 8: topaz 9, from
// the glyphs of font_10x9.hpp, and those tools/mkfont.py writes.
// graphics.library puts them in its list of fonts in memory, so they can be
// opened whatever disks are in the drives.

namespace hombre {

// One size of a font. Its glyphs are cells x_size bits wide, side by side
// in the one bit plane at data, modulo bytes a row: a cell for every
// character from lo_char to hi_char, then the one drawn for all others.
// Beside it the same cells of coverage, four bits a pixel, the left pixel
// in the high nibble of a byte, coverage_modulo bytes a row at coverage, or
// none. style and flags are the tf_Style of the font and the tf_Flags it has
// besides those of every ROM font.
struct RomFont {
    const char* name;
    u32 y_size;
    u32 x_size;
    u32 baseline;
    u32 bold_smear;
    u32 lo_char;
    u32 hi_char;
    u32 modulo;
    u32 coverage_modulo;
    const u8* data;
    const u8* coverage;
    u32 style = 0;
    u32 flags = 0;
};

// topaz 9, whose characters are a fifth wider than those of topaz 8.
RomFont topaz_9();

// The fonts tools/mkfont.py wrote.
u32 rom_font_count();

// The font at index, counted from 0. False past the last one.
bool rom_font(u32 index, RomFont& out);

}
