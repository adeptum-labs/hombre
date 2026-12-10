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

#include "hmac_sha1.hpp"

namespace hombre::crypto {

inline constexpr u32 kWpaPskIterations = 4096;
inline constexpr u32 kPbkdf2SliceIterations = 512;  // what one tick may do

// PBKDF2-HMAC-SHA1 (RFC 8018) done a slice at a time. Holds the keyed HMAC
// states, which are as secret as the password; wipe() clears everything.
class Pbkdf2Sha1 {
public:
    // salt at most 64 bytes, out_bytes 1..40. False (nothing kept) otherwise.
    bool start(const u8* password, usize password_bytes, const u8* salt, usize salt_bytes,
               u32 iterations, usize out_bytes);
    // Does up to `iterations` more HMAC rounds over all blocks. True when done.
    bool step(u32 iterations);
    bool done() const;
    // Copies the result (out_bytes) and wipes the job.
    void finish(u8* out);
    void wipe();
    ~Pbkdf2Sha1() { wipe(); }
private:
    HmacSha1Key key_;
    u8 salt_[64]; u32 salt_bytes_ = 0;
    u8 u_[2][kSha1Bytes], t_[2][kSha1Bytes];
    u32 iterations_ = 0, block_ = 0, round_ = 0; usize out_bytes_ = 0;
    bool active_ = false;
};

// Whole run, for tests and normal context.
void pbkdf2_sha1(const u8* password, usize password_bytes, const u8* salt, usize salt_bytes,
                 u32 iterations, u8* out, usize out_bytes);
// True when text is a WPA passphrase: 8..63 bytes of 0x20..0x7E.
bool wpa_passphrase_valid(const char* text);
// True when text is exactly 64 hex digits; fills psk.
bool wpa_parse_hex_psk(const char* text, u8 (&psk)[32]);

}
