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
#include "crypto/aes_wrap.hpp"
#include "crypto/hmac_sha1.hpp"
#include "crypto/wipe.hpp"
#include "net/wifi_eapol.hpp"

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::wifi;

namespace hombre::net::wifi {

struct SupplicantTest {
    static void pairwise_key(const Supplicant& supplicant, u8 (&ptk)[48]) {
        for (u32 i = 0; i < 48; ++i) {
            ptk[i] = supplicant.tptk_[i];
        }
    }
};

}

namespace {

constexpr u32 kM1Bytes = 99;
constexpr u32 kM2Bytes = 121;
constexpr u32 kReplyBytes = 99;
constexpr u32 kRsnBytes = 22;
constexpr u32 kKeyDescriptorBytes = 95;
constexpr u32 kBodyLengthOffset = 2;
constexpr u32 kKeyInfoOffset = 5;
constexpr u32 kReplayOffset = 9;
constexpr u32 kNonceOffset = 17;
constexpr u32 kRscOffset = 65;
constexpr u32 kMicOffset = 81;
constexpr u32 kKeyDataLengthOffset = 97;
constexpr u32 kKeyDataOffset = 99;

constexpr u8 kGtk[16] = {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
                         0xA8, 0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF};
constexpr u8 kGtk2[16] = {0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7,
                          0xB8, 0xB9, 0xBA, 0xBB, 0xBC, 0xBD, 0xBE, 0xBF};
constexpr u64 kRsc = 0x0102030405060708;
constexpr u64 kRsc2 = 0x1122334455667788;
// The packet number in the counter: the six bytes CCMP has.
constexpr u64 kPnMask = 0x0000FFFFFFFFFFFF;

constexpr char kM2Hex[] =
    "0103007502010a00000000000000000001"
    "404142434445464748494a4b4c4d4e4f"
    "505152535455565758595a5b5c5d5e5f"
    "00000000000000000000000000000000"
    "00000000000000000000000000000000"
    "00000000000000000000000000000000"
    "001630140100000fac040100000fac040100000fac020000";
constexpr char kM2MicHex[] = "a4e1071c3c3e8766cc104e8aa1d035ce";

struct Vector {
    u8 pmk[32]{};
    u8 aa[6]{};
    u8 spa[6]{};
    u8 anonce[32]{};
    u8 snonce[32]{};
    u8 ptk[48]{};
};

struct Derived {
    u8 kck[16]{};
    u8 kek[16]{};
    u8 tk[16]{};
};

void copy(u8* dst, const u8* src, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        dst[i] = src[i];
    }
}

void zero(u8* dst, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        dst[i] = 0;
    }
}

bool same(const u8* a, const u8* b, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

u8 hex_digit(char c) {
    return static_cast<u8>(c <= '9' ? c - '0' : c - 'a' + 10);
}

void from_hex(const char* text, u8* out, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        out[i] = static_cast<u8>((hex_digit(text[2 * i]) << 4) | hex_digit(text[2 * i + 1]));
    }
}

u16 read_be16(const u8* at) {
    return static_cast<u16>((at[0] << 8) | at[1]);
}

u64 read_be64(const u8* at) {
    u64 value = 0;
    for (u32 i = 0; i < 8; ++i) {
        value = (value << 8) | at[i];
    }
    return value;
}

void write_be16(u8* at, u16 value) {
    at[0] = static_cast<u8>(value >> 8);
    at[1] = static_cast<u8>(value);
}

void write_be64(u8* at, u64 value) {
    for (u32 i = 0; i < 8; ++i) {
        at[i] = static_cast<u8>(value >> (56 - 8 * i));
    }
}

