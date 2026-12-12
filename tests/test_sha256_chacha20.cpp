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
#include "crypto/chacha20.hpp"
#include "crypto/sha256.hpp"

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

std::string sha256_hex(const std::string& message) {
    u8 out[crypto::kSha256Bytes];
    crypto::sha256(message.data(), message.size(), out);
    return hex(out, sizeof out);
}

// FIPS 180-4 examples, as NIST's "Cryptographic Standards and Guidelines:
// Examples with Intermediate Values" give them.
void hashes_the_fips_vectors() {
    CHECK(sha256_hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    // A million 'a's, fed in uneven pieces across the block edges.
    crypto::Sha256 hash;
    hash.init();
    const std::string piece(997, 'a');
    usize left = 1000000;
    while (left != 0) {
        const usize take = left < piece.size() ? left : piece.size();
        hash.update(piece.data(), take);
        left -= take;
    }
    u8 out[crypto::kSha256Bytes];
    hash.final(out);
    CHECK(hex(out, sizeof out) ==
          "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

void key_of_bytes(u8 (&key)[crypto::kChaChaKeyBytes]) {
    for (u32 i = 0; i < sizeof key; ++i) {
        key[i] = static_cast<u8>(i);
    }
}

// RFC 8439, 2.3.2, 2.4.2 and A.1.
void runs_the_rfc_8439_vectors() {
    u8 key[crypto::kChaChaKeyBytes];
    key_of_bytes(key);
    const u8 nonce1[crypto::kChaChaNonceBytes] = {0, 0, 0, 9, 0, 0, 0, 0x4a, 0, 0, 0, 0};
    u8 block[crypto::kChaChaBlockBytes];
    crypto::chacha20_block(key, 1, nonce1, block);
    CHECK(hex(block, sizeof block) ==
          "10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e"
          "d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e");

    const u8 nonce2[crypto::kChaChaNonceBytes] = {0, 0, 0, 0, 0, 0, 0, 0x4a, 0, 0, 0, 0};
    const std::string text =
        "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for "
        "the future, sunscreen would be it.";
    std::vector<u8> data(text.begin(), text.end());
    crypto::chacha20_xor(key, 1, nonce2, data.data(), data.data(), data.size());
    CHECK(hex(data.data(), data.size()) ==
          "6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0b"
          "f91b65c5524733ab8f593dabcd62b3571639d624e65152ab8f530c359f0861d8"
          "07ca0dbf500d6a6156a38e088a22b65e52bc514d16ccf806818ce91ab7793736"
          "5af90bbf74a35be6b40b8eedf2785e42874d");
    crypto::chacha20_xor(key, 1, nonce2, data.data(), data.data(), data.size());
    CHECK(std::string(data.begin(), data.end()) == text);

    const u8 zero_key[crypto::kChaChaKeyBytes]{};
    const u8 zero_nonce[crypto::kChaChaNonceBytes]{};
    crypto::chacha20_block(zero_key, 0, zero_nonce, block);
    CHECK(hex(block, sizeof block) ==
          "76b8e0ada0f13d90405d6ae55386bd28bdd219b8a08ded1aa836efcc8b770dc7"
          "da41597c5157488d7724e03fb8d84a376a43b8f41518a11cc387b669b2ee6586");
}

}

int main() {
    hashes_the_fips_vectors();
    runs_the_rfc_8439_vectors();
    return check::finish("test_sha256_chacha20");
}
