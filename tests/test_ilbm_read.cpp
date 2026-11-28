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

// The ILBM reader: the chunks of a file, the rows of an indexed and a true
// colour picture, plain and ByteRun1, a mask plane read past or handed out,
// and the files that are damaged or cut short.

#include "check.hpp"
#include "image/ilbm.hpp"

#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::image;

namespace {

void put32(std::vector<u8>& v, u32 x) {
    for (int i = 3; i >= 0; --i) {
        v.push_back(static_cast<u8>(x >> (i * 8)));
    }
}

void put16(std::vector<u8>& v, u32 x) {
    v.push_back(static_cast<u8>(x >> 8));
    v.push_back(static_cast<u8>(x));
}

void add_chunk(std::vector<u8>& form, const char* name, const std::vector<u8>& data) {
    form.insert(form.end(), name, name + 4);
    put32(form, static_cast<u32>(data.size()));
    form.insert(form.end(), data.begin(), data.end());
    if ((data.size() & 1) != 0) {
        form.push_back(0);
    }
}

std::vector<u8> bmhd(u32 width, u32 height, u8 depth, u8 masking, u8 compression) {
    std::vector<u8> h;
    put16(h, width);
    put16(h, height);
    put16(h, 0);
    put16(h, 0);
    h.push_back(depth);
    h.push_back(masking);
    h.push_back(compression);
    h.push_back(0);
    put16(h, 0);
    h.push_back(10);
    h.push_back(11);
    put16(h, 320);
    put16(h, 200);
    return h;
}

std::vector<u8> wrap_ilbm(const std::vector<u8>& chunks) {
    std::vector<u8> file = {'F', 'O', 'R', 'M'};
    put32(file, static_cast<u32>(chunks.size()) + 4);
    file.insert(file.end(), {'I', 'L', 'B', 'M'});
    file.insert(file.end(), chunks.begin(), chunks.end());
    return file;
}

std::vector<u8> picture(u32 width, u32 height, u8 depth, u8 masking, u8 compression,
                        const std::vector<u8>& body, const std::vector<u8>& colours = {}) {
    std::vector<u8> chunks;
    add_chunk(chunks, "BMHD", bmhd(width, height, depth, masking, compression));
    if (!colours.empty()) {
        add_chunk(chunks, "CMAP", colours);
    }
    add_chunk(chunks, "BODY", body);
    return wrap_ilbm(chunks);
}

u32 row_bytes(u32 width) { return ilbm::row_bytes(width); }

// The rows of an indexed picture whose pen at x, y is pen(x, y), plane by
// plane, plain or packed.
template <typename Pen>
std::vector<u8> indexed_body(u32 width, u32 height, u32 depth, bool packed, Pen pen) {
    const u32 bytes = row_bytes(width);
    std::vector<u8> body;
    for (u32 y = 0; y < height; ++y) {
        for (u32 plane = 0; plane < depth; ++plane) {
            std::vector<u8> row(bytes, 0);
            for (u32 x = 0; x < width; ++x) {
                if (((pen(x, y) >> plane) & 1u) != 0) {
                    row[x / 8] = static_cast<u8>(row[x / 8] | (0x80u >> (x & 7)));
                }
            }
            if (packed) {
                std::vector<u8> out(ilbm::packed_bound(bytes));
                const u32 n = ilbm::pack_row(row.data(), bytes, out.data());
                body.insert(body.end(), out.begin(), out.begin() + n);
            } else {
                body.insert(body.end(), row.begin(), row.end());
            }
        }
    }
    return body;
}

// The rows of a true colour picture, red in planes 0 to 7, green in 8 to
// 15 and blue in 16 to 23, plane by plane.
template <typename Pixel>
std::vector<u8> true_colour_body(u32 width, u32 height, Pixel pixel, bool packed = false) {
    const u32 bytes = row_bytes(width);
    std::vector<u8> body;
    for (u32 y = 0; y < height; ++y) {
        for (u32 plane = 0; plane < 24; ++plane) {
            std::vector<u8> row(bytes, 0);
            for (u32 x = 0; x < width; ++x) {
                const u32 rgb = pixel(x, y);
                const u32 channel = plane < 8 ? (rgb >> 16) & 0xFF
                                    : (plane < 16 ? (rgb >> 8) & 0xFF : rgb & 0xFF);
                if (((channel >> (plane % 8)) & 1u) != 0) {
                    row[x / 8] = static_cast<u8>(row[x / 8] | (0x80u >> (x & 7)));
                }
            }
            if (packed) {
                std::vector<u8> out(ilbm::packed_bound(bytes));
                const u32 n = ilbm::pack_row(row.data(), bytes, out.data());
                body.insert(body.end(), out.begin(), out.begin() + n);
            } else {
                body.insert(body.end(), row.begin(), row.end());
            }
        }
    }
    return body;
}

void reads_an_indexed_picture() {
    constexpr u32 kWidth = 20;
    constexpr u32 kHeight = 3;
    constexpr u32 kDepth = 2;
    const auto pen = [](u32 x, u32 y) { return (x / 4 + y) % 4; };
    const std::vector<u8> colours = {0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255};
    for (const bool packed : {false, true}) {
        const std::vector<u8> file =
            picture(kWidth, kHeight, kDepth, 0, packed ? 1 : 0,
                    indexed_body(kWidth, kHeight, kDepth, packed, pen), colours);
        ilbm::Reader reader;
        CHECK(ilbm::open(file.data(), file.size(), reader));
        CHECK(reader.indexed());
        CHECK(!reader.true_colour());
        CHECK_EQ(reader.header.width, kWidth);
        CHECK_EQ(reader.header.height, kHeight);
        CHECK_EQ(reader.row_bytes(), row_bytes(kWidth));
        CHECK_EQ(reader.colour_count, 4u);
        for (u32 y = 0; y < kHeight; ++y) {
            std::vector<u8> row(row_bytes(kWidth));
            for (u32 plane = 0; plane < kDepth; ++plane) {
                CHECK(reader.read_row(row.data()));
                for (u32 x = 0; x < kWidth; ++x) {
                    const u32 bit = (row[x / 8] >> (7 - (x & 7))) & 1u;
                    CHECK_EQ(bit, (pen(x, y) >> plane) & 1u);
                }
            }
        }
        // All rows were read.
        std::vector<u8> extra(row_bytes(kWidth));
        CHECK(!reader.read_row(extra.data()));
    }
}

void reads_a_true_colour_picture() {
    constexpr u32 kWidth = 11;
    constexpr u32 kHeight = 2;
    const auto pixel = [](u32 x, u32 y) {
        return ((x * 24) << 16) | ((y * 100) << 8) | (x * 7 + y * 13);
    };
    for (const bool packed : {false, true}) {
        const std::vector<u8> file = picture(kWidth, kHeight, 24, 0, packed ? 1 : 0,
                                             true_colour_body(kWidth, kHeight, pixel, packed));
        ilbm::Reader reader;
        CHECK(ilbm::open(file.data(), file.size(), reader));
        CHECK(reader.true_colour());
        CHECK(!reader.indexed());
        CHECK_EQ(reader.header.depth, 24u);
        for (u32 y = 0; y < kHeight; ++y) {
            std::vector<u8> rows(24 * row_bytes(kWidth));
            for (u32 plane = 0; plane < 24; ++plane) {
                CHECK(reader.read_row(rows.data() + plane * row_bytes(kWidth)));
            }
            for (u32 x = 0; x < kWidth; ++x) {
                u32 red = 0;
                u32 green = 0;
                u32 blue = 0;
                const u32 shift = 7 - (x & 7);
                for (u32 plane = 0; plane < 8; ++plane) {
                    const u32 at = plane * row_bytes(kWidth) + x / 8;
                    red |= ((rows[at] >> shift) & 1u) << plane;
                    green |= ((rows[at + 8 * row_bytes(kWidth)] >> shift) & 1u) << plane;
                    blue |= ((rows[at + 16 * row_bytes(kWidth)] >> shift) & 1u) << plane;
                }
                CHECK_EQ(red, (pixel(x, y) >> 16) & 0xFF);
                CHECK_EQ(green, (pixel(x, y) >> 8) & 0xFF);
                CHECK_EQ(blue, pixel(x, y) & 0xFF);
            }
        }
        std::vector<u8> extra(row_bytes(kWidth));
        CHECK(!reader.read_row(extra.data()));
    }
}

void reads_past_a_mask_plane() {
    constexpr u32 kWidth = 8;
    constexpr u32 kHeight = 2;
    const u32 bytes = row_bytes(kWidth);
    std::vector<u8> body;
    for (u32 y = 0; y < kHeight; ++y) {
        std::vector<u8> row(bytes, static_cast<u8>(0x11 * (y + 1)));
        body.insert(body.end(), row.begin(), row.end());
        std::vector<u8> mask(bytes, 0xFF);  // mskHasMask: read past
        body.insert(body.end(), mask.begin(), mask.end());
    }
    const std::vector<u8> file = picture(kWidth, kHeight, 1, 1, 0, body);
    ilbm::Reader reader;
    CHECK(ilbm::open(file.data(), file.size(), reader));
    for (u32 y = 0; y < kHeight; ++y) {
        std::vector<u8> row(bytes);
        CHECK(reader.read_row(row.data()));
        for (u32 i = 0; i < bytes; ++i) {
            CHECK_EQ(row[i], 0x11 * (y + 1));
        }
    }

    // A caller that asks for the mask row has it.
    ilbm::Reader asked;
    CHECK(ilbm::open(file.data(), file.size(), asked));
    for (u32 y = 0; y < kHeight; ++y) {
        std::vector<u8> row(bytes);
        std::vector<u8> mask(bytes);
        CHECK(asked.read_row(row.data(), mask.data()));
        for (u32 i = 0; i < bytes; ++i) {
            CHECK_EQ(row[i], 0x11 * (y + 1));
            CHECK_EQ(mask[i], 0xFFu);
        }
    }

    // A packed mask row is read past as well.
    std::vector<u8> packed;
    for (u32 y = 0; y < kHeight; ++y) {
        std::vector<u8> row(bytes, static_cast<u8>(0x22 * (y + 1)));
        std::vector<u8> out(ilbm::packed_bound(bytes));
        u32 n = ilbm::pack_row(row.data(), bytes, out.data());
        packed.insert(packed.end(), out.begin(), out.begin() + n);
        std::vector<u8> mask(bytes, 0xFF);
        n = ilbm::pack_row(mask.data(), bytes, out.data());
        packed.insert(packed.end(), out.begin(), out.begin() + n);
    }
    const std::vector<u8> packed_file = picture(kWidth, kHeight, 1, 1, 1, packed);
    ilbm::Reader packed_reader;
    CHECK(ilbm::open(packed_file.data(), packed_file.size(), packed_reader));
    for (u32 y = 0; y < kHeight; ++y) {
        std::vector<u8> row(bytes);
        CHECK(packed_reader.read_row(row.data()));
        for (u32 i = 0; i < bytes; ++i) {
            CHECK_EQ(row[i], 0x22 * (y + 1));
        }
    }

    // The packed mask row reaches the caller that asks for it.
    ilbm::Reader packed_asked;
    CHECK(ilbm::open(packed_file.data(), packed_file.size(), packed_asked));
    for (u32 y = 0; y < kHeight; ++y) {
        std::vector<u8> row(bytes);
        std::vector<u8> mask(bytes);
        CHECK(packed_asked.read_row(row.data(), mask.data()));
        for (u32 i = 0; i < bytes; ++i) {
            CHECK_EQ(row[i], 0x22 * (y + 1));
            CHECK_EQ(mask[i], 0xFFu);
        }
    }
}

// A true colour picture's mask row differs from one picture row to the
// next, plain and packed: each reaches the caller with its own row.
void hands_out_a_mask_row_for_each_row() {
    constexpr u32 kWidth = 20;
    constexpr u32 kHeight = 4;
    const u32 bytes = row_bytes(kWidth);
    const auto pixel = [](u32 x, u32 y) { return ((x * 9) << 16) | ((y * 50) << 8) | x; };
    const auto opaque = [](u32 x, u32 y) { return (x * 3 + y * 5) % 7 < 4; };
    for (const bool packed : {false, true}) {
        std::vector<u8> body;
        std::vector<std::vector<u8>> masks;
        const std::vector<u8> colour = true_colour_body(kWidth, kHeight, pixel, packed);
        u32 at = 0;
        for (u32 y = 0; y < kHeight; ++y) {
            // The twenty-four rows of this picture row, then its mask.
            for (u32 plane = 0; plane < 24; ++plane) {
                const u32 from = at;
                if (packed) {
                    CHECK(ilbm::unpack_row(colour.data(), static_cast<u32>(colour.size()), at,
                                           nullptr, bytes));
                } else {
                    at += bytes;
                }
                body.insert(body.end(), colour.begin() + from, colour.begin() + at);
            }
            std::vector<u8> mask(bytes, 0);
            for (u32 x = 0; x < kWidth; ++x) {
                if (opaque(x, y)) {
                    mask[x / 8] = static_cast<u8>(mask[x / 8] | (0x80u >> (x & 7)));
                }
            }
            masks.push_back(mask);
            if (packed) {
                std::vector<u8> out(ilbm::packed_bound(bytes));
                const u32 n = ilbm::pack_row(mask.data(), bytes, out.data());
                body.insert(body.end(), out.begin(), out.begin() + n);
            } else {
                body.insert(body.end(), mask.begin(), mask.end());
            }
        }
        const std::vector<u8> file =
            picture(kWidth, kHeight, 24, ilbm::kMaskHasMask, packed ? 1 : 0, body);
        ilbm::Reader reader;
        CHECK(ilbm::open(file.data(), file.size(), reader));
        std::vector<u8> rows(24 * bytes);
        std::vector<u8> mask(bytes);
        for (u32 y = 0; y < kHeight; ++y) {
            for (u32 plane = 0; plane < 24; ++plane) {
                CHECK(reader.read_row(rows.data() + plane * bytes,
                                      plane == 23 ? mask.data() : nullptr));
            }
            CHECK(mask == masks[y]);
            for (u32 x = 0; x < kWidth; ++x) {
                u32 red = 0;
                for (u32 plane = 0; plane < 8; ++plane) {
                    red |= ((rows[plane * bytes + x / 8] >> (7 - (x & 7))) & 1u) << plane;
                }
                CHECK_EQ(red, (pixel(x, y) >> 16) & 0xFF);
            }
        }
        CHECK(!reader.read_row(rows.data()));
    }
}

void rejects_files_that_are_no_ilbm() {
    ilbm::Reader reader;
    CHECK(!ilbm::open(nullptr, 0, reader));
    const std::vector<u8> empty;
    CHECK(!ilbm::open(empty.data(), empty.size(), reader));
    const std::vector<u8> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
                                 0, 0, 0, 0, 0, 0, 0, 0};
    CHECK(!ilbm::open(png.data(), png.size(), reader));

