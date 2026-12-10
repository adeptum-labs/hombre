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
#include "crypto/hmac_sha1.hpp"
#include "crypto/pbkdf2.hpp"
#include "crypto/sha1.hpp"
#include "crypto/wipe.hpp"

#include <string>
#include <vector>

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

std::string sha1_hex(const std::string& message) {
    u8 out[crypto::kSha1Bytes];
    crypto::sha1(reinterpret_cast<const u8*>(message.data()), message.size(), out);
    return hex(out, sizeof out);
}

std::string hmac_hex(const std::vector<u8>& key, const std::string& message) {
    u8 out[crypto::kSha1Bytes];
    crypto::hmac_sha1(key.data(), key.size(),
                      reinterpret_cast<const u8*>(message.data()), message.size(), out);
    return hex(out, sizeof out);
}

void hashes_the_fips_vectors() {
    CHECK(sha1_hex("") == std::string("da39a3ee5e6b4b0d3255bfef95601890afd80709"));
    CHECK(sha1_hex("abc") == std::string("a9993e364706816aba3e25717850c26c9cd0d89d"));
    CHECK(sha1_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          std::string("84983e441c3bd26ebaae4aa1f95129e5e54670f1"));
    CHECK(sha1_hex(std::string(1000000, 'a')) ==
          std::string("34aa973cd4c4daa4f61eeb2bdbad27316534016f"));
}

void absorbs_the_message_in_any_chunks() {
    const std::string message = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    const std::string longer = message + message + message + message;

    u8 expected[crypto::kSha1Bytes];
    crypto::sha1(reinterpret_cast<const u8*>(longer.data()), longer.size(), expected);

    crypto::Sha1 one_byte;
    one_byte.init();
    for (char c : longer) {
        one_byte.update(reinterpret_cast<const u8*>(&c), 1);
    }
    u8 out[crypto::kSha1Bytes];
    one_byte.final(out);
    CHECK(hex(out, sizeof out) == hex(expected, sizeof expected));

    crypto::Sha1 chunks;
    chunks.init();
    usize offset = 0;
    usize size = 63;
    while (offset < longer.size()) {
        const usize take = longer.size() - offset < size ? longer.size() - offset : size;
        chunks.update(reinterpret_cast<const u8*>(longer.data()) + offset, take);
        offset += take;
        size = size == 63u ? 65u : 63u;
    }
    chunks.final(out);
    CHECK(hex(out, sizeof out) == hex(expected, sizeof expected));
}

void authenticates_the_rfc_vectors() {
    CHECK(hmac_hex(std::vector<u8>(20, 0x0b), "Hi There") ==
          std::string("b617318655057264e28bc0b6fb378c8ef146be00"));
    CHECK(hmac_hex(std::vector<u8>{'J', 'e', 'f', 'e'}, "what do ya want for nothing?") ==
          std::string("effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"));

    const std::vector<u8> long_key(80, 0xaa);
    const std::string message = "Test Using Larger Than Block-Size Key - Hash Key First";
    crypto::HmacSha1Key keyed;
    crypto::hmac_sha1_key(long_key.data(), long_key.size(), keyed);
    u8 out[crypto::kSha1Bytes];
    crypto::hmac_sha1(keyed, reinterpret_cast<const u8*>(message.data()), message.size(), out);
    CHECK(hex(out, sizeof out) == std::string("aa4ae5e15272d00e95705637ce8a3b55ed402112"));
}

void signs_a_two_part_message_like_a_joined_one() {
    const std::string part1 = "Hi ";
    const std::string part2 = "There";
    const std::string joined = part1 + part2;

    const std::vector<u8> key(20, 0x0b);
    crypto::HmacSha1Key keyed;
    crypto::hmac_sha1_key(key.data(), key.size(), keyed);

    u8 split[crypto::kSha1Bytes];
    crypto::hmac_sha1(keyed, reinterpret_cast<const u8*>(part1.data()), part1.size(),
                      reinterpret_cast<const u8*>(part2.data()), part2.size(), split);

    u8 whole[crypto::kSha1Bytes];
    crypto::hmac_sha1(keyed, reinterpret_cast<const u8*>(joined.data()), joined.size(), whole);
    CHECK(hex(split, sizeof split) == hex(whole, sizeof whole));
}

