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

#include "wifi_ccmp.hpp"

#include "../crypto/wipe.hpp"

namespace {

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::wifi;

constexpr u32 kHeaderBytes = 24;
constexpr u8 kFrameTypeData = 2;
constexpr u8 kProtected = 0x40;
constexpr u8 kQosSubtype = 0x80;
constexpr u8 kBothDs = 0x03;
constexpr u8 kExtIv = 0x20;
constexpr u8 kCcmFlags = 0x59;       // Adata, M = 8, L = 2
constexpr u8 kCounterFlags = 0x01;
constexpr u32 kNonQosSlot = kReplaySlots - 1;

void copy_bytes(u8* dst, const u8* src, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        dst[i] = src[i];
    }
}

bool is_data(const u8* frame) {
    return ((frame[0] >> 2) & 0x03) == kFrameTypeData;
}

bool is_qos(const u8* frame) {
    return is_data(frame) && (frame[0] & kQosSubtype) != 0;
}

u32 qos_control_offset(const u8* frame) {
    return kHeaderBytes + ((frame[1] & kBothDs) == kBothDs ? 6 : 0);
}

u32 replay_slot(const u8* frame) {
    if (!is_qos(frame)) {
        return kNonQosSlot;
    }
    return static_cast<u32>(frame[qos_control_offset(frame)] & 0x0F);
}

void write_counter(u8 (&block)[16], const u8 (&nonce)[13], u16 index) {
    block[0] = kCounterFlags;
    copy_bytes(block + 1, nonce, 13);
    block[14] = static_cast<u8>(index >> 8);
    block[15] = static_cast<u8>(index);
}

void write_b0(u8 (&block)[16], const u8 (&nonce)[13], u32 bytes) {
    block[0] = kCcmFlags;
    copy_bytes(block + 1, nonce, 13);
    block[14] = static_cast<u8>(bytes >> 8);
    block[15] = static_cast<u8>(bytes);
}

void mac_start(const crypto::Aes128& aes, const u8 (&nonce)[13], u32 bytes, u8 (&x)[16],
               u8 (&s0)[16]) {
    u8 b0[16];
    u8 a0[16];
    write_b0(b0, nonce, bytes);
    write_counter(a0, nonce, 0);
    aes.encrypt2(b0, a0, x, s0);
    crypto::secure_zero(b0, sizeof b0);
    crypto::secure_zero(a0, sizeof a0);
}

void mac_aad(const crypto::Aes128& aes, u8 (&x)[16], const u8* aad, u32 aad_bytes) {
    const u32 total = aad_bytes + 2;
    for (u32 at = 0; at < total; at += 16) {
        u8 block[16]{};
        for (u32 i = 0; i < 16 && at + i < total; ++i) {
            const u32 index = at + i;
            block[i] = index == 0 ? static_cast<u8>(aad_bytes >> 8)
                     : index == 1 ? static_cast<u8>(aad_bytes)
                     : aad[index - 2];
        }
        for (u32 i = 0; i < 16; ++i) {
            x[i] = static_cast<u8>(x[i] ^ block[i]);
        }
        aes.encrypt(x, x);
        crypto::secure_zero(block, sizeof block);
    }
}

// Runs the CBC-MAC over the payload, pairing each block with its counter block
// in one bitsliced pass. With stream set, the counter stream is XORed into the
// payload as well, which encrypts it.
void mac_payload(const crypto::Aes128& aes, const u8 (&nonce)[13], u8 (&x)[16], u8* payload,
                 u32 bytes, bool stream) {
    for (u32 at = 0, index = 1; at < bytes; at += 16, ++index) {
        u8 mac_in[16];
        u8 counter[16];
        u8 key_stream[16];
        const u32 count = bytes - at < 16 ? bytes - at : 16;
        for (u32 i = 0; i < 16; ++i) {
            const u8 plain = i < count ? payload[at + i] : static_cast<u8>(0);
            mac_in[i] = static_cast<u8>(x[i] ^ plain);
        }
        write_counter(counter, nonce, static_cast<u16>(index));
        aes.encrypt2(mac_in, counter, x, key_stream);
        if (stream) {
            for (u32 i = 0; i < count; ++i) {
                payload[at + i] = static_cast<u8>(payload[at + i] ^ key_stream[i]);
            }
        }
        crypto::secure_zero(mac_in, sizeof mac_in);
        crypto::secure_zero(counter, sizeof counter);
        crypto::secure_zero(key_stream, sizeof key_stream);
    }
}

