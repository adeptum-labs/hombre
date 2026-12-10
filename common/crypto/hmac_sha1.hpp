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

#include "sha1.hpp"

namespace hombre::crypto {

// The states after absorbing key^ipad and key^opad: signing many short
// messages with one key then costs two compressions per message.
struct HmacSha1Key {
    Sha1 inner, outer;
};

void hmac_sha1_key(const u8* key, usize key_bytes, HmacSha1Key& out);  // keys over 64 bytes are hashed first

void hmac_sha1(const HmacSha1Key& key, const u8* data, usize bytes, u8 (&out)[kSha1Bytes]);
void hmac_sha1(const u8* key, usize key_bytes, const u8* data, usize bytes,
               u8 (&out)[kSha1Bytes]);

// Two-part message: data1 then data2 (for the PRF and EAPOL MIC without copies).
void hmac_sha1(const HmacSha1Key& key, const u8* data1, usize bytes1, const u8* data2,
               usize bytes2, u8 (&out)[kSha1Bytes]);

// PRF-n of IEEE 802.11 (label without its NUL; the function adds the 0x00 byte).
void prf_sha1(const u8* key, usize key_bytes, const char* label, const u8* data,
              usize data_bytes, u8* out, usize out_bytes);

}
