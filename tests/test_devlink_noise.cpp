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
#include "devlink/noise.hpp"
#include "devlink/pairing.hpp"
#include "third_party/monocypher/monocypher.h"

#include <cstring>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::devlink;

namespace {

using Bytes = std::vector<u8>;

Bytes from_hex(const char* text) {
    Bytes out;
    for (usize i = 0; text[i] != 0 && text[i + 1] != 0; i += 2) {
        auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
        out.push_back(static_cast<u8>(nibble(text[i]) << 4 | nibble(text[i + 1])));
    }
    return out;
}

std::string hex(const u8* data, usize bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (usize i = 0; i < bytes; ++i) {
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 0x0f]);
    }
    return out;
}

std::string hex(const Bytes& data) { return hex(data.data(), data.size()); }

Bytes text_bytes(const char* text) { return Bytes(text, text + std::strlen(text)); }

KeyPair key_pair(const char* secret_hex) {
    KeyPair pair;
    const Bytes secret = from_hex(secret_hex);
    std::memcpy(pair.secret, secret.data(), kKeyBytes);
    key_pair_from_secret(pair);
    return pair;
}

// The published test keys: the cacophony vectors' initiator (the PC) and
// responder (Hombre) static and ephemeral secrets.
constexpr const char* kInitStatic = "e61ef9919cde45dd5f82166404bd08e38bceb5dfdfded0a34c8df7ed542214d1";
constexpr const char* kInitEphemeral = "893e28b9dc6ca8d611ab664754b8ceb7bac5117349a4439a6b0569da977c464a";
constexpr const char* kRespStatic = "4a3acbfdb163dec651dfa3194dece676d437029c62a408b4c5ea9114246e4893";
constexpr const char* kRespEphemeral = "bbdb4cdbd309f1a1f2e1456967fe288cadd6f712d65dc7b7793d5e63da6b375b";

struct Pair {
    Handshake initiator;
    Handshake responder;
};

void start_pair(Pair& pair, const Bytes& prologue) {
    pair.initiator.start(Handshake::Role::Initiator, key_pair(kInitStatic),
                         key_pair(kInitEphemeral), prologue.data(), prologue.size());
    pair.responder.start(Handshake::Role::Responder, key_pair(kRespStatic),
                         key_pair(kRespEphemeral), prologue.data(), prologue.size());
}

// Writes one handshake message with `writer` and reads it with `reader`;
// returns the message, and checks the payload came through.
Bytes exchange(Handshake& writer, Handshake& reader, const Bytes& payload) {
    u8 out[256];
    usize out_bytes = 0;
    const u8 none = 0;
    CHECK(writer.write_message(payload.empty() ? &none : payload.data(), payload.size(), out,
                               sizeof out, out_bytes));
    u8 plain[256];
    usize plain_bytes = 0;
    CHECK(reader.read_message(out, out_bytes, plain, sizeof plain, plain_bytes));
    CHECK(Bytes(plain, plain + plain_bytes) == payload);
    return Bytes(out, out + out_bytes);
}

Bytes seal(CipherState& cipher, const Bytes& plain) {
    Bytes out(plain.size() + kTagBytes);
    CHECK(cipher.encrypt(nullptr, 0, plain.data(), plain.size(), out.data()));
    return out;
}

Bytes open(CipherState& cipher, const Bytes& sealed) {
    Bytes out(sealed.size() - kTagBytes + 1);
    CHECK(cipher.decrypt(nullptr, 0, sealed.data(), sealed.size(), out.data()));
    out.pop_back();
    return out;
}