void apply_stream(const crypto::Aes128& aes, const u8 (&nonce)[13], u8* payload, u32 bytes) {
    for (u32 at = 0, index = 1; at < bytes; at += 16, ++index) {
        u8 counter[16];
        u8 key_stream[16];
        const u32 count = bytes - at < 16 ? bytes - at : 16;
        write_counter(counter, nonce, static_cast<u16>(index));
        aes.encrypt(counter, key_stream);
        for (u32 i = 0; i < count; ++i) {
            payload[at + i] = static_cast<u8>(payload[at + i] ^ key_stream[i]);
        }
        crypto::secure_zero(counter, sizeof counter);
        crypto::secure_zero(key_stream, sizeof key_stream);
    }
}

void finish_mac(const u8 (&x)[16], const u8 (&s0)[16], u8 (&tag)[kCcmpMicBytes]) {
    for (u32 i = 0; i < kCcmpMicBytes; ++i) {
        tag[i] = static_cast<u8>(x[i] ^ s0[i]);
    }
}

bool mic_equal(const u8* a, const u8* b) {
    u8 diff = 0;
    for (u32 i = 0; i < kCcmpMicBytes; ++i) {
        diff = static_cast<u8>(diff | (a[i] ^ b[i]));
    }
    return diff == 0;
}

u64 read_pn(const u8* ccmp) {
    u64 pn = 0;
    pn |= static_cast<u64>(ccmp[0]);
    pn |= static_cast<u64>(ccmp[1]) << 8;
    pn |= static_cast<u64>(ccmp[4]) << 16;
    pn |= static_cast<u64>(ccmp[5]) << 24;
    pn |= static_cast<u64>(ccmp[6]) << 32;
    pn |= static_cast<u64>(ccmp[7]) << 40;
    return pn;
}

void write_pn(u8* ccmp, u64 pn, u8 key_id) {
    ccmp[0] = static_cast<u8>(pn);
    ccmp[1] = static_cast<u8>(pn >> 8);
    ccmp[2] = 0;
    ccmp[3] = static_cast<u8>(kExtIv | (key_id << 6));
    ccmp[4] = static_cast<u8>(pn >> 16);
    ccmp[5] = static_cast<u8>(pn >> 24);
    ccmp[6] = static_cast<u8>(pn >> 32);
    ccmp[7] = static_cast<u8>(pn >> 40);
}

}

