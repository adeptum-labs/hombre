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
#include "devlink/shot.hpp"

#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::devlink;

namespace {

using Bytes = std::vector<u8>;

std::string hex(const u8* data, usize bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (usize i = 0; i < bytes; ++i) {
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 0x0f]);
    }
    return out;
}

void put16(Bytes& out, u16 value) {
    out.push_back(static_cast<u8>(value));
    out.push_back(static_cast<u8>(value >> 8));
}

void put32(Bytes& out, u32 value) {
    for (u32 i = 0; i < 4; ++i) {
        out.push_back(static_cast<u8>(value >> (8 * i)));
    }
}

u16 le16(const u8* p) { return static_cast<u16>(p[0] | p[1] << 8); }

u32 le32(const u8* p) {
    return static_cast<u32>(p[0]) | static_cast<u32>(p[1]) << 8 |
           static_cast<u32>(p[2]) << 16 | static_cast<u32>(p[3]) << 24;
}

Bytes encode_row(const std::vector<u32>& row, const std::vector<u32>* above = nullptr) {
    std::vector<u8> out(1 + 4 * row.size());
    const usize n = encode_shot_row(row.data(), above != nullptr ? above->data() : nullptr,
                                    static_cast<u32>(row.size()), out.data());
    out.resize(n);
    return out;
}

bool decode_row(const u8* in, usize bytes, const u32* above, u32 width, std::vector<u32>& out) {
    out.clear();
    const usize bound = 1 + 4 * static_cast<usize>(width);
    if (bytes == 0 || bytes > bound) {
        return false;
    }
    if (in[0] == kShotRowSame) {
        if (bytes != 1 || above == nullptr) {
            return false;
        }
        out.assign(above, above + width);
        return true;
    }
    if (in[0] == kShotRowRaw) {
        if (bytes != bound) {
            return false;
        }
        for (u32 i = 0; i < width; ++i) {
            out.push_back(le32(in + 1 + 4 * static_cast<usize>(i)));
        }
        return true;
    }
    if (in[0] != kShotRowRuns) {
        return false;
    }
    usize at = 1;
    while (out.size() < width) {
        if (bytes - at < 2) {
            return false;
        }
        const u16 header = le16(in + at);
        at += 2;
        const usize count = static_cast<usize>(header & 0x7FFFu) + 1;
        if (count > static_cast<usize>(width) - out.size()) {
            return false;
        }
        if ((header & 0x8000u) != 0) {
            if (count < 3 || bytes - at < 4) {
                return false;
            }
            out.insert(out.end(), count, le32(in + at));
            at += 4;
        } else {
            if (bytes - at < 4 * count) {
                return false;
            }
            for (usize i = 0; i < count; ++i) {
                out.push_back(le32(in + at + 4 * i));
            }
            at += 4 * count;
        }
    }
    return at == bytes;
}

void bound_covers_the_worst_case_picture() {
    CHECK_EQ(shot_bound(1440, 900), u64{900} * 5761);
    const u64 width = 0xFFFFFFFFu;
    const u64 height = 0xFFFFFFFFu;
    CHECK_EQ(shot_bound(0xFFFFFFFFu, 0xFFFFFFFFu), height * (1 + 4 * width));
    CHECK_EQ(kShotEncodingRows, 1);
    CHECK_EQ(kShotRowRaw, 0x00);
    CHECK_EQ(kShotRowSame, 0x01);
    CHECK_EQ(kShotRowRuns, 0x02);
    CHECK_EQ(kShotRunMax, 32768u);
}

void row_zero_is_never_same() {
    const std::vector<u32> row(16, 0x00123456u);
    const Bytes first = encode_row(row);
    CHECK_EQ(first[0], kShotRowRuns);
    CHECK_EQ(first.size(), 7u);
    const Bytes above = encode_row(row, &row);
    CHECK(above == Bytes{kShotRowSame});
}

void same_row_is_one_byte() {
    const std::vector<u32> above = {0x00010203u, 0x00040506u, 0x00070809u};
    const Bytes same = encode_row(above, &above);
    CHECK(same == Bytes{kShotRowSame});
    CHECK_EQ(same.size(), 1u);
    std::vector<u32> changed = above;
    changed[2] ^= 0x00000001u;
    const Bytes other = encode_row(changed, &above);
    CHECK_EQ(other[0], kShotRowRaw);
    CHECK_EQ(other.size(), 1 + 4 * changed.size());
}

