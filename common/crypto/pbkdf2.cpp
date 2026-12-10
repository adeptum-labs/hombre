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

#include "pbkdf2.hpp"
#include "wipe.hpp"

namespace {

using namespace hombre;

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

}

namespace hombre::crypto {

bool Pbkdf2Sha1::start(const u8* password, usize password_bytes, const u8* salt,
                       usize salt_bytes, u32 iterations, usize out_bytes) {
    const bool valid = salt_bytes <= sizeof salt_ && out_bytes >= 1 && out_bytes <= 40 &&
                       iterations >= 1;
    wipe();
    if (!valid) {
        return false;
    }

    hmac_sha1_key(password, password_bytes, key_);
    for (usize i = 0; i < salt_bytes; ++i) {
        salt_[i] = salt[i];
    }
    salt_bytes_ = static_cast<u32>(salt_bytes);
    iterations_ = iterations;
    out_bytes_ = out_bytes;
    active_ = true;
    return true;
}

bool Pbkdf2Sha1::step(u32 iterations) {
    while (active_ && iterations != 0) {
        --iterations;

        if (round_ == 0) {
            const u32 number = block_ + 1;
            const u8 index[4] = {
                static_cast<u8>(number >> 24), static_cast<u8>(number >> 16),
                static_cast<u8>(number >> 8), static_cast<u8>(number)};
            hmac_sha1(key_, salt_, salt_bytes_, index, sizeof index, u_[block_]);
            for (u32 i = 0; i < kSha1Bytes; ++i) {
                t_[block_][i] = u_[block_][i];
            }
            round_ = 1;
        } else {
            hmac_sha1(key_, u_[block_], kSha1Bytes, u_[block_]);
            for (u32 i = 0; i < kSha1Bytes; ++i) {
                t_[block_][i] ^= u_[block_][i];
            }
            ++round_;
        }

        if (round_ == iterations_) {
            ++block_;
            round_ = 0;
            active_ = block_ != (out_bytes_ + kSha1Bytes - 1) / kSha1Bytes;
        }
    }
    return !active_;
}

bool Pbkdf2Sha1::done() const {
    return !active_;
}

void Pbkdf2Sha1::finish(u8* out) {
    const u32 blocks = static_cast<u32>((out_bytes_ + kSha1Bytes - 1) / kSha1Bytes);
    usize copied = 0;
    for (u32 block = 0; block < blocks; ++block) {
        for (u32 i = 0; i < kSha1Bytes && copied < out_bytes_; ++i) {
            out[copied++] = t_[block][i];
        }
    }
    wipe();
}

void Pbkdf2Sha1::wipe() {
    secure_zero(this, sizeof *this);
}

void pbkdf2_sha1(const u8* password, usize password_bytes, const u8* salt, usize salt_bytes,
                 u32 iterations, u8* out, usize out_bytes) {
    Pbkdf2Sha1 job;
    if (!job.start(password, password_bytes, salt, salt_bytes, iterations, out_bytes)) {
        return;
    }
    while (!job.step(iterations)) {
    }
    job.finish(out);
}

bool wpa_passphrase_valid(const char* text) {
    if (text == nullptr) {
        return false;
    }
    usize length = 0;
    while (text[length] != '\0') {
        const auto c = static_cast<unsigned char>(text[length]);
        if (c < 0x20 || c > 0x7e) {
            return false;
        }
        ++length;
    }
    return length >= 8 && length <= 63;
}

bool wpa_parse_hex_psk(const char* text, u8 (&psk)[32]) {
    if (text == nullptr) {
        return false;
    }
    usize length = 0;
    while (text[length] != '\0') {
        if (length == 64) {
            return false;
        }
        ++length;
    }
    if (length != 64) {
        return false;
    }

    for (usize i = 0; i < 32; ++i) {
        const int high = hex_value(text[i * 2]);
        const int low = hex_value(text[i * 2 + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        psk[i] = static_cast<u8>((high << 4) | low);
    }
    return true;
}

}
