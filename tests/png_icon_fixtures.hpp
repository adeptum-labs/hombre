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

// The FORM ICON part OS 3.5 and OS 4 icons append to their classic parts.
struct IffIcon {
    std::vector<u8> chunks;

    IffIcon& chunk(const char* id, const std::vector<u8>& data) {
        chunks.insert(chunks.end(), id, id + 4);
        png_writer::be32(chunks, static_cast<u32>(data.size()));
        chunks.insert(chunks.end(), data.begin(), data.end());
        if ((data.size() & 1) != 0) {
            chunks.push_back(0);
        }
        return *this;
    }

    std::vector<u8> form() const {
        std::vector<u8> out = {'F', 'O', 'R', 'M'};
        png_writer::be32(out, static_cast<u32>(4 + chunks.size()));
        out.insert(out.end(), {'I', 'C', 'O', 'N'});
        out.insert(out.end(), chunks.begin(), chunks.end());
        return out;
    }
};

// A FACE chunk: the size minus one, the flags (bit 0 frameless), the
// aspect and the largest palette in bytes minus one.
inline std::vector<u8> face(u32 width, u32 height, u32 flags = 0, u32 max_palette = 0) {
    return {static_cast<u8>(width - 1), static_cast<u8>(height - 1),
            static_cast<u8>(flags), 1, static_cast<u8>(max_palette >> 8),
            static_cast<u8>(max_palette)};
}

// An IMAG chunk: depth-bit palette indices, raw or RLE, and its palette as
// R,G,B triples; an empty palette reuses the previous image's.
inline std::vector<u8> imag(u32 depth, u32 format, u32 flags, u32 colours, u32 transparent,
                            const std::vector<u8>& image, const std::vector<u8>& palette,
                            u32 palette_format = 0) {
    std::vector<u8> out;
    out.push_back(static_cast<u8>(transparent));
    out.push_back(static_cast<u8>(colours - 1));
    out.push_back(static_cast<u8>(flags));
    out.push_back(static_cast<u8>(format));
    out.push_back(static_cast<u8>(palette_format));
    out.push_back(static_cast<u8>(depth));
    png_writer::be16(out, static_cast<u32>(image.size() - 1));
    png_writer::be16(out, palette.empty() ? 0 : static_cast<u32>(palette.size() - 1));
    out.insert(out.end(), image.begin(), image.end());
    out.insert(out.end(), palette.begin(), palette.end());
    return out;
}

// Indices packed depth bits each, MSB-first, as an IMAG image holds them.
inline std::vector<u8> pack_indices(const std::vector<u8>& indices, u32 depth) {
    std::vector<u8> out;
    u32 bit = 0;
    for (const u8 index : indices) {
        for (u32 i = 0; i < depth; ++i) {
            if ((bit & 7) == 0) {
                out.push_back(0);
            }
            const u32 value = (index >> (depth - 1 - i)) & 1u;
            out.back() = static_cast<u8>(out.back() | (value << (7 - (bit & 7))));
            ++bit;
        }
    }
    return out;
}

// An ARGB chunk: its ten-byte header and the zlib stream of A,R,G,B bytes.
inline std::vector<u8> argb_chunk(const std::vector<u8>& argb) {
    const std::vector<u8> zlib = png_writer::stored_zlib(argb);
    std::vector<u8> out;
    png_writer::be32(out, 1);
    png_writer::be32(out, static_cast<u32>(zlib.size() - 1));
    png_writer::be16(out, 0);
    out.insert(out.end(), zlib.begin(), zlib.end());
    return out;
}

}