    std::vector<u8> not_ilbm = wrap_ilbm({});
    not_ilbm[8] = 'X';
    CHECK(!ilbm::open(not_ilbm.data(), not_ilbm.size(), reader));

    // A chunk whose length reaches past the file ends the reading: here
    // BMHD's, so no header was read.
    std::vector<u8> cut = picture(8, 2, 1, 0, 0,
                                  indexed_body(8, 2, 1, false, [](u32 x, u32) {
                                      return x & 1u;
                                  }));
    cut[16] = 0;
    cut[17] = 0;
    cut[18] = 0;
    cut[19] = 0x7F;
    CHECK(!ilbm::open(cut.data(), cut.size(), reader));
}

void rejects_bad_headers() {
    ilbm::Reader reader;
    const std::vector<u8> body = indexed_body(8, 2, 1, false, [](u32 x, u32) {
        return x & 1u;
    });
    const auto refused = [&](u32 width, u32 height, u8 depth, u8 masking, u8 compression) {
        const std::vector<u8> file = picture(width, height, depth, masking, compression, body);
        return !ilbm::open(file.data(), file.size(), reader);
    };
    CHECK(refused(0, 2, 1, 0, 0));
    CHECK(refused(8, 0, 1, 0, 0));
    CHECK(refused(8, 2, 0, 0, 0));
    CHECK(refused(8, 2, 9, 0, 0));
    CHECK(refused(8, 2, 23, 0, 0));
    CHECK(refused(8, 2, 25, 0, 0));
    CHECK(refused(8, 2, 1, 0, 2));

    // No BMHD, no BODY, and no chunk at all.
    std::vector<u8> chunks;
    add_chunk(chunks, "CMAP", {0, 0, 0});
    add_chunk(chunks, "BODY", body);
    const std::vector<u8> no_header = wrap_ilbm(chunks);
    CHECK(!ilbm::open(no_header.data(), no_header.size(), reader));
    chunks.clear();
    add_chunk(chunks, "BMHD", bmhd(8, 2, 1, 0, 0));
    const std::vector<u8> no_body = wrap_ilbm(chunks);
    CHECK(!ilbm::open(no_body.data(), no_body.size(), reader));
    const std::vector<u8> only_form = wrap_ilbm({});
    CHECK(!ilbm::open(only_form.data(), only_form.size(), reader));
}

