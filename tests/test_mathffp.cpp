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

// mathffp.library against the results the 3.1 ROM gives.

#include "libs/mathffp_library/mathffp_library.hpp"
#include "check.hpp"
#include "exec_rig.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

MathFfpLibrary g_mathffp;

struct Pair {
    u32 input;
    u32 expected;
};

struct Two {
    u32 first;
    u32 second;
    u32 expected;
};

u32 call(Rig& r, u32 lvo) {
    CHECK_EQ(r.call(g_mathffp.base(), lvo), ExitReason::Halt);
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

void check_unary(Rig& r, u32 lvo, const Pair* table, u32 count) {
    for (u32 i = 0; i < count; ++i) {
        CHECK_EQ(unary(r, lvo, table[i].input), table[i].expected);
    }
}

void check_binary(Rig& r, u32 lvo, const Two* table, u32 count) {
    for (u32 i = 0; i < count; ++i) {
        CHECK_EQ(binary(r, lvo, table[i].first, table[i].second), table[i].expected);
    }
}

void open_library_finds_the_native() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    r.m.cpu.a[1] = r.str(kData, "mathffp.library");
    r.m.cpu.d[0] = 0;
    CHECK_EQ(r.call(r.base(), exec_lvo::OpenLibrary), ExitReason::Halt);
    const u32 base = r.cpu().d[0];
    CHECK_EQ(base, g_mathffp.base());
    CHECK_EQ(r.get16(base + LIB_VERSION), kHombreLibVersion);
    r.m.cpu.a[1] = base;
    CHECK_EQ(r.call(r.base(), exec_lvo::CloseLibrary), ExitReason::Halt);
}

void fix_converts_to_a_long() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    constexpr Pair kTable[] = {
        {0x80000041u, 0x00000001u}, {0x800000C1u, 0xFFFFFFFFu}, {0x80000040u, 0x00000000u},
        {0x800000C0u, 0x00000000u}, {0xC0000041u, 0x00000001u}, {0xA0000042u, 0x00000002u},
        {0xA00000C2u, 0xFFFFFFFEu}, {0xFFFFFF7Fu, 0x7FFFFFFFu}, {0xFFFFFFFFu, 0x80000000u},
        {0x80000060u, 0x7FFFFFFFu}, {0x8000005Fu, 0x40000000u}, {0xFFFFFF5Fu, 0x7FFFFF80u},
        {0xFFFFFFDFu, 0x80000080u}, {0x800000E0u, 0x80000000u}, {0xFFFFFF58u, 0x00FFFFFFu},
        {0x00000000u, 0x00000000u},
    };
    check_unary(r, mathffp_lvo::SPFix, kTable, sizeof(kTable) / sizeof(kTable[0]));
}

void flt_converts_from_a_long() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    constexpr Pair kTable[] = {
        {0x00000001u, 0x80000041u}, {0x80000041u, 0xFFFFFFDFu}, {0x800000C1u, 0xFFFFFEDFu},
        {0xC0000041u, 0xFFFFFFDEu}, {0xFFFFFF7Fu, 0x810000C8u}, {0xFFFFFFFFu, 0x800000C1u},
        {0x00000041u, 0x82000047u}, {0x00000080u, 0x80000048u}, {0x12345641u, 0x91A2B25Du},
        {0x99999A42u, 0xCCCCCBDFu}, {0x00000000u, 0x00000000u},
    };
    check_unary(r, mathffp_lvo::SPFlt, kTable, sizeof(kTable) / sizeof(kTable[0]));
}

void floor_and_ceil_round_to_a_whole() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    struct Whole {
        u32 input;
        u32 floor;
        u32 ceil;
    };
    constexpr Whole kTable[] = {
        {0x80000041u, 0x80000041u, 0x80000041u}, {0x80000040u, 0x00000000u, 0x80000041u},
        {0x800000C0u, 0x800000C1u, 0x00000000u}, {0xC0000041u, 0x80000041u, 0x80000042u},
        {0xA0000042u, 0x80000042u, 0xC0000042u}, {0xA00000C2u, 0xC00000C2u, 0x800000C2u},
        {0xFFFFFF41u, 0x80000041u, 0x80000042u}, {0x99999A42u, 0x80000042u, 0xC0000042u},
        {0xC00000C0u, 0x800000C1u, 0x00000000u}, {0x80000058u, 0x80000058u, 0x80000058u},
    };
    for (const Whole& w : kTable) {
        CHECK_EQ(unary(r, mathffp_lvo::SPFloor, w.input), w.floor);
        CHECK_EQ(unary(r, mathffp_lvo::SPCeil, w.input), w.ceil);
    }
}

void add_sums_the_two() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    constexpr Two kTable[] = {
        {0x80000041u, 0x80000041u, 0x80000042u}, {0xFFFFFF41u, 0x80000041u, 0xBFFFFF42u},
        {0x80000059u, 0x80000041u, 0x80000059u}, {0x80000058u, 0x80000040u, 0x80000058u},
        {0xFFFFFF41u, 0xA00000C2u, 0x800004C0u}, {0x80000058u, 0xA00000C2u, 0xFFFFFC57u},
        {0xFFFFFF41u, 0xA0000042u, 0x90000043u}, {0x80000058u, 0xC0000041u, 0x80000258u},
        {0x80000058u, 0xA0000042u, 0x80000358u}, {0xFFFFFF58u, 0xA0000042u, 0x80000159u},
        {0xFFFFFF5Fu, 0x80000060u, 0x80000061u}, {0x99999A42u, 0xFFFFFF41u, 0x8CCCCD43u},
    };
    check_binary(r, mathffp_lvo::SPAdd, kTable, sizeof(kTable) / sizeof(kTable[0]));
}

