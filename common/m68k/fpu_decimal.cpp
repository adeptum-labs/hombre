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

#include "fpu_decimal.hpp"

namespace hombre::m68k::fpu {

namespace {

constexpr i32 kDigits = 17;

// A whole number of any size the conversions come to: at most a mantissa
// times 5 to the power 4951 + 16, or 2 to the 11600.
class Big {
public:
    explicit Big(u64 value) : words_{}, size_(value != 0 ? 1 : 0) { words_[0] = value; }

    void multiply(u64 factor) {
        u64 carry = 0;
        for (u32 i = 0; i < size_; ++i) {
            const u128 part = static_cast<u128>(words_[i]) * factor + carry;
            words_[i] = static_cast<u64>(part);
            carry = static_cast<u64>(part >> 64);
        }
        if (carry != 0) {
            words_[size_++] = carry;
        }
    }

    void multiply_by_power_of_five(u32 power) {
        constexpr u64 kFiveTo27 = 7450580596923828125;
        for (; power >= 27; power -= 27) {
            multiply(kFiveTo27);
        }
        u64 rest = 1;
        for (; power != 0; --power) {
            rest *= 5;
        }
        multiply(rest);
    }

    void shift_left(u32 count) {
        const u32 words = count / 64;
        const u32 bits = count % 64;
        if (size_ == 0) {
            return;
        }
        words_[size_ + words] = 0;
        for (u32 i = size_; i-- > 0;) {
            if (bits != 0) {
                words_[i + words + 1] |= words_[i] >> (64 - bits);
            }
            words_[i + words] = words_[i] << bits;
        }
        for (u32 i = 0; i < words; ++i) {
            words_[i] = 0;
        }
        size_ += words + 1;
        while (size_ != 0 && words_[size_ - 1] == 0) {
            --size_;
        }
    }

    u32 bits() const {
        return size_ == 0 ? 0 : 64 * size_ - leading_zeros(words_[size_ - 1]);
    }

    // The 64 bits from bit at up, and whether any below them are set.
    u64 from(u32 at) const {
        const u32 word = at / 64;
        const u32 shift = at % 64;
        const u64 low = word < size_ ? words_[word] >> shift : 0;
        const u64 high = shift != 0 && word + 1 < size_ ? words_[word + 1] << (64 - shift) : 0;
        return low | high;
    }
    bool any_below(u32 at) const {
        const u32 word = at / 64;
        for (u32 i = 0; i < word && i < size_; ++i) {
            if (words_[i] != 0) {
                return true;
            }
        }
        return word < size_ && at % 64 != 0 && words_[word] << (64 - at % 64) != 0;
    }

    bool at_least(const Big& other) const {
        if (size_ != other.size_) {
            return size_ > other.size_;
        }
        for (u32 i = size_; i-- > 0;) {
            if (words_[i] != other.words_[i]) {
                return words_[i] > other.words_[i];
            }
        }
        return true;
    }

    // Less other, which it is at least.
    void subtract(const Big& other) {
        u64 borrow = 0;
        for (u32 i = 0; i < size_; ++i) {
            const u128 part = static_cast<u128>(words_[i]) -
                              (i < other.size_ ? other.words_[i] : 0) - borrow;
            words_[i] = static_cast<u64>(part);
            borrow = static_cast<u64>(part >> 64) != 0 ? 1 : 0;
        }
        while (size_ != 0 && words_[size_ - 1] == 0) {
            --size_;
        }
    }