void derives_the_prf_vectors() {
    u8 out[64];

    const std::vector<u8> key(20, 0x0b);
    crypto::prf_sha1(key.data(), key.size(), "prefix", reinterpret_cast<const u8*>("Hi There"),
                     8, out, sizeof out);
    CHECK(hex(out, sizeof out) ==
             std::string("bcd4c650b30b9684951829e0d75f9d54b862175ed9f00606e17d8da35402ffee75"
                         "df78c3d31e0f889f012120c0862beb67753e7439ae242edb8373698356cf5a"));

    const std::vector<u8> jefe{'J', 'e', 'f', 'e'};
    const std::string message = "what do ya want for nothing?";
    crypto::prf_sha1(jefe.data(), jefe.size(), "prefix-2",
                     reinterpret_cast<const u8*>(message.data()), message.size(), out,
                     sizeof out);
    CHECK(hex(out, sizeof out) ==
          std::string("47c4908e30c947521ad20be9053450ecbea23d3aa604b77326d8b3825ff7475c"
                      "06f51fb9c5313d1e9f90d897d134b72e090fc23150bc8414382043418678e700"));
}

void zeroes_the_whole_buffer() {
    u8 buffer[16];
    for (usize i = 0; i < sizeof buffer; ++i) {
        buffer[i] = 0xAA;
    }
    crypto::secure_zero(buffer, sizeof buffer);
    for (usize i = 0; i < sizeof buffer; ++i) {
        CHECK_EQ(buffer[i], static_cast<u8>(0));
    }
}

std::string pbkdf2_hex(const std::string& password, const std::string& salt, u32 iterations,
                       usize out_bytes) {
    std::vector<u8> out(out_bytes);
    crypto::pbkdf2_sha1(reinterpret_cast<const u8*>(password.data()), password.size(),
                        reinterpret_cast<const u8*>(salt.data()), salt.size(), iterations,
                        out.data(), out.size());
    return hex(out.data(), out.size());
}

void derives_the_pbkdf2_vectors() {
    CHECK(pbkdf2_hex("password", "salt", 1, 20) ==
          std::string("0c60c80f961f0e71f3a9b524af6012062fe037a6"));
    CHECK(pbkdf2_hex("password", "salt", 4096, 20) ==
          std::string("4b007901b765489abead49d926f721d065a429c1"));
}

void derives_the_wpa_psk_vectors() {
    CHECK(pbkdf2_hex("password", "IEEE", crypto::kWpaPskIterations, 32) ==
          std::string("f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e"));
    CHECK(pbkdf2_hex("ThisIsAPassword", "ThisIsASSID", crypto::kWpaPskIterations, 32) ==
          std::string("0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af"));
    CHECK(pbkdf2_hex(std::string(32, 'a'), std::string(32, 'Z'), crypto::kWpaPskIterations, 32) ==
          std::string("becb93866bb8c3832cb777c2f559807c8c59afcb6eae734885001300a981cc62"));
}

void derives_a_psk_in_slices() {
    const std::string password = "password";
    const std::string ssid = "IEEE";

    crypto::Pbkdf2Sha1 job;
    CHECK(job.start(reinterpret_cast<const u8*>(password.data()), password.size(),
                    reinterpret_cast<const u8*>(ssid.data()), ssid.size(),
                    crypto::kWpaPskIterations, 32));
    u32 steps = 0;
    while (!job.done()) {
        job.step(crypto::kPbkdf2SliceIterations);
        ++steps;
    }
    CHECK_EQ(steps, 16u);

    u8 psk[32];
    job.finish(psk);
    CHECK(hex(psk, sizeof psk) ==
          std::string("f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e"));
}