void sub_takes_the_second_away() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    constexpr Two kTable[] = {
        {0x80000058u, 0xC0000041u, 0xFFFFFE57u}, {0xFFFFFF41u, 0xA0000042u, 0x800004C0u},
        {0x800000C1u, 0xFFFFFF41u, 0xBFFFFFC2u}, {0xA0000042u, 0xFFFFFF41u, 0x80000440u},
        {0x80000059u, 0x80000041u, 0x80000059u}, {0xC0000040u, 0x80000058u, 0x800000D8u},
    };
    check_binary(r, mathffp_lvo::SPSub, kTable, sizeof(kTable) / sizeof(kTable[0]));
}

void mul_multiplies_the_two() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    constexpr Two kTable[] = {
        {0xC0000041u, 0x80000042u, 0xC0000042u}, {0x8000007Fu, 0x80000041u, 0xFFFFFF7Fu},
        {0x8000007Fu, 0x800000C1u, 0xFFFFFFFFu}, {0x80000001u, 0x80000040u, 0x00000000u},
        {0x80000081u, 0x80000040u, 0x80000080u}, {0x80000060u, 0x80000060u, 0xFFFFFF7Fu},
        {0x800000E0u, 0x80000060u, 0xFFFFFFFFu},
    };
    check_binary(r, mathffp_lvo::SPMul, kTable, sizeof(kTable) / sizeof(kTable[0]));
}

void div_divides_the_two() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    constexpr Two kTable[] = {
        {0x80000041u, 0x80000041u, 0x80000041u}, {0x80000001u, 0xC0000041u, 0x00000000u},
        {0x800000C1u, 0x80000001u, 0xFFFFFFFFu}, {0x800000C1u, 0x80000081u, 0xFFFFFF7Fu},
        {0x80000001u, 0x80000042u, 0x00000000u}, {0x80000081u, 0xC0000041u, 0xAAAAAB80u},
        {0x80000081u, 0xFFFFFF41u, 0x80000180u}, {0x80000041u, 0x00000000u, 0xFFFFFF7Fu},
        {0x800000C1u, 0x00000000u, 0xFFFFFFFFu},
    };
    check_binary(r, mathffp_lvo::SPDiv, kTable, sizeof(kTable) / sizeof(kTable[0]));
}

void abs_and_neg_change_the_sign() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    CHECK_EQ(unary(r, mathffp_lvo::SPAbs, 0x800000C1u), 0x80000041u);
    CHECK_EQ(unary(r, mathffp_lvo::SPNeg, 0x80000041u), 0x800000C1u);
    CHECK_EQ(unary(r, mathffp_lvo::SPNeg, 0x00000000u), 0x00000000u);
}

// SPCmp leaves the first number in D1 and the second in D0, and the condition
// codes are those of D0 against D1, the other way round from the result.
void cmp_orders_the_two() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    const u32 cmp = mathffp_lvo::SPCmp;
    CHECK_EQ(binary(r, cmp, 0x80000041u, 0x80000042u), 0x00000001u);
    CHECK_EQ(r.cpu().sr & 0xF, 0x8);
    CHECK_EQ(binary(r, cmp, 0x80000042u, 0x80000041u), 0xFFFFFFFFu);
    CHECK_EQ(r.cpu().sr & 0xF, 0x0);
    CHECK_EQ(binary(r, cmp, 0x80000041u, 0x80000041u), 0x00000000u);
    CHECK_EQ(r.cpu().sr & 0xF, 0x4);
}

// SPTst takes its number in D1.
void tst_tells_the_sign() {
    Rig r;
    CHECK(g_mathffp.init(r.m, g_exec));
    const u32 tst = mathffp_lvo::SPTst;
    r.cpu().d[1] = 0x80000041u;
    CHECK_EQ(call(r, tst), 0x00000001u);
    CHECK_EQ(r.cpu().sr & 0xF, 0x0);
    r.cpu().d[1] = 0x800000C1u;
    CHECK_EQ(call(r, tst), 0xFFFFFFFFu);
    CHECK_EQ(r.cpu().sr & 0xF, 0x8);
    r.cpu().d[1] = 0x00000000u;
    CHECK_EQ(call(r, tst), 0x00000000u);
    CHECK_EQ(r.cpu().sr & 0xF, 0x4);
}

}  // namespace

int main() {
    open_library_finds_the_native();
    fix_converts_to_a_long();
    flt_converts_from_a_long();
    floor_and_ceil_round_to_a_whole();
    add_sums_the_two();
    sub_takes_the_second_away();
    mul_multiplies_the_two();
    div_divides_the_two();
    abs_and_neg_change_the_sign();
    cmp_orders_the_two();
    tst_tells_the_sign();
    return check::finish("test_mathffp");
}
