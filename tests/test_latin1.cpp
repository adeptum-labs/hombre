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

// The two cases of the letters of ISO 8859-1.

#include "check.hpp"
#include "latin1.hpp"

#include <initializer_list>

using namespace hombre;

namespace {

void letters_have_two_cases() {
    CHECK_EQ(latin1_lower('A'), 'a');
    CHECK_EQ(latin1_lower('Z'), 'z');
    CHECK_EQ(latin1_upper('a'), 'A');
    CHECK_EQ(latin1_upper('z'), 'Z');
    CHECK_EQ(latin1_lower(0xC0), 0xE0);
    CHECK_EQ(latin1_lower(0xDE), 0xFE);
    CHECK_EQ(latin1_upper(0xE0), 0xC0);
    CHECK_EQ(latin1_upper(0xFE), 0xDE);
}

void other_characters_stay() {
    for (const u8 c : {'@', '[', '`', '{', '0', ' '}) {
        CHECK_EQ(latin1_lower(c), c);
        CHECK_EQ(latin1_upper(c), c);
    }
    for (const u8 c : {0x00, 0xBF, 0xD7, 0xDF, 0xF7, 0xFF}) {
        CHECK_EQ(latin1_lower(static_cast<u8>(c)), c);
        CHECK_EQ(latin1_upper(static_cast<u8>(c)), c);
    }
}

void a_letter_comes_back_from_the_other_case() {
    for (u32 i = 0; i < 256; ++i) {
        const u8 c = static_cast<u8>(i);
        if (latin1_lower(c) != c) {
            CHECK_EQ(latin1_upper(latin1_lower(c)), c);
        }
        if (latin1_upper(c) != c) {
            CHECK_EQ(latin1_lower(latin1_upper(c)), c);
        }
    }
}

}

int main() {
    letters_have_two_cases();
    other_characters_stay();
    a_letter_comes_back_from_the_other_case();
    return check::finish("test_latin1");
}