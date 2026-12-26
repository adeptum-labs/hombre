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

#include "fpu_functions.hpp"

// The functions are worked out with numbers of 128 bits, whose operations
// here are each within about a unit in the last place: enough for the 64 bits
// of a result to be the rounded ones but for the rarest of arguments. Where
// an addition or a product loses bits the lowest one is set, so that a result
// next to a number that can be stored still rounds as the mode says.

namespace hombre::m68k::fpu {

namespace {

constexpr Exact constant(i32 exponent, u64 high, u64 low) {
    return Exact{false, exponent, static_cast<u128>(high) << 64 | low};
}

constexpr Exact kPi = constant(1, 0xC90FDAA22168C234, 0xC4C6628B80DC1CD1);  // pi
constexpr Exact kHalfPi = constant(0, 0xC90FDAA22168C234, 0xC4C6628B80DC1CD1);  // pi / 2
constexpr Exact kE = constant(1, 0xADF85458A2BB4A9A, 0xAFDC5620273D3CF2);  // e
constexpr Exact kLn2 = constant(-1, 0xB17217F7D1CF79AB, 0xC9E3B39803F2F6AF);  // ln 2
constexpr Exact kLn10 = constant(1, 0x935D8DDDAAA8AC16, 0xEA56D62B82D30A29);  // ln 10
constexpr Exact kLog10Of2 = constant(-2, 0x9A209A84FBCFF798, 0x8F8959AC0B7C9178);  // log10 2
constexpr Exact kLog2OfE = constant(0, 0xB8AA3B295C17F0BB, 0xBE87FED0691D3E89);  // log2 e
constexpr Exact kLog10OfE = constant(-2, 0xDE5BD8A937287195, 0x355BAAAFAD33DC32);  // log10 e
constexpr Exact kLog2Of10 = constant(1, 0xD49A784BCD1B8AFE, 0x492BF6FF4DAFDB4D);  // log2 10
constexpr Exact kOne = constant(0, kIntegerBit, 0);
constexpr Exact kTwo = constant(1, kIntegerBit, 0);

// The arc tangents of 1/8, 2/8 to 8/8.
constexpr Exact kArcTangents[8] = {
    constant(-4, 0xFEADD4D5617B6E32, 0xC897989F3E888EF8),
    constant(-3, 0xFADBAFC96406EB15, 0x6DC79EF5F7A217E6),
    constant(-2, 0xB7B0CA0F26F78473, 0x8AA32122DCFE4483),
    constant(-2, 0xED63382B0DDA7B45, 0x6FE445ECBC3A8D03),
    constant(-1, 0x8F005D5EF7F59F9B, 0x5C835E1665C43748),
    constant(-1, 0xA4BC7D1934F70924, 0x19A87F2A457DAC9F),
    constant(-1, 0xB8053E2BC2319E73, 0xCB2DA55210A4443D),
    constant(-1, 0xC90FDAA22168C234, 0xC4C6628B80DC1CD1),
};

// 2 / pi: the bits after the binary point, enough for the largest argument.
constexpr u64 kTwoOverPi[] = {
    0xA2F9836E4E441529, 0xFC2757D1F534DDC0, 0xDB6295993C439041, 0xFE5163ABDEBBC561,
    0xB7246E3A424DD2E0, 0x06492EEA09D1921C, 0xFE1DEB1CB129A73E, 0xE88235F52EBB4484,
    0xE99C7026B45F7E41, 0x3991D639835339F4, 0x9C845F8BBDF9283B, 0x1FF897FFDE05980F,
    0xEF2F118B5A0A6D1F, 0x6D367ECF27CB09B7, 0x4F463F669E5FEA2D, 0x7527BAC7EBE5F17B,
    0x3D0739F78A5292EA, 0x6BFB5FB11F8D5D08, 0x56033046FC7B6BAB, 0xF0CFBC209AF4361D,
    0xA9E391615EE61B08, 0x6599855F14A06840, 0x8DFFD8804D732731, 0x06061556CA73A8C9,
    0x60E27BC08C6B47C4, 0x19C367CDDCE8092A, 0x8359C4768B961CA6, 0xDDAF44D15719053E,
    0xA5FF07053F7E33E8, 0x32C2DE4F98327DBB, 0xC33D26EF6B1E5EF8, 0x9F3A1F35CAF27F1D,
    0x87F121907C7C246A, 0xFA6ED5772D30433B, 0x15C614B59D19C3C2, 0xC4AD414D2C5D000C,
    0x467D862D71E39AC6, 0x9B0062337CD2B497, 0xA7B4D55537F63ED7, 0x1810A3FC764D2A9D,
    0x64ABD770F87C6357, 0xB07AE715175649C0, 0xD9D63B3884A7CB23, 0x24778AD623545AB9,
    0x1F001B0AF1DFCE19, 0xFF319F6A1E666157, 0x9947FBACD87F7EB7, 0x652289E83260BFE6,
    0xCDC4EF09366CD43F, 0x5DD7DE16DE3B5892, 0x9BDE2822D2E88628, 0x4D58E232CAC616E3,
    0x08CB7DE050C017A7, 0x1DF35BE01834132E, 0x6212830148835B8E, 0xF57FB0ADF2E91E43,
    0x4A48D36710D8DDAA, 0x425FAECE616AA428, 0x0AB499D3F2A6067F, 0x775C83C2A3883C61,
    0x78738A5A8CAFBDD7, 0x6F63A62DCBBFF4EF, 0x818D67C12645CA55, 0x36D9CAD2A8288D61,
    0xC277C9121426049B, 0x4612C459C444C5C8, 0x91B24DF31700AD43, 0xD4E5492910D5FDFC,
    0xBE00CC941EEECE70, 0xF53E1380F1ECC3E7, 0xB328F8C79405933E, 0x71C1B3092EF3450B,
    0x9C12887B20AB9FB5, 0x2EC292472F327B6D, 0x550C90A7721FE76B, 0x96CB314A1679E279,
    0x4189DFF49794E884, 0xE6E29731996BED88, 0x365F5F0EFDBBB49A, 0x486CA46742727132,
    0x5D8DB8159F09E5BC, 0x25318D3974F71C05, 0x30010C0D68084B58, 0xEE2C90AA4702E774,
    0x24D6BDA67DF77248, 0x6EEF169FA6948EF6, 0x91B45153D1F20ACF, 0x3398207E4BF56863,
    0xB25F3EDD035D407F, 0x8985295255C06437, 0x10D86D324832754C, 0x5BD4714E6E5445C1,
    0x090B69F52AD56614, 0x9D072750045DDB3B, 0xB4C576EA17F9877D, 0x6B49BA271D296996,
    0xACCCC65414AD6AE2, 0x9089D98850722CBE, 0xA4049407777030F3, 0x27FC00A871EA49C2,
    0x663DE06483DD9797, 0x3FA3FD94438C860D, 0xDE41319D39928C70, 0xDDE7B7173BDF082B,
    0x3715A0805C93805A, 0x921110D8E80FAF80, 0x6C4BFFDB0F903876, 0x185915A562BBCB61,
    0xB989C7BD401004F2, 0xD2277549F6B6EBBB, 0x22DBAA140A2F2689, 0x768364333B091A94,
    0x0EAA3A51C2A31DAE, 0xEDAF12265C4DC26D, 0x9C7A2D9756C0833F, 0x03F6F0098C402B99,
    0x316D07B43915200C, 0x5BC3D8C492F54BAD, 0xC6A5CA4ECD37A736, 0xA9E69492AB6842DD,
    0xDE6319EF8C76528B, 0x6837DBFCABA1AE31, 0x15DFA1AE00DAFB0C, 0x664D64B705ED3065,
    0x29BF56573AFF47B9, 0xF96AF3BE75DF9328, 0x3080ABF68C6615CB, 0x040622FA1DE4D9A4,
    0xB33D8F1B5709CD36, 0xE9424EA4BE13B523, 0x331AAAF0A8654FA5, 0xC1D20F3F0BCD785B,
    0x76F923048B7B7217, 0x8953A6C6E26E6F00, 0xEBEF584A9BB7DAC4, 0xBA66AACFCF761D02,
    0xD12DF1B1C1998C77, 0xADC3DA4886A05DF7, 0xF480C62FF0AC9AEC, 0xDDBC5C3F6DDED01F,
    0xC790B6DB2A3A25A3, 0x9AAF009353AD0457, 0xB6B42D297E804BA7, 0x07DA0EAA76A1597B,
    0x2A12162DB7DCFDE5, 0xFAFEDB89FDBE896C, 0x76E4FCA90670803E, 0x156E85FF87FD073E,
    0x2833676186182AEA, 0xBD4DAFE7B36E6D8F, 0x3967955BBF3148D7, 0x8416DF30432DC735,
    0x6125CE70C9B8CB30, 0xFD6CBFA200A4E46C, 0x05A0DD5A476F21D2, 0x1262845CB9496170,
    0xE0566B0152993755, 0x50B7D51EC4F1335F, 0x6E13E4305DA92E85, 0xC3B21D3632A1A4B7,
    0x08D4B1EA21F716E4, 0x698F77FF2780030C, 0x2D408DA0CD4F99A5, 0x20D3A2B30A5D2F42,
    0xF9B4CBDA11D0BE7D, 0xC1DB9BBD17AB81A2, 0xCA5C6A0817552E55, 0x0027F0147F8607E1,
    0x640B148D4196DEBE, 0x872AFDDAB6256B34, 0x897BFEF3059EBFB9, 0x4F6A68A82A4A5AC4,
    0x4FBCF82D985AD795, 0xC7F48D4D0DA63A20, 0x5F57A4B13F149538, 0x800120CC86DD71B6,
    0xDEC9F560BF11654D, 0x6B0701ACB08CD0C0, 0xB24855510EFB1EC3, 0x72953B06A33540C0,
    0x7BDC06CC45E0FA29, 0x4EC8CAD641F3E8DE, 0x647CD8649B31BED9, 0xC397A4D45877C5E3,
    0x6913DAF03C3ABA46, 0x18465F7555F5BDD2, 0xC6926E5D2EACED44, 0x0E423E1C87C461E9,
    0xFD29F3D6E7CA7C22, 0x35916FC5E0088DD7, 0xFFE26A6EC6FDB0C1, 0x0893745D7CB2AD6B,
    0x9D6ECD7B723E6A11, 0xC6A9CFF7DF7329BA, 0xC9B55100B70DB2E2, 0x24BA74607DE58AD8,
    0x742C150D0C188194, 0x667E162901767A9F, 0xBEFDFDEF4556367E, 0xD913D9ECB9BA8BFC,
    0x97C427A831C36EF1, 0x36C59456A8D8B5A8, 0xB40ECCCF2D891234, 0x576F89562CE3CE99,
    0xB920D6AA5E6B9C2A, 0x3ECC5F114A0BFDFB, 0xF4E16D3B8E2C86E2, 0x84D4E9A9B4FCD1EE,
    0xEFC9352E61392F44, 0x2138C8D91B0AFC81, 0x6A4AFBD81C2F84B4, 0x538C994ECC2254DC,
    0x552AD6C6C096190B, 0xB8701A649569605A, 0x26EE523F0F117F11, 0xB5F4F5CBFC2DBC34,
    0xEEBC34CC5DE8605E, 0xDD9B8E67EF3392B8, 0x17C99B5861BC57E1, 0xC68351103ED84871,
    0xDDDD1C2DA118AF46, 0x2C21D7F359987AD9, 0xC0549EFA864FFC06, 0x56AE79E536228922,
    0xAD38DC9367AAE855, 0x3826829BE7CAA40D, 0x51B133990ED7A948, 0x0569F0B265A7887F,
    0x974C8836D1F9B392, 0x214A827B21CF98DC, 0x9F405547DC3A74E1, 0x42EB67DF9DFE5FD4,
    0x5EA4677B7AACBAA2, 0xF65523882B55BA41, 0x086E59862A218347, 0x39E6E389D49EE540,
    0xFB49E956FFCA0F1C, 0x8A59C52BFA94C5C1, 0xD3CFC50FAE5ADB86, 0xC5476243853B8621,
    0x94792C8761107B4C, 0x2A1A2C8012BF4390, 0x2688893C78E4C4A8, 0x7BDBE5C23AC4EAF4,
    0x268A67F7BF920D2B, 0xA365B1933D0B7CBD, 0xDC51A463DD27DDE1, 0x6919949A9529A828,
    0xCE68B4ED09209F44, 0xCA984E638270237C, 0x7E32B90F8EF5A7E7, 0x561408F1212A9DB5,
    0x4D7E6F5119A5ABF9, 0xB5D6DF8261DD9602, 0x36169F3AC4A1A283, 0x6DED727A8D39A9B8,
    0x825C326B5B2746ED, 0x34007700D255F4FC, 0x4D59018071E0E13F, 0x89B295F364A8F1AE,
    0xA74B38FC4CEAB2BB, 0x47270BABC3A734BA,
};

// --- 128-bit arithmetic ------------------------------------------------

bool is_zero(const Exact& a) {
    return a.mantissa == 0;
}

Exact negate(Exact a) {
    a.negative = !a.negative;
    return a;
}

// a * 2^power.
Exact scale(Exact a, i32 power) {
    a.exponent += power;
    return a;
}

Exact plus(const Exact& a, const Exact& b) {
    if (is_zero(a)) {
        return b;
    }
    if (is_zero(b)) {
        return a;
    }
    const bool a_first =
        a.exponent > b.exponent || (a.exponent == b.exponent && a.mantissa >= b.mantissa);
    const Exact& big = a_first ? a : b;
    const Exact& small = a_first ? b : a;
    const u128 x = shift_right_jam(big.mantissa, 1);
    const u128 y =
        shift_right_jam(small.mantissa, static_cast<u32>(big.exponent - small.exponent) + 1);
    return exact(big.negative, big.exponent + 1, big.negative == small.negative ? x + y : x - y);
}

Exact minus(const Exact& a, const Exact& b) {
    return plus(a, negate(b));
}

Exact times(const Exact& a, const Exact& b) {
    const u64 ah = static_cast<u64>(a.mantissa >> 64);
    const u64 al = static_cast<u64>(a.mantissa);
    const u64 bh = static_cast<u64>(b.mantissa >> 64);
    const u64 bl = static_cast<u64>(b.mantissa);
    const u128 low = static_cast<u128>(al) * bl;
    const u128 left = static_cast<u128>(ah) * bl;
    const u128 right = static_cast<u128>(al) * bh;
    const u128 middle = (low >> 64) + static_cast<u64>(left) + static_cast<u64>(right);
    const u128 high =
        static_cast<u128>(ah) * bh + (left >> 64) + (right >> 64) + (middle >> 64);
    const bool lost = static_cast<u64>(low) != 0 || static_cast<u64>(middle) != 0;
    return exact(a.negative != b.negative, a.exponent + b.exponent + 1, high | (lost ? 1 : 0));
}

Exact over(const Exact& a, u64 divisor) {
    u64 rest = 0;
    const u64 high = divide_wide(0, static_cast<u64>(a.mantissa >> 64), divisor, rest);
    const u64 middle = divide_wide(rest, static_cast<u64>(a.mantissa), divisor, rest);
    const u64 low = divide_wide(rest, 0, divisor, rest);
    // 192 bits of quotient, of which the first may be few.
    const u128 top = static_cast<u128>(high) << 64 | middle;
    if (top == 0) {
        return Exact{a.negative, 0, 0};
    }
    const u32 shift = leading_zeros(top);
    const u128 mantissa = shift == 0 ? top : top << shift | (low >> (64 - shift));
    return Exact{a.negative, a.exponent - static_cast<i32>(shift), mantissa};
}

Exact over(const Exact& a, const Exact& b) {
    // A bit of the quotient at a time; what is left stays below b.
    u128 rest = a.mantissa;
    u128 quotient = 0;
    bool carry = false;
    for (u32 i = 0; i < 128; ++i) {
        quotient <<= 1;
        if (carry || rest >= b.mantissa) {
            rest -= b.mantissa;
            quotient |= 1;
        }
        carry = (rest >> 127) != 0;
        rest <<= 1;
    }
    return exact(a.negative != b.negative, a.exponent - b.exponent,
                 quotient | (rest != 0 || carry ? 1 : 0));
}

// From the 70 bits the unit's own square root gives, one step of Newton's.
Exact root(const Exact& a) {
    const Exact near = square_root(
        Number{Kind::Finite, false, a.exponent, static_cast<u64>(a.mantissa >> 64)});
    return scale(plus(near, over(a, near)), -1);
}

Exact whole(i32 value) {
    const u32 size = value < 0 ? 0u - static_cast<u32>(value) : static_cast<u32>(value);
    return exact(value < 0, 127, size);
}

// The nearest whole number of a value below 2^30.
i32 nearest(const Exact& a) {
    if (a.exponent < -1) {
        return 0;
    }
    const u128 halves = a.mantissa >> (126 - a.exponent);
    const i32 size = static_cast<i32>((halves + 1) >> 1);
    return a.negative ? -size : size;
}

// Whether adding term to sum still changes it.
bool matters(const Exact& term, const Exact& sum) {
    return !is_zero(term) && term.exponent > sum.exponent - 130;
}

// x + sign * x^3 / divisor, for an x so small that the series of the function
// that starts like this has no other term that matters.
constexpr i32 kTiny = -34;
Exact with_cube(const Exact& x, bool add, u64 divisor) {
    const Exact cube = over(times(times(x, x), x), divisor);
    return add ? plus(x, cube) : minus(x, cube);
}

// --- the exponential ---------------------------------------------------

// Beyond these every result is above the largest number or below the
// smallest, whatever is taken from it or added to it.
constexpr i32 kFarExponent = 15;
constexpr Exact kHuge = constant(40000, kIntegerBit, 1);
constexpr Exact kMinute = constant(-40000, kIntegerBit, 1);

// e^x - 1 for |x| below 1.
Exact exp_minus_one_near(const Exact& x) {
    Exact sum = x;
    Exact term = x;
    for (u64 n = 2; matters(term, sum); ++n) {
        term = over(times(term, x), n);
        sum = plus(sum, term);
    }
    return sum;
}

// 2^power * e^r, for |r| of at most about half of ln 2.
Exact exp_reduced(const Exact& r, i32 power) {
    // e^r - 1 of an eighth of r, doubled three times over: (1 + y)^2 - 1.
    Exact y = exp_minus_one_near(scale(r, -3));
    for (u32 i = 0; i < 3; ++i) {
        y = plus(scale(y, 1), times(y, y));
    }
    return scale(plus(kOne, y), power);
}

Exact exp(const Exact& x) {
    if (is_zero(x)) {
        return kOne;
    }
    if (x.exponent >= kFarExponent) {
        return x.negative ? kMinute : kHuge;
    }
    const i32 power = nearest(times(x, kLog2OfE));
    return exp_reduced(minus(x, times(whole(power), kLn2)), power);
}

Exact exp_minus_one(const Exact& x) {
    return x.exponent < -1 ? exp_minus_one_near(x) : minus(exp(x), kOne);
}

// --- the logarithm -----------------------------------------------------

// ln((1 + s) / (1 - s)) = 2 (s + s^3 / 3 + s^5 / 5 ...), for |s| below 1/3.
Exact log_of_ratio(const Exact& s) {
    const Exact square = times(s, s);
    Exact sum = s;
    Exact power = s;
    for (u64 n = 3;; n += 2) {
        power = times(power, square);
        const Exact term = over(power, n);
        if (!matters(term, sum)) {
            return scale(plus(sum, term), 1);
        }
        sum = plus(sum, term);
    }
}

// ln x for a positive x, zero for 1.
Exact log(const Exact& x) {
    // x = m * 2^power with m from about 0.7 to 1.4.
    Exact m = x;
    m.exponent = 0;
    i32 power = x.exponent;
    if (static_cast<u64>(m.mantissa >> 64) > 0xB504F333F9DE6484) {
        m.exponent = -1;
        ++power;
    }
    const Exact off = minus(m, kOne);
    Exact sum{false, 0, 0};
    if (!is_zero(off)) {
        sum = log_of_ratio(over(off, plus(m, kOne)));
    }
    return power == 0 ? sum : plus(times(whole(power), kLn2), sum);
}

// ln(1 + x) for x above -1.
Exact log_plus_one(const Exact& x) {
    if (x.exponent < -2) {
        return log_of_ratio(over(x, plus(kTwo, x)));
    }
    return log(plus(kOne, x));
}

// --- circles -----------------------------------------------------------

Exact arc_tangent(const Exact& x) {
    if (x.exponent < kTiny) {
        return with_cube(x, false, 3);
    }
    Exact t = x;
    t.negative = false;
    Exact base{false, 0, 0};
    bool from_right_angle = false;
    if (t.exponent > 0 || (t.exponent == 0 && t.mantissa != u128{1} << 127)) {
        t = over(kOne, t);
        from_right_angle = true;
    }
    const i32 eighths = nearest(scale(t, 3));
    if (eighths != 0) {
        // atan t = atan c + atan((t - c) / (1 + t c))
        const Exact c = scale(whole(eighths), -3);
        base = kArcTangents[eighths - 1];
        t = over(minus(t, c), plus(kOne, times(t, c)));
    }
    Exact sum = t;
    if (!is_zero(t)) {
        const Exact square = negate(times(t, t));
        Exact power = t;
        for (u64 n = 3;; n += 2) {
            power = times(power, square);
            const Exact term = over(power, n);
            if (!matters(term, sum)) {
                break;
            }
            sum = plus(sum, term);
        }
    }
    sum = plus(base, sum);
    if (from_right_angle) {
        sum = minus(kHalfPi, sum);
    }
    sum.negative = x.negative;
    return sum;
}

// asin x for |x| below 1.
Exact arc_sine(const Exact& x) {
    if (x.exponent < kTiny) {
        return with_cube(x, true, 6);
    }
    return arc_tangent(over(x, root(times(minus(kOne, x), plus(kOne, x)))));
}

// An angle less a whole number of right angles, the nearest one, whose two
// lowest bits are in quarter.
struct Reduced {
    Exact angle;
    u32 quarter;
};

Reduced reduce(const Number& x) {
    if (x.exponent < -1) {
        return {exact(x), 0};
    }
    // The mantissa times five words of 2 / pi, of which the first is where
    // the product no longer is a multiple of four right angles.
    constexpr u32 kWords = 5;
    const u32 first = x.exponent < 65 ? 0 : static_cast<u32>(x.exponent - 65) / 64;
    u64 product[kWords + 1];  // the lowest word first
    u64 carry = 0;
    for (u32 i = 0; i < kWords; ++i) {
        const u128 part =
            static_cast<u128>(x.mantissa) * kTwoOverPi[first + kWords - 1 - i] + carry;
        product[i] = static_cast<u64>(part);
        carry = static_cast<u64>(part >> 64);
    }
    product[kWords] = carry;
    // The bits of the fraction, and the 64 from any one of them up.
    const u32 bits = static_cast<u32>(64 * static_cast<i32>(first + kWords) + 63 - x.exponent);
    const auto from = [&](u32 bit) {
        const u32 word = bit / 64;
        const u32 shift = bit % 64;
        const u64 low = word <= kWords ? product[word] >> shift : 0;
        const u64 high = shift != 0 && word < kWords ? product[word + 1] << (64 - shift) : 0;
        return low | high;
    };
    u32 quarter = static_cast<u32>(from(bits) & 3);
    bool negative = false;
    if ((from(bits - 1) & 1) != 0) {
        // Past the middle: the next whole number is nearer, from below.
        negative = true;
        ++quarter;
        u64 borrow = 1;
        for (u64& word : product) {
            word = ~word + borrow;
            borrow = borrow != 0 && word == 0 ? 1 : 0;
        }
    }
    // The highest 128 bits of the fraction from its first one on.
    u32 top = bits;
    while (top > 128 && (from(top - 1) & 1) == 0) {
        --top;
    }
    const u128 fraction = static_cast<u128>(from(top - 64)) << 64 | from(top - 128);
    const Exact turn = exact(negative, static_cast<i32>(top) - static_cast<i32>(bits) - 1,
                             fraction);
    Exact angle = times(turn, kHalfPi);
    if (x.negative) {
        angle = negate(angle);
        quarter = 0u - quarter;
    }
    return {angle, quarter & 3};
}

// first - first x^2 / ((n + 1) (n + 2)) + ..., the sine's and the cosine's
// series from the term of x^n on, for |x| up to a quarter of pi.
Exact alternating(const Exact& first, const Exact& x, u64 n) {
    const Exact square = negate(times(x, x));
    Exact sum = first;
    Exact term = first;
    do {
        term = over(times(term, square), (n + 1) * (n + 2));
        sum = plus(sum, term);
        n += 2;
    } while (matters(term, sum));
    return sum;
}

Exact sine_near(const Exact& x) {
    return is_zero(x) ? x : alternating(x, x, 1);
}
Exact cosine_near(const Exact& x) {
    return is_zero(x) ? kOne : alternating(kOne, x, 0);
}

Exact sine_of(const Reduced& r) {
    const Exact size = (r.quarter & 1) != 0 ? cosine_near(r.angle) : sine_near(r.angle);
    return (r.quarter & 2) != 0 ? negate(size) : size;
}
Exact cosine_of(const Reduced& r) {
    return sine_of({r.angle, (r.quarter + 1) & 3});
}

// --- the hyperbolic functions ------------------------------------------

Exact hyperbolic_sine(const Exact& x) {
    if (x.exponent < kTiny) {
        return with_cube(x, true, 6);
    }
    if (x.exponent < 0) {
        const Exact y = exp_minus_one(x);
        return scale(plus(y, over(y, plus(y, kOne))), -1);
    }
    return scale(minus(exp(x), exp(negate(x))), -1);
}

Exact hyperbolic_cosine(const Exact& x) {
    return scale(plus(exp(x), exp(negate(x))), -1);
}

Exact hyperbolic_tangent(const Exact& x) {
    if (x.exponent < kTiny) {
        return with_cube(x, false, 3);
    }
    const Exact twice = scale(x, 1);
    if (x.exponent < 0) {
        const Exact y = exp_minus_one(twice);
        return over(y, plus(y, kTwo));
    }
    Exact size = twice;
    size.negative = false;
    Exact result = minus(kOne, over(kTwo, plus(exp(size), kOne)));
    result.negative = x.negative;
    return result;
}

// atanh x for |x| below 1.
Exact arc_hyperbolic_tangent(const Exact& x) {
    if (x.exponent < kTiny) {
        return with_cube(x, true, 3);
    }
    if (x.exponent < -2) {
        return scale(log_of_ratio(x), -1);
    }
    return scale(log(over(plus(kOne, x), minus(kOne, x))), -1);
}

// --- what is exact -----------------------------------------------------

// 10^n, exact for n up to 27.
constexpr i32 kExactPowers = 27;
u128 power_of_ten(i32 n) {
    u128 power = 1;
    for (i32 i = 0; i < n; ++i) {
        power *= 10;
    }
    return power;
}

Result settled(const Number& n) {
    return Result{true, n, {}};
}
Result settled(i32 value) {
    return settled(from_integer(value));
}
// A result that is not a number the unit can store, which its lowest bit
// says.
Result inexact(Exact e) {
    e.mantissa |= 1;
    return Result{false, {}, e};
}
Result invalid(u32& status) {
    status |= kOperr;
    return settled(made_nan());
}
Result pole(bool negative, u32& status) {
    status |= kDz;
    return settled(infinity(negative));
}

Result two_to(const Number& x) {
    const Exact e = exact(x);
    if (x.exponent >= kFarExponent) {
        return inexact(x.negative ? kMinute : kHuge);
    }
    const i32 power = nearest(e);
    const Exact rest = minus(e, whole(power));
    if (is_zero(rest)) {
        return Result{false, {}, scale(kOne, power)};
    }
    return inexact(exp_reduced(times(rest, kLn2), power));
}

Result ten_to(const Number& x) {
    const Exact e = exact(x);
    if (x.exponent >= kFarExponent) {
        return inexact(x.negative ? kMinute : kHuge);
    }
    const i32 near = nearest(e);
    if (near >= 0 && near <= kExactPowers && is_zero(minus(e, whole(near)))) {
        return Result{false, {}, exact(false, 127, power_of_ten(near))};
    }
    const i32 power = nearest(times(e, kLog2Of10));
    return inexact(exp_reduced(minus(times(e, kLn10), times(whole(power), kLn2)), power));
}

Result log_to_base(const Number& x, const Exact& factor, bool ten) {
    const Exact e = exact(x);
    if (!ten && x.mantissa == kIntegerBit) {
        return settled(x.exponent);
    }
    const Exact result = times(log(e), factor);
    if (ten && x.exponent >= 0 && x.exponent < 90) {
        const i32 near = nearest(result);
        const Exact power = exact(false, 127, power_of_ten(near));
        if (power.exponent == e.exponent && power.mantissa == e.mantissa) {
            return settled(near);
        }
    }
    return inexact(result);
}

// Whether |x| is above 1, and whether it is 1.
bool beyond_one(const Number& x) {
    return x.exponent > 0 || (x.exponent == 0 && x.mantissa != kIntegerBit);
}
bool is_one(const Number& x) {
    return x.exponent == 0 && x.mantissa == kIntegerBit;
}

Result of_zero(Function f, const Number& x, u32& status) {
    switch (f) {
    case Function::Acos: return inexact(kHalfPi);
    case Function::Cos:
    case Function::Cosh:
    case Function::Etox:
    case Function::Twotox:
    case Function::Tentox: return settled(1);
    case Function::Logn:
    case Function::Log2:
    case Function::Log10: return pole(true, status);
    default: return settled(x);
    }
}

Result of_infinity(Function f, const Number& x, u32& status) {
    switch (f) {
    case Function::Atan: {
        Exact angle = kHalfPi;
        angle.negative = x.negative;
        return inexact(angle);
    }
    case Function::Tanh: return settled(x.negative ? -1 : 1);
    case Function::Sinh: return settled(x);
    case Function::Cosh: return settled(infinity(false));
    case Function::Etox:
    case Function::Twotox:
    case Function::Tentox: return settled(x.negative ? zero(false) : x);
    case Function::Etoxm1: return x.negative ? settled(-1) : settled(x);
    case Function::Logn:
    case Function::Log2:
    case Function::Log10:
    case Function::Lognp1: return x.negative ? invalid(status) : settled(x);
    default: return invalid(status);
    }
}

}

Result evaluate(Function f, const Number& x, u32& status) {
    if (x.kind == Kind::Zero) {
        return of_zero(f, x, status);
    }
    if (x.kind == Kind::Infinity) {
        return of_infinity(f, x, status);
    }
    const Exact e = exact(x);
    switch (f) {
    case Function::Sin:
        return inexact(x.exponent < kTiny ? with_cube(e, false, 6) : sine_of(reduce(x)));
    case Function::Cos: return inexact(cosine_of(reduce(x)));
    case Function::Tan: {
        if (x.exponent < kTiny) {
            return inexact(with_cube(e, true, 3));
        }
        const Reduced r = reduce(x);
        return inexact(over(sine_of(r), cosine_of(r)));
    }
    case Function::Asin:
    case Function::Acos: {
        if (beyond_one(x)) {
            return invalid(status);
        }
        const bool sine = f == Function::Asin;
        if (is_one(x)) {
            if (!sine) {
                return x.negative ? inexact(kPi) : settled(0);
            }
            Exact angle = kHalfPi;
            angle.negative = x.negative;
            return inexact(angle);
        }
        // acos x = 2 atan(sqrt((1 - x) / (1 + x)))
        return inexact(sine ? arc_sine(e)
                            : scale(arc_tangent(root(over(minus(kOne, e), plus(kOne, e)))), 1));
    }
    case Function::Atan: return inexact(arc_tangent(e));
    case Function::Sinh: return inexact(hyperbolic_sine(e));
    case Function::Cosh: return inexact(hyperbolic_cosine(e));
    case Function::Tanh: return inexact(hyperbolic_tangent(e));
    case Function::Atanh:
        if (is_one(x)) {
            return pole(x.negative, status);
        }
        return beyond_one(x) ? invalid(status) : inexact(arc_hyperbolic_tangent(e));
    case Function::Etox: return inexact(exp(e));
    case Function::Etoxm1: return inexact(exp_minus_one(e));
    case Function::Twotox: return two_to(x);
    case Function::Tentox: return ten_to(x);
    case Function::Logn:
        if (x.negative) {
            return invalid(status);
        }
        return is_one(x) ? settled(0) : inexact(log(e));
    case Function::Lognp1:
        if (x.negative && is_one(x)) {
            return pole(true, status);
        }
        return x.negative && beyond_one(x) ? invalid(status) : inexact(log_plus_one(e));
    case Function::Log2:
    case Function::Log10:
        if (x.negative) {
            return invalid(status);
        }
        return f == Function::Log2 ? log_to_base(x, kLog2OfE, false)
                                   : log_to_base(x, kLog10OfE, true);
    }
    return invalid(status);
}

SineCosine sine_and_cosine(const Number& x, u32& status) {
    if (x.kind != Kind::Finite) {
        return {evaluate(Function::Sin, x, status), evaluate(Function::Cos, x, status)};
    }
    const Reduced r = reduce(x);
    return {inexact(x.exponent < kTiny ? with_cube(exact(x), false, 6) : sine_of(r)),
            inexact(cosine_of(r))};
}

Result rom_constant(u32 offset) {
    switch (offset) {
    case 0x00: return inexact(kPi);
    case 0x0B: return inexact(kLog10Of2);
    case 0x0C: return inexact(kE);
    case 0x0D: return inexact(kLog2OfE);
    case 0x0E: return inexact(kLog10OfE);
    case 0x30: return inexact(kLn2);
    case 0x31: return inexact(kLn10);
    default: break;
    }
    if (offset < 0x32 || offset > 0x3F) {
        return settled(zero(false));
    }
    // 10^0, then 10 to the powers of two up to 4096.
    return ten_to(from_integer(offset == 0x32 ? 0 : 1 << (offset - 0x33)));
}

}