Vector four_way_vector() {
    Vector v;
    from_hex("f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e", v.pmk, 32);
    const u8 aa[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
    const u8 spa[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
    copy(v.aa, aa, 6);
    copy(v.spa, spa, 6);
    for (u32 i = 0; i < 32; ++i) {
        v.anonce[i] = static_cast<u8>(0x10 + i);
        v.snonce[i] = static_cast<u8>(0x40 + i);
    }
    from_hex("b91e5ead01589020ad0fbd39856ea5987e2f0ae21bfe6b5a2ef30f6b5381dff2"
             "9d6436e840213a91618e78e9c6271900", v.ptk, 48);
    return v;
}

Derived derive(const Vector& v) {
    Derived keys;
    copy(keys.kck, v.ptk, 16);
    copy(keys.kek, v.ptk + 16, 16);
    copy(keys.tk, v.ptk + 32, 16);
    return keys;
}

bool mic_valid(const u8* frame, u32 bytes, const u8 (&kck)[16]) {
    u8 copy_of_frame[kEapolMaxBytes];
    copy(copy_of_frame, frame, bytes);
    zero(copy_of_frame + kMicOffset, 16);
    u8 digest[crypto::kSha1Bytes];
    crypto::hmac_sha1(kck, 16, copy_of_frame, bytes, digest);
    const bool valid = same(digest, frame + kMicOffset, 16);
    crypto::secure_zero(digest, sizeof digest);
    crypto::secure_zero(copy_of_frame, sizeof copy_of_frame);
    return valid;
}

u32 build_m1(u64 replay, const u8 (&anonce)[32], u8* out, u32 capacity) {
    if (capacity < kM1Bytes) {
        return 0;
    }
    zero(out, kM1Bytes);
    out[0] = 1;
    out[1] = 3;
    write_be16(out + kBodyLengthOffset, static_cast<u16>(kKeyDescriptorBytes));
    out[4] = 2;
    write_be16(out + kKeyInfoOffset, 0x008A);
    write_be64(out + kReplayOffset, replay);
    copy(out + kNonceOffset, anonce, 32);
    return kM1Bytes;
}

u32 build_key_frame(u16 key_info, u64 replay, const u8* nonce, u64 rsc, const u8* key_data,
                    u32 key_data_bytes, const u8 (&kck)[16], u8* out, u32 capacity) {
    const u32 frame_bytes = kKeyDataOffset + key_data_bytes;
    if (out == nullptr || capacity < frame_bytes) {
        return 0;
    }
    zero(out, frame_bytes);
    out[0] = 1;
    out[1] = 3;
    write_be16(out + kBodyLengthOffset,
               static_cast<u16>(kKeyDescriptorBytes + key_data_bytes));
    out[4] = 2;
    write_be16(out + kKeyInfoOffset, key_info);
    write_be64(out + kReplayOffset, replay);
    if (nonce != nullptr) {
        copy(out + kNonceOffset, nonce, 32);
    }
    for (u32 i = 0; i < 8; ++i) {
        out[kRscOffset + i] = static_cast<u8>(rsc >> (8 * i));
    }
    write_be16(out + kKeyDataLengthOffset, static_cast<u16>(key_data_bytes));
    if (key_data_bytes != 0) {
        copy(out + kKeyDataOffset, key_data, key_data_bytes);
    }
    u8 digest[crypto::kSha1Bytes];
    crypto::hmac_sha1(kck, 16, out, frame_bytes, digest);
    copy(out + kMicOffset, digest, 16);
    crypto::secure_zero(digest, sizeof digest);
    return frame_bytes;
}

u32 build_m3(u64 replay, const u8 (&anonce)[32], const u8* rsn, u32 rsn_bytes,
             const u8 (&gtk)[16], u8 key_id, u64 rsc, const u8 (&kck)[16],
             const u8 (&kek)[16], u8* out, u32 capacity) {
    u8 plain[64];
    zero(plain, sizeof plain);
    u32 at = 0;
    copy(plain + at, rsn, rsn_bytes);
    at += rsn_bytes;
    plain[at++] = 0xDD;
    plain[at++] = 22;
    plain[at++] = 0x00;
    plain[at++] = 0x0F;
    plain[at++] = 0xAC;
    plain[at++] = 0x01;
    plain[at++] = static_cast<u8>(key_id & 0x03);
    plain[at++] = 0;
    copy(plain + at, gtk, 16);
    at += 16;
    if (at % 8 != 0) {
        plain[at++] = 0xDD;
        while (at % 8 != 0) {
            plain[at++] = 0;
        }
    }
    u8 wrapped[128];
    crypto::aes_key_wrap(kek, plain, at / 8, wrapped);
    const u32 length = build_key_frame(0x13CA, replay, anonce, rsc, wrapped, at + 8, kck,
                                       out, capacity);
    crypto::secure_zero(plain, sizeof plain);
    crypto::secure_zero(wrapped, sizeof wrapped);
    return length;
}

u32 build_g1(u64 replay, const u8 (&gtk)[16], u8 key_id, u64 rsc, const u8 (&kck)[16],
             const u8 (&kek)[16], u8* out, u32 capacity) {
    u8 plain[24];
    plain[0] = 0xDD;
    plain[1] = 22;
    plain[2] = 0x00;
    plain[3] = 0x0F;
    plain[4] = 0xAC;
    plain[5] = 0x01;
    plain[6] = static_cast<u8>(key_id & 0x03);
    plain[7] = 0;
    copy(plain + 8, gtk, 16);
    u8 wrapped[32];
    crypto::aes_key_wrap(kek, plain, 3, wrapped);
    const u32 length = build_key_frame(0x1382, replay, nullptr, rsc, wrapped, 32, kck,
                                       out, capacity);
    crypto::secure_zero(plain, sizeof plain);
    crypto::secure_zero(wrapped, sizeof wrapped);
    return length;
}

void start(Supplicant& supplicant, const Vector& v) {
    supplicant.begin(v.pmk, v.spa, v.aa, kStationRsn, kRsnBytes, nullptr, 0, v.snonce);
    u8 m1[kM1Bytes];
    CHECK_EQ(build_m1(1, v.anonce, m1, sizeof m1), kM1Bytes);
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m1, kM1Bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
}

u32 build_m3_default(const Vector& v, const Derived& keys, u64 replay, const u8* rsn,
                     u32 rsn_bytes, u8* out, u32 capacity) {
    return build_m3(replay, v.anonce, rsn, rsn_bytes, kGtk, 1, kRsc, keys.kck, keys.kek,
                    out, capacity);
}

void derives_the_pairwise_key() {
    const Vector v = four_way_vector();
    Supplicant supplicant;
    start(supplicant, v);

    u8 ptk[48];
    SupplicantTest::pairwise_key(supplicant, ptk);
    CHECK(same(ptk, v.ptk, 48));
}

void builds_the_second_message() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    supplicant.begin(v.pmk, v.spa, v.aa, kStationRsn, kRsnBytes, nullptr, 0, v.snonce);

    u8 m1[kM1Bytes];
    CHECK_EQ(build_m1(1, v.anonce, m1, sizeof m1), kM1Bytes);
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m1, kM1Bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK(supplicant.sent_m2());

    u8 expected[kM2Bytes];
    from_hex(kM2Hex, expected, kM2Bytes);
    from_hex(kM2MicHex, expected + kMicOffset, 16);

    CHECK_EQ(reply_bytes, kM2Bytes);
    CHECK(same(reply, expected, kM2Bytes));
    CHECK(mic_valid(reply, reply_bytes, keys.kck));
}

void completes_the_handshake() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);
    CHECK(!supplicant.keys_in_place());

    u8 m3[256];
    const u32 m3_bytes = build_m3_default(v, keys, 2, kStationRsn, kRsnBytes, m3,
                                          sizeof m3);
    CHECK(m3_bytes != 0);
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK_EQ(reply_bytes, kReplyBytes);
    CHECK_EQ(read_be16(reply + kKeyInfoOffset), static_cast<u16>(0x030A));
    CHECK_EQ(read_be64(reply + kReplayOffset), static_cast<u64>(2));
    CHECK(mic_valid(reply, reply_bytes, keys.kck));
    CHECK_EQ(reply[kKeyDataLengthOffset], static_cast<u8>(0));
    CHECK_EQ(reply[kKeyDataLengthOffset + 1], static_cast<u8>(0));

    u8 tk[16];
    CHECK(supplicant.take_pairwise(tk));
    CHECK(same(tk, keys.tk, 16));
    CHECK(!supplicant.take_pairwise(tk));

    u8 gtk[16];
    u8 key_id = 0;
    u64 rsc = 0;
    CHECK(supplicant.take_group(gtk, key_id, rsc));
    CHECK(same(gtk, kGtk, 16));
    CHECK_EQ(key_id, static_cast<u8>(1));
    CHECK_EQ(rsc, kRsc & kPnMask);
    CHECK(supplicant.keys_in_place());
    CHECK(!supplicant.take_group(gtk, key_id, rsc));
}

