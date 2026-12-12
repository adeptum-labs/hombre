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

#include "../../third_party/monocypher/monocypher.h"
#include "noise.hpp"

namespace hombre::devlink {

// Pairing commits the PC to its nonce before it sees Hombre's, so neither
// side can steer the 6-digit code the owner compares.
inline constexpr char kCommitDomain[] = "HOMBRE-PAIR-COMMIT";
inline constexpr char kCodeDomain[] = "HOMBRE-PAIR-CODE";
inline constexpr u32 kCodeModulus = 1000000;
inline constexpr usize kNonceBytes = 32;
inline constexpr usize kCommitBytes = 32;
inline constexpr usize kFingerprintBytes = 8;

// BLAKE2b-256(kCommitDomain || h || n_i), without the domain's terminator.
inline void pair_commit(const u8 (&h)[kHashBytes], const u8 (&n_i)[kNonceBytes],
                        u8 (&out)[kCommitBytes]) {
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, kCommitBytes);
    crypto_blake2b_update(&ctx, reinterpret_cast<const u8*>(kCommitDomain),
                          sizeof kCommitDomain - 1);
    crypto_blake2b_update(&ctx, h, kHashBytes);
    crypto_blake2b_update(&ctx, n_i, kNonceBytes);
    crypto_blake2b_final(&ctx, out);
}

// LE64 of the first 8 bytes of BLAKE2b-256(kCodeDomain || h || n_i || n_r),
// mod 10^6.
inline u32 pair_code(const u8 (&h)[kHashBytes], const u8 (&n_i)[kNonceBytes],
                     const u8 (&n_r)[kNonceBytes]) {
    u8 hash[32];
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, sizeof hash);
    crypto_blake2b_update(&ctx, reinterpret_cast<const u8*>(kCodeDomain), sizeof kCodeDomain - 1);
    crypto_blake2b_update(&ctx, h, kHashBytes);
    crypto_blake2b_update(&ctx, n_i, kNonceBytes);
    crypto_blake2b_update(&ctx, n_r, kNonceBytes);
    crypto_blake2b_final(&ctx, hash);
    u64 value = 0;
    for (u32 i = 0; i < 8; ++i) {
        value |= static_cast<u64>(hash[i]) << (8 * i);
    }
    return static_cast<u32>(value % kCodeModulus);
}

// The first 8 bytes of BLAKE2b-256(public key).
inline void fingerprint(const u8 (&public_key)[kKeyBytes], u8 (&out)[kFingerprintBytes]) {
    u8 hash[32];
    crypto_blake2b(hash, sizeof hash, public_key, kKeyBytes);
    for (usize i = 0; i < kFingerprintBytes; ++i) {
        out[i] = hash[i];
    }
}

// "811 759".
inline void format_code(u32 code, char (&out)[8]) {
    code %= kCodeModulus;
    u32 divisor = kCodeModulus / 10;
    usize at = 0;
    for (u32 digit = 0; digit < 6; ++digit) {
        if (digit == 3) {
            out[at++] = ' ';
        }
        out[at++] = static_cast<char>('0' + code / divisor % 10);
        divisor /= 10;
    }
    out[at] = '\0';
}

// "4113 b32f 2b67 8712".
inline void format_fingerprint(const u8 (&fp)[kFingerprintBytes], char (&out)[20]) {
    static constexpr char digits[] = "0123456789abcdef";
    usize at = 0;
    for (usize i = 0; i < kFingerprintBytes; ++i) {
        if (i != 0 && i % 2 == 0) {
            out[at++] = ' ';
        }
        out[at++] = digits[fp[i] >> 4];
        out[at++] = digits[fp[i] & 0x0f];
    }
    out[at] = '\0';
}

}