    bool is_zero() const { return size_ == 0; }

private:
    static constexpr u32 kWords = 192;
    u64 words_[kWords];
    u32 size_;
};

// The first bits of a / b, of which a has shift more than the quotient is
// meant to have, and in rest whether it goes on. a loses what was taken.
u128 quotient(Big& a, Big& b, u32 bits) {
    // b lined up with the first bit, then half of it with each one after:
    // instead a doubles, which takes no shift to the right.
    u128 result = 0;
    b.shift_left(bits - 1);
    for (u32 i = 0; i < bits; ++i) {
        result <<= 1;
        if (a.at_least(b)) {
            a.subtract(b);
            result |= 1;
        }
        a.shift_left(1);
    }
    return result;
}

u32 digit(u32 word, u32 at) {
    return word >> at & 15;
}

// The digits 17 to 0 of value, highest first, into the longs.
void put_digits(u64 value, u32 longs[3]) {
    longs[1] = 0;
    longs[2] = 0;
    for (u32 i = 0; i < 8; ++i, value /= 10) {
        longs[2] |= static_cast<u32>(value % 10) << (4 * i);
    }
    for (u32 i = 0; i < 8; ++i, value /= 10) {
        longs[1] |= static_cast<u32>(value % 10) << (4 * i);
    }
    longs[0] |= static_cast<u32>(value % 10);
}

u64 power_of_ten(i32 n) {
    u64 power = 1;
    for (; n > 0; --n) {
        power *= 10;
    }
    return power;
}

// |n| * 10^scale as a whole number, cut off, with in half and below what it
// lost: whether at least a half, and whether anything but that half.
u64 scaled(const Number& n, i32 scale, bool& half, bool& below) {
    // n = mantissa * 2^two, and 10^scale = 5^scale * 2^scale.
    const i32 two = n.exponent - 63 + scale;
    Big value(n.mantissa);
    if (scale >= 0) {
        value.multiply_by_power_of_five(static_cast<u32>(scale));
        if (two >= 0) {
            value.shift_left(static_cast<u32>(two));
            half = false;
            below = false;
            return value.from(0);
        }
        const u32 cut = static_cast<u32>(-two);
        half = (value.from(cut - 1) & 1) != 0;
        below = value.any_below(cut - 1);
        return value.from(cut);
    }
    Big divisor(1);
    divisor.multiply_by_power_of_five(static_cast<u32>(-scale));
    if (two >= 0) {
        value.shift_left(static_cast<u32>(two));
    } else {
        divisor.shift_left(static_cast<u32>(-two));
    }
    // One bit more than the number may have, for the half.
    const u64 bits = static_cast<u64>(quotient(value, divisor, 64) );
    half = false;
    below = false;
    // What is left has been doubled 64 times, as the divisor was 63 times
    // before: it is at least that when a half or more was cut off.
    half = value.at_least(divisor);
    if (half) {
        value.subtract(divisor);
    }
    below = !value.is_zero();
    return bits;
}

}

Number from_decimal(const u32 longs[3], Rounding mode, u32& status) {
    const bool negative = (longs[0] & 0x80000000) != 0;
    const u64 fraction = static_cast<u64>(longs[1]) << 32 | longs[2];
    if ((longs[0] & 0x7FFF0000) == 0x7FFF0000) {
        return fraction == 0 ? infinity(negative) : Number{Kind::Nan, negative, 0, fraction};
    }
    u64 value = digit(longs[0], 0);
    for (u32 i = 0; i < 16; ++i) {
        value = value * 10 + digit(longs[1 + i / 8], 28 - 4 * (i % 8));
    }
    if (value == 0) {
        return zero(negative);
    }
    i32 power = static_cast<i32>(digit(longs[0], 24) * 100 + digit(longs[0], 20) * 10 +
                                 digit(longs[0], 16));
    power = ((longs[0] & 0x40000000) != 0 ? -power : power) - (kDigits - 1);

    Big big(value);
    Exact e{};
    if (power >= 0) {
        big.multiply_by_power_of_five(static_cast<u32>(power));
        const u32 size = big.bits();
        u64 top = 0;
        bool more = false;
        u64 next = 0;
        if (size > 128) {
            top = big.from(size - 64);
            next = big.from(size - 128);
            more = big.any_below(size - 128);
        } else {
            big.shift_left(128 - size);
            top = big.from(64);
            next = big.from(0);
        }
        e = exact(negative, static_cast<i32>(size) - 1 + power,
                  static_cast<u128>(top) << 64 | next | (more ? 1 : 0));
    } else {
        Big divisor(1);
        divisor.multiply_by_power_of_five(static_cast<u32>(-power));
        // The value made larger by enough for the quotient to have from 100
        // to 102 bits.
        const u32 size = divisor.bits() + 101 - big.bits();
        big.shift_left(size);
        const u128 bits = quotient(big, divisor, 102);
        e = exact(negative, 127 - static_cast<i32>(size) + power,
                  bits);
        e.mantissa |= big.is_zero() ? 0 : 1;
    }
    u32 lost = 0;
    const Number n = round(e, kExtended, mode, lost);
    if ((lost & kInex2) != 0) {
        status |= kInex1;
    }
    return n;
}

void to_decimal(const Number& n, i32 k, Rounding mode, u32 longs[3], u32& status) {
    longs[0] = n.negative ? 0x80000000u : 0;
    longs[1] = 0;
    longs[2] = 0;
    if (n.kind == Kind::Zero) {
        return;
    }
    if (n.kind != Kind::Finite) {
        longs[0] |= 0x7FFF0000;
        if (n.kind == Kind::Nan) {
            longs[1] = static_cast<u32>(n.mantissa >> 32);
            longs[2] = static_cast<u32>(n.mantissa);
        }
        return;
    }
    // The power of ten of the first digit, by the logarithm: right, or one
    // below, as the digits then show.
    i32 power = static_cast<i32>((static_cast<i64>(n.exponent) * 1292913986) >> 32);
    bool half = false;
    bool below = false;
    if (scaled(n, 17 - power, half, below) >= 1000000000000000000) {
        ++power;
    }
    i32 digits = k > 0 ? k : power + 1 - k;
    if (k > kDigits) {
        status |= kOperr;
    }
    digits = digits > kDigits ? kDigits : (digits < 1 ? 1 : digits);
    u64 value = scaled(n, digits - 1 - power, half, below);
    if (half || below) {
        status |= kInex2;
        if (rounds_up(mode, n.negative, (value & 1) != 0, half, below)) {
            ++value;
            if (value == power_of_ten(digits)) {
                value /= 10;
                ++power;
            }
        }
    }
    put_digits(value * power_of_ten(kDigits - digits), longs);
    const u32 size = static_cast<u32>(power < 0 ? -power : power);
    longs[0] |= (power < 0 ? 0x40000000u : 0) | (size / 100 % 10) << 24 | (size / 10 % 10) << 20 |
                (size % 10) << 16 | (size / 1000) << 12;
    if (size > 999) {
        status |= kOperr;
    }
}

}
