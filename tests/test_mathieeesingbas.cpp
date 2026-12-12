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

// mathieeesingbas.library against the host's own binary32 arithmetic.

#include "libs/mathieeesingbas_library/mathieeesingbas_library.hpp"
#include "check.hpp"
#include "exec_rig.hpp"

#include <bit>
#include <cmath>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

MathIeeeSingBasLibrary g_math;

constexpr u32 kNaNBits = 0x7FC00000u;
constexpr u32 kSignBit = 0x80000000u;

// 0, -0, 1, -1, 0.5, 1.5, 2.5, -2.5, FLT_MAX, FLT_MIN, the smallest and the
// largest denormal, both infinities and a NaN.
constexpr u32 kTable[] = {
    0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x3F000000u,
    0x3FC00000u, 0x40200000u, 0xC0200000u, 0x7F7FFFFFu, 0x00800000u,
    0x00000001u, 0x007FFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u,
};

bool is_nan_bits(u32 bits) {
    return (bits & 0x7F800000u) == 0x7F800000u && (bits & 0x007FFFFFu) != 0;
}

u32 call(Rig& r, u32 lvo) {
    CHECK_EQ(r.call(g_math.base(), lvo), ExitReason::Halt);
    return r.cpu().d[0];
}

u32 unary(Rig& r, u32 lvo, u32 value) {
    r.cpu().d[0] = value;
    return call(r, lvo);
}

u32 binary(Rig& r, u32 lvo, u32 first, u32 second) {
    r.cpu().d[0] = first;
    r.cpu().d[1] = second;
    return call(r, lvo);
}

float as_float(u32 bits) { return std::bit_cast<float>(bits); }

u32 as_bits(float value) { return std::bit_cast<u32>(value); }

u32 host_binary(u32 lvo, u32 a, u32 b) {
    const float x = as_float(a);
    const float y = as_float(b);
    switch (lvo) {
    case mathieeesingbas_lvo::IEEESPAdd:
        return as_bits(x + y);
    case mathieeesingbas_lvo::IEEESPSub:
        return as_bits(x - y);
    case mathieeesingbas_lvo::IEEESPMul:
        return as_bits(x * y);
    default:
        return as_bits(x / y);
    }
}

i32 host_compare(u32 a, u32 b) {
    const float x = as_float(a);
    const float y = as_float(b);
    if (std::isnan(x) || std::isnan(y)) {
        return 1;
    }
    return x < y ? -1 : x > y ? 1 : 0;
}

u32 host_fix(u32 bits) {
    const double x = as_float(bits);
    if (std::isnan(x)) {
        return 0x7FFFFFFFu;
    }
    if (x > 2147483647.0) {
        return 0x7FFFFFFFu;
    }
    if (x < -2147483648.0) {
        return 0x80000000u;
    }
    return static_cast<u32>(static_cast<i32>(x));
}

// A NaN result is only required to be a NaN: its sign and payload are not.
void check_result(u32 got, u32 want) {
    CHECK(is_nan_bits(want) ? is_nan_bits(got) : got == want);
}

void check_compare(Rig& r, u32 got, i32 want) {
    CHECK_EQ(got, static_cast<u32>(want));
    const u16 sr = r.cpu().sr;
    CHECK_EQ(sr & 0x0C, want < 0 ? 0x08 : want == 0 ? 0x04 : 0);
    CHECK_EQ(sr & 0x03, 0);
}

void open_library_finds_the_native() {
    Rig r;
    CHECK(g_math.init(r.m, g_exec));
    r.m.cpu.a[1] = r.str(kData, "mathieeesingbas.library");
    r.m.cpu.d[0] = 0;
    CHECK_EQ(r.call(r.base(), exec_lvo::OpenLibrary), ExitReason::Halt);
    const u32 base = r.cpu().d[0];
    CHECK_EQ(base, g_math.base());
    CHECK_EQ(r.get16(base + LIB_VERSION), kHombreLibVersion);
    r.m.cpu.a[1] = base;
    CHECK_EQ(r.call(r.base(), exec_lvo::CloseLibrary), ExitReason::Halt);
}

void fixed_values_match_the_host() {
    Rig r;
    CHECK(g_math.init(r.m, g_exec));
    const u32 binary_ops[] = {mathieeesingbas_lvo::IEEESPAdd, mathieeesingbas_lvo::IEEESPSub,
                              mathieeesingbas_lvo::IEEESPMul, mathieeesingbas_lvo::IEEESPDiv};
    for (u32 bits : kTable) {
        CHECK_EQ(unary(r, mathieeesingbas_lvo::IEEESPAbs, bits), bits & 0x7FFFFFFFu);
        CHECK_EQ(unary(r, mathieeesingbas_lvo::IEEESPNeg, bits), bits ^ kSignBit);
        CHECK_EQ(unary(r, mathieeesingbas_lvo::IEEESPFix, bits), host_fix(bits));
        check_result(unary(r, mathieeesingbas_lvo::IEEESPFloor, bits),
                     as_bits(std::floor(as_float(bits))));
        check_result(unary(r, mathieeesingbas_lvo::IEEESPCeil, bits),
                     as_bits(std::ceil(as_float(bits))));
    }
    for (u32 a : kTable) {
        for (u32 b : kTable) {
            for (u32 lvo : binary_ops) {
                check_result(binary(r, lvo, a, b), host_binary(lvo, a, b));
            }
            check_compare(r, binary(r, mathieeesingbas_lvo::IEEESPCmp, a, b), host_compare(a, b));
        }
        check_compare(r, unary(r, mathieeesingbas_lvo::IEEESPTst, a), host_compare(a, 0));
    }
}

