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

class Aes128 {
public:
    void set_key(const u8 (&key)[16]);
    void encrypt(const u8* in16, u8* out16) const;
    // Two independent blocks in one bitsliced pass (CCM pairs the CBC-MAC block
    // with the counter block).
    void encrypt2(const u8* in_a, const u8* in_b, u8* out_a, u8* out_b) const;
    void decrypt(const u8* in16, u8* out16) const;
    void wipe();
    ~Aes128() { wipe(); }

private:
    u32 skey_[120];   // expanded schedule as aes_ct_skey_expand lays it out for 10 rounds
};

}
