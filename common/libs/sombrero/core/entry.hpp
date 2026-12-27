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

#include "../../../types.hpp"

// What a field for one line lets in, and whole numbers as text.

namespace hombre::sombrero {

// The text may become these at any time while it is typed, so an unfinished
// one is let in too: a sign alone, or an address of two parts.
enum class Entry : u8 {
    Any,
    Number,     // digits with a sign
    Count,      // digits
    Real,       // digits with a sign and one decimal point
    Hex,
    Address,    // up to four numbers of at most 255, with points between
    Telephone,  // digits and what parts them
};
bool lets_in(Entry, const u8* chars, u32 length);

// A number in digits, with its sign.
struct Digits {
    u8 chars[11];
    u32 length = 0;
};
Digits digits_of(i32 number);
// The number the text begins with, after spaces, kept to what an i32 holds;
// 0 without digits.
i32 number_of(const u8* chars, u32 length);
// The number so many steps on, kept to its range.
i32 stepped(i32 number, i64 by, i32 least, i32 most);

}
