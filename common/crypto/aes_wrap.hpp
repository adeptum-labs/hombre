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

#include "../types.hpp"

namespace hombre::crypto {

// RFC 3394 with the default IV. n = number of 64-bit blocks of plaintext (>= 2).
void aes_key_wrap(const u8 (&kek)[16], const u8* plain, u32 n, u8* out /* 8*(n+1) */);

// False (out wiped) when the IV does not come out as A6A6A6A6A6A6A6A6, and
// false with out untouched when n is under 2.
bool aes_key_unwrap(const u8 (&kek)[16], const u8* wrapped, u32 n, u8* out /* 8*n */);

}