void refuses_a_changed_mic() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);

    u8 m3[256];
    const u32 m3_bytes = build_m3_default(v, keys, 2, kStationRsn, kRsnBytes, m3,
                                          sizeof m3);
    m3[kMicOffset] = static_cast<u8>(m3[kMicOffset] ^ 0x01);
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Failed);
    CHECK(supplicant.failure() == EapolFailure::MicMismatch);

    u8 tk[16];
    CHECK(!supplicant.take_pairwise(tk));
    u8 gtk[16];
    u8 key_id = 0;
    u64 rsc = 0;
    CHECK(!supplicant.take_group(gtk, key_id, rsc));
}

void refuses_a_changed_anonce() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);

    u8 other[32];
    for (u32 i = 0; i < 32; ++i) {
        other[i] = static_cast<u8>(0x80 + i);
    }
    u8 m3[256];
    const u32 m3_bytes = build_m3(2, other, kStationRsn, kRsnBytes, kGtk, 1, kRsc,
                                  keys.kck, keys.kek, m3, sizeof m3);
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Failed);
    CHECK(supplicant.failure() == EapolFailure::AnonceChanged);

    u8 tk[16];
    CHECK(!supplicant.take_pairwise(tk));
}

void refuses_a_different_rsn() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);

    u8 rsn[kRsnBytes];
    copy(rsn, kStationRsn, kRsnBytes);
    rsn[kRsnBytes - 1] = static_cast<u8>(rsn[kRsnBytes - 1] ^ 0x01);
    u8 m3[256];
    const u32 m3_bytes = build_m3_default(v, keys, 2, rsn, kRsnBytes, m3, sizeof m3);
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Failed);
    CHECK(supplicant.failure() == EapolFailure::RsnMismatch);
}

