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

inline constexpr u32 kSha256Bytes = 32;
inline constexpr u32 kSha256BlockBytes = 64;

// SHA-256 as FIPS 180-4 defines it.
struct Sha256 {
    u32 state[8];
    u64 length;          // bytes absorbed
    u8 block[kSha256BlockBytes];
    u32 used;            // bytes in block

    void init();
    void update(const void* data, usize bytes);
    void final(u8 (&out)[kSha256Bytes]);   // wipes the state afterwards
};

void sha256(const void* data, usize bytes, u8 (&out)[kSha256Bytes]);

}