// RFC 8439, 2.8.2. CipherState never makes this nonce (its first four bytes
// are zero), so the Monocypher calls it rests on are checked directly.
void aead_matches_rfc_8439() {
    const Bytes key = from_hex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    const Bytes nonce = from_hex("070000004041424344454647");
    const Bytes ad = from_hex("50515253c0c1c2c3c4c5c6c7");
    const Bytes plain = text_bytes("Ladies and Gentlemen of the class of '99: If I could offer you "
                                   "only one tip for the future, sunscreen would be it.");
    CHECK_EQ(plain.size(), 114u);
    Bytes cipher(plain.size());
    u8 mac[16];
    crypto_aead_ctx ctx;
    crypto_aead_init_ietf(&ctx, key.data(), nonce.data());
    crypto_aead_write(&ctx, cipher.data(), mac, ad.data(), ad.size(), plain.data(), plain.size());
    CHECK(hex(cipher) ==
          "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282fafb"
          "69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fab324e4fad6"
          "75945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116");
    CHECK(hex(mac, sizeof mac) == "1ae10b594f09e26a7e902ecbd0600691");

    Bytes back(plain.size());
    crypto_aead_init_ietf(&ctx, key.data(), nonce.data());
    CHECK_EQ(crypto_aead_read(&ctx, back.data(), mac, ad.data(), ad.size(), cipher.data(),
                              cipher.size()),
             0);
    CHECK(back == plain);
}

void cipher_state_rejects_changed_and_replayed_messages() {
    u8 key[kKeyBytes];
    for (u32 i = 0; i < kKeyBytes; ++i) {
        key[i] = static_cast<u8>(i * 7);
    }
    CipherState send;
    CipherState receive;
    send.init(key);
    receive.init(key);
    const Bytes ad = text_bytes("ad");
    const Bytes plain = text_bytes("a message");
    Bytes sealed(plain.size() + kTagBytes);
    CHECK(send.encrypt(ad.data(), ad.size(), plain.data(), plain.size(), sealed.data()));

    u8 out[64];
    Bytes changed = sealed;
    changed.back() ^= 0x01;  // the tag
    CHECK(!receive.decrypt(ad.data(), ad.size(), changed.data(), changed.size(), out));
    changed = sealed;
    changed[0] ^= 0x80;  // the text
    CHECK(!receive.decrypt(ad.data(), ad.size(), changed.data(), changed.size(), out));
    const Bytes other_ad = text_bytes("ae");
    CHECK(!receive.decrypt(other_ad.data(), other_ad.size(), sealed.data(), sealed.size(), out));
    CHECK(!receive.decrypt(ad.data(), ad.size(), sealed.data(), kTagBytes - 1, out));

    // The failures left the counter alone, so the real message still opens.
    CHECK(receive.decrypt(ad.data(), ad.size(), sealed.data(), sealed.size(), out));
    CHECK(Bytes(out, out + plain.size()) == plain);
    CHECK(!receive.decrypt(ad.data(), ad.size(), sealed.data(), sealed.size(), out));

    receive.wipe();
    CHECK(!receive.has_key());
    CHECK(!receive.decrypt(ad.data(), ad.size(), sealed.data(), sealed.size(), out));
}

void hmac_blake2b_matches_the_known_value() {
    const Bytes key = text_bytes("key");
    const Bytes message = text_bytes("The quick brown fox jumps over the lazy dog");
    u8 out[kHashBytes];
    // Split in two at an odd place, as Noise's HKDF splits its input.
    hmac_blake2b(key.data(), key.size(), message.data(), 9, message.data() + 9,
                 message.size() - 9, out);
    CHECK(hex(out, sizeof out) ==
          "92294f92c0dfb9b00ec9ae8bd94d7e7d8a036b885a499f149dfe2fd2199394aaaf6b8894a1730cccb2cd05"
          "0f9bcf5062a38b51b0dab33207f8ef35ae2c9df51b");
}

