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

// Host only: builds the icOn data and the PNG files the icon tests feed to
// the library. The kernel never includes this file.

#include "png_writer.hpp"

#include <string>
#include <vector>

namespace hombre::png_icon_fixtures {

struct IconChunk {
    std::vector<u8> bytes;

    IconChunk& num(u32 tag, u32 value) {
        png_writer::be32(bytes, tag);
        png_writer::be32(bytes, value);
        return *this;
    }

    IconChunk& text(u32 tag, const std::string& value) {
        png_writer::be32(bytes, tag);
        bytes.insert(bytes.end(), value.begin(), value.end());
        bytes.push_back(0);
        return *this;
    }
};

// A width by height picture of one colour: its columns up to the middle
// opaque, its last column clear, the rest half clear.
inline std::vector<u8> pattern(u32 width, u32 height, u32 colour) {
    std::vector<u8> rgba(static_cast<usize>(width) * height * 4);
    const u8 red = static_cast<u8>(colour >> 16);
    const u8 green = static_cast<u8>(colour >> 8);
    const u8 blue = static_cast<u8>(colour);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u8* pixel = rgba.data() + (static_cast<usize>(y) * width + x) * 4;
            pixel[0] = red;
            pixel[1] = green;
            pixel[2] = blue;
            pixel[3] = x < width / 2 ? 255 : (x == width - 1 ? 0 : 128);
        }
    }
    return rgba;
}

// A dual icon when selected_rgba is not empty, else a single one; icon data
// null for none.
inline std::vector<u8> png_icon(u32 width, u32 height, const std::vector<u8>& normal_rgba,
                                const std::vector<u8>& selected_rgba, const IconChunk* icon) {
    std::vector<u8> png = png_writer::rgba_png(width, height, normal_rgba);
    if (icon != nullptr) {
        png = png_writer::insert_before_iend(png, "icOn", icon->bytes);
    }
    if (!selected_rgba.empty()) {
        const std::vector<u8> second = png_writer::rgba_png(width, height, selected_rgba);
        png.insert(png.end(), second.begin(), second.end());
    }
    return png;
}

}
