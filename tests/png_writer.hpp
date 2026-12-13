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

// Host only: writes PNG files for tests and tools. The kernel never
// includes this file.

#include "types.hpp"

#include <cassert>
#include <cstring>
#include <vector>

namespace hombre::png_writer {

inline void be32(std::vector<u8>& v, u32 x) {
    for (int i = 3; i >= 0; --i) {
        v.push_back(static_cast<u8>(x >> (i * 8)));
    }
}

inline void be16(std::vector<u8>& v, u32 x) {
    v.push_back(static_cast<u8>(x >> 8));
    v.push_back(static_cast<u8>(x));
}

inline u32 crc32(const u8* data, usize bytes) {
    u32 crc = 0xFFFFFFFFu;
    for (usize i = 0; i < bytes; ++i) {
        crc ^= data[i];
        for (u32 bit = 0; bit < 8; ++bit) {
            crc = (crc & 1) != 0 ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
        }
    }
    return ~crc;
}

inline u32 adler32(const std::vector<u8>& data) {
    u32 a = 1;
    u32 b = 0;
    for (const u8 c : data) {
        a = (a + c) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

inline void chunk_png(std::vector<u8>& out, const char* id, const std::vector<u8>& data) {
    be32(out, static_cast<u32>(data.size()));
    const usize crc_at = out.size();
    out.insert(out.end(), id, id + 4);
    out.insert(out.end(), data.begin(), data.end());
    be32(out, crc32(out.data() + crc_at, out.size() - crc_at));
}

// A zlib stream of stored deflate blocks, with the checksum of the bytes.
inline std::vector<u8> stored_zlib(const std::vector<u8>& raw) {
    std::vector<u8> zlib = {0x78, 0x01};
    for (usize at = 0; at < raw.size();) {
        const usize part = raw.size() - at < 65535 ? raw.size() - at : 65535;
        const u32 length = static_cast<u32>(part);
        const u32 complement = ~length;
        zlib.push_back(at + part == raw.size() ? 1 : 0);
        zlib.push_back(static_cast<u8>(length));
        zlib.push_back(static_cast<u8>(length >> 8));
        zlib.push_back(static_cast<u8>(complement));
        zlib.push_back(static_cast<u8>(complement >> 8));
        zlib.insert(zlib.end(), raw.begin() + static_cast<long>(at),
                    raw.begin() + static_cast<long>(at + part));
        at += part;
    }
    be32(zlib, adler32(raw));
    return zlib;
}

// An 8-bit R,G,B,A PNG of width by height pixels, rgba holding
// width * height * 4 bytes row after row, its zlib stream stored blocks.
inline std::vector<u8> rgba_png(u32 width, u32 height, const std::vector<u8>& rgba) {
    assert(rgba.size() == static_cast<usize>(width) * height * 4);
    std::vector<u8> raw;
    raw.reserve(static_cast<usize>(height) * (static_cast<usize>(width) * 4 + 1));
    for (u32 y = 0; y < height; ++y) {
        raw.push_back(0);  // filter: none
        const usize row = static_cast<usize>(y) * width * 4;
        raw.insert(raw.end(), rgba.begin() + static_cast<long>(row),
                   rgba.begin() + static_cast<long>(row + static_cast<usize>(width) * 4));
    }
    std::vector<u8> header;
    be32(header, width);
    be32(header, height);
    header.insert(header.end(), {8, 6, 0, 0, 0});  // 8 bits of RGBA, no interlace
    std::vector<u8> png = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    chunk_png(png, "IHDR", header);
    chunk_png(png, "IDAT", stored_zlib(raw));
    chunk_png(png, "IEND", std::vector<u8>());
    return png;
}

// The PNG with a chunk of id and data just before its IEND; empty when the
// chunks do not reach an IEND.
inline std::vector<u8> insert_before_iend(const std::vector<u8>& png, const char* id,
                                          const std::vector<u8>& data) {
    if (png.size() < 8) {
        return {};
    }
    std::vector<u8> out(png.begin(), png.begin() + 8);
    usize pos = 8;
    while (pos + 8 <= png.size()) {
        const u32 length = (u32{png[pos]} << 24) | (u32{png[pos + 1]} << 16) |
                           (u32{png[pos + 2]} << 8) | png[pos + 3];
        const usize bytes = 12 + static_cast<usize>(length);
        if (bytes > png.size() - pos) {
            break;
        }
        if (std::memcmp(png.data() + pos + 4, "IEND", 4) == 0) {
            chunk_png(out, id, data);
            out.insert(out.end(), png.begin() + static_cast<long>(pos), png.end());
            return out;
        }
        out.insert(out.end(), png.begin() + static_cast<long>(pos),
                   png.begin() + static_cast<long>(pos + bytes));
        pos += bytes;
    }
    return {};
}

}