void raw_is_chosen_when_runs_is_not_shorter() {
    const u32 four[] = {1, 2, 3, 4};
    u8 out[32];
    const usize n = encode_shot_row(four, nullptr, 4, out);
    CHECK_EQ(n, 17u);
    CHECK_EQ(out[0], kShotRowRaw);
    CHECK(hex(out, n) == "00" "01000000" "02000000" "03000000" "04000000");

    const u32 one[] = {0x00A1B2C3u};
    u8 small[8];
    const usize m = encode_shot_row(one, nullptr, 1, small);
    CHECK_EQ(m, 5u);
    CHECK_EQ(small[0], kShotRowRaw);
    CHECK(hex(small, m) == "00" "c3b2a100");
}

void flat_row_is_one_repeat_run() {
    const std::vector<u32> row(100, 0x00123456u);
    const Bytes bytes = encode_row(row);
    CHECK_EQ(bytes.size(), 7u);
    CHECK_EQ(bytes[0], kShotRowRuns);
    CHECK_EQ(le16(bytes.data() + 1), 0x8063u);
    CHECK_EQ(le32(bytes.data() + 3), 0x00123456u);
    CHECK(hex(bytes.data(), bytes.size()) == "02" "6380" "56341200");
}

void literal_and_repeat_split_at_three() {
    const u32 a = 0x00000011u;
    const u32 b = 0x00000022u;
    const u32 c = 0x00000033u;
    const std::vector<u32> row = {a, a, b, b, b, c};
    const Bytes bytes = encode_row(row);
    Bytes expected{kShotRowRuns};
    put16(expected, 0x0001);
    put32(expected, a);
    put32(expected, a);
    put16(expected, 0x8002);
    put32(expected, b);
    put16(expected, 0x0000);
    put32(expected, c);
    CHECK_EQ(bytes.size(), 23u);
    CHECK(bytes == expected);
}

void two_equal_pixels_begin_a_literal() {
    const u32 a = 1;
    const u32 b = 2;
    const u32 c = 3;
    const u32 d = 4;
    const std::vector<u32> row = {a, a, b, b, b, c, d, d};
    const Bytes bytes = encode_row(row);
    Bytes expected{kShotRowRuns};
    put16(expected, 0x0001);
    put32(expected, a);
    put32(expected, a);
    put16(expected, 0x8002);
    put32(expected, b);
    put16(expected, 0x0002);
    put32(expected, c);
    put32(expected, d);
    put32(expected, d);
    CHECK_EQ(bytes.size(), 31u);
    CHECK(bytes == expected);
}

void long_flat_row_splits_at_run_max() {
    const std::vector<u32> row(40000, 0x00654321u);
    const Bytes bytes = encode_row(row);
    CHECK_EQ(bytes.size(), 13u);
    CHECK_EQ(le16(bytes.data() + 1), 0xFFFFu);
    CHECK_EQ(le32(bytes.data() + 3), 0x00654321u);
    CHECK_EQ(le16(bytes.data() + 7), 0x9C3Fu);
    CHECK_EQ(le32(bytes.data() + 9), 0x00654321u);
    CHECK(hex(bytes.data(), bytes.size()) == "02" "ffff" "21436500" "3f9c" "21436500");
}

void all_distinct_long_row_falls_back_to_raw() {
    std::vector<u32> row(32770);
    for (u32 i = 0; i < 32770u; ++i) {
        row[i] = i;
    }
    const Bytes bytes = encode_row(row);
    CHECK_EQ(bytes.size(), 1u + 4u * 32770u);
    CHECK_EQ(bytes[0], kShotRowRaw);
    CHECK_EQ(le32(bytes.data() + 1), 0u);
    CHECK_EQ(le32(bytes.data() + bytes.size() - 4), 32769u);
}

