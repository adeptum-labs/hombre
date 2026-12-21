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

#include <cstring>
#include <vector>

#include "check.hpp"

#define memcpy hombre_test_memcpy
#define memset hombre_test_memset
#define memmove hombre_test_memmove
#define memcmp hombre_test_memcmp
#include "../common/mem.cpp"
#undef memcpy
#undef memset
#undef memmove
#undef memcmp

using namespace hombre;

namespace {

constexpr usize kGuard = 16;
constexpr usize kMaxLen = 100;

u8 pattern(usize i) {
    return static_cast<u8>((i * 37u + 11u) & 0xFFu);
}

int sign_of(int value) {
    return value < 0 ? -1 : value > 0 ? 1 : 0;
}

void copy_and_set_match_libc_at_every_length_and_alignment() {
    const usize kBytes = kGuard * 2 + kMaxLen + 8;
    std::vector<u8> src(kBytes);
    for (usize i = 0; i < src.size(); ++i) {
        src[i] = pattern(i);
    }
    const std::vector<u8> src_before = src;
    for (u32 src_align = 0; src_align < 8; ++src_align) {
        for (u32 dst_align = 0; dst_align < 8; ++dst_align) {
            for (usize len = 0; len <= kMaxLen; ++len) {
                std::vector<u8> ours(kBytes, 0xA5);
                std::vector<u8> lib(kBytes, 0xA5);
                const u8* src_p = src.data() + kGuard + src_align;
                u8* ours_p = ours.data() + kGuard + dst_align;
                u8* lib_p = lib.data() + kGuard + dst_align;
                CHECK(hombre_test_memcpy(ours_p, src_p, len) == ours_p);
                CHECK(std::memcpy(lib_p, src_p, len) == lib_p);
                CHECK(ours == lib);
                CHECK(src == src_before);
                const int values[] = {0, 0x3C, 0x1FF};
                for (const int value : values) {
                    CHECK(hombre_test_memset(ours_p, value, len) == ours_p);
                    CHECK(std::memset(lib_p, value, len) == lib_p);
                    CHECK(ours == lib);
                    CHECK(src == src_before);
                }
            }
        }
    }
}

void move_matches_libc_for_overlaps_and_alignments() {
    constexpr usize kSize = kGuard * 2 + 400;
    constexpr usize kBase = kGuard + 130;
    constexpr usize kDistances[] = {0, 1, 2, 3, 7, 8, 9, 15, 16, 31, 64, 120};
    std::vector<u8> base(kSize);
    for (usize i = 0; i < base.size(); ++i) {
        base[i] = pattern(i);
    }
    for (u32 align = 0; align < 8; ++align) {
        const usize src_at = kBase + align;
        for (usize distance : kDistances) {
            for (usize len = 0; len <= kMaxLen; ++len) {
                for (int direction = -1; direction <= 1; direction += 2) {
                    const usize dest_at =
                        direction < 0 ? src_at - distance : src_at + distance;
                    std::vector<u8> ours = base;
                    std::vector<u8> lib = base;
                    u8* ours_d = ours.data() + dest_at;
                    u8* lib_d = lib.data() + dest_at;
                    CHECK(hombre_test_memmove(ours_d, ours.data() + src_at, len) == ours_d);
                    CHECK(std::memmove(lib_d, lib.data() + src_at, len) == lib_d);
                    CHECK(ours == lib);
                }
            }
        }
    }
}

void compare_matches_libc_at_every_length_and_alignment() {
    const usize kBytes = kGuard * 2 + kMaxLen + 8;
    for (u32 x_align = 0; x_align < 8; ++x_align) {
        for (u32 y_align = 0; y_align < 8; ++y_align) {
            for (usize len = 0; len <= kMaxLen; ++len) {
                // Guards differ on either side: reading past len would not
                // compare equal.
                std::vector<u8> x(kBytes, 0x00);
                std::vector<u8> y(kBytes, 0xFF);
                for (usize i = 0; i < len; ++i) {
                    const u8 v = pattern(i);
                    x[kGuard + x_align + i] = v;
                    y[kGuard + y_align + i] = v;
                }
                const u8* xp = x.data() + kGuard + x_align;
                const u8* yp = y.data() + kGuard + y_align;
                CHECK_EQ(hombre_test_memcmp(xp, yp, len), 0);
                CHECK_EQ(std::memcmp(xp, yp, len), 0);
                if (len != 0) {
                    const usize at = len / 2;
                    u8& changed = y[kGuard + y_align + at];
                    const u8 old = changed;
                    changed = static_cast<u8>(old + 1);
                    CHECK_EQ(sign_of(hombre_test_memcmp(xp, yp, len)),
                             sign_of(std::memcmp(xp, yp, len)));
                    changed = old;
                }
            }
        }
    }
}

void compare_signs_follow_the_first_differing_byte_in_a_chunk() {
    for (usize byte = 0; byte < 8; ++byte) {
        u8 x[8];
        u8 y[8];
        for (usize i = 0; i < 8; ++i) {
            x[i] = i < byte ? 0x55 : 0x20;
            y[i] = x[i];
        }
        x[byte] = 0x01;
        y[byte] = 0x02;
        for (usize i = byte + 1; i < 8; ++i) {
            x[i] = 0xFF;
            y[i] = 0x00;
        }
        CHECK(hombre_test_memcmp(x, y, 8) < 0);
        CHECK(std::memcmp(x, y, 8) < 0);
        x[byte] = 0x02;
        y[byte] = 0x01;
        for (usize i = byte + 1; i < 8; ++i) {
            x[i] = 0x00;
            y[i] = 0xFF;
        }
        CHECK(hombre_test_memcmp(x, y, 8) > 0);
        CHECK(std::memcmp(x, y, 8) > 0);
    }
}

}

int main() {
    copy_and_set_match_libc_at_every_length_and_alignment();
    move_matches_libc_for_overlaps_and_alignments();
    compare_matches_libc_at_every_length_and_alignment();
    compare_signs_follow_the_first_differing_byte_in_a_chunk();
    return check::finish("test_mem");
}