namespace hombre::net::wifi {

void ccmp_install(CcmpKey& key, const u8 (&tk)[16], u8 key_id, u64 rsc) {
    key.aes.set_key(tk);
    key.key_id = static_cast<u8>(key_id & 0x03);
    key.tx_pn = 0;
    for (u32 i = 0; i < kReplaySlots; ++i) {
        key.rx_pn[i] = rsc;
    }
    key.installed = true;
}

void ccmp_wipe(CcmpKey& key) {
    crypto::secure_zero(&key, sizeof key);
}

void ccmp_nonce(const u8* header, u32 header_bytes, u64 pn, u8 (&nonce)[13]) {
    for (u32 i = 0; i < 13; ++i) {
        nonce[i] = 0;
    }
    if (header == nullptr || header_bytes < kHeaderBytes) {
        return;
    }
    const bool qos = is_qos(header);
    const u32 needed = kHeaderBytes + ((header[1] & kBothDs) == kBothDs ? 6 : 0) +
                       (qos ? 2 : 0);
    if (header_bytes < needed) {
        return;
    }
    nonce[0] = qos ? static_cast<u8>(header[qos_control_offset(header)] & 0x0F) : 0;
    copy_bytes(nonce + 1, header + 10, 6);
    nonce[7] = static_cast<u8>(pn >> 40);
    nonce[8] = static_cast<u8>(pn >> 32);
    nonce[9] = static_cast<u8>(pn >> 24);
    nonce[10] = static_cast<u8>(pn >> 16);
    nonce[11] = static_cast<u8>(pn >> 8);
    nonce[12] = static_cast<u8>(pn);
}

u32 ccmp_aad(const u8* header, u32 header_bytes, u8 (&aad)[30]) {
    if (header == nullptr || header_bytes < kHeaderBytes) {
        return 0;
    }
    const bool data = is_data(header);
    const bool qos = is_qos(header);
    const bool both_ds = (header[1] & kBothDs) == kBothDs;
    const u32 needed = kHeaderBytes + (both_ds ? 6 : 0) + (qos ? 2 : 0);
    if (header_bytes < needed) {
        return 0;
    }

    u8 fc0 = header[0];
    u8 fc1 = static_cast<u8>(header[1] & ~0x38);
    if (data) {
        fc0 = static_cast<u8>(fc0 & ~0x70);
    }
    if (qos) {
        fc1 = static_cast<u8>(fc1 & ~0x80);
    }
    aad[0] = fc0;
    aad[1] = fc1;
    copy_bytes(aad + 2, header + 4, 18);   // A1, A2 and A3
    aad[20] = static_cast<u8>(header[22] & 0x0F);
    aad[21] = 0;
    u32 at = 22;
    if (both_ds) {
        copy_bytes(aad + at, header + 24, 6);
        at += 6;
    }
    if (qos) {
        aad[at] = static_cast<u8>(header[qos_control_offset(header)] & 0x0F);
        aad[at + 1] = 0;
        at += 2;
    }
    return at;
}

u32 ccmp_encrypt(CcmpKey& key, u8* frame, u32 header_bytes, u32 bytes, u32 capacity) {
    if (!key.installed || frame == nullptr || header_bytes < kHeaderBytes ||
        header_bytes > bytes) {
        return 0;
    }
    if (bytes > capacity || capacity - bytes < kCcmpHeaderBytes + kCcmpMicBytes) {
        return 0;
    }

    const u8 fc1 = frame[1];
    frame[1] = static_cast<u8>(fc1 | kProtected);
    u8 aad[30];
    const u32 aad_bytes = ccmp_aad(frame, header_bytes, aad);
    if (aad_bytes == 0) {
        frame[1] = fc1;
        return 0;
    }

    const u32 payload = bytes - header_bytes;
    for (u32 i = bytes; i > header_bytes; --i) {
        frame[i - 1 + kCcmpHeaderBytes] = frame[i - 1];
    }

    const u64 pn = ++key.tx_pn;
    write_pn(frame + header_bytes, pn, key.key_id);
    u8 nonce[13];
    ccmp_nonce(frame, header_bytes, pn, nonce);
    u8* const body = frame + header_bytes + kCcmpHeaderBytes;

    u8 x[16];
    u8 s0[16];
    mac_start(key.aes, nonce, payload, x, s0);
    mac_aad(key.aes, x, aad, aad_bytes);
    mac_payload(key.aes, nonce, x, body, payload, true);
    u8 tag[kCcmpMicBytes];
    finish_mac(x, s0, tag);
    copy_bytes(body + payload, tag, kCcmpMicBytes);

    crypto::secure_zero(x, sizeof x);
    crypto::secure_zero(s0, sizeof s0);
    crypto::secure_zero(tag, sizeof tag);
    crypto::secure_zero(nonce, sizeof nonce);
    crypto::secure_zero(aad, sizeof aad);
    return bytes + kCcmpHeaderBytes + kCcmpMicBytes;
}

CcmpResult ccmp_decrypt(CcmpKey& key, u8* frame, u32 header_bytes, u32 bytes, u32& out_bytes) {
    if (!key.installed) {
        return CcmpResult::NoKey;
    }
    if (frame == nullptr || header_bytes < kHeaderBytes || header_bytes > bytes ||
        bytes - header_bytes < kCcmpHeaderBytes + kCcmpMicBytes) {
        return CcmpResult::TooShort;
    }

    const u8* const ccmp = frame + header_bytes;
    if ((ccmp[3] & kExtIv) == 0) {
        return CcmpResult::NoExtIv;
    }
    if ((ccmp[3] >> 6) != key.key_id) {
        return CcmpResult::WrongKeyId;
    }

    u8 aad[30];
    const u32 aad_bytes = ccmp_aad(frame, header_bytes, aad);
    if (aad_bytes == 0) {
        return CcmpResult::TooShort;
    }

    const u64 pn = read_pn(ccmp);
    const u32 slot = replay_slot(frame);
    if (pn <= key.rx_pn[slot]) {
        return CcmpResult::Replay;
    }

    const u32 payload = bytes - header_bytes - kCcmpHeaderBytes - kCcmpMicBytes;
    u8* const body = frame + header_bytes + kCcmpHeaderBytes;
    u8 nonce[13];
    ccmp_nonce(frame, header_bytes, pn, nonce);
    apply_stream(key.aes, nonce, body, payload);

    u8 x[16];
    u8 s0[16];
    mac_start(key.aes, nonce, payload, x, s0);
    mac_aad(key.aes, x, aad, aad_bytes);
    mac_payload(key.aes, nonce, x, body, payload, false);
    u8 tag[kCcmpMicBytes];
    finish_mac(x, s0, tag);

    const bool good = mic_equal(tag, body + payload);
    crypto::secure_zero(x, sizeof x);
    crypto::secure_zero(s0, sizeof s0);
    crypto::secure_zero(tag, sizeof tag);
    crypto::secure_zero(nonce, sizeof nonce);
    crypto::secure_zero(aad, sizeof aad);
    if (!good) {
        return CcmpResult::BadMic;
    }

    for (u32 i = 0; i < payload; ++i) {
        frame[header_bytes + i] = body[i];
    }
    frame[1] = static_cast<u8>(frame[1] & ~kProtected);
    key.rx_pn[slot] = pn;
    out_bytes = header_bytes + payload;
    return CcmpResult::Ok;
}

}
