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

// IFF ILBM pictures as the EA IFF 85 standard lays them out: a FORM of
// type ILBM holding BMHD, the bitmap header, then CAMG (the display mode),
// CMAP (the colours as R, G, B bytes), NAME and BODY, the rows of every
// plane in turn, plain or packed with ByteRun1, and after a true colour
// picture's twenty-four planes an optional mask row. The reader takes a
// file of any contents and hands out the rows of BODY a plane at a time,
// with the mask row to callers that ask for it; the writer takes the rows
// and makes the bytes. Pure C++: the caller hands in the file and the row
// buffers; nothing is allocated.

namespace hombre::image::ilbm {

// BMHD's bmh_Compression.
constexpr u8 kCompressNone = 0;
constexpr u8 kCompressByteRun1 = 1;

// BMHD's bmh_Masking: mskHasMask puts a mask row after the planes of every
// row, which the reader reads past unless the caller asks for it. The other
// values add no row.
constexpr u8 kMaskHasMask = 1;

// The largest picture side the writer takes, the most indexed planes it
// writes and the true colour plane count the writer and the reader take.
constexpr u32 kMaxSide = 16383;
constexpr u32 kMaxDepth = 8;
constexpr u32 kTrueColourDepth = 24;

// The bytes of one row of one plane: a whole number of 16-bit words.
constexpr u32 row_bytes(u32 width) { return ((width + 15) / 16) * 2; }

// The most bytes ByteRun1 makes of a row of n bytes: a count byte for every
// 128 bytes of literals.
constexpr u32 packed_bound(u32 n) { return n + (n + 127) / 128; }

// The BMHD chunk's fields.
struct Header {
    u16 width = 0;
    u16 height = 0;
    i16 left = 0;
    i16 top = 0;
    u8 depth = 0;
    u8 masking = 0;
    u8 compression = kCompressByteRun1;
    u16 transparent = 0;
    u8 x_aspect = 1;
    u8 y_aspect = 1;
    i16 page_width = 0;
    i16 page_height = 0;
};

// What a picture file says besides its rows: colours are colour_count
// R, G, B triplets, which a true colour picture writes none of; a CAMG
// chunk goes out when has_mode; a NAME chunk when name_length is not 0.
struct Picture {
    Header header;
    bool has_mode = false;
    u32 mode_id = 0;
    const u8* colours = nullptr;
    u32 colour_count = 0;
    const u8* name = nullptr;
    u32 name_length = 0;
};

// Packs the n bytes at src with ByteRun1 into out, which has room for
// packed_bound(n): runs of three or more equal bytes as a repeat, the
// rest as literals, neither longer than 128 bytes. The bytes made.
inline u32 pack_row(const u8* src, u32 n, u8* out) {
    u32 at = 0;
    u32 i = 0;
    while (i < n) {
        u32 run = 1;
        while (i + run < n && run < 128 && src[i + run] == src[i]) {
            ++run;
        }
        if (run >= 3) {
            out[at++] = static_cast<u8>(257 - run);
            out[at++] = src[i];
            i += run;
            continue;
        }
        // Literals up to the next run of three, at most 128.
        const u32 start = i;
        while (i < n && i - start < 128) {
            if (i + 2 < n && src[i] == src[i + 1] && src[i] == src[i + 2]) {
                break;
            }
            ++i;
        }
        const u32 count = i - start;
        out[at++] = static_cast<u8>(count - 1);
        for (u32 k = 0; k < count; ++k) {
            out[at++] = src[start + k];
        }
    }
    return at;
}

namespace detail {

inline void be32(u8* at, u32 v) {
    at[0] = static_cast<u8>(v >> 24);
    at[1] = static_cast<u8>(v >> 16);
    at[2] = static_cast<u8>(v >> 8);
    at[3] = static_cast<u8>(v);
}

inline void be16(u8* at, u32 v) {
    at[0] = static_cast<u8>(v >> 8);
    at[1] = static_cast<u8>(v);
}

inline u32 be32_at(const u8* at) {
    return (u32{at[0]} << 24) | (u32{at[1]} << 16) | (u32{at[2]} << 8) | at[3];
}

inline u32 be16_at(const u8* at) { return (u32{at[0]} << 8) | at[1]; }

inline u32 id(const char (&name)[5]) {
    return (u32{static_cast<u8>(name[0])} << 24) | (u32{static_cast<u8>(name[1])} << 16) |
           (u32{static_cast<u8>(name[2])} << 8) | static_cast<u8>(name[3]);
}

template <typename Sink>
bool chunk_header(Sink& sink, u32 chunk_id, u32 size) {
    u8 head[8];
    be32(head, chunk_id);
    be32(head + 4, size);
    return sink(head, 8);
}

template <typename Sink>
bool pad(Sink& sink, u32 size) {
    const u8 zero = 0;
    return (size & 1) == 0 || sink(&zero, 1);
}

}

// Unpacks one row of ByteRun1 data from at into out, which has room for
// bytes, and moves at past it. out may be null to read past the row. False
// when the data ends or a count runs past the row or the data.
inline bool unpack_row(const u8* data, u32 size, u32& at, u8* out, u32 bytes) {
    u32 done = 0;
    while (done < bytes) {
        if (at >= size) {
            return false;
        }
        const i32 count = static_cast<i8>(data[at++]);
        if (count >= 0) {
            const u32 run = static_cast<u32>(count) + 1;
            if (run > size - at || run > bytes - done) {
                return false;
            }
            if (out != nullptr) {
                for (u32 i = 0; i < run; ++i) {
                    out[done + i] = data[at + i];
                }
            }
            at += run;
            done += run;
            continue;
        }
        // -128 is a no-op that fills nothing.
        if (count == -128) {
            continue;
        }
        const u32 run = static_cast<u32>(-count) + 1;
        if (at >= size || run > bytes - done) {
            return false;
        }
        if (out != nullptr) {
            for (u32 i = 0; i < run; ++i) {
                out[done + i] = data[at];
            }
        }
        ++at;
        done += run;
    }
    return true;
}

// A file open for reading: the header, the colour map and BODY, whose rows
// read_row hands out in order. Every read is bounds checked against the
// bytes the caller gave, so a damaged file ends the reading rather than
// reaching past them.
struct Reader {
    Header header;
    const u8* colours = nullptr;
    u32 colour_count = 0;
    const u8* body = nullptr;
    u32 body_bytes = 0;
    u32 at = 0;     // how far into BODY the rows read reach
    u32 plane = 0;  // the next plane of the picture row being read