void ignores_a_replayed_m3() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);

    u8 m3[256];
    const u32 m3_bytes = build_m3_default(v, keys, 2, kStationRsn, kRsnBytes, m3,
                                          sizeof m3);
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Ignored);
    CHECK(supplicant.failure() == EapolFailure::Replay);
}

void answers_a_retransmitted_m3() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);

    u8 m3[256];
    u32 m3_bytes = build_m3_default(v, keys, 2, kStationRsn, kRsnBytes, m3, sizeof m3);
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);

    u8 tk[16];
    CHECK(supplicant.take_pairwise(tk));
    u8 gtk[16];
    u8 key_id = 0;
    u64 rsc = 0;
    CHECK(supplicant.take_group(gtk, key_id, rsc));

    m3_bytes = build_m3_default(v, keys, 3, kStationRsn, kRsnBytes, m3, sizeof m3);
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK_EQ(reply_bytes, kReplyBytes);
    CHECK_EQ(read_be16(reply + kKeyInfoOffset), static_cast<u16>(0x030A));
    CHECK(!supplicant.take_pairwise(tk));
    CHECK(!supplicant.take_group(gtk, key_id, rsc));
}

// The first message is not signed, so anyone can send one.
void survives_a_forged_replay_counter() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);

    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    u8 m1[kM1Bytes];
    const u32 m1_bytes = build_m1(1000, v.anonce, m1, sizeof m1);
    CHECK_EQ(supplicant.receive(m1, m1_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);

    u8 m3[256];
    const u32 m3_bytes = build_m3_default(v, keys, 2, kStationRsn, kRsnBytes, m3,
                                          sizeof m3);
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
}