// Bytes after the last chunk, such as the padding some programs write,
// and chunks that reach past the file end the reading; what was read
// before stands.
void reads_up_to_trailing_bytes() {
    constexpr u32 kWidth = 8;
    constexpr u32 kHeight = 2;
    const auto pen = [](u32 x, u32) { return x & 1u; };
    const std::vector<u8> whole =
        picture(kWidth, kHeight, 1, 0, 0, indexed_body(kWidth, kHeight, 1, false, pen));
    for (const u8 fill : {u8{0x1A}, u8{0xFF}, u8{0x00}}) {
        for (const usize extra : {usize{1}, usize{7}, usize{8}, usize{16}, usize{513}}) {
            std::vector<u8> file = whole;
            file.insert(file.end(), extra, fill);
            ilbm::Reader reader;
            CHECK(ilbm::open(file.data(), file.size(), reader));
            std::vector<u8> row(row_bytes(kWidth));
            for (u32 y = 0; y < kHeight; ++y) {
                CHECK(reader.read_row(row.data()));
                CHECK_EQ(row[0], 0x55u);
            }
        }
    }

    // A chunk after BODY that claims more bytes than there are.
    std::vector<u8> file = whole;
    file.insert(file.end(), {'A', 'N', 'N', 'O', 0x00, 0x10, 0x00, 0x00, 'x', 'y'});
    ilbm::Reader reader;
    CHECK(ilbm::open(file.data(), file.size(), reader));
}

