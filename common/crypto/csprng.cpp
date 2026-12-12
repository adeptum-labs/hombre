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

#include "csprng.hpp"
#include "wipe.hpp"

namespace hombre::crypto {

namespace {

constexpr u8 kZeroNonce[kChaChaNonceBytes]{};
// Separates the reseed hash from any other use of SHA-256 on the same bytes.
constexpr char kReseedLabel[] = "Hombre random reseed";

// A request's stream is cut into pieces this long, each under a key of its
// own, so that its block counter never wraps.
constexpr usize kPieceBytes = usize{1} << 30;

}

void chacha20_stream(const u8 (&key)[kChaChaKeyBytes], u8* out, usize bytes) {
    chacha20_xor(key, 0, kZeroNonce, nullptr, out, bytes);
}

void Csprng::init() {
    secure_zero(key_, sizeof key_);
    pool_.init();
    pool_credit_ = 0;
    key_credit_ = 0;
    reseeds_ = 0;
}

void Csprng::absorb(const void* data, usize bytes, u64 credit) {
    pool_.update(data, bytes);
    pool_credit_ += credit;
}

void Csprng::reseed(const void* extra, usize extra_bytes) {
    u8 digest[kSha256Bytes];
    pool_.final(digest);
    pool_.init();

    Sha256 hash;
    hash.init();
    hash.update(kReseedLabel, sizeof kReseedLabel - 1);
    hash.update(key_, sizeof key_);
    hash.update(digest, sizeof digest);
    if (extra_bytes != 0) {
        hash.update(extra, extra_bytes);
    }
    hash.final(key_);
    secure_zero(digest, sizeof digest);

    key_credit_ += pool_credit_;
    pool_credit_ = 0;
    ++reseeds_;
}

void Csprng::block_out(u8* out, usize bytes) {
    u8 block[kChaChaBlockBytes];
    chacha20_block(key_, 0, kZeroNonce, block);
    for (u32 i = 0; i < kChaChaKeyBytes; ++i) {
        key_[i] = block[i];
    }
    const usize room = kChaChaBlockBytes - kChaChaKeyBytes;
    const usize take = bytes < room ? bytes : room;
    for (usize i = 0; i < take; ++i) {
        out[i] = block[kChaChaKeyBytes + i];
    }
    secure_zero(block, sizeof block);
}

void Csprng::generate(u8* out, usize bytes) {
    if (bytes <= kChaChaBlockBytes - kChaChaKeyBytes) {
        block_out(out, bytes);
        return;
    }
    while (bytes != 0) {
        u8 request[kChaChaKeyBytes];
        block_out(request, sizeof request);
        const usize take = bytes < kPieceBytes ? bytes : kPieceBytes;
        chacha20_stream(request, out, take);
        secure_zero(request, sizeof request);
        out += take;
        bytes -= take;
    }
}

}
