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

#include "aes_wrap.hpp"
#include "aes128.hpp"
#include "wipe.hpp"

namespace {

using namespace hombre;

constexpr u8 kKeyWrapIv[8] = {0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6};

void copy_bytes(u8* dst, const u8* src, usize bytes) {
    for (usize i = 0; i < bytes; ++i) {
        dst[i] = src[i];
    }
}

}

namespace hombre::crypto {

void aes_key_wrap(const u8 (&kek)[16], const u8* plain, u32 n, u8* out) {
    if (n < 2) {
        return;
    }
    Aes128 aes;
    aes.set_key(kek);

    u8 a[8];
    copy_bytes(a, kKeyWrapIv, sizeof a);
    for (u32 i = 0; i < n; ++i) {
        const usize offset = static_cast<usize>(i) * 8;
        copy_bytes(out + offset + 8, plain + offset, 8);
    }

    u8 block[16];
    for (u32 j = 0; j < 6; ++j) {
        for (u32 i = 1; i <= n; ++i) {
            const usize offset = static_cast<usize>(i) * 8;
            copy_bytes(block, a, 8);
            copy_bytes(block + 8, out + offset, 8);
            aes.encrypt(block, block);
            const u64 t = static_cast<u64>(n) * j + i;
            for (u32 k = 0; k < 8; ++k) {
                a[k] = block[k] ^ static_cast<u8>(t >> (56 - 8 * k));
            }
            copy_bytes(out + offset, block + 8, 8);
        }
    }
    copy_bytes(out, a, 8);

    crypto::secure_zero(a, sizeof a);
    crypto::secure_zero(block, sizeof block);
}

bool aes_key_unwrap(const u8 (&kek)[16], const u8* wrapped, u32 n, u8* out) {
    // Fewer than two blocks is no wrapped key: with none, nothing would be
    // decrypted and the check value alone would pass without the key.
    if (n < 2) {
        return false;
    }
    Aes128 aes;
    aes.set_key(kek);

    u8 a[8];
    copy_bytes(a, wrapped, sizeof a);
    for (u32 i = 0; i < n; ++i) {
        const usize offset = static_cast<usize>(i) * 8;
        copy_bytes(out + offset, wrapped + offset + 8, 8);
    }

    u8 block[16];
    for (u32 j = 6; j != 0;) {
        --j;
        for (u32 i = n; i > 0; --i) {
            const u64 t = static_cast<u64>(n) * j + i;
            for (u32 k = 0; k < 8; ++k) {
                block[k] = a[k] ^ static_cast<u8>(t >> (56 - 8 * k));
            }
            // The output has no leading block, so the first is at its start.
            u8* const r = out + static_cast<usize>(i - 1) * 8;
            copy_bytes(block + 8, r, 8);
            aes.decrypt(block, block);
            copy_bytes(a, block, 8);
            copy_bytes(r, block + 8, 8);
        }
    }

    // Every byte is compared, so the time taken says nothing about which
    // one differs.
    u8 difference = 0;
    for (u32 i = 0; i < 8; ++i) {
        difference = static_cast<u8>(difference | (a[i] ^ kKeyWrapIv[i]));
    }
    const bool intact = difference == 0;
    crypto::secure_zero(a, sizeof a);
    crypto::secure_zero(block, sizeof block);
    if (!intact) {
        crypto::secure_zero(out, static_cast<usize>(n) * 8);
    }
    return intact;
}

}
