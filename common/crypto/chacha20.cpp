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

#include "chacha20.hpp"
#include "wipe.hpp"

namespace {

using namespace hombre;

inline u32 rotate_left(u32 value, u32 bits) {
    return (value << bits) | (value >> (32 - bits));
}

inline u32 load_le32(const u8* p) {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
}

// RFC 8439, 2.1.
inline void quarter_round(u32 (&x)[16], u32 a, u32 b, u32 c, u32 d) {
    x[a] += x[b];
    x[d] = rotate_left(x[d] ^ x[a], 16);
    x[c] += x[d];
    x[b] = rotate_left(x[b] ^ x[c], 12);
    x[a] += x[b];
    x[d] = rotate_left(x[d] ^ x[a], 8);
    x[c] += x[d];
    x[b] = rotate_left(x[b] ^ x[c], 7);
}

}

namespace hombre::crypto {

void chacha20_block(const u8 (&key)[kChaChaKeyBytes], u32 counter,
                    const u8 (&nonce)[kChaChaNonceBytes], u8 (&out)[kChaChaBlockBytes]) {
    // "expand 32-byte k", then the key, the counter and the nonce.
    u32 input[16];
    input[0] = 0x61707865;
    input[1] = 0x3320646e;
    input[2] = 0x79622d32;
    input[3] = 0x6b206574;
    for (u32 i = 0; i < 8; ++i) {
        input[4 + i] = load_le32(key + 4 * i);
    }
    input[12] = counter;
    for (u32 i = 0; i < 3; ++i) {
        input[13 + i] = load_le32(nonce + 4 * i);
    }

    u32 x[16];
    for (u32 i = 0; i < 16; ++i) {
        x[i] = input[i];
    }
    for (u32 round = 0; round < 10; ++round) {
        quarter_round(x, 0, 4, 8, 12);
        quarter_round(x, 1, 5, 9, 13);
        quarter_round(x, 2, 6, 10, 14);
        quarter_round(x, 3, 7, 11, 15);
        quarter_round(x, 0, 5, 10, 15);
        quarter_round(x, 1, 6, 11, 12);
        quarter_round(x, 2, 7, 8, 13);
        quarter_round(x, 3, 4, 9, 14);
    }
    for (u32 i = 0; i < 16; ++i) {
        const u32 word = x[i] + input[i];
        out[4 * i] = static_cast<u8>(word);
        out[4 * i + 1] = static_cast<u8>(word >> 8);
        out[4 * i + 2] = static_cast<u8>(word >> 16);
        out[4 * i + 3] = static_cast<u8>(word >> 24);
    }
    secure_zero(input, sizeof input);
    secure_zero(x, sizeof x);
}

void chacha20_xor(const u8 (&key)[kChaChaKeyBytes], u32 counter,
                  const u8 (&nonce)[kChaChaNonceBytes], const u8* in, u8* out, usize bytes) {
    u8 stream[kChaChaBlockBytes];
    while (bytes != 0) {
        chacha20_block(key, counter++, nonce, stream);
        const usize take = bytes < kChaChaBlockBytes ? bytes : kChaChaBlockBytes;
        for (usize i = 0; i < take; ++i) {
            out[i] = in != nullptr ? static_cast<u8>(in[i] ^ stream[i]) : stream[i];
        }
        if (in != nullptr) {
            in += take;
        }
        out += take;
        bytes -= take;
    }
    secure_zero(stream, sizeof stream);
}

}
