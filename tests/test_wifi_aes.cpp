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

#include "check.hpp"
#include "crypto/aes128.hpp"
#include "crypto/aes_wrap.hpp"

#include <string>

using namespace hombre;

namespace {

std::string hex(const u8* data, usize bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (usize i = 0; i < bytes; ++i) {
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 0x0f]);
    }
    return out;
}

u8 hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return static_cast<u8>(c - '0');
    }
    return static_cast<u8>(c - 'a' + 10);
}

void from_hex(const char* text, u8* out, usize bytes) {
    for (usize i = 0; i < bytes; ++i) {
        out[i] = static_cast<u8>((hex_digit(text[i * 2]) << 4) | hex_digit(text[i * 2 + 1]));
    }
}

u32 xorshift(u32& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

void fill_random(u8* block, usize bytes, u32& state) {
    for (usize i = 0; i < bytes; ++i) {
        block[i] = static_cast<u8>(xorshift(state) >> 24);
    }
}

void encrypts_the_fips_vector() {
    u8 key[16];
    u8 plain[16];
    u8 expected[16];
    for (u32 i = 0; i < 16; ++i) {
        key[i] = static_cast<u8>(i);
        plain[i] = static_cast<u8>(i * 0x11);
    }
    from_hex("69c4e0d86a7b0430d8cdb78070b4c55a", expected, sizeof expected);

    crypto::Aes128 aes;
    aes.set_key(key);

    u8 cipher[16];
    aes.encrypt(plain, cipher);
    CHECK(hex(cipher, sizeof cipher) == hex(expected, sizeof expected));

    u8 back[16];
    aes.decrypt(cipher, back);
    CHECK(hex(back, sizeof back) == hex(plain, sizeof plain));
}

void pairs_two_blocks_in_one_pass() {
    u8 key[16];
    u32 seed = 0x12345678;
    fill_random(key, sizeof key, seed);

    crypto::Aes128 aes;
    aes.set_key(key);

    u32 state = 0x9e3779b9;
    for (u32 pair = 0; pair < 100; ++pair) {
        u8 a[16];
        u8 b[16];
        fill_random(a, sizeof a, state);
        fill_random(b, sizeof b, state);

        u8 out_a[16];
        u8 out_b[16];
        aes.encrypt2(a, b, out_a, out_b);

        u8 single_a[16];
        u8 single_b[16];
        aes.encrypt(a, single_a);
        aes.encrypt(b, single_b);

        CHECK(hex(out_a, sizeof out_a) == hex(single_a, sizeof single_a));
        CHECK(hex(out_b, sizeof out_b) == hex(single_b, sizeof single_b));
    }
}

void wraps_and_unwraps_the_rfc_vector() {
    u8 kek[16];
    u8 plain[16];
    u8 expected[24];
    from_hex("000102030405060708090a0b0c0d0e0f", kek, sizeof kek);
    from_hex("00112233445566778899aabbccddeeff", plain, sizeof plain);
    from_hex("1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5", expected, sizeof expected);

    u8 wrapped[24];
    crypto::aes_key_wrap(kek, plain, 2, wrapped);
    CHECK(hex(wrapped, sizeof wrapped) == hex(expected, sizeof expected));

    u8 back[16];
    CHECK(crypto::aes_key_unwrap(kek, wrapped, 2, back));
    CHECK(hex(back, sizeof back) == hex(plain, sizeof plain));
}

// The check value on its own is what no blocks would unwrap to.
void rejects_fewer_than_two_blocks() {
    const u8 kek[16] = {};
    const u8 forged[16] = {0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6};
    u8 out[8] = {};
    CHECK(!crypto::aes_key_unwrap(kek, forged, 0, out));
    CHECK(!crypto::aes_key_unwrap(kek, forged, 1, out));
}

void rejects_a_damaged_wrap() {
    u8 kek[16];
    u8 wrapped[24];
    from_hex("000102030405060708090a0b0c0d0e0f", kek, sizeof kek);
    from_hex("1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5", wrapped, sizeof wrapped);
    wrapped[17] = static_cast<u8>(wrapped[17] ^ 0x80);

    u8 out[16];
    for (usize i = 0; i < sizeof out; ++i) {
        out[i] = 0xAA;
    }

    CHECK(!crypto::aes_key_unwrap(kek, wrapped, 2, out));
    for (usize i = 0; i < sizeof out; ++i) {
        CHECK_EQ(out[i], static_cast<u8>(0));
    }
}

void wraps_the_group_key_data() {
    u8 kek[16];
    u8 key_data[24];
    u8 expected[32];
    // The KEK is PTK[16..31] of the four-way handshake, and the key data is
    // the group key KDE DD 16 00 0F AC 01, key id 1, then the 16-byte GTK.
    from_hex("7e2f0ae21bfe6b5a2ef30f6b5381dff2", kek, sizeof kek);
    from_hex("dd16000fac010100a0a1a2a3a4a5a6a7a8a9aaabacadaeaf", key_data, sizeof key_data);
    from_hex("315e91f474748fc016a295df3d5dec276f0c5dbc20169e522e783c974a90070f", expected,
             sizeof expected);

    u8 wrapped[32];
    crypto::aes_key_wrap(kek, key_data, 3, wrapped);
    CHECK(hex(wrapped, sizeof wrapped) == hex(expected, sizeof expected));

    u8 back[24];
    CHECK(crypto::aes_key_unwrap(kek, wrapped, 3, back));
    CHECK(hex(back, sizeof back) == hex(key_data, sizeof key_data));
}

}

int main() {
    encrypts_the_fips_vector();
    pairs_two_blocks_in_one_pass();
    wraps_and_unwraps_the_rfc_vector();
    rejects_fewer_than_two_blocks();
    rejects_a_damaged_wrap();
    wraps_the_group_key_data();
    return check::finish("test_wifi_aes");
}
