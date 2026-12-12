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

inline constexpr u32 kChaChaKeyBytes = 32;
inline constexpr u32 kChaChaNonceBytes = 12;
inline constexpr u32 kChaChaBlockBytes = 64;

// The ChaCha20 block function of RFC 8439, 2.3: 64 bytes of key stream for
// one block counter.
void chacha20_block(const u8 (&key)[kChaChaKeyBytes], u32 counter,
                    const u8 (&nonce)[kChaChaNonceBytes], u8 (&out)[kChaChaBlockBytes]);

// RFC 8439, 2.4: `bytes` of key stream from block `counter` on, xored into
// `in` (or taken as they are when `in` is null) and written to `out`, which
// may be `in`.
void chacha20_xor(const u8 (&key)[kChaChaKeyBytes], u32 counter,
                  const u8 (&nonce)[kChaChaNonceBytes], const u8* in, u8* out, usize bytes);

}