void never_installs_a_key_twice() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);

    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    u8 m1[kM1Bytes];
    u32 m1_bytes = build_m1(1, v.anonce, m1, sizeof m1);
    CHECK_EQ(supplicant.receive(m1, m1_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);

    u8 m3[256];
    u32 m3_bytes = build_m3_default(v, keys, 2, kStationRsn, kRsnBytes, m3, sizeof m3);
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    u8 tk[16];
    CHECK(supplicant.take_pairwise(tk));
    u8 gtk[16];
    u8 key_id = 0;
    u64 rsc = 0;
    CHECK(supplicant.take_group(gtk, key_id, rsc));

    u8 other[32];
    copy(other, v.anonce, sizeof other);
    other[0] = static_cast<u8>(other[0] ^ 0x01);
    m1_bytes = build_m1(3, other, m1, sizeof m1);
    CHECK_EQ(supplicant.receive(m1, m1_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    m1_bytes = build_m1(3, v.anonce, m1, sizeof m1);
    CHECK_EQ(supplicant.receive(m1, m1_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);

    m3_bytes = build_m3_default(v, keys, 4, kStationRsn, kRsnBytes, m3, sizeof m3);
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK(!supplicant.take_pairwise(tk));
    CHECK(supplicant.keys_in_place());
}

void keeps_its_key_through_a_forged_first_message() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);

    u8 m3[256];
    const u32 m3_bytes = build_m3_default(v, keys, 2, kStationRsn, kRsnBytes, m3,
                                          sizeof m3);
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    u8 tk[16];
    CHECK(supplicant.take_pairwise(tk));
    u8 gtk[16];
    u8 key_id = 0;
    u64 rsc = 0;
    CHECK(supplicant.take_group(gtk, key_id, rsc));

    u8 other[32];
    copy(other, v.anonce, sizeof other);
    other[0] = static_cast<u8>(other[0] ^ 0x01);
    u8 m1[kM1Bytes];
    const u32 m1_bytes = build_m1(3, other, m1, sizeof m1);
    CHECK_EQ(supplicant.receive(m1, m1_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK(supplicant.keys_in_place());

    u8 g1[256];
    const u32 g1_bytes = build_g1(4, kGtk2, 2, kRsc2, keys.kck, keys.kek, g1, sizeof g1);
    CHECK_EQ(supplicant.receive(g1, g1_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK(supplicant.take_group(gtk, key_id, rsc));
}

void updates_the_group_key() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);

    u8 m3[256];
    const u32 m3_bytes = build_m3_default(v, keys, 2, kStationRsn, kRsnBytes, m3,
                                          sizeof m3);
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    CHECK_EQ(supplicant.receive(m3, m3_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    u8 tk[16];
    CHECK(supplicant.take_pairwise(tk));
    u8 gtk[16];
    u8 key_id = 0;
    u64 rsc = 0;
    CHECK(supplicant.take_group(gtk, key_id, rsc));

    u8 g1[256];
    const u32 g1_bytes = build_g1(4, kGtk2, 2, kRsc2, keys.kck, keys.kek, g1, sizeof g1);
    CHECK_EQ(supplicant.receive(g1, g1_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK_EQ(reply_bytes, kReplyBytes);
    CHECK_EQ(read_be16(reply + kKeyInfoOffset), static_cast<u16>(0x0302));
    CHECK_EQ(read_be64(reply + kReplayOffset), static_cast<u64>(4));
    CHECK(mic_valid(reply, reply_bytes, keys.kck));

    CHECK(supplicant.take_group(gtk, key_id, rsc));
    CHECK(same(gtk, kGtk2, 16));
    CHECK_EQ(key_id, static_cast<u8>(2));
    CHECK_EQ(rsc, kRsc2 & kPnMask);

    const u32 again_bytes = build_g1(5, kGtk2, 2, kRsc2, keys.kck, keys.kek, g1,
                                     sizeof g1);
    CHECK_EQ(supplicant.receive(g1, again_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Reply);
    CHECK(!supplicant.take_group(gtk, key_id, rsc));
}

void refuses_bad_key_data_lengths() {
    const Vector v = four_way_vector();
    const Derived keys = derive(v);
    Supplicant supplicant;
    start(supplicant, v);

    u8 junk[32];
    for (u32 i = 0; i < 32; ++i) {
        junk[i] = static_cast<u8>(i);
    }
    u8 reply[kEapolMaxBytes];
    u32 reply_bytes = 0;
    u8 frame[256];

    u32 frame_bytes = build_key_frame(0x13CA, 2, v.anonce, 0, junk, 23, keys.kck, frame,
                                      sizeof frame);
    CHECK_EQ(supplicant.receive(frame, frame_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Failed);
    CHECK(supplicant.failure() == EapolFailure::BadKeyData);

    frame_bytes = build_key_frame(0x13CA, 2, v.anonce, 0, junk, 25, keys.kck, frame,
                                  sizeof frame);
    CHECK_EQ(supplicant.receive(frame, frame_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Failed);
    CHECK(supplicant.failure() == EapolFailure::BadKeyData);

    frame_bytes = build_m3_default(v, keys, 2, kStationRsn, kRsnBytes, frame,
                                   sizeof frame);
    CHECK(frame_bytes != 0);
    frame[kKeyDataLengthOffset] = 0x03;
    frame[kKeyDataLengthOffset + 1] = 0xE8;
    CHECK_EQ(supplicant.receive(frame, frame_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Failed);
    CHECK(supplicant.failure() == EapolFailure::BadLength);

    frame_bytes = build_m3_default(v, keys, 2, kStationRsn, kRsnBytes, frame,
                                   sizeof frame);
    frame[kBodyLengthOffset] = 0x01;
    frame[kBodyLengthOffset + 1] = 0x00;
    CHECK_EQ(supplicant.receive(frame, frame_bytes, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Failed);
    CHECK(supplicant.failure() == EapolFailure::BadLength);

    CHECK_EQ(supplicant.receive(frame, frame_bytes - 10, reply, sizeof reply, reply_bytes),
             Supplicant::Result::Failed);
    CHECK(supplicant.failure() == EapolFailure::BadLength);
}

void wipes_every_secret() {
    const Vector v = four_way_vector();
    Supplicant supplicant;
    start(supplicant, v);
    supplicant.wipe();

    const u8* raw = reinterpret_cast<const u8*>(&supplicant);
    for (usize i = 0; i < sizeof supplicant; ++i) {
        CHECK_EQ(raw[i], static_cast<u8>(0));
    }
}

}

int main() {
    derives_the_pairwise_key();
    builds_the_second_message();
    completes_the_handshake();
    refuses_a_changed_mic();
    refuses_a_changed_anonce();
    refuses_a_different_rsn();
    ignores_a_replayed_m3();
    answers_a_retransmitted_m3();
    survives_a_forged_replay_counter();
    never_installs_a_key_twice();
    keeps_its_key_through_a_forged_first_message();
    updates_the_group_key();
    refuses_bad_key_data_lengths();
    wipes_every_secret();
    return check::finish("test_wifi_eapol");
}
