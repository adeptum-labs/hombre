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
#include "net/net_types.hpp"
#include "net/wifi_ccmp.hpp"

#include <string>

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::wifi;

namespace {

constexpr u32 kHeaderBytes = 24;
constexpr u32 kQosHeaderBytes = 26;
constexpr u32 kPayloadBytes = 20;
constexpr u64 kVectorPn = 0xB5039776E70C;

constexpr u8 kVectorHeader[kHeaderBytes] = {
    0x08, 0x48, 0xC3, 0x2C, 0x0F, 0xD2, 0xE1, 0x28, 0xA5, 0x7C, 0x50, 0x30,
    0xF1, 0x84, 0x44, 0x08, 0xAB, 0xAE, 0xA5, 0xB8, 0xFC, 0xBA, 0x80, 0x33};
constexpr u8 kVectorPlain[kPayloadBytes] = {
    0xF8, 0xBA, 0x1A, 0x55, 0xD0, 0x2F, 0x85, 0xAE, 0x96, 0x7B,
    0xB6, 0x2F, 0xB6, 0xCD, 0xA8, 0xEB, 0x7E, 0x78, 0xA0, 0x50};
constexpr u8 kVectorCipher[kPayloadBytes] = {
    0xF3, 0xD0, 0xA2, 0xFE, 0x9A, 0x3D, 0xBF, 0x23, 0x42, 0xA6,
    0x43, 0xE4, 0x32, 0x46, 0xE8, 0x0C, 0x3C, 0x04, 0xD0, 0x19};
constexpr u8 kVectorMic[kCcmpMicBytes] = {0x78, 0x45, 0xCE, 0x0B, 0x16, 0xF9, 0x76, 0x23};
constexpr u8 kVectorCcmp[kCcmpHeaderBytes] = {0x0C, 0xE7, 0x00, 0x20,
                                              0x76, 0x97, 0x03, 0xB5};
constexpr u8 kBssid[kMacBytes] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
constexpr u8 kOwn[kMacBytes] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
constexpr u8 kPeer[kMacBytes] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};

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

bool same(const u8* a, const u8* b, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

void copy(u8* dst, const u8* src, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        dst[i] = src[i];
    }
}

void install_vector_key(CcmpKey& key) {
    u8 tk[16];
    from_hex("c97c1f67ce371185514a8a19f2bdd52f", tk, sizeof tk);
    ccmp_install(key, tk, 0, 0);
}

u32 encrypt_vector(CcmpKey& key, u8* frame, u32 capacity, u64 pn) {
    copy(frame, kVectorHeader, kHeaderBytes);
    copy(frame + kHeaderBytes, kVectorPlain, kPayloadBytes);
    key.tx_pn = pn - 1;
    return ccmp_encrypt(key, frame, kHeaderBytes, kHeaderBytes + kPayloadBytes, capacity);
}

u32 encrypt_qos(CcmpKey& key, u8* frame, u32 capacity, u8 tid, u64 pn) {
    for (u32 i = 0; i < kQosHeaderBytes; ++i) {
        frame[i] = 0;
    }
    frame[0] = 0x88;
    frame[1] = 0x01;   // ToDS
    copy(frame + 4, kBssid, kMacBytes);
    copy(frame + 10, kOwn, kMacBytes);
    copy(frame + 16, kPeer, kMacBytes);
    frame[24] = tid;
    for (u32 i = 0; i < kPayloadBytes; ++i) {
        frame[kQosHeaderBytes + i] = static_cast<u8>(i);
    }
    key.tx_pn = pn - 1;
    return ccmp_encrypt(key, frame, kQosHeaderBytes, kQosHeaderBytes + kPayloadBytes, capacity);
}