// Masking says what the rows hold: only mskHasMask adds a row; the others,
// mskHasTransparentColor and mskLasso among them, are read as no mask.
void reads_every_masking() {
    constexpr u32 kWidth = 8;
    constexpr u32 kHeight = 2;
    const auto pen = [](u32 x, u32 y) { return (x + y) & 1u; };
    for (const u8 masking : {u8{0}, u8{2}, u8{3}, u8{4}, u8{0xFF}}) {
        for (const bool packed : {false, true}) {
            const std::vector<u8> file =
                picture(kWidth, kHeight, 1, masking, packed ? 1 : 0,
                        indexed_body(kWidth, kHeight, 1, packed, pen));
            ilbm::Reader reader;
            CHECK(ilbm::open(file.data(), file.size(), reader));
            CHECK_EQ(reader.header.masking, masking);
            std::vector<u8> row(row_bytes(kWidth));
            for (u32 y = 0; y < kHeight; ++y) {
                CHECK(reader.read_row(row.data()));
                CHECK_EQ(row[0], y == 0 ? 0x55u : 0xAAu);
            }
            CHECK(!reader.read_row(row.data()));
        }
    }
}

void a_cut_short_body_ends_the_reading() {
    constexpr u32 kWidth = 8;
    constexpr u32 kHeight = 2;
    const std::vector<u8> full = indexed_body(kWidth, kHeight, 1, false, [](u32 x, u32) {
        return x & 1u;
    });
    for (usize length = 0; length < full.size(); ++length) {
        const std::vector<u8> body(full.begin(), full.begin() + static_cast<long>(length));
        const std::vector<u8> file = picture(kWidth, kHeight, 1, 0, 0, body);
        ilbm::Reader reader;
        CHECK(ilbm::open(file.data(), file.size(), reader));
        u32 read = 0;
        std::vector<u8> row(row_bytes(kWidth));
        while (reader.read_row(row.data())) {
            ++read;
        }
        CHECK(read < kHeight);
    }

    // A file cut inside BODY, whose length still says the whole: the bytes
    // there are read, as far as they go.
    const std::vector<u8> whole = picture(kWidth, kHeight, 1, 0, 0, full);
    for (usize cut = 1; cut <= full.size(); ++cut) {
        const std::vector<u8> file(whole.begin(), whole.end() - static_cast<long>(cut));
        ilbm::Reader reader;
        CHECK(ilbm::open(file.data(), file.size(), reader));
        CHECK_EQ(reader.body_bytes, full.size() - cut);
        u32 read = 0;
        std::vector<u8> row(row_bytes(kWidth));
        while (reader.read_row(row.data())) {
            CHECK_EQ(row[0], 0x55u);
            ++read;
        }
        CHECK_EQ(read, (full.size() - cut) / row_bytes(kWidth));
    }
    // One cut inside BODY's own header leaves no BODY.
    for (usize cut = full.size() + 1; cut <= full.size() + 8; ++cut) {
        const std::vector<u8> file(whole.begin(), whole.end() - static_cast<long>(cut));
        ilbm::Reader reader;
        CHECK(!ilbm::open(file.data(), file.size(), reader));
    }

    // A ByteRun1 count that runs past the row or past the file.
    const u8 repeats_past_row[] = {0xFE, 0x01};  // three bytes where two are due
    u32 at = 0;
    u8 row[2]{};
    CHECK(!ilbm::unpack_row(repeats_past_row, sizeof repeats_past_row, at, row, sizeof row));
    const u8 literals_past_data[] = {0x03, 0x01, 0x02};  // four literals, two bytes
    at = 0;
    CHECK(!ilbm::unpack_row(literals_past_data, sizeof literals_past_data, at, row, sizeof row));
    const u8 cut_repeat[] = {0xFD};  // a repeat with no value
    at = 0;
    CHECK(!ilbm::unpack_row(cut_repeat, sizeof cut_repeat, at, row, sizeof row));
    const u8 no_op_then_literal[] = {0x80, 0x01, 0x01, 0x02};
    at = 0;
    CHECK(ilbm::unpack_row(no_op_then_literal, sizeof no_op_then_literal, at, row, sizeof row));
    CHECK_EQ(row[0], 1u);
    CHECK_EQ(row[1], 2u);
}

}

int main() {
    reads_an_indexed_picture();
    reads_a_true_colour_picture();
    reads_past_a_mask_plane();
    hands_out_a_mask_row_for_each_row();
    rejects_files_that_are_no_ilbm();
    rejects_bad_headers();
    reads_up_to_trailing_bytes();
    reads_every_masking();
    a_cut_short_body_ends_the_reading();
    return check::finish("test_ilbm_read");
}