// The cacophony vector for Noise_XX_25519_ChaChaPoly_BLAKE2b.
void handshake_matches_cacophony() {
    Pair pair;
    start_pair(pair, from_hex("4a6f686e2047616c74"));
    const Bytes m0 = exchange(pair.initiator, pair.responder,
                              from_hex("4c756477696720766f6e204d69736573"));
    CHECK(hex(m0) == "ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c79444c756477696720"
                     "766f6e204d69736573");
    const Bytes m1 = exchange(pair.responder, pair.initiator,
                              from_hex("4d757272617920526f746862617264"));
    CHECK(hex(m1) ==
          "95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f1448088430505b6745ce64a5f33f0e8"
          "e3b83f11ce8802bca507f4f2d8b564dbe277e1966116e132faa2dfd70b8b077b9f94b913df5056ae131946"
          "9b824a98d54bbaa82c325595587064f978c4b6d104f7596e6f");
    const Bytes m2 = exchange(pair.initiator, pair.responder, from_hex("462e20412e20486179656b"));
    CHECK(hex(m2) ==
          "99579e1c1ee15e422a57ddd6b16d37087b17558e8369c18991b4b2ca3a824abf904cdcf5458b5431a75af0"
          "34ca9e9b982de039eaaf156775e2d580cd4e5ebae89c3f8cb2594b556d8a8169");

    const char* hash = "8cf47d7b3cb5804c0109d48e8bcdbee2cbb65687d8ea2c92994ca361fb86151ad93627b98936"
                       "cbb32de56e8abb21def3925011ac3e35db9cbeea73ab9a4392c2";
    CHECK(hex(pair.initiator.hash(), kHashBytes) == hash);
    CHECK(hex(pair.responder.hash(), kHashBytes) == hash);
    CHECK(hex(pair.initiator.remote_static(), kKeyBytes) ==
          hex(key_pair(kRespStatic).public_key, kKeyBytes));
    CHECK(hex(pair.responder.remote_static(), kKeyBytes) ==
          hex(key_pair(kInitStatic).public_key, kKeyBytes));

    CipherState init_send, init_receive, resp_send, resp_receive;
    CHECK(pair.initiator.split(init_send, init_receive));
    CHECK(pair.responder.split(resp_send, resp_receive));

    const Bytes p3 = from_hex("4361726c204d656e676572");
    const Bytes c3 = seal(resp_send, p3);
    CHECK(hex(c3) == "fc56eea290b3f3a21aac0c70cd5787b5ee99be37d2f4d751329b55");
    CHECK(open(init_receive, c3) == p3);
    const Bytes p4 = from_hex("4a65616e2d426170746973746520536179");
    const Bytes c4 = seal(init_send, p4);
    CHECK(hex(c4) == "bb31c9da10d5639a4cdb88a12f5c61de41bbc7df09bf75d94f8184fe4157f5c68f");
    CHECK(open(resp_receive, c4) == p4);
    const Bytes p5 = from_hex("457567656e2042f6686d20766f6e2042617765726b");
    const Bytes c5 = seal(resp_send, p5);
    CHECK(hex(c5) == "f6199cadb152fb27f82be0a0891ec76a33598ae92a46cab2fb5a8ed5bf48b7f267f8370af7");
    CHECK(open(init_receive, c5) == p5);
}

