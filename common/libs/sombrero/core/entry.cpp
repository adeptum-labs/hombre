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

#include "entry.hpp"

#include <algorithm>
#include <limits>

namespace hombre::sombrero {

namespace {

bool digit(u8 c) { return c >= '0' && c <= '9'; }

bool address(const u8* chars, u32 length) {
    u32 points = 0;
    u32 part = 0;
    bool digits = false;
    for (u32 i = 0; i < length; ++i) {
        if (digit(chars[i])) {
            part = part * 10 + (chars[i] - u32{'0'});
            digits = true;
            if (part > 255) {
                return false;
            }
        } else if (chars[i] == '.' && digits && ++points <= 3) {
            part = 0;
            digits = false;
        } else {
            return false;
        }
    }
    return true;
}

}

bool lets_in(Entry entry, const u8* chars, u32 length) {
    if (entry == Entry::Address) {
        return address(chars, length);
    }
    u32 points = 0;
    for (u32 i = 0; i < length; ++i) {
        const u8 c = chars[i];
        bool fits = digit(c);
        switch (entry) {
        case Entry::Any:
            fits = true;
            break;
        case Entry::Number:
            fits |= c == '-' && i == 0;
            break;
        case Entry::Real:
            fits |= ((c == '-' || c == '+') && i == 0) || (c == '.' && ++points == 1);
            break;
        case Entry::Hex:
            fits |= (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            break;
        case Entry::Telephone:
            fits |= c == ' ' || c == '+' || c == '-' || c == '(' || c == ')' || c == '/' ||
                    c == '.' || c == '*' || c == '#';
            break;
        case Entry::Count:
        case Entry::Address:
            break;
        }
        if (!fits) {
            return false;
        }
    }
    return true;
}

Digits digits_of(i32 number) {
    Digits out;
    u32 left = number < 0 ? 0u - static_cast<u32>(number) : static_cast<u32>(number);
    do {
        out.chars[out.length++] = static_cast<u8>('0' + left % 10);
        left /= 10;
    } while (left != 0);
    if (number < 0) {
        out.chars[out.length++] = '-';
    }
    std::reverse(out.chars, out.chars + out.length);
    return out;
}

i32 number_of(const u8* chars, u32 length) {
    u32 at = 0;
    while (at < length && chars[at] == ' ') {
        ++at;
    }
    const bool negative = at < length && chars[at] == '-';
    at += negative ? 1 : 0;
    i64 value = 0;
    for (; at < length && digit(chars[at]); ++at) {
        value = std::min<i64>(value * 10 + (chars[at] - i64{'0'}), i64{1} << 32);
    }
    return stepped(0, negative ? -value : value, std::numeric_limits<i32>::min(),
                   std::numeric_limits<i32>::max());
}

i32 stepped(i32 number, i64 by, i32 least, i32 most) {
    return static_cast<i32>(std::max<i64>(least, std::min<i64>(i64{number} + by, most)));
}

}
