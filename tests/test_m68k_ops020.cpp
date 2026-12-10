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
#include "m68k_ops020.hpp"

using namespace hombre;
using namespace hombre::m68k;

namespace {

// X is set in every case, as the low five bits of SR hold it.
constexpr u32 kX = 0x10;
// X N Z V from the table, with C only ever cleared.
constexpr u32 kXZ = 0x14;
constexpr u32 kXZV = 0x16;
constexpr u32 kXN = 0x18;
constexpr u32 kXNV = 0x1A;
constexpr u32 kXV = 0x12;
constexpr u32 kXNZV = 0x1E;

struct MulCase {
    u32 multiplicand;
    u32 multiplier;
    bool is_signed;
    bool wide;
    u32 low;
    u32 high;
    u32 ccr;
};

void mul_long_matches_the_manual() {
    const MulCase cases[] = {
        {0x10000, 0x10000, false, false, 0, 0, kXV},
        {1, 0xFFFFFFFF, false, false, 0xFFFFFFFF, 0, kX},
        {0xFFFFFFFF, 0xFFFFFFFF, false, true, 0x00000001, 0xFFFFFFFE, kXN},
        {0xFFFFFFFF, 0xFFFFFFFF, true, true, 1, 0, kX},
        {0xFFFFFFFE, 3, true, false, 0xFFFFFFFA, 0, kXN},
        {0x7FFFFFFF, 2, true, false, 0xFFFFFFFE, 0, kXV},
        {0x80000000, 0xFFFFFFFF, true, false, 0x80000000, 0, kXV},
        {0, 0x12345678, false, true, 0, 0, kXZ},
    };
    for (const MulCase& c : cases) {
        const MulLong r = mul_long(c.multiplicand, c.multiplier, c.is_signed, c.wide, kX);
        CHECK_EQ(r.low, c.low);
        if (c.wide) {
            CHECK_EQ(r.high, c.high);
        }
        CHECK_EQ(r.ccr, c.ccr);
    }
}

struct DivCase {
    u32 divisor;
    u32 low;
    u32 high;
    bool is_signed;
    bool wide;
    bool zero;
    bool overflow;
    u32 quotient;
    u32 remainder;
    u32 ccr;
};

void div_long_matches_the_manual() {
    // Every flag is set on the way in, so what a result keeps is visible.
    constexpr u32 kAll = 0x1F;
    const DivCase cases[] = {
        {7, 100, 0, false, false, false, false, 14, 2, kX},
        {7, 0xFFFFFF9C, 0, true, false, false, false, 0xFFFFFFF2, 0xFFFFFFFE, kXN},
        {0xFFFFFFFF, 0x80000000, 0, true, false, false, true, 0, 0, kXNZV},
        {2, 0, 1, false, true, false, false, 0x80000000, 0, kXN},
        {1, 0, 1, false, true, false, true, 0, 0, kXNZV},
        {4, 0xFFFFFFF0, 0xFFFFFFFF, true, true, false, false, 0xFFFFFFFC, 0, kXN},
        {1, 0, 1, true, true, false, true, 0, 0, kXNZV},
        {0, 5, 0, false, false, true, false, 0, 0, kX},
        {3, 0, 0, false, false, false, false, 0, 0, kXZ},
    };
    for (const DivCase& c : cases) {
        const DivLong r =
            div_long(c.divisor, c.low, c.high, c.is_signed, c.wide, kAll);
        CHECK_EQ(r.zero, c.zero);
        CHECK_EQ(r.overflow, c.overflow);
        CHECK_EQ(r.quotient, c.quotient);
        CHECK_EQ(r.remainder, c.remainder);
        CHECK_EQ(r.ccr, c.ccr);
    }
}

struct BoundsCase {
    u32 value;
    u32 lower;
    u32 upper;
    Size size;
    bool address;
    bool out;
    bool zero;
};

void check_bounds_matches_the_manual() {
    const BoundsCase cases[] = {
        {0x15, 0x10, 0x20, Size::Byte, false, false, false},
        {0xAB10, 0x10, 0x20, Size::Byte, false, false, true},
        {0x21, 0x10, 0x20, Size::Byte, false, true, false},
        {0x0F, 0x10, 0x20, Size::Byte, false, true, false},
        {0x00, 0xFB, 0x05, Size::Byte, false, false, false},
        {0xFB, 0xFB, 0x05, Size::Byte, false, false, true},
        {0x06, 0xFB, 0x05, Size::Byte, false, true, false},
        {0xFA, 0xFB, 0x05, Size::Byte, false, true, false},
        {0x80, 0xFB, 0x05, Size::Byte, false, true, false},
        {0xFFFFFFF8, 0xFFF0, 0x0010, Size::Word, true, false, false},
        {0x0000FFF8, 0xFFF0, 0x0010, Size::Word, true, true, false},
        {0x80000000, 0x1000, 0x2000, Size::Long, false, true, false},
        // Unsigned ranges.
        {0x80, 0x10, 0xF0, Size::Byte, false, false, false},
        {0x08, 0x10, 0xF0, Size::Byte, false, true, false},
        {0xF8, 0x10, 0xF0, Size::Byte, false, true, false},
        {0x80000000, 0x70000000, 0x90000000, Size::Long, false, false, false},
    };
    for (const BoundsCase& c : cases) {
        const Bounds r = check_bounds(c.value, c.lower, c.upper, c.size, c.address, 0);
        CHECK_EQ(r.out, c.out);
        CHECK_EQ(r.ccr, (c.zero ? kCcrZBit : 0u) | (c.out ? kCcrCBit : 0u));
    }
}

void pack_and_unpack() {
    CHECK_EQ(pack_bcd(0x3132, 0), 0x12u);
    CHECK_EQ(pack_bcd(0x3132, 0xCFD0), 0x12u);
    CHECK_EQ(pack_bcd(0x0304, 0), 0x34u);
    CHECK_EQ(unpack_bcd(0x12, 0x3030), 0x3132u);
    CHECK_EQ(unpack_bcd(0x9A, 0), 0x090Au);
}

}

int main() {
    mul_long_matches_the_manual();
    div_long_matches_the_manual();
    check_bounds_matches_the_manual();
    pack_and_unpack();
    return check::finish("test_m68k_ops020");
}