// The same keys under Hombre's prologue and empty payloads.
void handshake_matches_the_hombre_vectors() {
    Pair pair;
    start_pair(pair, text_bytes("HOMBRE-DEVLINK/1"));
    CHECK(hex(key_pair(kInitStatic).public_key, kKeyBytes) ==
          "6bc3822a2aa7f4e6981d6538692b3cdf3e6df9eea6ed269eb41d93c22757b75a");
    CHECK(hex(key_pair(kRespStatic).public_key, kKeyBytes) ==
          "31e0303fd6418d2f8c0e78b91f22e8caed0fbe48656dcf4767e4834f701b8f62");

    const Bytes m1 = exchange(pair.initiator, pair.responder, {});
    CHECK(hex(m1) == "ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c7944");
    const Bytes m2 = exchange(pair.responder, pair.initiator, {});
    CHECK(hex(m2) ==
          "95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f1448088430505b6745ce64a5f33f0e8"
          "e3b83f11ce8802bca507f4f2d8b564dbe277e19661328d86fd63f77657df58cf6f58c916fcb9b9ece1ed2e"
          "2f33753621d6cbd3ba01");
    const Bytes m3 = exchange(pair.initiator, pair.responder, {});
    CHECK(hex(m3) ==
          "99579e1c1ee15e422a57ddd6b16d37087b17558e8369c18991b4b2ca3a824abf646c59d65af68cbe044825"
          "4ff6439e17b082a327f4f2042619c4d38d6c1fe919");
    CHECK(hex(pair.responder.hash(), kHashBytes) ==
          "1b07519510dc04a6c113b4ba8690649d8fd747497a8121576e9055db4d84184e45c0ea2b8a4bfa431dc6c5"
          "0babf3165d99325d67f4fac9295624ec32463d4685");

    CipherState send, receive;
    CHECK(pair.responder.split(send, receive));
    const Bytes to_hombre = from_hex("3acb28e9f096f552129371df67cafa4d4693bec67d288a9b5bf7311649790514");
    const Bytes to_pc = from_hex("c3afbe61fd5761493bc55a143def98f3c8e12991c8371b0916351bc841727f89");
    CipherState known_to_hombre, known_to_pc;
    known_to_hombre.init(*reinterpret_cast<const u8(*)[kKeyBytes]>(to_hombre.data()));
    known_to_pc.init(*reinterpret_cast<const u8(*)[kKeyBytes]>(to_pc.data()));

    // WELCOME, mode 0, version 1, 5199800 bytes, CRC 0x1a2b3c4d, "Hombre".
    const Bytes welcome = from_hex("80000100b8574f004d3c2b1a06486f6d627265");
    const Bytes sealed = seal(send, welcome);
    CHECK(seal(known_to_pc, welcome) == sealed);
    CHECK_EQ(sealed.size(), 0x23u);
    CHECK(hex(sealed) == "3f379dce08a9d9cc30f5556415978e2a17c6950a484c62f291a49ac3a71e60e6633145");

    const Bytes request = text_bytes("a request");
    CHECK(open(receive, seal(known_to_hombre, request)) == request);
}

void low_order_ephemeral_fails_the_responder() {
    Pair pair;
    start_pair(pair, text_bytes("HOMBRE-DEVLINK/1"));
    const u8 zeros[kKeyBytes] = {};
    u8 plain[8];
    usize plain_bytes = 0;
    CHECK(pair.responder.read_message(zeros, sizeof zeros, plain, sizeof plain, plain_bytes));
    u8 out[128];
    usize out_bytes = 0;
    const u8 none = 0;
    CHECK(!pair.responder.write_message(&none, 0, out, sizeof out, out_bytes));
    CHECK_EQ(out_bytes, 0u);
    CHECK(!pair.responder.done());
}

void messages_out_of_order_fail() {
    Pair pair;
    start_pair(pair, text_bytes("HOMBRE-DEVLINK/1"));
    u8 out[128];
    usize out_bytes = 0;
    const u8 none = 0;
    CHECK(!pair.responder.write_message(&none, 0, out, sizeof out, out_bytes));
    CHECK(pair.initiator.write_message(&none, 0, out, sizeof out, out_bytes));
    usize plain_bytes = 0;
    u8 plain[8];
    CHECK(!pair.initiator.read_message(out, out_bytes, plain, sizeof plain, plain_bytes));
    // A failed handshake stays failed.
    CHECK(!pair.initiator.write_message(&none, 0, out, sizeof out, out_bytes));
    CipherState a, b;
    CHECK(!pair.initiator.split(a, b));
    CHECK(!a.has_key());
}

