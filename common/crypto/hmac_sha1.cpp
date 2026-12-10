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

#include "hmac_sha1.hpp"
#include "wipe.hpp"

namespace {

using namespace hombre;
using namespace hombre::crypto;

// One message, in up to two pieces, against the keyed states.
void hmac_finish(const HmacSha1Key& key, const u8* data1, usize bytes1, const u8* data2,
                 usize bytes2, u8 (&out)[kSha1Bytes]) {
    u8 inner_digest[kSha1Bytes];
    Sha1 inner = key.inner;
    inner.update(data1, bytes1);
    inner.update(data2, bytes2);
    inner.final(inner_digest);

    Sha1 outer = key.outer;
    outer.update(inner_digest, kSha1Bytes);
    outer.final(out);

    secure_zero(inner_digest, sizeof inner_digest);
}

}

namespace hombre::crypto {

void hmac_sha1_key(const u8* key, usize key_bytes, HmacSha1Key& out) {
    u8 pad[kSha1BlockBytes] = {};
    if (key_bytes > kSha1BlockBytes) {
        u8 digest[kSha1Bytes];
        sha1(key, key_bytes, digest);
        for (u32 i = 0; i < kSha1Bytes; ++i) {
            pad[i] = digest[i];
        }
        secure_zero(digest, sizeof digest);
    } else {
        for (usize i = 0; i < key_bytes; ++i) {
            pad[i] = key[i];
        }
    }

    u8 other[kSha1BlockBytes];
    for (u32 i = 0; i < kSha1BlockBytes; ++i) {
        other[i] = static_cast<u8>(pad[i] ^ 0x36);
    }
    out.inner.init();
    out.inner.update(other, kSha1BlockBytes);

    for (u32 i = 0; i < kSha1BlockBytes; ++i) {
        other[i] = static_cast<u8>(pad[i] ^ 0x5c);
    }
    out.outer.init();
    out.outer.update(other, kSha1BlockBytes);

    secure_zero(pad, sizeof pad);
    secure_zero(other, sizeof other);
}

void hmac_sha1(const HmacSha1Key& key, const u8* data, usize bytes, u8 (&out)[kSha1Bytes]) {
    hmac_finish(key, data, bytes, nullptr, 0, out);
}

void hmac_sha1(const HmacSha1Key& key, const u8* data1, usize bytes1, const u8* data2,
               usize bytes2, u8 (&out)[kSha1Bytes]) {
    hmac_finish(key, data1, bytes1, data2, bytes2, out);
}

void hmac_sha1(const u8* key, usize key_bytes, const u8* data, usize bytes,
               u8 (&out)[kSha1Bytes]) {
    HmacSha1Key keyed;
    hmac_sha1_key(key, key_bytes, keyed);
    hmac_sha1(keyed, data, bytes, out);
    secure_zero(&keyed, sizeof keyed);
}

void prf_sha1(const u8* key, usize key_bytes, const char* label, const u8* data,
              usize data_bytes, u8* out, usize out_bytes) {
    usize label_bytes = 0;
    while (label[label_bytes] != '\0') {
        ++label_bytes;
    }

    HmacSha1Key keyed;
    hmac_sha1_key(key, key_bytes, keyed);

    usize produced = 0;
    for (u32 i = 0; produced < out_bytes; ++i) {
        const u8 zero = 0;
        const u8 counter = static_cast<u8>(i);

        u8 inner_digest[kSha1Bytes];
        Sha1 inner = keyed.inner;
        inner.update(reinterpret_cast<const u8*>(label), label_bytes);
        inner.update(&zero, 1);
        inner.update(data, data_bytes);
        inner.update(&counter, 1);
        inner.final(inner_digest);

        u8 block[kSha1Bytes];
        Sha1 outer = keyed.outer;
        outer.update(inner_digest, kSha1Bytes);
        outer.final(block);

        const usize remaining = out_bytes - produced;
        const usize take = remaining < kSha1Bytes ? remaining : kSha1Bytes;
        for (usize j = 0; j < take; ++j) {
            out[produced + j] = block[j];
        }
        produced += take;

        secure_zero(inner_digest, sizeof inner_digest);
        secure_zero(block, sizeof block);
    }

    secure_zero(&keyed, sizeof keyed);
}

}