void decoder_refuses_malformed_rows() {
    std::vector<u32> out;
    const std::vector<u32> above = {0x00112233u, 0x00445566u};
    const u8 same[] = {kShotRowSame};
    CHECK(decode_row(same, sizeof same, above.data(), 2, out));
    CHECK(out == above);
    CHECK(!decode_row(same, sizeof same, nullptr, 2, out));
    const u8 same_extra[] = {kShotRowSame, 0};
    CHECK(!decode_row(same_extra, sizeof same_extra, above.data(), 2, out));

    const u8 bad_tag[] = {0x03};
    CHECK(!decode_row(bad_tag, sizeof bad_tag, nullptr, 2, out));
    CHECK(!decode_row(bad_tag, 0, nullptr, 2, out));

    Bytes raw{kShotRowRaw};
    put32(raw, above[0]);
    put32(raw, above[1]);
    CHECK(decode_row(raw.data(), raw.size(), nullptr, 2, out));
    CHECK(out == above);
    CHECK(!decode_row(raw.data(), raw.size() - 1, nullptr, 2, out));
    Bytes longer = raw;
    longer.push_back(0);
    CHECK(!decode_row(longer.data(), longer.size(), nullptr, 2, out));

    Bytes no_header{kShotRowRuns, 0x00};
    CHECK(!decode_row(no_header.data(), no_header.size(), nullptr, 2, out));
    Bytes short_pixel{kShotRowRuns, 0x00, 0x00, 1, 2, 3};
    CHECK(!decode_row(short_pixel.data(), short_pixel.size(), nullptr, 2, out));
    Bytes too_long{kShotRowRuns};
    put16(too_long, 0x0002);
    put32(too_long, 1);
    put32(too_long, 2);
    put32(too_long, 3);
    CHECK(!decode_row(too_long.data(), too_long.size(), nullptr, 2, out));

    Bytes short_repeat{kShotRowRuns};
    put16(short_repeat, 0x8000);
    put32(short_repeat, 1);
    CHECK(!decode_row(short_repeat.data(), short_repeat.size(), nullptr, 2, out));
    Bytes repeat_two{kShotRowRuns};
    put16(repeat_two, 0x8001);
    put32(repeat_two, 1);
    CHECK(!decode_row(repeat_two.data(), repeat_two.size(), nullptr, 3, out));
    Bytes repeat_wide{kShotRowRuns};
    put16(repeat_wide, 0x8002);
    put32(repeat_wide, 1);
    CHECK(!decode_row(repeat_wide.data(), repeat_wide.size(), nullptr, 2, out));
    CHECK(decode_row(repeat_wide.data(), repeat_wide.size(), nullptr, 3, out));
    CHECK(out == std::vector<u32>(3, 1u));

    Bytes trailing{kShotRowRuns};
    put16(trailing, 0x8002);
    put32(trailing, 1);
    trailing.push_back(0);
    CHECK(!decode_row(trailing.data(), trailing.size(), nullptr, 3, out));
    CHECK(decode_row(trailing.data(), trailing.size() - 1, nullptr, 3, out));

    Bytes over_bound{kShotRowRuns};
    put16(over_bound, 0x8002);
    put32(over_bound, 1);
    CHECK(!decode_row(over_bound.data(), over_bound.size(), nullptr, 1, out));
}

void round_trip(const std::vector<u32>& row, const std::vector<u32>* above) {
    std::vector<u8> out(1 + 4 * row.size());
    const u32 width = static_cast<u32>(row.size());
    const u32* above_pixels = above != nullptr ? above->data() : nullptr;
    const usize n = encode_shot_row(row.data(), above_pixels, width, out.data());
    CHECK(n <= 1 + 4 * static_cast<usize>(width));
    std::vector<u32> decoded;
    CHECK(decode_row(out.data(), n, above_pixels, width, decoded));
    CHECK(decoded == row);
}

u32 next_random(u32& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

std::vector<u32> random_row(usize width, u32& state) {
    std::vector<u32> row(width);
    for (usize i = 0; i < width; ++i) {
        row[i] = next_random(state) & 0x00FFFFFFu;
    }
    return row;
}

std::vector<u32> short_repeat_row(usize width, u32& state) {
    std::vector<u32> row(width);
    usize at = 0;
    while (at < width) {
        const u32 pixel = next_random(state) & 0x00FFFFFFu;
        const usize count = 1 + next_random(state) % 5u;
        for (usize i = 0; i < count && at < width; ++i) {
            row[at++] = pixel;
        }
    }
    return row;
}

void round_trip_pictures() {
    const usize widths[] = {1, 2, 3, 4, 5, 7, 64, 1000, 32767, 32768, 32769, 65537};
    u32 state = 0x9E3779B9u;
    for (const usize width : widths) {
        const std::vector<u32> flat(width, 0x00420000u + static_cast<u32>(width));
        const std::vector<u32> other_flat(width, 0x00430000u + static_cast<u32>(width));
        const std::vector<u32> random = random_row(width, state);
        const std::vector<u32> repeats = short_repeat_row(width, state);
        round_trip(flat, nullptr);
        round_trip(random, &flat);
        round_trip(repeats, &random);
        round_trip(random, &random);
        round_trip(other_flat, &random);
    }
}

}

int main() {
    bound_covers_the_worst_case_picture();
    row_zero_is_never_same();
    same_row_is_one_byte();
    raw_is_chosen_when_runs_is_not_shorter();
    flat_row_is_one_repeat_run();
    literal_and_repeat_split_at_three();
    two_equal_pixels_begin_a_literal();
    long_flat_row_splits_at_run_max();
    all_distinct_long_row_falls_back_to_raw();
    decoder_refuses_malformed_rows();
    round_trip_pictures();
    return check::finish("test_devlink_shot");
}