void short_messages_fail() {
    Pair pair;
    start_pair(pair, text_bytes("HOMBRE-DEVLINK/1"));
    u8 plain[8];
    usize plain_bytes = 0;
    u8 m1[32];
    usize m1_bytes = 0;
    const u8 none = 0;
    CHECK(pair.initiator.write_message(&none, 0, m1, sizeof m1, m1_bytes));
    CHECK(!pair.responder.read_message(m1, 31, plain, sizeof plain, plain_bytes));

    start_pair(pair, text_bytes("HOMBRE-DEVLINK/1"));
    exchange(pair.initiator, pair.responder, {});
    u8 m2[96];
    usize m2_bytes = 0;
    CHECK(pair.responder.write_message(&none, 0, m2, sizeof m2, m2_bytes));
    CHECK_EQ(m2_bytes, 96u);
    CHECK(!pair.initiator.read_message(m2, 95, plain, sizeof plain, plain_bytes));

    start_pair(pair, text_bytes("HOMBRE-DEVLINK/1"));
    exchange(pair.initiator, pair.responder, {});
    exchange(pair.responder, pair.initiator, {});
    u8 m3[64];
    usize m3_bytes = 0;
    CHECK(pair.initiator.write_message(&none, 0, m3, sizeof m3, m3_bytes));
    CHECK_EQ(m3_bytes, 64u);
    CHECK(!pair.responder.read_message(m3, 63, plain, sizeof plain, plain_bytes));
    CHECK(!pair.responder.done());
}

void small_output_buffers_fail() {
    Pair pair;
    start_pair(pair, text_bytes("HOMBRE-DEVLINK/1"));
    u8 out[31];
    usize out_bytes = 0;
    const u8 none = 0;
    CHECK(!pair.initiator.write_message(&none, 0, out, sizeof out, out_bytes));

    start_pair(pair, text_bytes("HOMBRE-DEVLINK/1"));
    u8 m1[48];
    const Bytes payload(16, 0x55);
    CHECK(pair.initiator.write_message(payload.data(), payload.size(), m1, sizeof m1, out_bytes));
    u8 plain[15];
    usize plain_bytes = 0;
    CHECK(!pair.responder.read_message(m1, out_bytes, plain, sizeof plain, plain_bytes));
}

void pairing_matches_the_vectors() {
    const Bytes h = from_hex("1b07519510dc04a6c113b4ba8690649d8fd747497a8121576e9055db4d84184e45c0ea"
                             "2b8a4bfa431dc6c50babf3165d99325d67f4fac9295624ec32463d4685");
    u8 hash[kHashBytes];
    std::memcpy(hash, h.data(), kHashBytes);
    u8 n_i[kNonceBytes];
    u8 n_r[kNonceBytes];
    std::memset(n_i, 0x11, sizeof n_i);
    std::memset(n_r, 0x22, sizeof n_r);

    u8 commit[kCommitBytes];
    pair_commit(hash, n_i, commit);
    CHECK(hex(commit, sizeof commit) ==
          "a834a82f0fc21c0779585fbf303d1a5296a35b8a70771f7253f3fdbc1a2173cb");
    CHECK_EQ(pair_code(hash, n_i, n_r), 811759u);
    // Either nonce changes the code.
    n_r[31] ^= 1;
    CHECK(pair_code(hash, n_i, n_r) != 811759u);

    u8 fp[kFingerprintBytes];
    fingerprint(key_pair(kRespStatic).public_key, fp);
    CHECK(hex(fp, sizeof fp) == "4113b32f2b678712");
    char fp_text[20];
    format_fingerprint(fp, fp_text);
    CHECK(std::string(fp_text) == "4113 b32f 2b67 8712");
}

void codes_are_shown_in_two_groups() {
    char text[8];
    format_code(811759, text);
    CHECK(std::string(text) == "811 759");
    format_code(5, text);
    CHECK(std::string(text) == "000 005");
    format_code(999999, text);
    CHECK(std::string(text) == "999 999");
}

}

int main() {
    aead_matches_rfc_8439();
    cipher_state_rejects_changed_and_replayed_messages();
    hmac_blake2b_matches_the_known_value();
    handshake_matches_cacophony();
    handshake_matches_the_hombre_vectors();
    low_order_ephemeral_fails_the_responder();
    messages_out_of_order_fail();
    short_messages_fail();
    small_output_buffers_fail();
    pairing_matches_the_vectors();
    codes_are_shown_in_two_groups();
    return check::finish("test_devlink_noise");
}