void random_pairs_match_the_host() {
    Rig r;
    CHECK(g_math.init(r.m, g_exec));
    const u32 binary_ops[] = {mathieeesingbas_lvo::IEEESPAdd, mathieeesingbas_lvo::IEEESPSub,
                              mathieeesingbas_lvo::IEEESPMul, mathieeesingbas_lvo::IEEESPDiv};
    u32 state = 0x2545F491u;
    const auto next = [&state]() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };
    for (u32 i = 0; i < 200000; ++i) {
        const u32 a = next();
        const u32 b = next();
        for (u32 lvo : binary_ops) {
            check_result(binary(r, lvo, a, b), host_binary(lvo, a, b));
        }
    }
}

void flo_to_float_rounds_to_nearest_even() {
    Rig r;
    CHECK(g_math.init(r.m, g_exec));
    const u32 flt = mathieeesingbas_lvo::IEEESPFlt;
    const auto verify = [&r, flt](u32 bits) {
        const u32 want = as_bits(static_cast<float>(std::bit_cast<i32>(bits)));
        CHECK_EQ(unary(r, flt, bits), want);
    };
    verify(0);
    for (u32 exponent = 0; exponent < 31; ++exponent) {
        const u32 power = 1u << exponent;
        for (u32 neighbour : {power - 1, power, power + 1}) {
            verify(neighbour);
            verify(0u - neighbour);
        }
    }
    verify(16777217u);
    verify(2147483647u);
    verify(2147483648u);  // -2147483648
}

void fix_truncates_toward_zero() {
    Rig r;
    CHECK(g_math.init(r.m, g_exec));
    const u32 fix = mathieeesingbas_lvo::IEEESPFix;
    CHECK_EQ(unary(r, fix, 0x4039999Au), 2u);
    CHECK_EQ(unary(r, fix, 0xC039999Au), 0xFFFFFFFEu);
    CHECK_EQ(unary(r, fix, 0xBF000000u), 0u);
    CHECK_EQ(unary(r, fix, as_bits(3000000000.0f)), 0x7FFFFFFFu);
    CHECK_EQ(unary(r, fix, as_bits(-3000000000.0f)), 0x80000000u);
    CHECK_EQ(unary(r, fix, 0xCF000000u), 0x80000000u);
    CHECK_EQ(unary(r, fix, kNaNBits), 0x7FFFFFFFu);
}

void floor_and_ceil_are_integral() {
    Rig r;
    CHECK(g_math.init(r.m, g_exec));
    const auto verify = [&r](u32 bits) {
        const float x = as_float(bits);
        check_result(unary(r, mathieeesingbas_lvo::IEEESPFloor, bits), as_bits(std::floor(x)));
        check_result(unary(r, mathieeesingbas_lvo::IEEESPCeil, bits), as_bits(std::ceil(x)));
    };
    for (u32 bits : kTable) {
        verify(bits);
    }
    u32 state = 0x9E3779B9u;
    for (u32 i = 0; i < 10000; ++i) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        verify(state);
    }
    // The sign of a zero result is the sign it came from.
    CHECK_EQ(unary(r, mathieeesingbas_lvo::IEEESPFloor, 0xBF000000u), 0xBF800000u);
    CHECK_EQ(unary(r, mathieeesingbas_lvo::IEEESPCeil, 0xBF000000u), 0x80000000u);
}

void compare_orders_the_operands() {
    Rig r;
    CHECK(g_math.init(r.m, g_exec));
    const u32 cmp = mathieeesingbas_lvo::IEEESPCmp;
    const u32 tst = mathieeesingbas_lvo::IEEESPTst;

    // Every call leaves X as it found it and clears V and C.
    r.cpu().sr = 0x0013;
    check_compare(r, binary(r, cmp, 0x3F800000u, 0x40000000u), -1);
    CHECK_EQ(r.cpu().sr & 0x18, 0x18);
    r.cpu().sr = 0x0013;
    check_compare(r, binary(r, cmp, 0x40000000u, 0x3F800000u), 1);
    CHECK_EQ(r.cpu().sr & 0x18, 0x10);
    r.cpu().sr = 0x0013;
    check_compare(r, binary(r, cmp, 0x80000000u, 0x00000000u), 0);
    CHECK_EQ(r.cpu().sr & 0x18, 0x10);
    r.cpu().sr = 0x0013;
    check_compare(r, binary(r, cmp, kNaNBits, 0x3F800000u), 1);
    CHECK_EQ(r.cpu().sr & 0x18, 0x10);

    r.cpu().sr = 0x0013;
    check_compare(r, unary(r, tst, 0xBF800000u), -1);
    CHECK_EQ(r.cpu().sr & 0x18, 0x18);
    r.cpu().sr = 0x0013;
    check_compare(r, unary(r, tst, 0x00000000u), 0);
    CHECK_EQ(r.cpu().sr & 0x18, 0x10);
    r.cpu().sr = 0x0013;
    check_compare(r, unary(r, tst, 0x80000000u), 0);
    CHECK_EQ(r.cpu().sr & 0x18, 0x10);
    r.cpu().sr = 0x0013;
    check_compare(r, unary(r, tst, kNaNBits), 1);
    CHECK_EQ(r.cpu().sr & 0x18, 0x10);
}

}

int main() {
    open_library_finds_the_native();
    fixed_values_match_the_host();
    random_pairs_match_the_host();
    flo_to_float_rounds_to_nearest_even();
    fix_truncates_toward_zero();
    floor_and_ceil_are_integral();
    compare_orders_the_operands();
    return check::finish("test_mathieeesingbas");
}