    // One to eight planes of pen indexes, or twenty-four of R, G and B.
    bool indexed() const { return header.depth >= 1 && header.depth <= kMaxDepth; }
    bool true_colour() const { return header.depth == kTrueColourDepth; }
    u32 row_bytes() const { return ilbm::row_bytes(header.width); }

    // Reads the next row of BODY into out, which has row_bytes() room. The
    // rows come a picture row at a time, plane by plane; the mask row that
    // mskHasMask puts after them is read into mask, which has row_bytes()
    // room too, when it is not null, and read past otherwise. False when
    // the picture is cut short.
    bool read_row(u8* out, u8* mask = nullptr);
};

inline bool Reader::read_row(u8* out, u8* mask) {
    if (out == nullptr || plane >= header.depth) {
        return false;
    }
    const u32 bytes = row_bytes();
    if (header.compression == kCompressByteRun1) {
        if (!unpack_row(body, body_bytes, at, out, bytes)) {
            return false;
        }
    } else {
        if (body == nullptr || at > body_bytes || bytes > body_bytes - at) {
            return false;
        }
        for (u32 i = 0; i < bytes; ++i) {
            out[i] = body[at++];
        }
    }
    if (++plane < header.depth) {
        return true;
    }
    plane = 0;
    if (header.masking != kMaskHasMask) {
        return true;
    }
    if (header.compression == kCompressByteRun1) {
        return unpack_row(body, body_bytes, at, mask, bytes);
    }
    if (at > body_bytes || bytes > body_bytes - at) {
        return false;
    }
    if (mask != nullptr) {
        for (u32 i = 0; i < bytes; ++i) {
            mask[i] = body[at + i];
        }
    }
    at += bytes;
    return true;
}

// Reads the ILBM at file, of bytes bytes, into out. False unless it is a
// FORM ILBM holding a BMHD with a width, a height and one to eight or
// twenty-four planes, and a BODY; chunks it does not know are read past. A
// chunk that reaches past the file, such as bytes of padding after the
// last one, ends the reading, and the chunks before it stand; a BODY cut
// so is read as far as the file goes.
inline bool open(const u8* file, usize bytes, Reader& out) {
    out = Reader{};
    if (file == nullptr || bytes < 12 ||
        detail::be32_at(file) != detail::id("FORM") ||
        detail::be32_at(file + 8) != detail::id("ILBM")) {
        return false;
    }
    bool header_seen = false;
    bool body_seen = false;
    for (usize at = 12; at + 8 <= bytes;) {
        const u32 length = detail::be32_at(file + at + 4);
        const u8* data = file + at + 8;
        const u32 chunk = detail::be32_at(file + at);
        if (length > bytes - at - 8) {
            // A file cut inside BODY keeps the rows that are there.
            if (chunk == detail::id("BODY")) {
                out.body = data;
                out.body_bytes = static_cast<u32>(bytes - at - 8);
                body_seen = true;
            }
            break;
        }
        if (chunk == detail::id("BMHD") && length >= 20) {
            Header& h = out.header;
            h.width = static_cast<u16>(detail::be16_at(data));
            h.height = static_cast<u16>(detail::be16_at(data + 2));
            h.left = static_cast<i16>(detail::be16_at(data + 4));
            h.top = static_cast<i16>(detail::be16_at(data + 6));
            h.depth = data[8];
            h.masking = data[9];
            h.compression = data[10];
            h.transparent = static_cast<u16>(detail::be16_at(data + 12));
            h.x_aspect = data[14];
            h.y_aspect = data[15];
            h.page_width = static_cast<i16>(detail::be16_at(data + 16));
            h.page_height = static_cast<i16>(detail::be16_at(data + 18));
            header_seen = true;
        } else if (chunk == detail::id("CMAP")) {
            out.colours = data;
            out.colour_count = length / 3;
        } else if (chunk == detail::id("BODY")) {
            out.body = data;
            out.body_bytes = length;
            body_seen = true;
        }
        at += 8 + length + (length & 1);
    }
    const Header& h = out.header;
    const bool depth_taken = (h.depth >= 1 && h.depth <= kMaxDepth) ||
                             h.depth == kTrueColourDepth;
    return header_seen && body_seen && h.width != 0 && h.height != 0 && depth_taken &&
           h.compression <= kCompressByteRun1;
}

// Whether the writer takes the picture: sides 1 to kMaxSide, 1 to
// kMaxDepth planes of indexes or twenty-four of true colour, a known
// compression, and a mask plane only on a true colour picture.
inline bool writable(const Picture& p) {
    const Header& h = p.header;
    const bool indexed = h.depth >= 1 && h.depth <= kMaxDepth;
    const bool true_colour = h.depth == kTrueColourDepth;
    return h.width != 0 && h.height != 0 && h.width <= kMaxSide && h.height <= kMaxSide &&
           (indexed || true_colour) &&
           (h.masking != kMaskHasMask || true_colour) &&
           (h.compression == kCompressNone || h.compression == kCompressByteRun1) &&
           p.colour_count <= 256;
}

// Writes the picture as an ILBM file through sink(const u8*, u32), which
// returns false to stop. rows(plane, y) gives the row_bytes(width) bytes of
// a row of a plane, or null to stop; a true colour picture with mskHasMask
// asks for the mask row that follows the twenty-four planes as plane
// twenty-four. A true colour picture is written without a CMAP chunk. With
// ByteRun1 the rows are read twice: once to size the BODY, once to write
// it. False when the picture is not writable, rows or sink stopped, or the
// rows of the second pass make another size than those of the first.
template <typename Rows, typename Sink>
bool write(const Picture& p, Rows&& rows, Sink&& sink) {
    if (!writable(p)) {
        return false;
    }
    const Header& h = p.header;
    const u32 bytes = row_bytes(h.width);
    const u32 planes = h.depth + (h.masking == kMaskHasMask ? 1u : 0u);
    u8 packed[packed_bound(row_bytes(kMaxSide))];
    u64 body = 0;
    for (u32 y = 0; y < h.height; ++y) {
        for (u32 plane = 0; plane < planes; ++plane) {
            const u8* row = rows(plane, y);
            if (row == nullptr) {
                return false;
            }
            body += h.compression == kCompressByteRun1 ? pack_row(row, bytes, packed) : bytes;
        }
    }
    const u32 colours = h.depth == kTrueColourDepth ? 0 : p.colour_count * 3;
    u64 form = 4 + 8 + 20 + 8 + body + (body & 1);
    form += p.has_mode ? 8 + 4 : 0;
    form += colours != 0 ? 8 + colours + (colours & 1) : 0;
    form += p.name_length != 0 ? 8 + p.name_length + (p.name_length & 1) : 0;
    if (form > 0x7FFFFFFF) {
        return false;
    }
    u8 head[12];
    detail::be32(head, detail::id("FORM"));
    detail::be32(head + 4, static_cast<u32>(form));
    detail::be32(head + 8, detail::id("ILBM"));
    if (!sink(head, 12)) {
        return false;
    }
    u8 bmhd[20];
    detail::be16(bmhd, h.width);
    detail::be16(bmhd + 2, h.height);
    detail::be16(bmhd + 4, static_cast<u16>(h.left));
    detail::be16(bmhd + 6, static_cast<u16>(h.top));
    bmhd[8] = h.depth;
    bmhd[9] = h.masking;
    bmhd[10] = h.compression;
    bmhd[11] = 0;
    detail::be16(bmhd + 12, h.transparent);
    bmhd[14] = h.x_aspect;
    bmhd[15] = h.y_aspect;
    detail::be16(bmhd + 16, static_cast<u16>(h.page_width));
    detail::be16(bmhd + 18, static_cast<u16>(h.page_height));
    if (!detail::chunk_header(sink, detail::id("BMHD"), 20) || !sink(bmhd, 20)) {
        return false;
    }
    if (p.has_mode) {
        u8 camg[4];
        detail::be32(camg, p.mode_id);
        if (!detail::chunk_header(sink, detail::id("CAMG"), 4) || !sink(camg, 4)) {
            return false;
        }
    }
    if (colours != 0 && (!detail::chunk_header(sink, detail::id("CMAP"), colours) ||
                         !sink(p.colours, colours) || !detail::pad(sink, colours))) {
        return false;
    }
    if (p.name_length != 0 &&
        (!detail::chunk_header(sink, detail::id("NAME"), p.name_length) ||
         !sink(p.name, p.name_length) || !detail::pad(sink, p.name_length))) {
        return false;
    }
    if (!detail::chunk_header(sink, detail::id("BODY"), static_cast<u32>(body))) {
        return false;
    }
    // Rows that changed since the first pass may pack to another size than
    // FORM and BODY say: nothing goes past BODY's size, and a BODY that
    // ends short of it fails the write.
    u64 written = 0;
    for (u32 y = 0; y < h.height; ++y) {
        for (u32 plane = 0; plane < planes; ++plane) {
            const u8* row = rows(plane, y);
            if (row == nullptr) {
                return false;
            }
            const bool pack = h.compression == kCompressByteRun1;
            const u32 size = pack ? pack_row(row, bytes, packed) : bytes;
            written += size;
            if (written > body || !sink(pack ? packed : row, size)) {
                return false;
            }
        }
    }
    return written == body && detail::pad(sink, static_cast<u32>(body));
}

}
