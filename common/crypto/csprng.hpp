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
#include "chacha20.hpp"
#include "sha256.hpp"

namespace hombre::crypto {

// Entropy is counted in 64ths of a bit.
inline constexpr u32 kCreditPerBit = 64;
// What a key must have taken in before its output counts as unpredictable.
inline constexpr u64 kSeededCredit = 256 * kCreditPerBit;

// A ChaCha20 generator with fast key erasure, as D. J. Bernstein describes
// it in "Fast-key-erasure random-number generators" (2017): every request
// runs ChaCha20 under the current key, the first 32 bytes of the stream
// become the next key at once and the old key is gone, so the state taken
// afterwards tells nothing of what came out before. Entropy goes into a
// SHA-256 pool; a reseed hashes the pool into a new key.
//
// It takes no lock: random.cpp keeps the one the kernel uses behind its own.
class Csprng {
public:
    // Empty: the key is all zero and nothing is credited.
    void init();

    // Hashes `bytes` into the pool and credits `credit` 64ths of a bit.
    void absorb(const void* data, usize bytes, u64 credit);

    // Hashes the pool, and `extra` (fresh hardware bits, say, credited
    // nowhere), into the key, moves the pool's credit to the key, and starts
    // the pool afresh.
    void reseed(const void* extra, usize extra_bytes);

    // `bytes` of output, at most kChaChaBlockBytes - kChaChaKeyBytes, from one
    // block under the key; the block's first 32 bytes replace the key.
    void block_out(u8* out, usize bytes);

    // `bytes` of output, any number: one block yields the next key and a key
    // for the request, whose own stream fills `out`.
    void generate(u8* out, usize bytes);

    u64 pool_credit() const { return pool_credit_; }
    u64 key_credit() const { return key_credit_; }
    u64 reseeds() const { return reseeds_; }
    bool seeded() const { return key_credit_ >= kSeededCredit; }

    // For the tests: the key in force now.
    const u8 (&key_for_test() const)[kChaChaKeyBytes] { return key_; }

private:
    u8 key_[kChaChaKeyBytes]{};
    Sha256 pool_{};
    u64 pool_credit_ = 0;
    u64 key_credit_ = 0;
    u64 reseeds_ = 0;
};

// Fills `out` with the ChaCha20 stream of `key` from block 0 under the zero
// nonce, as Csprng::generate does with a request's key.
void chacha20_stream(const u8 (&key)[kChaChaKeyBytes], u8* out, usize bytes);

}
