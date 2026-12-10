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

inline constexpr u32 kSha1Bytes = 20;
inline constexpr u32 kSha1BlockBytes = 64;

struct Sha1 {
    u32 state[5];
    u64 length;          // bytes absorbed
    u8 block[kSha1BlockBytes];
    u32 used;            // bytes in block

    void init();
    void update(const u8* data, usize bytes);
    void final(u8 (&out)[kSha1Bytes]);   // wipes the state afterwards
};

void sha1(const u8* data, usize bytes, u8 (&out)[kSha1Bytes]);

}
