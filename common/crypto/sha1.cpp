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

#include "sha1.hpp"
#include "wipe.hpp"

namespace {

using namespace hombre;

inline u32 rotate_left(u32 value, u32 bits) {
    return (value << bits) | (value >> (32 - bits));
}

void compress(u32 (&state)[5], const u8* block) {
    u32 w[80];
    for (u32 i = 0; i < 16; ++i) {
        w[i] = (static_cast<u32>(block[i * 4]) << 24) |
               (static_cast<u32>(block[i * 4 + 1]) << 16) |
               (static_cast<u32>(block[i * 4 + 2]) << 8) |
               static_cast<u32>(block[i * 4 + 3]);
    }
    for (u32 i = 16; i < 80; ++i) {
        w[i] = rotate_left(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    u32 a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (u32 i = 0; i < 80; ++i) {
        u32 f, k;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5A827999;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDC;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6;
        }
        const u32 t = rotate_left(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotate_left(b, 30);
        b = a;
        a = t;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;

    crypto::secure_zero(w, sizeof w);
}

}

namespace hombre::crypto {

void Sha1::init() {
    state[0] = 0x67452301;
    state[1] = 0xEFCDAB89;
    state[2] = 0x98BADCFE;
    state[3] = 0x10325476;
    state[4] = 0xC3D2E1F0;
    length = 0;
    used = 0;
}

void Sha1::update(const u8* data, usize bytes) {
    length += bytes;
    while (bytes != 0) {
        const usize room = kSha1BlockBytes - used;
        const usize take = bytes < room ? bytes : room;
        for (usize i = 0; i < take; ++i) {
            block[used + i] = data[i];
        }
        used += static_cast<u32>(take);
        data += take;
        bytes -= take;
        if (used == kSha1BlockBytes) {
            compress(state, block);
            used = 0;
        }
    }
}

void Sha1::final(u8 (&out)[kSha1Bytes]) {
    const u64 bits = length * 8u;

    u8 pad[kSha1BlockBytes] = {};
    pad[0] = 0x80;
    update(pad, used < 56u ? 56u - used : 120u - used);

    u8 length_bytes[8];
    for (u32 i = 0; i < 8; ++i) {
        length_bytes[i] = static_cast<u8>(bits >> (56 - 8 * i));
    }
    update(length_bytes, 8);

    for (u32 i = 0; i < 5; ++i) {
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

void sha1(const u8* data, usize bytes, u8 (&out)[kSha1Bytes]) {
    Sha1 digest;
    digest.init();
    digest.update(data, bytes);
    digest.final(out);
}

}
