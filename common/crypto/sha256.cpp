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

#include "sha256.hpp"
#include "wipe.hpp"

namespace {

using namespace hombre;

// FIPS 180-4, 4.2.2: the first 32 bits of the fractional parts of the cube
// roots of the first 64 primes.
constexpr u32 kRound[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
    0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
    0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
    0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
    0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
    0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2,
};

inline u32 rotate_right(u32 value, u32 bits) {
    return (value >> bits) | (value << (32 - bits));
}

void compress(u32 (&state)[8], const u8* block) {
    u32 w[64];
    for (u32 i = 0; i < 16; ++i) {
        w[i] = (static_cast<u32>(block[i * 4]) << 24) |
               (static_cast<u32>(block[i * 4 + 1]) << 16) |
               (static_cast<u32>(block[i * 4 + 2]) << 8) |
               static_cast<u32>(block[i * 4 + 3]);
    }
    for (u32 i = 16; i < 64; ++i) {
        const u32 s0 = rotate_right(w[i - 15], 7) ^ rotate_right(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const u32 s1 = rotate_right(w[i - 2], 17) ^ rotate_right(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    u32 a = state[0], b = state[1], c = state[2], d = state[3];
    u32 e = state[4], f = state[5], g = state[6], h = state[7];
    for (u32 i = 0; i < 64; ++i) {
        const u32 sum1 = rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
        const u32 choose = (e & f) ^ (~e & g);
        const u32 t1 = h + sum1 + choose + kRound[i] + w[i];
        const u32 sum0 = rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
        const u32 majority = (a & b) ^ (a & c) ^ (b & c);
        const u32 t2 = sum0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;

    crypto::secure_zero(w, sizeof w);
}

}

namespace hombre::crypto {

void Sha256::init() {
    // FIPS 180-4, 5.3.3.
    state[0] = 0x6a09e667;
    state[1] = 0xbb67ae85;
    state[2] = 0x3c6ef372;
    state[3] = 0xa54ff53a;
    state[4] = 0x510e527f;
    state[5] = 0x9b05688c;
    state[6] = 0x1f83d9ab;
    state[7] = 0x5be0cd19;
    length = 0;
    used = 0;
}

void Sha256::update(const void* data, usize bytes) {
    const u8* in = static_cast<const u8*>(data);
    length += bytes;
    while (bytes != 0) {
        const usize room = kSha256BlockBytes - used;
        const usize take = bytes < room ? bytes : room;
        for (usize i = 0; i < take; ++i) {
            block[used + i] = in[i];
        }
        used += static_cast<u32>(take);
        in += take;
        bytes -= take;
        if (used == kSha256BlockBytes) {
            compress(state, block);
            used = 0;
        }
    }
}

void Sha256::final(u8 (&out)[kSha256Bytes]) {
    const u64 bits = length * 8u;

    u8 pad[kSha256BlockBytes] = {};
    pad[0] = 0x80;
    update(pad, used < 56u ? 56u - used : 120u - used);

    u8 length_bytes[8];
    for (u32 i = 0; i < 8; ++i) {
        length_bytes[i] = static_cast<u8>(bits >> (56 - 8 * i));
    }
    update(length_bytes, 8);

    for (u32 i = 0; i < 8; ++i) {
        out[i * 4] = static_cast<u8>(state[i] >> 24);
        out[i * 4 + 1] = static_cast<u8>(state[i] >> 16);
        out[i * 4 + 2] = static_cast<u8>(state[i] >> 8);
        out[i * 4 + 3] = static_cast<u8>(state[i]);
    }

    secure_zero(state, sizeof state);
    secure_zero(block, sizeof block);
    length = 0;
    used = 0;
}

void sha256(const void* data, usize bytes, u8 (&out)[kSha256Bytes]) {
    Sha256 digest;
    digest.init();
    digest.update(data, bytes);
    digest.final(out);
}

}