void steps_one_round_at_a_time() {
    const std::string password = "password";
    const std::string ssid = "IEEE";

    crypto::Pbkdf2Sha1 job;
    CHECK(job.start(reinterpret_cast<const u8*>(password.data()), password.size(),
                    reinterpret_cast<const u8*>(ssid.data()), ssid.size(),
                    crypto::kWpaPskIterations, 32));
    while (!job.done()) {
        job.step(1);
    }

    u8 psk[32];
    job.finish(psk);
    CHECK(hex(psk, sizeof psk) ==
          std::string("f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e"));
}

void wipes_the_job_when_finished() {
    const std::string password = "password";
    const std::string ssid = "IEEE";

    crypto::Pbkdf2Sha1 job;
    CHECK(job.start(reinterpret_cast<const u8*>(password.data()), password.size(),
                    reinterpret_cast<const u8*>(ssid.data()), ssid.size(),
                    crypto::kWpaPskIterations, 32));
    while (!job.done()) {
        job.step(crypto::kPbkdf2SliceIterations);
    }
    u8 psk[32];
    job.finish(psk);

    const auto* raw = reinterpret_cast<const u8*>(&job);
    for (usize i = 0; i < sizeof job; ++i) {
        CHECK_EQ(raw[i], static_cast<u8>(0));
    }
}

void recognises_a_passphrase() {
    CHECK(!crypto::wpa_passphrase_valid(std::string(7, 'a').c_str()));
    CHECK(!crypto::wpa_passphrase_valid(std::string(64, 'a').c_str()));
    CHECK(crypto::wpa_passphrase_valid(std::string(8, 'a').c_str()));
    CHECK(crypto::wpa_passphrase_valid(std::string(63, 'a').c_str()));

    std::string too_high(8, 'a');
    too_high[6] = static_cast<char>(0x7f);
    CHECK(!crypto::wpa_passphrase_valid(too_high.c_str()));

    std::string too_low(8, 'a');
    too_low[3] = static_cast<char>(0x1f);
    CHECK(!crypto::wpa_passphrase_valid(too_low.c_str()));

    std::string high_byte(8, 'a');
    high_byte[5] = static_cast<char>(0x80);
    CHECK(!crypto::wpa_passphrase_valid(high_byte.c_str()));
}

void parses_a_hex_psk() {
    const std::string good =
        "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e";
    CHECK_EQ(good.size(), static_cast<usize>(64));

    u8 psk[32];
    CHECK(crypto::wpa_parse_hex_psk(good.c_str(), psk));
    CHECK(hex(psk, sizeof psk) == good);

    std::string mixed = good;
    mixed[0] = 'F';
    CHECK(crypto::wpa_parse_hex_psk(mixed.c_str(), psk));
    CHECK(hex(psk, sizeof psk) == good);

    CHECK(!crypto::wpa_parse_hex_psk(good.substr(0, 63).c_str(), psk));
    CHECK(!crypto::wpa_parse_hex_psk((good + "e").c_str(), psk));

    std::string bad = good;
    bad[63] = 'g';
    CHECK(!crypto::wpa_parse_hex_psk(bad.c_str(), psk));
}

}

int main() {
    hashes_the_fips_vectors();
    absorbs_the_message_in_any_chunks();
    authenticates_the_rfc_vectors();
    signs_a_two_part_message_like_a_joined_one();
    derives_the_prf_vectors();
    zeroes_the_whole_buffer();
    derives_the_pbkdf2_vectors();
    derives_the_wpa_psk_vectors();
    derives_a_psk_in_slices();
    steps_one_round_at_a_time();
    wipes_the_job_when_finished();
    recognises_a_passphrase();
    parses_a_hex_psk();
    return check::finish("test_wifi_crypto");
}