void computes_the_nonce_and_aad() {
    u8 nonce[13];
    ccmp_nonce(kVectorHeader, kHeaderBytes, kVectorPn, nonce);
    CHECK(hex(nonce, sizeof nonce) == std::string("005030f1844408b5039776e70c"));

    u8 aad[30] = {};
    CHECK_EQ(ccmp_aad(kVectorHeader, kHeaderBytes, aad), 22u);
    CHECK(hex(aad, 22) == std::string("08400fd2e128a57c5030f1844408abaea5b8fcba0000"));

    u8 qos[32] = {};
    qos[0] = 0x88;
    qos[1] = 0x43;   // ToDS, FromDS, Protected
    for (u32 i = 4; i < 22; ++i) {
        qos[i] = static_cast<u8>(i);
    }
    qos[22] = 0xCD;
    qos[23] = 0xAB;
    for (u32 i = 24; i < 30; ++i) {
        qos[i] = static_cast<u8>(0x40 + i);
    }
    qos[30] = 0x35;
    qos[31] = 0x21;

    CHECK_EQ(ccmp_aad(qos, sizeof qos, aad), 30u);
    CHECK_EQ(aad[0], static_cast<u8>(0x88));
    CHECK_EQ(aad[1], static_cast<u8>(0x43));
    CHECK(same(aad + 2, qos + 4, 18));
    CHECK_EQ(aad[20], static_cast<u8>(0x0D));
    CHECK_EQ(aad[21], static_cast<u8>(0));
    CHECK(same(aad + 22, qos + 24, 6));
    CHECK_EQ(aad[28], static_cast<u8>(0x05));
    CHECK_EQ(aad[29], static_cast<u8>(0));
    CHECK_EQ(ccmp_aad(qos, 29, aad), 0u);
    CHECK_EQ(ccmp_aad(qos, 23, aad), 0u);

    ccmp_nonce(qos, sizeof qos, 0x010203040506, nonce);
    CHECK_EQ(nonce[0], static_cast<u8>(0x05));
    CHECK(same(nonce + 1, qos + 10, 6));
    const u8 pn_bytes[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    CHECK(same(nonce + 7, pn_bytes, sizeof pn_bytes));
}

void encrypts_and_decrypts_the_annex_vector() {
    CcmpKey key;
    install_vector_key(key);

    u8 frame[64] = {};
    const u32 length = encrypt_vector(key, frame, sizeof frame, kVectorPn);
    CHECK_EQ(length, 60u);
    CHECK_EQ(key.tx_pn, kVectorPn);
    CHECK_EQ(frame[1], static_cast<u8>(0x48));
    CHECK(same(frame + kHeaderBytes, kVectorCcmp, kCcmpHeaderBytes));
    CHECK(same(frame + kHeaderBytes + kCcmpHeaderBytes, kVectorCipher, kPayloadBytes));
    CHECK(same(frame + kHeaderBytes + kCcmpHeaderBytes + kPayloadBytes, kVectorMic,
               kCcmpMicBytes));

    u32 out_bytes = 0;
    CHECK(ccmp_decrypt(key, frame, kHeaderBytes, length, out_bytes) == CcmpResult::Ok);
    CHECK_EQ(out_bytes, 44u);
    CHECK_EQ(frame[1], static_cast<u8>(0x08));
    CHECK(same(frame + kHeaderBytes, kVectorPlain, kPayloadBytes));
    CHECK_EQ(key.rx_pn[kReplaySlots - 1], kVectorPn);
}

void refuses_a_replayed_frame() {
    CcmpKey key;
    install_vector_key(key);

    u8 air[64] = {};
    const u32 length = encrypt_vector(key, air, sizeof air, kVectorPn);
    u8 again[sizeof air];
    copy(again, air, length);

    u32 out_bytes = 0;
    CHECK(ccmp_decrypt(key, air, kHeaderBytes, length, out_bytes) == CcmpResult::Ok);
    CHECK_EQ(key.rx_pn[kReplaySlots - 1], kVectorPn);
    CHECK(ccmp_decrypt(key, again, kHeaderBytes, length, out_bytes) == CcmpResult::Replay);
    CHECK_EQ(key.rx_pn[kReplaySlots - 1], kVectorPn);
}

void refuses_a_changed_frame() {
    CcmpKey key;
    install_vector_key(key);

    u8 air[64] = {};
    const u32 length = encrypt_vector(key, air, sizeof air, kVectorPn);
    u8 frame[sizeof air];
    u32 out_bytes = 0;

    copy(frame, air, length);
    frame[kHeaderBytes + kCcmpHeaderBytes] =
        static_cast<u8>(frame[kHeaderBytes + kCcmpHeaderBytes] ^ 0x01);
    CHECK(ccmp_decrypt(key, frame, kHeaderBytes, length, out_bytes) == CcmpResult::BadMic);

    copy(frame, air, length);
    frame[16] = static_cast<u8>(frame[16] ^ 0x01);   // A3 is part of the AAD
    CHECK(ccmp_decrypt(key, frame, kHeaderBytes, length, out_bytes) == CcmpResult::BadMic);
    CHECK_EQ(key.rx_pn[kReplaySlots - 1], static_cast<u64>(0));
}

void refuses_bad_ccmp_headers() {
    CcmpKey key;
    install_vector_key(key);

    u8 air[64] = {};
    const u32 length = encrypt_vector(key, air, sizeof air, kVectorPn);
    u32 out_bytes = 0;

    air[kHeaderBytes + 3] = 0x00;   // ExtIV clear
    CHECK(ccmp_decrypt(key, air, kHeaderBytes, length, out_bytes) == CcmpResult::NoExtIv);
    air[kHeaderBytes + 3] = 0x60;   // ExtIV with key ID 1
    CHECK(ccmp_decrypt(key, air, kHeaderBytes, length, out_bytes) == CcmpResult::WrongKeyId);
    air[kHeaderBytes + 3] = 0x20;
    CHECK(ccmp_decrypt(key, air, kHeaderBytes, kHeaderBytes + 15, out_bytes) ==
          CcmpResult::TooShort);
    CHECK(ccmp_decrypt(key, air, kHeaderBytes - 1, length, out_bytes) == CcmpResult::TooShort);

    CcmpKey absent;
    CHECK(ccmp_decrypt(absent, air, kHeaderBytes, length, out_bytes) == CcmpResult::NoKey);
}

void keeps_a_replay_counter_per_tid() {
    CcmpKey key;
    install_vector_key(key);

    u8 frame[64] = {};
    u32 out_bytes = 0;

    const u32 tid0 = encrypt_qos(key, frame, sizeof frame, 0, 20);
    CHECK(ccmp_decrypt(key, frame, kQosHeaderBytes, tid0, out_bytes) == CcmpResult::Ok);
    CHECK_EQ(key.rx_pn[0], static_cast<u64>(20));

    const u32 tid5 = encrypt_qos(key, frame, sizeof frame, 5, 10);
    CHECK(ccmp_decrypt(key, frame, kQosHeaderBytes, tid5, out_bytes) == CcmpResult::Ok);
    CHECK_EQ(key.rx_pn[5], static_cast<u64>(10));
    CHECK_EQ(key.rx_pn[kReplaySlots - 1], static_cast<u64>(0));
}

void wipes_the_key() {
    CcmpKey key;
    install_vector_key(key);
    ccmp_wipe(key);

    CHECK(!key.installed);
    CHECK_EQ(key.tx_pn, static_cast<u64>(0));
    const auto* raw = reinterpret_cast<const u8*>(&key);
    for (usize i = 0; i < sizeof key; ++i) {
        CHECK_EQ(raw[i], static_cast<u8>(0));
    }
}

void round_trips_large_frames() {
    CcmpKey key;
    install_vector_key(key);

    constexpr u32 kBodyBytes = 1500;
    u8 frame[kHeaderBytes + kBodyBytes + kCcmpHeaderBytes + kCcmpMicBytes];
    u8 plain[kBodyBytes];
    for (u32 i = 0; i < kBodyBytes; ++i) {
        plain[i] = static_cast<u8>((i * 31 + 7) & 0xFF);
    }

    for (u32 pn = 1; pn <= 100; ++pn) {
        for (u32 i = 0; i < kHeaderBytes; ++i) {
            frame[i] = 0;
        }
        frame[0] = 0x08;
        frame[1] = 0x01;   // ToDS
        copy(frame + kHeaderBytes, plain, kBodyBytes);
        key.tx_pn = pn - 1;
        const u32 length = ccmp_encrypt(key, frame, kHeaderBytes, kHeaderBytes + kBodyBytes,
                                        sizeof frame);
        CHECK_EQ(length, kHeaderBytes + kBodyBytes + kCcmpHeaderBytes + kCcmpMicBytes);

        u32 out_bytes = 0;
        CHECK(ccmp_decrypt(key, frame, kHeaderBytes, length, out_bytes) == CcmpResult::Ok);
        CHECK_EQ(out_bytes, kHeaderBytes + kBodyBytes);
        CHECK(same(frame + kHeaderBytes, plain, kBodyBytes));
    }
    CHECK_EQ(key.tx_pn, static_cast<u64>(100));
    CHECK_EQ(key.rx_pn[kReplaySlots - 1], static_cast<u64>(100));
}

}

int main() {
    computes_the_nonce_and_aad();
    encrypts_and_decrypts_the_annex_vector();
    refuses_a_replayed_frame();
    refuses_a_changed_frame();
    refuses_bad_ccmp_headers();
    keeps_a_replay_counter_per_tid();
    wipes_the_key();
    round_trips_large_frames();
    return check::finish("test_wifi_ccmp");
}
